#include "es8311.h"
#include "es8311_reg.h"
#include "display/i2c.h"

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace {
    // The one clock-divider combination this driver supports: MCLK from
    // the dedicated MCLK pin at 256x the sample rate, 16000 Hz sample
    // rate (see beeper.cpp, the only caller). Vendored from Espressif's
    // full coeff_div[] table (see es8311.h's header comment), trimmed to
    // just this one matching row -- add more rows here, in the same
    // {mclk, rate, pre_div, pre_multi, adc_div, dac_div, fs_mode, lrck_h,
    // lrck_l, bclk_div, adc_osr, dac_osr} order as the original, if a
    // different sample rate is ever needed.
    constexpr uint32_t kMclk    = 4096000;
    constexpr uint32_t kRate    = 16000;
    constexpr uint8_t  kPreDiv  = 0x01;
    constexpr uint8_t  kPreMulti = 0x00;
    constexpr uint8_t  kAdcDiv  = 0x01;
    constexpr uint8_t  kDacDiv  = 0x01;
    constexpr uint8_t  kFsMode  = 0x00;
    constexpr uint8_t  kLrckH   = 0x00;
    constexpr uint8_t  kLrckL   = 0xff;
    constexpr uint8_t  kBclkDiv = 0x04;
    constexpr uint8_t  kAdcOsr  = 0x10;
    constexpr uint8_t  kDacOsr  = 0x10;

    void write_reg(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t value) { DEV_I2C_Write_Byte(dev, reg, value); }

    uint8_t read_reg(i2c_master_dev_handle_t dev, uint8_t reg) {
        uint8_t value = 0;
        DEV_I2C_Read_Nbyte(dev, reg, &value, 1);
        return value;
    }
}

bool es8311_init(i2c_master_dev_handle_t dev, const Es8311ClockConfig& clk_cfg) {
    if (!clk_cfg.mclk_from_mclk_pin || clk_cfg.sample_frequency != int(kRate) || clk_cfg.mclk_frequency != int(kMclk)) {
        return false;
    }

    // Reset to defaults, then power on (es8311_init() in the original).
    write_reg(dev, ES8311_RESET_REG00, 0x1F);
    vTaskDelay(pdMS_TO_TICKS(20));
    write_reg(dev, ES8311_RESET_REG00, 0x00);
    write_reg(dev, ES8311_RESET_REG00, 0x80);

    // ---- Clock source/polarity (es8311_clock_config()) ----
    uint8_t reg01 = 0x3F;  // enable all clocks
    if (clk_cfg.mclk_inverted) {
        reg01 |= (1 << 6);
    }
    write_reg(dev, ES8311_CLK_MANAGER_REG01, reg01);

    uint8_t reg06 = read_reg(dev, ES8311_CLK_MANAGER_REG06);
    if (clk_cfg.sclk_inverted) {
        reg06 |= (1 << 5);
    } else {
        reg06 &= ~(1 << 5);
    }
    write_reg(dev, ES8311_CLK_MANAGER_REG06, reg06);

    // ---- Sample-rate dividers (es8311_sample_frequency_config()) ----
    uint8_t reg02 = read_reg(dev, ES8311_CLK_MANAGER_REG02) & 0x07;
    reg02 |= (kPreDiv - 1) << 5;
    reg02 |= kPreMulti << 3;
    write_reg(dev, ES8311_CLK_MANAGER_REG02, reg02);

    write_reg(dev, ES8311_CLK_MANAGER_REG03, (kFsMode << 6) | kAdcOsr);
    write_reg(dev, ES8311_CLK_MANAGER_REG04, kDacOsr);
    write_reg(dev, ES8311_CLK_MANAGER_REG05, ((kAdcDiv - 1) << 4) | (kDacDiv - 1));

    reg06 = read_reg(dev, ES8311_CLK_MANAGER_REG06) & 0xE0;
    reg06 |= (kBclkDiv < 19) ? (kBclkDiv - 1) : kBclkDiv;
    write_reg(dev, ES8311_CLK_MANAGER_REG06, reg06);

    uint8_t reg07 = read_reg(dev, ES8311_CLK_MANAGER_REG07) & 0xC0;
    reg07 |= kLrckH;
    write_reg(dev, ES8311_CLK_MANAGER_REG07, reg07);
    write_reg(dev, ES8311_CLK_MANAGER_REG08, kLrckL);

    // ---- Format (es8311_fmt_config()): slave mode, 16-bit I2S in/out ----
    write_reg(dev, ES8311_RESET_REG00, read_reg(dev, ES8311_RESET_REG00) & 0xBF);
    write_reg(dev, ES8311_SDPIN_REG09, 3 << 2);   // 16-bit
    write_reg(dev, ES8311_SDPOUT_REG0A, 3 << 2);  // 16-bit

    // ---- Power up the analog/DAC path (rest of es8311_init()) ----
    write_reg(dev, ES8311_SYSTEM_REG0D, 0x01);  // power up analog circuitry
    write_reg(dev, ES8311_SYSTEM_REG0E, 0x02);  // enable analog PGA, ADC modulator
    write_reg(dev, ES8311_SYSTEM_REG12, 0x00);  // power up DAC
    write_reg(dev, ES8311_SYSTEM_REG13, 0x10);  // enable output to HP drive
    write_reg(dev, ES8311_ADC_REG1C, 0x6A);     // ADC equalizer bypass, cancel DC offset
    write_reg(dev, ES8311_DAC_REG37, 0x08);     // bypass DAC equalizer

    return true;
}

void es8311_voice_volume_set(i2c_master_dev_handle_t dev, int volume) {
    if (volume < 0) {
        volume = 0;
    } else if (volume > 100) {
        volume = 100;
    }
    write_reg(dev, ES8311_DAC_REG32, volume == 0 ? 0 : uint8_t((volume * 256 / 100) - 1));
}
