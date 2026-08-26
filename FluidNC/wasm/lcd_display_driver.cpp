// The wasm/Emscripten implementation of Driver/lcd_display.h -- see that
// header for the interface this is filling in, and
// FluidNC/esp32/esp32p4/display/lcd_display_driver.cpp for the real
// hardware counterpart.
//
// LVGL's own SDL driver (vendored at lvgl/src/drivers/sdl/, unmodified)
// already does everything the P4 driver has to do by hand: opening a
// window (a browser <canvas>, via SDL2's Emscripten port -- see env:wasm's
// -sUSE_SDL=2 build flag) and turning SDL_MOUSEBUTTONDOWN/MOTION *and*
// SDL_FINGERDOWN/MOTION into the same lv_indev_t pointer stream, so mouse
// clicks on a desktop browser and taps on a touchscreen one both work with
// no extra code here. lv_sdl_window_create() also registers its own LVGL
// timer that pumps SDL's event queue (SDL_PollEvent) every 5ms and wires
// lv_tick_set_cb(SDL_GetTicks) as the tick source -- both driven purely by
// LCDChannel::handle()'s existing lv_timer_handler() calls, so unlike the
// P4 driver, nothing here needs its own periodic timer/ISR at all.
#include "Driver/lcd_display.h"

#ifdef FLUIDNC_LCD_DISPLAY

#include "drivers/sdl/lv_sdl_window.h"
#include "drivers/sdl/lv_sdl_mouse.h"

// Matches the real Waveshare panel's physical size (displays_config.h's
// SCREEN_DEFAULT) so this behaves the same as the P4 hardware, blank
// space below the UI included -- not the tablet UI's own smaller native
// canvas (TabletGui::WIDTH/HEIGHT).
#define WASM_DISPLAY_WIDTH 800
#define WASM_DISPLAY_HEIGHT 1280

lv_display_t* lcd_display_init() {
    lv_display_t* display = lv_sdl_window_create(WASM_DISPLAY_WIDTH, WASM_DISPLAY_HEIGHT);
    // lv_sdl_window_create() makes the SDL window (the <canvas>, on
    // Emscripten) resizable by default, and TabletGui's own layout is
    // built entirely around this fixed WASM_DISPLAY_WIDTH/HEIGHT, so a
    // browser window resize shouldn't be allowed to actually resize it.
    // lv_sdl_window_set_resizeable(display, false) looks like the fix, but
    // is a no-op on Emscripten: SDL_SetWindowResizable() only updates the
    // window's SDL_WINDOW_RESIZABLE flag when the video backend implements
    // a SetWindowResizable driver hook (SDL_video.c), and Emscripten's
    // (SDL_emscriptenvideo.c) doesn't. The actual fix lives in
    // demo/index.html's #canvas CSS instead -- see its own comment.
    lv_sdl_mouse_create();
    return display;
}

#endif  // FLUIDNC_LCD_DISPLAY
