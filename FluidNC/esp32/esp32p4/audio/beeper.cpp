#include "audio/beeper.h"
#include "audio/es8311.h"
#include "display/i2c.h"

#include <driver/i2s_std.h>
#include <driver/gpio.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <cmath>

namespace {
    // Pin numbers from this board's own BSP header (waveshare's
    // esp32_p4_platform component -- not vendored here, just cross-checked
    // against it): BSP_I2S_MCLK/SCLK/LCLK/DOUT and BSP_POWER_AMP_IO. SDA/SCL
    // are display/i2c.h's own EXAMPLE_I2C_MASTER_SDA/SCL (the bus is shared
    // with the touch controller -- see beeper_init()'s comment).
    constexpr gpio_num_t kI2sMclk   = GPIO_NUM_13;
    constexpr gpio_num_t kI2sBclk   = GPIO_NUM_12;
    constexpr gpio_num_t kI2sWs     = GPIO_NUM_10;
    constexpr gpio_num_t kI2sDout   = GPIO_NUM_9;
    constexpr gpio_num_t kPaEnable  = GPIO_NUM_53;
    constexpr uint8_t    kEs8311Addr = 0x18;  // ES8311's CE pin is tied low on this board
    constexpr uint32_t   kSampleRate = 16000;

    i2s_chan_handle_t s_tx_chan = nullptr;

    // A short 1 kHz tone, built once at init() rather than regenerated on
    // every beep(). Fades in/out over the first/last few ms to avoid an
    // audible click from the discontinuity at the buffer edges.
    constexpr int     kToneMs      = 60;
    constexpr int      kToneSamples = kSampleRate * kToneMs / 1000;
    int16_t             s_tone[kToneSamples];

    void build_tone() {
        constexpr float kFreqHz     = 1000.0f;
        constexpr float kTwoPi      = 6.28318530718f;
        constexpr int    kFadeSamples = kSampleRate * 5 / 1000;
        for (int i = 0; i < kToneSamples; i++) {
            float envelope = 1.0f;
            if (i < kFadeSamples) {
                envelope = float(i) / kFadeSamples;
            } else if (i > kToneSamples - kFadeSamples) {
                envelope = float(kToneSamples - i) / kFadeSamples;
            }
            float t  = float(i) / kSampleRate;
            s_tone[i] = int16_t(sinf(kTwoPi * kFreqHz * t) * 12000.0f * envelope);
        }
    }
}

void beeper_init() {
    gpio_config_t pa_cfg = {
        .pin_bit_mask = 1ULL << kPaEnable,
        .mode         = GPIO_MODE_OUTPUT,
    };
    gpio_config(&pa_cfg);
    gpio_set_level(kPaEnable, 1);

    // Reuses the I2C bus display/i2c.cpp's DEV_I2C_Init() already created
    // for the touch controller (see LCDChannel::init(), which calls that
    // before this) -- just adds the codec as a second device on it, the
    // same way displays_config.cpp does for the display's own registers.
    i2c_master_dev_handle_t codec_dev = nullptr;
    DEV_I2C_Set_Slave_Addr(&codec_dev, kEs8311Addr);

    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
    // Without this, once beep()'s short buffer is exhausted the DMA just
    // keeps repeating the last data it was fed instead of going silent --
    // producing a looping tone until the next beep() overwrites it, rather
    // than one short beep per press.
    chan_cfg.auto_clear = true;
    i2s_new_channel(&chan_cfg, &s_tx_chan, nullptr);

    i2s_std_config_t std_cfg = {
        .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(kSampleRate),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg =
            {
                .mclk = kI2sMclk,
                .bclk = kI2sBclk,
                .ws   = kI2sWs,
                .dout = kI2sDout,
                .din  = I2S_GPIO_UNUSED,
            },
    };
    std_cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    i2s_channel_init_std_mode(s_tx_chan, &std_cfg);
    i2s_channel_enable(s_tx_chan);

    Es8311ClockConfig clk_cfg;
    clk_cfg.mclk_from_mclk_pin = true;
    clk_cfg.mclk_frequency     = kSampleRate * I2S_MCLK_MULTIPLE_256;
    clk_cfg.sample_frequency   = kSampleRate;
    es8311_init(codec_dev, clk_cfg);
    es8311_voice_volume_set(codec_dev, 70);

    build_tone();
}

void beeper_beep() {
    if (!s_tx_chan) {
        return;
    }
    size_t written = 0;
    i2s_channel_write(s_tx_chan, s_tone, sizeof(s_tone), &written, pdMS_TO_TICKS(200));
}
