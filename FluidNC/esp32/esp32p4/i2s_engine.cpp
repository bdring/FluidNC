// Copyright (c) 2026 - Mitch Bradley
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

// I2SO shift-register output and the I2S stepping engine for ESP32-P4.
//
// The ESP32-P4 has no CPU-writable I2S FIFO like the ESP32's, so frames
// stream from a circular DMA ring.  The DMA EOF interrupt at the end of each
// chunk refills that chunk with the frames that follow, which is the same
// sample-by-sample scheme as the ESP32 I2S FIFO engine: pulse frames, then
// delay frames, then call pulse_func.
//
// Two peripherals can produce the frames; build with -DI2SO_USE_PARLIO to
// select PARLIO, else I2S is used.
//
// I2S: one 32-bit TDM slot per frame, MSB first, with a one-BCK WS pulse
// that rises with the first bit of each frame and latches the previous
// frame, like the ESP32 engine.  BCK is 32 / frame_us MHz.
//
// PARLIO: the 4-bit bus drives DATA, BCK and WS as data lines; the PARLIO
// clock is not brought out.  Generating BCK as data lets WS rise and fall
// while BCK is idle, the same waveform as the ESP32-S3 engine, so
// level-sensitive latches see no shifting while WS is high.  Each frame is
// 80 PARLIO clocks:
//   clocks 0-63:  32 data bits, MSB first, two clocks each (BCK low, high)
//   clock  64:    BCK, WS and DATA low
//   clocks 65-79: WS high, latching the word
// The PARLIO clock is 80 / frame_us MHz, i.e. 40 MHz for 2 us frames.
//
// The GDMA and PARLIO register setup follows the PARLIO stepping engine in
// bdring/FluidNC PR #1964.  This uses private IDF headers (esp_private/*.h,
// hal/*_ll.h), written against IDF 5.5.

#include "Driver/step_engine.h"
#include "Driver/i2s_out.h"
#include "Driver/delay_usecs.h"
#include "Driver/fluidnc_gpio.h"
#include "Logging.h"

#include <esp_attr.h>
#include <esp_cache.h>
#include <esp_heap_caps.h>
#include <esp_private/gdma.h>
#include <esp_private/gdma_link.h>
#include <esp_private/periph_ctrl.h>

#ifdef I2SO_USE_PARLIO
#    include <esp_clk_tree.h>
#    include <hal/parlio_ll.h>
#    include <soc/parlio_periph.h>
#else
#    include <clk_ctrl_os.h>  // APLL
#    include <esp_private/i2s_platform.h>
#    include <hal/i2s_ll.h>
#    include <soc/i2s_periph.h>
#endif

// The ISR refills a chunk while the DMA plays the others, so the step
// latency is up to CHUNK_COUNT chunks and the ISR deadline is
// CHUNK_COUNT - 1 chunks: 64 us and 48 us with 2 us frames.
static const size_t CHUNK_FRAMES = 8;
static const size_t CHUNK_COUNT  = 4;

static uint32_t i2s_frame_us = 2;

static volatile uint32_t i2s_out_port_data = 0;

static bool i2s_out_initialized = false;

#ifdef I2SO_USE_PARLIO

// PARLIO data lines
static const int DATA_LINE = 0;
static const int BCK_LINE  = 1;
static const int WS_LINE   = 2;
static const int BUS_WIDTH = 4;

static const uint32_t CLOCKS_PER_FRAME = 80;
static const size_t   FRAME_WORDS      = CLOCKS_PER_FRAME * BUS_WIDTH / 32;  // 10

// 1 us frames would need an 80 MHz PARLIO clock
static const uint32_t MIN_FRAME_US = 2;

// As in PR #1964
static const size_t MIN_DMA_ALIGN = 64;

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

