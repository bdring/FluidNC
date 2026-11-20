// Copyright (c) 2026 - Mitch Bradley
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

// I2SO shift-register output and the I2S stepping engine for ESP32-P4,
// using the PARLIO TX unit in place of the ESP32's I2S peripheral.
//
// The PARLIO bus is 4 bits wide and drives DATA, BCK and WS as three of its
// data lines; the PARLIO clock itself is not brought out.  Generating BCK
// as data lets WS rise and fall while BCK is idle, so the latch works with
// both edge-triggered latches (74HC595 RCLK) and level-sensitive ones (LED
// driver LE), with the same waveform as the ESP32-S3 engine.
//
// Each I2S frame carries one 32-bit output word in 80 PARLIO clocks:
//   clocks 0-63:  32 data bits, MSB first, two clocks each (BCK low, high)
//   clock  64:    BCK, WS and DATA low
//   clocks 65-79: WS high, latching the word
// The PARLIO clock is 80 / frame_us MHz, i.e. 40 MHz for 2 us frames.
//
// A circular DMA ring of frames streams continuously.  The DMA EOF
// interrupt at the end of each chunk refills that chunk with the frames
// that follow, which is the same sample-by-sample scheme as the ESP32 I2S
// FIFO engine: pulse frames, then delay frames, then call pulse_func.
//
// The GDMA and PARLIO register setup follows the PARLIO stepping engine in
// bdring/FluidNC PR #1964.  It uses private IDF headers (esp_private/gdma*.h,
// hal/parlio_ll.h), written against IDF 5.5.

#include "Driver/step_engine.h"
#include "Driver/i2s_out.h"
#include "Driver/delay_usecs.h"
#include "Driver/fluidnc_gpio.h"
#include "Logging.h"

#include <esp_attr.h>
#include <esp_cache.h>
#include <esp_clk_tree.h>
#include <esp_heap_caps.h>
#include <esp_private/gdma.h>
#include <esp_private/gdma_link.h>
#include <esp_private/periph_ctrl.h>
#include <hal/parlio_ll.h>
#include <soc/parlio_periph.h>

// PARLIO data lines
static const int DATA_LINE = 0;
static const int BCK_LINE  = 1;
static const int WS_LINE   = 2;
static const int BUS_WIDTH = 4;

static const uint32_t CLOCKS_PER_FRAME = 80;
static const size_t   FRAME_BYTES      = CLOCKS_PER_FRAME * BUS_WIDTH / 8;  // 40
static const size_t   FRAME_WORDS      = FRAME_BYTES / sizeof(uint32_t);    // 10

// The ISR refills a chunk while the DMA plays the others, so the step
// latency is up to CHUNK_COUNT chunks and the ISR deadline is
// CHUNK_COUNT - 1 chunks: 64 us and 48 us with 2 us frames.
static const size_t CHUNK_FRAMES = 8;
static const size_t CHUNK_COUNT  = 4;
static const size_t CHUNK_WORDS  = CHUNK_FRAMES * FRAME_WORDS;
static const size_t CHUNK_BYTES  = CHUNK_WORDS * sizeof(uint32_t);  // 320

// With LSB-first packing, each byte holds two clocks, the first in the low
// nibble.  A data bit d is (BCK low, DATA d) then (BCK high, DATA d).
static constexpr uint32_t bitByte(uint32_t nibble, int bit) {
    return ((nibble >> bit) & 1) ? 0x31 : 0x20;
}
// Four data bits, MSB first, as four bytes in memory order
static constexpr uint32_t nibbleWord(uint32_t n) {
    return bitByte(n, 3) | (bitByte(n, 2) << 8) | (bitByte(n, 1) << 16) | (bitByte(n, 0) << 24);
}
// The ISR uses this, so it must be in DRAM, not flash
DRAM_ATTR static const uint32_t nibble_words[16] = {
    nibbleWord(0),  nibbleWord(1),  nibbleWord(2),  nibbleWord(3),  nibbleWord(4),  nibbleWord(5),
    nibbleWord(6),  nibbleWord(7),  nibbleWord(8),  nibbleWord(9),  nibbleWord(10), nibbleWord(11),
    nibbleWord(12), nibbleWord(13), nibbleWord(14), nibbleWord(15),
};
// Clock 64: all low; clocks 65-79: WS high
static const uint32_t LATCH_WORD0 = 0x44444440;
static const uint32_t LATCH_WORD1 = 0x44444444;

