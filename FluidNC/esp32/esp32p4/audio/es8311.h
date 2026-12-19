#pragma once

#include "driver/i2c_master.h"

// Minimal playback-only port of Espressif's ES8311 codec driver
// (Apache-2.0): https://github.com/espressif/esp-bsp/tree/master/components/es8311
// Trimmed to just what beeper.cpp needs (16-bit playback, no
// mic/mute/fade/register-dump), and rewired onto this project's own
// new-API I2C layer (display/i2c.h's DEV_I2C_Write_Byte()/
// DEV_I2C_Read_Nbyte()) instead of the legacy driver/i2c.h the original
// targets -- the two I2C driver generations can't both be installed on
// the same port, and this board's I2C bus is already owned by the touch
// controller via the new API (see LCDChannel::init()).

struct Es8311ClockConfig {
    bool mclk_inverted     = false;
    bool sclk_inverted     = false;
    bool mclk_from_mclk_pin = true;  // false: clock is derived from the SCLK/BCLK pin instead
    int  mclk_frequency;             // ignored if mclk_from_mclk_pin is false
    int  sample_frequency;           // in Hz
};

// dev must already be added to the I2C bus at the ES8311's address (see
// DEV_I2C_Set_Slave_Addr()). Returns false if sample_frequency/mclk_frequency
// don't match a known clock-divider combination (see es8311.cpp's coeff_div[]).
bool es8311_init(i2c_master_dev_handle_t dev, const Es8311ClockConfig& clk_cfg);

// volume is 0-100.
void es8311_voice_volume_set(i2c_master_dev_handle_t dev, int volume);
