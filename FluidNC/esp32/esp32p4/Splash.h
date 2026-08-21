#pragma once

// Brings up the 10.1" DSI touch panel (Waveshare ESP32-P4-Platform's
// SCREEN_10_1_DSI_TOUCH_A config) and shows a "Welcome to FluidNC" splash
// screen via LVGL. Only built/called when FLUIDNC_LCD_DISPLAY is defined
// (see platformio.ini) -- boards without this panel attached don't pay for
// the GFX/LVGL dependency.
void fluidnc_display_init();

// Services LVGL's timers/redraw. Call periodically from the main loop.
void fluidnc_display_poll();
