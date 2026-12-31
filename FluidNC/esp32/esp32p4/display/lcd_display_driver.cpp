// The ESP32-P4/Waveshare-panel implementation of Driver/lcd_display.h --
// see that header for the interface this is filling in. Panel/touch
// bring-up is adapted from waveshareteam/ESP32-P4-Platform's
// examples/arduino/examples/LVGLV9_Arduino sketch (dsi_panel.*, gt911.*,
// displays_config.* are copied close to verbatim from that repo).
#include "Driver/lcd_display.h"

#ifdef FLUIDNC_LCD_DISPLAY

#include <cstring>
#include <Arduino.h>
#include <esp_cache.h>
#include <esp_heap_caps.h>

#include "dsi_panel.h"
#include "gt911.h"
#include "displays_config.h"
#include "../audio/beeper.h"
#include "Logging.h"

static esp_lcd_touch_handle_t tp_handle = nullptr;
#define MAX_TOUCH_POINTS 5

// Owned by the panel driver (esp_lcd_dpi_panel_get_frame_buffer), not us --
// dsi_panel_init() just hands us the pointer.
static uint16_t* panel_framebuffer = nullptr;

#define LVGL_TICK_PERIOD 5  // ms
#define DRAW_BUF_HEIGHT 50
static lv_color_t* lv_draw_buf1;
static lv_color_t* lv_draw_buf2;
static uint16_t     touch_x[MAX_TOUCH_POINTS]        = { 0 };
static uint16_t     touch_y[MAX_TOUCH_POINTS]        = { 0 };
static uint16_t     touch_strength[MAX_TOUCH_POINTS] = { 0 };
static uint8_t      touch_cnt                        = 0;

// Scratch buffer for rotating a chunk before it's copied into the panel
// framebuffer -- sized once in lcd_display_init() to the same capacity as
// the draw buffers (logical_width * DRAW_BUF_HEIGHT pixels), since no
// single flush chunk can exceed that.
static uint16_t* rotate_scratch = nullptr;