static uint32_t i2s_frame_us = 2;

static volatile uint32_t i2s_out_port_data = 0;

static bool i2s_out_initialized = false;

static gdma_channel_handle_t   dma          = nullptr;
static gdma_link_list_handle_t dma_link     = nullptr;
static uint32_t*               ring         = nullptr;
static uint8_t                 refill_chunk = 0;

// The last two words encoded as frames, since the stream alternates
// between the pulse word and the idle word.
struct EncodedFrame {
    uint32_t word;
    uint32_t frame[FRAME_WORDS];
};
static EncodedFrame encoded[2];
static uint8_t      encoded_next = 0;

static void IRAM_ATTR encode_frame(uint32_t word, uint32_t* frame) {
    for (int i = 0; i < 8; i++) {
        frame[i] = nibble_words[(word >> (28 - 4 * i)) & 0xf];
    }
    frame[8] = LATCH_WORD0;
    frame[9] = LATCH_WORD1;
}

static const uint32_t* IRAM_ATTR frame_for(uint32_t word) {
    if (encoded[0].word == word) {
        return encoded[0].frame;
    }
    if (encoded[1].word == word) {
        return encoded[1].frame;
    }
    EncodedFrame& e = encoded[encoded_next];
    encoded_next ^= 1;
    e.word = word;
    encode_frame(word, e.frame);
    return e.frame;
}

static void IRAM_ATTR put_frame(uint32_t* dst, uint32_t word) {
    const uint32_t* src = frame_for(word);
    for (size_t i = 0; i < FRAME_WORDS; i++) {
        dst[i] = src[i];
    }
}

// Interface to step engine

static uint32_t _pulse_counts = 1;
static uint32_t _dir_counts   = 1;
static uint32_t _tick_divisor = 1;

static bool (*_pulse_func)() = nullptr;

static volatile bool     timer_running  = false;
static volatile uint32_t _delay_counts  = 40;
static uint32_t          _pulse_data    = 0;
static bool              _dir_pending   = false;
static uint32_t          _remaining_dir_counts   = 0;
static uint32_t          _remaining_pulse_counts = 0;
static uint32_t          _remaining_delay_counts = 0;

static void IRAM_ATTR fill_chunk(uint32_t* dst) {
    uint32_t remaining_dir   = _remaining_dir_counts;
    uint32_t remaining_pulse = _remaining_pulse_counts;
    uint32_t remaining_delay = _remaining_delay_counts;

    size_t n = 0;
    while (n < CHUNK_FRAMES) {
        uint32_t word;
        if (!timer_running) {
            remaining_dir = remaining_pulse = remaining_delay = 0;
            word                                              = i2s_out_port_data;
        } else if (remaining_dir) {
            --remaining_dir;
            word = i2s_out_port_data;
        } else if (remaining_pulse) {
            --remaining_pulse;
            word = _pulse_data;
        } else if (remaining_delay) {
            --remaining_delay;
            word = i2s_out_port_data;
        } else {
            // Set _pulse_data to the non-pulse value in case pulse_func()
            // does nothing, which can happen if it is not awake
            _pulse_data  = i2s_out_port_data;
            _dir_pending = false;

            _pulse_func();

            // pulse_func() might have stopped the timer; the next pass
            // through the loop handles that.
            remaining_dir   = _dir_pending ? _dir_counts : 0;
            remaining_pulse = _pulse_data == i2s_out_port_data ? 0 : _pulse_counts;
            uint32_t used   = remaining_dir + remaining_pulse;
            uint32_t delay  = _delay_counts;
            remaining_delay = delay > used ? delay - used : 0;
            if (!used && !remaining_delay) {
                remaining_delay = 1;
            }
            continue;
        }
        put_frame(dst, word);
        dst += FRAME_WORDS;
        ++n;
    }

    _remaining_dir_counts   = remaining_dir;
    _remaining_pulse_counts = remaining_pulse;
    _remaining_delay_counts = remaining_delay;
}

