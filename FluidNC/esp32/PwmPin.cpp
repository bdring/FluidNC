// Copyright 2022 - Mitch Bradley, Stefan de Bruijn
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

/*
  PWM capabilities provided by the ESP32 LEDC controller via the ESP-IDF driver
*/
#include "Config.h"
#include "Driver/PwmPin.h"

#include <soc/ledc_struct.h>  // LEDC

#include <soc/soc_caps.h>
#include <driver/ledc.h>
#include <cstdint>

#if CONFIG_IDF_TARGET_ESP32  // ESP32/PICO-D4
#    include <esp32/rom/gpio.h>
#elif CONFIG_IDF_TARGET_ESP32S2
#    include <esp32s2/rom/gpio.h>
#elif CONFIG_IDF_TARGET_ESP32S3
#    include <esp32s3/rom/gpio.h>
#elif CONFIG_IDF_TARGET_ESP32C3
#    include <esp32c3/rom/gpio.h>
#elif CONFIG_IDF_TARGET_ESP32P4
// P4 has no <esp32p4/rom/gpio.h> with gpio_matrix_out(); use the portable
// esp_rom_gpio_connect_out_signal() below instead (see PwmPin::~PwmPin()).
#    include <esp_rom_gpio.h>
#else
#    error Target CONFIG_IDF_TARGET is not supported
#endif

//Use XTAL clock if possible to avoid timer frequency error when setting APB clock < 80 Mhz
//Need to be fixed in ESP-IDF
#ifdef SOC_LEDC_SUPPORT_XTAL_CLOCK
#    define LEDC_DEFAULT_CLK LEDC_USE_XTAL_CLK
#    define CLOCK_FREQUENCY 40000000
#else
#    define LEDC_DEFAULT_CLK LEDC_USE_APB_CLK
#    define CLOCK_FREQUENCY 80000000
#endif

static objnum_t allocateChannel() {
    static objnum_t nextLedcChannel = 0;

    // Increment by 2 because there are only 4 timers so only
    // four completely independent channels.  We could be
    // smarter about this and look for an unallocated channel
    // that is already on the same frequency.  There is some
    // code for that in PinUsers/PwmPin.cpp TryGrabChannel()

    Assert(nextLedcChannel < LEDC_CHANNEL_MAX, "Out of LEDC PwmPin channels");
    auto result = nextLedcChannel;
    nextLedcChannel += (int(LEDC_CHANNEL_MAX) / int(LEDC_TIMER_MAX));
    return result;
}

// Calculate the highest PwmPin precision in bits for the desired frequency
// 80,000,000 (APB Clock) = freq * maxCount
// maxCount is a power of two between 2^1 and 2^20
// frequency is at most 80,000,000 / 2^1 = 40,000,000, limited elsewhere
// to 20,000,000 to give a period of at least 2^2 = 4 levels of control.
static uint8_t calc_pwm_precision(uint32_t frequency) {
    if (frequency == 0) {
        frequency = 1;  // Limited elsewhere but just to be safe...
    }

    // Increase the precision (bits) until it exceeds the frequency:
    const uint8_t  ledcMaxBits = LEDC_TIMER_BIT_MAX - 1;
    const uint32_t maxCount    = uint32_t(CLOCK_FREQUENCY) / frequency;
    for (uint32_t bits = 2; bits <= ledcMaxBits; ++bits) {
        if ((1u << bits) > maxCount) {
            return uint8_t(bits - 1);
        }
    }

    return ledcMaxBits;
}

