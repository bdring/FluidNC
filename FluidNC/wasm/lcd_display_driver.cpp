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

#ifdef __EMSCRIPTEN__
#    include <emscripten/proxying.h>
#    include <emscripten/threading.h>
#endif

// Matches the real Waveshare panel's physical size (displays_config.h's
// SCREEN_DEFAULT) so this behaves the same as the P4 hardware, blank
// space below the UI included -- not the tablet UI's own smaller native
// canvas (TabletGui::WIDTH/HEIGHT).
#define WASM_DISPLAY_WIDTH 800
#define WASM_DISPLAY_HEIGHT 1280

static lv_display_t* create_window_and_mouse() {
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

lv_display_t* lcd_display_init() {
#ifdef __EMSCRIPTEN__
    // lv_sdl_window_create()/lv_sdl_mouse_create() call
    // emscripten_set_mousedown_callback_on_thread() et al, which register
    // Emscripten's browser event listeners to deliver into whichever thread
    // calls them -- normally this one (LCDChannel::init() runs on FluidNC's
    // own dedicated wasm_main.cpp thread, not the browser's real main
    // thread). That cross-thread HTML5-event-callback delivery path turned
    // out to silently stop working once a job enters Hold (mousedown events
    // would stop reaching lv_sdl_mouse_handler() -- confirmed via extensive
    // devtools tracing that the browser's main thread runs its listener and
    // successfully hands the event off, but this thread's own runtime never
    // executes the proxied callback afterward), so this instead runs
    // SDL_Init()/mouse setup synchronously on the real main thread via
    // emscripten_proxy_sync(). Emscripten's browser listeners then target
    // main directly (no cross-thread callback proxy needed for that leg at
    // all); SDL's own internal event queue (a separate, genuinely
    // thread-safe producer/consumer structure, unrelated to the broken
    // mechanism) carries the event the rest of the way to whichever thread
    // later calls SDL_PollEvent() (still this one, via LCDChannel::handle()
    // -> lv_timer_handler()). This is a one-time startup call, so it
    // doesn't matter that the browser main thread is a different thread
    // from here.
    static lv_display_t* result = nullptr;
    emscripten_proxy_sync(
        emscripten_proxy_get_system_queue(),
        emscripten_main_runtime_thread_id(),
        [](void*) { result = create_window_and_mouse(); },
        nullptr);
    return result;
#else
    return create_window_and_mouse();
#endif
}

#endif  // FLUIDNC_LCD_DISPLAY