// Copies LVGL's small partial-render buffer into the panel's full-frame DMA
// framebuffer and flushes the CPU cache over just that region, so the DPI
// DMA engine (which reads the framebuffer directly, bypassing the CPU
// cache) sees the update. This replaces what Arduino_DSI_Display::
// draw16bitRGBBitmap did.
//
// lv_display_set_rotation() only swaps the *logical* resolution and
// transforms indev coordinates automatically -- it does NOT rotate the
// rendered pixel buffer for a custom flush_cb. That part is the display
// driver's job (confirmed by reading LVGL's own reference drivers, e.g.
// lv_linux_fbdev.c's flush_cb): lv_draw_sw_rotate() has to be called here
// explicitly, and the area itself has to be rotated back into physical
// (panel-native, 800-wide) coordinates via lv_display_rotate_area() before
// it's used to index into the framebuffer.
static void my_disp_flush(lv_display_t* disp, const lv_area_t* area, uint8_t* px_map) {
    uint32_t w = lv_area_get_width(area);
    uint32_t h = lv_area_get_height(area);

    lv_display_rotation_t rotation      = lv_display_get_rotation(disp);
    const uint16_t*        src           = (const uint16_t*)px_map;
    lv_area_t               physical_area = *area;

    if (rotation != LV_DISPLAY_ROTATION_0) {
        uint32_t w_stride = lv_draw_buf_width_to_stride(w, LV_COLOR_FORMAT_RGB565);
        uint32_t h_stride = lv_draw_buf_width_to_stride(h, LV_COLOR_FORMAT_RGB565);
        lv_draw_sw_rotate(px_map,
                           rotate_scratch,
                           w,
                           h,
                           w_stride,
                           rotation == LV_DISPLAY_ROTATION_180 ? w_stride : h_stride,
                           rotation,
                           LV_COLOR_FORMAT_RGB565);
        src = rotate_scratch;

        lv_display_rotate_area(disp, &physical_area);
        if (rotation != LV_DISPLAY_ROTATION_180) {
            w = lv_area_get_width(&physical_area);
            h = lv_area_get_height(&physical_area);
        }
    }

    uint16_t* dst = panel_framebuffer + (physical_area.y1 * display_cfg.width) + physical_area.x1;
    for (uint32_t row = 0; row < h; row++) {
        memcpy(dst, src, w * sizeof(uint16_t));
        src += w;
        dst += display_cfg.width;
    }
    esp_cache_msync(panel_framebuffer + (physical_area.y1 * display_cfg.width) + physical_area.x1,
                     (display_cfg.width * (h - 1) + w) * sizeof(uint16_t),
                     ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
    lv_display_flush_ready(disp);
}

// Drives the LVGL indev; TabletGui's own widgets/event callbacks handle
// touch through LVGL's normal event dispatch from there, turning button
// presses into Channel::push()-ed commands -- see TabletGui.cpp.
static void my_touchpad_read(lv_indev_t* indev, lv_indev_data_t* data) {
    esp_lcd_touch_read_data(tp_handle);
    bool touch_pressed = esp_lcd_touch_get_coordinates(tp_handle, touch_x, touch_y, touch_strength, &touch_cnt, MAX_TOUCH_POINTS);

    if (touch_pressed && touch_cnt > 0) {
        data->point.x = touch_x[0];
        data->point.y = touch_y[0];
        data->state   = LV_INDEV_STATE_PRESSED;
    } else {
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

static void lvglTick(void* param) {
    lv_tick_inc(LVGL_TICK_PERIOD);
}

// Fires for every completed click/tap on any widget (LVGL dispatches
// PRESSED/CLICKED/RELEASED to the active input device's own listeners
// before the target widget's -- see lv_indev.c's send_event()), so this
// one registration covers every button/dropdown/table in TabletGui without
// wiring each one individually.
static void onIndevClicked(lv_event_t* e) {
    beeper_beep();
}

lv_display_t* lcd_display_init() {
    DEV_I2C_Port port = DEV_I2C_Init();
    // The panel-control writes below use ESP_ERROR_CHECK and abort if
    // nothing answers, so check that a panel is attached first.
    if (i2c_master_probe(port.bus, display_cfg.i2c_address, 100) != ESP_OK) {
        i2c_master_bus_rm_device(port.dev);
        i2c_del_master_bus(port.bus);
        return nullptr;
    }
    display_init(port);
    tp_handle = touch_gt911_init(port);
    beeper_init();

    panel_framebuffer = dsi_panel_init(display_cfg);
    if (!panel_framebuffer) {
        log_error("lcd: DSI panel init failed");
        return nullptr;
    }

    for (int i = 0; i <= 255; i++) {
        set_display_backlight(port, i);
        delay(3);
    }

    // display_cfg.width/height (800x1280) is the panel's native, physical
    // orientation -- what dsi_panel_init()/my_disp_flush's framebuffer
    // stride is fixed to. The tablet UI is 800 wide, matching that native
    // width directly, so no rotation is needed: logical == physical
    // orientation, my_disp_flush's rotation branch (lv_draw_sw_rotate())
    // never triggers, and the touch driver's raw coordinates pass through
    // unmodified. (An earlier version rotated 270 degrees to landscape,
    // matching the panel's usual mounting -- rotate back to that if this
    // board ends up mounted landscape instead of portrait.)
    lv_display_t* lv_display = lv_display_create(display_cfg.width, display_cfg.height);
    lv_display_set_flush_cb(lv_display, my_disp_flush);
    lv_display_set_rotation(lv_display, LV_DISPLAY_ROTATION_0);

    int32_t logical_width = lv_display_get_horizontal_resolution(lv_display);
    size_t  draw_buf_size = logical_width * DRAW_BUF_HEIGHT;
    lv_draw_buf1          = (lv_color_t*)heap_caps_malloc(draw_buf_size * sizeof(lv_color_t), MALLOC_CAP_SPIRAM);
    lv_draw_buf2          = (lv_color_t*)heap_caps_malloc(draw_buf_size * sizeof(lv_color_t), MALLOC_CAP_SPIRAM);
    rotate_scratch        = (uint16_t*)heap_caps_malloc(draw_buf_size * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
    if (!lv_draw_buf1 || !lv_draw_buf2 || !rotate_scratch) {
        log_error("lcd: LVGL draw buffer allocation failed");
        return nullptr;
    }
    lv_display_set_buffers(lv_display, lv_draw_buf1, lv_draw_buf2, draw_buf_size, LV_DISPLAY_RENDER_MODE_PARTIAL);

    lv_indev_t* indev_touchpad = lv_indev_create();
    lv_indev_set_type(indev_touchpad, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev_touchpad, my_touchpad_read);
    lv_indev_add_event_cb(indev_touchpad, onIndevClicked, LV_EVENT_CLICKED, nullptr);

    const esp_timer_create_args_t lvgl_timer_args = { .callback = &lvglTick, .name = "lvgl_timer" };
    esp_timer_handle_t            lvgl_timer;
    esp_timer_create(&lvgl_timer_args, &lvgl_timer);
    esp_timer_start_periodic(lvgl_timer, LVGL_TICK_PERIOD * 1000);

    lv_display_set_dpi(lv_display, 150);
    lv_obj_set_style_bg_color(lv_screen_active(), lv_color_black(), 0);

    return lv_display;
}

#endif  // FLUIDNC_LCD_DISPLAY