static bool IRAM_ATTR on_dma_eof(gdma_channel_handle_t chan, gdma_event_data_t* event, void* arg) {
    // EOFs arrive in ring order, one per chunk, so this is the chunk that
    // the DMA just finished.
    uint8_t idx  = refill_chunk;
    refill_chunk = (idx + 1) % CHUNK_COUNT;

    uint32_t* dst = ring + idx * CHUNK_WORDS;
    fill_chunk(dst);
    // Write back the cache so the DMA sees the new frames.  Writing back a
    // line shared with the next chunk is harmless since the CPU is the only
    // writer of the ring.
    esp_cache_msync(dst, CHUNK_BYTES, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
    return false;
}

static bool init_parlio() {
    PERIPH_RCC_ATOMIC() {
        parlio_ll_enable_bus_clock(0, true);
        parlio_ll_reset_register(0);
    }
    PERIPH_RCC_ATOMIC() {
        parlio_ll_tx_reset_clock(&PARL_IO);
    }
    parlio_ll_tx_reset_fifo(&PARL_IO);
    PERIPH_RCC_ATOMIC() {
        parlio_ll_tx_enable_clock(&PARL_IO, false);
    }

    parlio_ll_tx_enable_clock_gating(&PARL_IO, false);
    parlio_ll_tx_set_bus_width(&PARL_IO, BUS_WIDTH);
    parlio_ll_tx_set_bit_pack_order(&PARL_IO, PARLIO_BIT_PACK_ORDER_LSB);
    parlio_ll_tx_set_sample_clock_edge(&PARL_IO, PARLIO_SAMPLE_EDGE_POS);
    parlio_ll_tx_set_valid_delay(&PARL_IO, 0, 0);

    uint32_t src_hz = 0;
    if (esp_clk_tree_src_get_freq_hz(
            (soc_module_clk_t)PARLIO_CLK_SRC_PLL_F160M, ESP_CLK_TREE_SRC_FREQ_PRECISION_CACHED, &src_hz) != ESP_OK ||
        src_hz == 0) {
        src_hz = 160000000;
    }
    uint32_t clock_hz = CLOCKS_PER_FRAME * 1000000 / i2s_frame_us;

    hal_utils_clk_div_t div = {};
    div.integer             = (src_hz + clock_hz / 2) / clock_hz;
    if (div.integer < 1 || div.integer > PARLIO_LL_TX_MAX_CLK_INT_DIV) {
        log_error("I2SO: bad PARLIO clock divider");
        return false;
    }

    PERIPH_RCC_ATOMIC() {
        parlio_ll_tx_enable_clock(&PARL_IO, true);
        parlio_ll_tx_set_clock_source(&PARL_IO, PARLIO_CLK_SRC_PLL_F160M);
        parlio_ll_tx_set_clock_div(&PARL_IO, &div);
    }
    return true;
}

static bool init_dma(uint32_t init_val) {
    gdma_channel_alloc_config_t chan_cfg = {};
    chan_cfg.direction                   = GDMA_CHANNEL_DIRECTION_TX;
    // Keep refilling the ring while the cache is disabled for flash writes,
    // else the DMA would replay stale chunks, step pulses included.
    chan_cfg.flags.isr_cache_safe = 1;
    if (gdma_new_axi_channel(&chan_cfg, &dma) != ESP_OK) {
        dma = nullptr;
        log_error("I2SO: GDMA channel alloc failed");
        return false;
    }
    if (gdma_connect(dma, GDMA_MAKE_TRIGGER(GDMA_TRIG_PERIPH_PARLIO, 0)) != ESP_OK) {
        log_error("I2SO: GDMA connect failed");
        return false;
    }

    gdma_strategy_config_t strategy = {};
    strategy.owner_check            = false;
    strategy.auto_update_desc       = false;
    strategy.eof_till_data_popped   = true;
    if (gdma_apply_strategy(dma, &strategy) != ESP_OK) {
        log_error("I2SO: GDMA strategy failed");
        return false;
    }

    gdma_transfer_config_t transfer = {};
    transfer.max_data_burst_size    = 32;
    transfer.access_ext_mem         = false;
    if (gdma_config_transfer(dma, &transfer) != ESP_OK) {
        log_error("I2SO: GDMA transfer config failed");
        return false;
    }

    size_t int_align = 0;
    size_t ext_align = 0;
    gdma_get_alignment_constraints(dma, &int_align, &ext_align);
    if (int_align < 64) {
        int_align = 64;
    }
    static_assert(CHUNK_BYTES % 64 == 0, "Chunks must be 64-byte aligned");
    if (CHUNK_BYTES % int_align) {
        log_error("I2SO: GDMA alignment mismatch");
        return false;
    }

    ring = (uint32_t*)heap_caps_aligned_alloc(int_align, CHUNK_COUNT * CHUNK_BYTES, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    if (!ring) {
        log_error("I2SO: ring alloc failed");
        return false;
    }
    for (size_t i = 0; i < CHUNK_COUNT * CHUNK_FRAMES; i++) {
        put_frame(ring + i * FRAME_WORDS, init_val);
    }
    esp_cache_msync(ring, CHUNK_COUNT * CHUNK_BYTES, ESP_CACHE_MSYNC_FLAG_DIR_C2M);

    gdma_link_list_config_t link_cfg = {};
    link_cfg.num_items               = CHUNK_COUNT;
    link_cfg.item_alignment          = 8;
    if (gdma_new_link_list(&link_cfg, &dma_link) != ESP_OK) {
        dma_link = nullptr;
        log_error("I2SO: GDMA link alloc failed");
        return false;
    }

    gdma_buffer_mount_config_t mounts[CHUNK_COUNT] = {};
    for (size_t i = 0; i < CHUNK_COUNT; i++) {
        mounts[i].buffer           = ring + i * CHUNK_WORDS;
        mounts[i].buffer_alignment = int_align;
        mounts[i].length           = CHUNK_BYTES;
        mounts[i].flags.mark_eof   = 1;
        mounts[i].flags.mark_final = GDMA_FINAL_LINK_TO_DEFAULT;
    }
    mounts[CHUNK_COUNT - 1].flags.mark_final = GDMA_FINAL_LINK_TO_START;
    if (gdma_link_mount_buffers(dma_link, 0, mounts, CHUNK_COUNT, nullptr) != ESP_OK) {
        log_error("I2SO: GDMA mount failed");
        return false;
    }
    for (size_t i = 0; i < CHUNK_COUNT; i++) {
        gdma_link_set_owner(dma_link, (int)i, GDMA_LLI_OWNER_DMA);
    }

    gdma_tx_event_callbacks_t cbs = {};
    cbs.on_trans_eof              = on_dma_eof;
    if (gdma_register_tx_event_callbacks(dma, &cbs, nullptr) != ESP_OK) {
        log_error("I2SO: GDMA callback failed");
        return false;
    }
    return true;
}

static bool start_stream() {
    parlio_ll_tx_reset_fifo(&PARL_IO);
    // While the TX unit is not sending, BCK stays low so the shift
    // registers keep their outputs.
    parlio_ll_tx_set_idle_data_value(&PARL_IO, 0);
    parlio_ll_tx_set_eof_condition(&PARL_IO, PARLIO_LL_TX_EOF_COND_DATA_LEN);
    parlio_ll_tx_set_trans_bit_len(&PARL_IO, 0x01);

    if (gdma_start(dma, gdma_link_get_head_addr(dma_link)) != ESP_OK) {
        log_error("I2SO: GDMA start failed");
        return false;
    }

    uint32_t guard = 200000;
    while (!parlio_ll_tx_is_ready(&PARL_IO) && --guard) {}
    if (guard == 0) {
        log_error("I2SO: PARLIO FIFO not ready");
        gdma_stop(dma);
        gdma_reset(dma);
        return false;
    }

    parlio_ll_tx_start(&PARL_IO, true);
    PERIPH_RCC_ATOMIC() {
        parlio_ll_tx_enable_clock(&PARL_IO, true);
    }
    return true;
}

static void route_pin(pinnum_t pin, int line, int8_t drive_strength) {
    gpio_route(pin, parlio_periph_signals.groups[0].tx_units[0].data_sigs[line]);
    if (drive_strength != -1) {
        gpio_drive_strength(pin, drive_strength);
    }
}

void i2s_out_init(i2s_out_init_t* init_param) {
    if (i2s_out_initialized) {
        return;
    }

    i2s_frame_us = init_param->min_pulse_us;
    if (i2s_frame_us < 2) {
        // 1 us frames would need an 80 MHz PARLIO clock
        log_info("I2SO: Min Pulse 1us unsupported, using 2us");
        i2s_frame_us = 2;
    }

    i2s_out_port_data = init_param->init_val;
    encoded[0].word   = ~init_param->init_val;  // Invalidate the cache
    encoded[1].word   = ~init_param->init_val;

    if (!init_parlio() || !init_dma(init_param->init_val) || !start_stream()) {
        return;
    }

    route_pin(init_param->data_pin, DATA_LINE, init_param->data_drive_strength);
    route_pin(init_param->bck_pin, BCK_LINE, init_param->bck_drive_strength);
    route_pin(init_param->ws_pin, WS_LINE, init_param->ws_drive_strength);

    i2s_out_initialized = true;
}

void IRAM_ATTR i2s_out_write(pinnum_t pin, uint8_t val) {
    uint32_t bit = 1 << pin;
    // Atomic read-modify-write, since this runs in the step ISR (direction
    // pins) and in tasks on either core.  The ISR picks up the new word at
    // its next refill.
    if (val) {
        __atomic_fetch_or(&i2s_out_port_data, bit, __ATOMIC_SEQ_CST);
    } else {
        __atomic_fetch_and(&i2s_out_port_data, ~bit, __ATOMIC_SEQ_CST);
    }
}

uint8_t i2s_out_read(pinnum_t pin) {
    return !!(i2s_out_port_data & (1 << pin));
}

void i2s_out_delay() {
    // A write reaches the pins after at most the whole ring plus the frame
    // that is playing.
    delay_us(i2s_frame_us * (CHUNK_COUNT * CHUNK_FRAMES + 1));
}

static void IRAM_ATTR set_timer_ticks(uint32_t ticks) {
    if (ticks) {
        uint32_t counts = ticks / _tick_divisor;
        _delay_counts   = counts ? counts : 1;
    }
}

static void IRAM_ATTR start_timer() {
    timer_running = true;
}

static void IRAM_ATTR stop_timer() {
    timer_running = false;
}

static uint32_t init_engine(uint32_t dir_delay_us, uint32_t pulse_us, uint32_t& frequency, bool (*callback)(void)) {
    frequency   = 20000000;
    _pulse_func = callback;

    if (pulse_us < i2s_frame_us) {
        pulse_us = i2s_frame_us;
    }
    if (pulse_us > I2S_MAX_USEC_PER_PULSE) {
        pulse_us = I2S_MAX_USEC_PER_PULSE;
    }
    _pulse_counts = (pulse_us + i2s_frame_us - 1) / i2s_frame_us;
    // At least one frame so the direction change latches before the step
    _dir_counts   = dir_delay_us ? (dir_delay_us + i2s_frame_us - 1) / i2s_frame_us : 1;
    _tick_divisor = frequency * i2s_frame_us / 1000000;

    set_timer_ticks(100);

    return _pulse_counts * i2s_frame_us;
}

static uint32_t init_step_pin(pinnum_t step_pin, bool step_invert) {
    return step_pin;
}

static void IRAM_ATTR set_dir_pin(pinnum_t pin, bool level) {
    i2s_out_write(pin, level);
}

// The direction frames are inserted ahead of the pulse by fill_chunk()
static void IRAM_ATTR finish_dir() {
    _dir_pending = true;
}

static void IRAM_ATTR start_step() {
    _pulse_data = i2s_out_port_data;
}

static void IRAM_ATTR set_step_pin(pinnum_t pin, bool level) {
    uint32_t bit = 1 << pin;
    if (level) {
        _pulse_data |= bit;
    } else {
        _pulse_data &= ~bit;
    }
}

static void IRAM_ATTR finish_step() {}

static bool IRAM_ATTR start_unstep() {
    return true;  // Skip the rest of the step process
}

// Not called since start_unstep() returns true
static void IRAM_ATTR finish_unstep() {}

static uint32_t max_pulses_per_sec() {
    return 1000000 / (2 * _pulse_counts * i2s_frame_us);
}

// clang-format off
static step_engine_t i2s_engine = {
    "I2S",
    init_engine,
    init_step_pin,
    set_dir_pin,
    finish_dir,
    start_step,
    set_step_pin,
    finish_step,
    start_unstep,
    finish_unstep,
    max_pulses_per_sec,
    set_timer_ticks,
    start_timer,
    stop_timer,
    NULL
};
// clang-format on
REGISTER_STEP_ENGINE(I2S, &i2s_engine);