static bool init_peripheral(uint32_t init_val) {
    encoded[0].word = ~init_val;  // Invalidate the cache
    encoded[1].word = ~init_val;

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

static esp_err_t new_dma_channel(const gdma_channel_alloc_config_t* cfg, gdma_channel_handle_t* chan) {
    return gdma_new_axi_channel(cfg, chan);
}

static gdma_trigger_t dma_trigger() {
    return GDMA_MAKE_TRIGGER(GDMA_TRIG_PERIPH_PARLIO, 0);
}

static void before_dma_start() {
    parlio_ll_tx_reset_fifo(&PARL_IO);
    // While the TX unit is not sending, BCK stays low so the shift
    // registers keep their outputs.
    parlio_ll_tx_set_idle_data_value(&PARL_IO, 0);
    parlio_ll_tx_set_eof_condition(&PARL_IO, PARLIO_LL_TX_EOF_COND_DATA_LEN);
    parlio_ll_tx_set_trans_bit_len(&PARL_IO, 0x01);
}

static bool after_dma_start() {
    uint32_t guard = 200000;
    while (!parlio_ll_tx_is_ready(&PARL_IO) && --guard) {}
    if (guard == 0) {
        log_error("I2SO: PARLIO FIFO not ready");
        return false;
    }
    parlio_ll_tx_start(&PARL_IO, true);
    PERIPH_RCC_ATOMIC() {
        parlio_ll_tx_enable_clock(&PARL_IO, true);
    }
    return true;
}

static void route_pins(i2s_out_init_t* p) {
    auto& sigs = parlio_periph_signals.groups[0].tx_units[0].data_sigs;
    gpio_route(p->data_pin, sigs[DATA_LINE]);
    gpio_route(p->bck_pin, sigs[BCK_LINE]);
    gpio_route(p->ws_pin, sigs[WS_LINE]);
}

#else  // I2S

static const size_t FRAME_WORDS = 1;

static const size_t MIN_DMA_ALIGN = 4;

static int        i2s_port = -1;
static i2s_dev_t* i2s_hw   = nullptr;

#    if HAL_CONFIG(CHIP_SUPPORT_MIN_REV) >= 300
static const uint32_t MIN_FRAME_US = 1;
#    else
// Before rev 3, I2S cannot use PLL_F160M, and the APLL tops out at 125 MHz,
// too slow for the 64 MHz MCLK that 1 us frames need.
static const uint32_t MIN_FRAME_US = 2;
#    endif

static void IRAM_ATTR put_frame(uint32_t* dst, uint32_t word) {
    *dst = word;
}

static bool init_peripheral(uint32_t init_val) {
    // Take the highest free port; the audio driver allocates from 0
    for (int port = SOC_I2S_NUM - 1; port >= 0; --port) {
        if (i2s_platform_acquire_occupation(I2S_CTLR_HP, port, "i2so") == ESP_OK) {
            i2s_port = port;
            break;
        }
    }
    if (i2s_port < 0) {
        log_error("I2SO: no free I2S port");
        return false;
    }
    i2s_hw = I2S_LL_GET_HW(i2s_port);

    // BCK = MCLK / 2
    uint32_t mclk_hz = 2 * 32 * 1000000 / i2s_frame_us;

#    if HAL_CONFIG(CHIP_SUPPORT_MIN_REV) >= 300
    i2s_clock_src_t src    = I2S_CLK_SRC_PLL_160M;
    uint32_t        src_hz = 160000000;
#    else
    i2s_clock_src_t src    = I2S_CLK_SRC_APLL;
    uint32_t        src_hz = 0;
    periph_rtc_apll_acquire();
    if (periph_rtc_apll_freq_set(64000000, &src_hz) != ESP_OK) {
        log_error("I2SO: APLL is in use at " << src_hz << " Hz");
        return false;
    }
#    endif

    // MCLK = src / (integer + numerator / denominator), with the fraction
    // rounded to a half, which covers 160 MHz / 64 MHz
    uint32_t            twice = (2 * (uint64_t)src_hz + mclk_hz / 2) / mclk_hz;
    hal_utils_clk_div_t div   = {};
    div.integer               = twice / 2;
    if (twice & 1) {
        div.numerator   = 1;
        div.denominator = 2;
    }
    if (div.integer < 2) {
        log_error("I2SO: bad I2S clock divider");
        return false;
    }

    PERIPH_RCC_ATOMIC() {
        i2s_ll_tx_enable_clock(i2s_hw);
        i2s_ll_tx_clk_set_src(i2s_hw, src);
        i2s_ll_tx_set_mclk(i2s_hw, &div);
    }
    i2s_ll_tx_set_bck_div_num(i2s_hw, 2);

    i2s_ll_tx_stop(i2s_hw);
    i2s_ll_tx_set_slave_mod(i2s_hw, false);

    // One 32-bit slot per frame, MSB first, with a one-BCK WS pulse that
    // starts with the first bit
    i2s_ll_tx_enable_tdm(i2s_hw);
    i2s_ll_tx_set_sample_bit(i2s_hw, 32, 32);
    i2s_ll_tx_set_half_sample_bit(i2s_hw, 16);
    i2s_ll_tx_set_chan_num(i2s_hw, 1);
    i2s_ll_tx_set_active_chan_mask(i2s_hw, 0x1);
    i2s_ll_tx_set_skip_mask(i2s_hw, false);
    i2s_ll_tx_enable_mono_mode(i2s_hw, false);
    i2s_ll_tx_set_ws_width(i2s_hw, 1);
    i2s_ll_tx_set_ws_idle_pol(i2s_hw, true);
    i2s_ll_tx_enable_msb_shift(i2s_hw, false);
    i2s_ll_tx_set_bit_order(i2s_hw, false);
    i2s_ll_tx_enable_left_align(i2s_hw, true);
    i2s_ll_tx_enable_big_endian(i2s_hw, false);
    i2s_ll_tx_set_pcm_type(i2s_hw, I2S_PCM_DISABLE);
    return true;
}

static esp_err_t new_dma_channel(const gdma_channel_alloc_config_t* cfg, gdma_channel_handle_t* chan) {
    return gdma_new_ahb_channel(cfg, chan);
}

static gdma_trigger_t dma_trigger() {
    // GDMA_MAKE_TRIGGER pastes the port number into macro names
    switch (i2s_port) {
        case 0:
            return GDMA_MAKE_TRIGGER(GDMA_TRIG_PERIPH_I2S, 0);
        case 1:
            return GDMA_MAKE_TRIGGER(GDMA_TRIG_PERIPH_I2S, 1);
        default:
            return GDMA_MAKE_TRIGGER(GDMA_TRIG_PERIPH_I2S, 2);
    }
}

static void before_dma_start() {
    i2s_ll_tx_reset(i2s_hw);
    i2s_ll_tx_reset_fifo(i2s_hw);
}

static bool after_dma_start() {
    i2s_ll_tx_start(i2s_hw);
    return true;
}

static void route_pins(i2s_out_init_t* p) {
    auto& sigs = i2s_periph_signal[i2s_port];
    gpio_route(p->data_pin, sigs.data_out_sig);
    gpio_route(p->bck_pin, sigs.m_tx_bck_sig);
    gpio_route(p->ws_pin, sigs.m_tx_ws_sig);
}

#endif

static const size_t CHUNK_WORDS = CHUNK_FRAMES * FRAME_WORDS;
static const size_t CHUNK_BYTES = CHUNK_WORDS * sizeof(uint32_t);

static gdma_channel_handle_t   dma          = nullptr;
static gdma_link_list_handle_t dma_link     = nullptr;
static uint32_t*               ring         = nullptr;
static uint8_t                 refill_chunk = 0;

// Interface to step engine

static uint32_t _pulse_counts = 1;
static uint32_t _dir_counts   = 1;
static uint32_t _tick_divisor = 1;

static bool (*_pulse_func)() = nullptr;

static volatile bool     timer_running           = false;
static volatile uint32_t _delay_counts           = 40;
static uint32_t          _pulse_data             = 0;
static bool              _dir_pending            = false;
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

static bool init_dma(uint32_t init_val) {
    gdma_channel_alloc_config_t chan_cfg = {};
    chan_cfg.direction                   = GDMA_CHANNEL_DIRECTION_TX;
    // Keep refilling the ring while the cache is disabled for flash writes,
    // else the DMA would replay stale chunks, step pulses included.
    chan_cfg.flags.isr_cache_safe = 1;
    if (new_dma_channel(&chan_cfg, &dma) != ESP_OK) {
        dma = nullptr;
        log_error("I2SO: GDMA channel alloc failed");
        return false;
    }
    if (gdma_connect(dma, dma_trigger()) != ESP_OK) {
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
    if (int_align < MIN_DMA_ALIGN) {
        int_align = MIN_DMA_ALIGN;
    }
    if (CHUNK_BYTES % int_align) {
        log_error("I2SO: GDMA alignment mismatch");
        return false;
    }

    ring = (uint32_t*)heap_caps_aligned_alloc(64, CHUNK_COUNT * CHUNK_BYTES, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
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
    before_dma_start();
    if (gdma_start(dma, gdma_link_get_head_addr(dma_link)) != ESP_OK) {
        log_error("I2SO: GDMA start failed");
        return false;
    }
    if (!after_dma_start()) {
        gdma_stop(dma);
        gdma_reset(dma);
        return false;
    }
    return true;
}

void i2s_out_init(i2s_out_init_t* init_param) {
    if (i2s_out_initialized) {
        return;
    }

    i2s_frame_us = init_param->min_pulse_us;
    if (i2s_frame_us < MIN_FRAME_US) {
        log_info("I2SO: Min Pulse " << i2s_frame_us << "us unsupported, using " << MIN_FRAME_US << "us");
        i2s_frame_us = MIN_FRAME_US;
    }

    i2s_out_port_data = init_param->init_val;

    if (!init_peripheral(init_param->init_val) || !init_dma(init_param->init_val) || !start_stream()) {
        return;
    }

    route_pins(init_param);
    if (init_param->data_drive_strength != -1) {
        gpio_drive_strength(init_param->data_pin, init_param->data_drive_strength);
    }
    if (init_param->bck_drive_strength != -1) {
        gpio_drive_strength(init_param->bck_pin, init_param->bck_drive_strength);
    }
    if (init_param->ws_drive_strength != -1) {
        gpio_drive_strength(init_param->ws_pin, init_param->ws_drive_strength);
    }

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
    // that is playing, plus one frame for the latch.
    delay_us(i2s_frame_us * (CHUNK_COUNT * CHUNK_FRAMES + 2));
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
