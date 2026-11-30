#pragma once

// Simple "beep" audio feedback for button pushes, through this board's
// on-board ES8311 codec + speaker (see es8311.h/.cpp). beeper_init() must
// be called once, after the shared I2C bus exists (see
// display/i2c.h's DEV_I2C_Init(), called from LCDChannel::init()).
void beeper_init();
void beeper_beep();
