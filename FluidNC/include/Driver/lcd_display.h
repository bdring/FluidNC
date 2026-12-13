#pragma once

// Brings up the physical LCD panel (bus/power/backlight), its touch
// controller, and any board-specific "UI feedback" hardware (this
// board's beeper), then wraps them as an LVGL display + input device.
// Hides everything hardware-specific behind this one call, so LCDChannel
// (FluidNC/src/ui/LCDChannel.cpp -- its only caller) stays free of any
// panel/touch/board-specific includes or calls.
//
// Implemented only for the Waveshare ESP32-P4 DSI panel today
// (FluidNC/esp32/esp32p4/display/lcd_display_driver.cpp). LCDChannel.cpp
// itself only compiles where FLUIDNC_LCD_DISPLAY is defined (currently
// just the P4 envs -- see platformio.ini), so no stub implementation is
// needed for other platforms; add one here if a future board gains a
// display of its own.
//
// lv_init() must already have been called. Returns nullptr on failure
// (e.g. panel init failure), already logged by the driver.
#include <lvgl.h>

lv_display_t* lcd_display_init();