PwmPin::PwmPin(pinnum_t gpio, bool isActiveLow, uint32_t frequency) : _gpio(gpio), _frequency(frequency) {
    uint8_t bits       = calc_pwm_precision(frequency);
    _period            = (1 << bits) - 1;
    _channel           = allocateChannel();
    ledc_timer_t timer = ledc_timer_t((_channel / 2) % 4);

#ifdef SOC_LEDC_SUPPORT_HS_MODE
    // Only ESP32 has LEDC_HIGH_SPEED_MODE with 8 channels per group
    ledc_mode_t speedmode = ledc_mode_t(int(_channel) / (int(LEDC_CHANNEL_MAX) / int(LEDC_SPEED_MODE_MAX)));
#else
    ledc_mode_t speedmode = LEDC_LOW_SPEED_MODE;
#endif

    ledc_timer_config_t ledc_timer = {};
    ledc_timer.speed_mode          = speedmode;
    ledc_timer.duty_resolution     = ledc_timer_bit_t(bits);
    ledc_timer.timer_num           = timer;
    ledc_timer.freq_hz             = frequency;
    ledc_timer.clk_cfg             = LEDC_DEFAULT_CLK;

    size_t attempt = 0;
    for (attempt = 0; attempt < 5; ++attempt) {
        if (ledc_timer_config(&ledc_timer) != ESP_OK) {
            log_error("ledc timer setup failed. Frequency: " << frequency << " hz; duty resolution: " << bits);
            --bits;
        } else {
            break;
        }
    }
    if (attempt == 5) {
        Assert(false, "LEDC timer setup failed");
    }

    uint32_t maxFrequency = uint32_t(CLOCK_FREQUENCY / float(1 << bits));
    log_info("    Max frequency of LEDC set at " << maxFrequency << "; duty resolution: " << bits << "; channel " << _channel);

    ledc_channel_config_t ledc_channel = { .gpio_num   = int(_gpio),
                                           .speed_mode = speedmode,
                                           .channel    = ledc_channel_t(_channel),
                                           .intr_type  = LEDC_INTR_DISABLE,
                                           .timer_sel  = timer,
                                           .duty       = 0,
                                           .hpoint     = 0,
                                           .flags      = { .output_invert = isActiveLow } };

    if (ledc_channel_config(&ledc_channel) != ESP_OK) {
        log_error("ledc channel setup failed. Frequency: " << frequency << " hz; duty resolution: " << bits << "; channel: " << _channel);
    }

    // We write 1 item to ensure the complete configuration is correct of both timer and ledc:
    auto chan_num = ledc_channel_t(_channel % 8);
    ledc_set_duty(speedmode, chan_num, 0);
    ledc_update_duty(speedmode, chan_num);
}

// cppcheck-suppress unusedFunction
void IRAM_ATTR PwmPin::setDuty(uint32_t duty) {
    // This is like ledcWrite, but it is called from an ISR
    // and ledcWrite uses RTOS features not compatible with ISRs
    // Also, ledcWrite infers enable from duty, which is incorrect
    // for use with RcServo which wants the

    // We might be able to use ledc_duty_config() which is IRAM_ATTR

    objnum_t c  = _channel & 7;
    bool     on = duty != 0;

#ifdef SOC_LEDC_SUPPORT_HS_MODE
    // Only ESP32 has LEDC_HIGH_SPEED_MODE with 8 channels per group
    ledc_mode_t speedmode = ledc_mode_t(int(_channel) / (int(LEDC_CHANNEL_MAX) / int(LEDC_SPEED_MODE_MAX)));
#else
    ledc_mode_t speedmode = LEDC_LOW_SPEED_MODE;
#endif

    // ledc_set_duty(speedmode, ledc_channel_t(c), duty);
    // This does:

#if CONFIG_IDF_TARGET_ESP32P4
    // TODO: the direct LEDC register poke below (ch.duty.duty,
    // ch.conf0.low_speed_update, ...) targets the register layout used by
    // ESP32/S2/S3/C3. On P4 chn_duty/chn_conf0 are laid out differently
    // (e.g. "para_up" instead of "low_speed_update"; see soc/esp32p4/.../
    // ledc_struct.h), and this hasn't been ported yet. Fall back to the
    // portable (non-ISR-safe) driver call for now.
    ledc_set_duty(speedmode, ledc_channel_t(c), duty);
    ledc_update_duty(speedmode, ledc_channel_t(c));
#else
    auto& ch = LEDC.channel_group[speedmode].channel[c];

    // These can be ignored because they should have been set by initial set_duty / update_duty (ctor):
    // ch.conf1.duty_inc   = 1;
    // ch.conf1.duty_num   = 1;
    // ch.conf1.duty_cycle = 1;
    // ch.conf1.duty_scale = 0;
    ch.duty.duty = duty << 4;

    // -> ledc_hal_set_sig_out_en(&(p_ledc_obj[speed_mode]->ledc_hal), channel, true);
    ch.conf0.sig_out_en = on;
    // -> ledc_hal_set_duty_start(&(p_ledc_obj[speed_mode]->ledc_hal), channel, true);
    while (ch.conf1.duty_start) {}
    ch.conf1.duty_start = on;
    // -> ledc_ls_channel_update(speed_mode, channel); // Doesn't seem to hurt for high speed channels.
    ch.conf0.low_speed_update = 1;
#endif

    // log_debug("Setting duty to " << duty);
}

PwmPin::~PwmPin() {
    // XXX we need to release the channel so it can be reused by later calls to pwmInit
#define MATRIX_DETACH_OUT_SIG 0x100
#if CONFIG_IDF_TARGET_ESP32P4
    esp_rom_gpio_connect_out_signal(_gpio, MATRIX_DETACH_OUT_SIG, false, false);
#else
    gpio_matrix_out(_gpio, MATRIX_DETACH_OUT_SIG, false, false);
#endif
}
