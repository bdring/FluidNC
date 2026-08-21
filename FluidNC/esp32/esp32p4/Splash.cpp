// Brings up the Waveshare 10.1" DSI touch panel and shows a
// "Welcome to FluidNC" splash screen via LVGL. Adapted from
// waveshareteam/ESP32-P4-Platform's examples/arduino/examples/LVGLV9_Arduino
// sketch, trimmed down from the full lv_demo_widgets() showcase to a single
// splash label -- the display/touch/backlight bring-up code (display/*.h,
// display/*.cpp) is copied close to verbatim from that repo.
//
// Compiles to nothing unless FLUIDNC_LCD_DISPLAY is defined (only eth_p4
// does): this file matches common_esp32p4's generic
// +<../esp32/esp32p4/*.cpp> build_src_filter glob, so it's compiled for
// every P4 env, but only eth_p4 pulls in the GFX/LVGL lib_deps and the
// display/ include path this needs.
#ifdef FLUIDNC_LCD_DISPLAY

#include "Splash.h"

#include <cstring>
#include <Arduino.h>
#include <esp_cache.h>
#include <esp_heap_caps.h>
#include <lvgl.h>

#include "display/dsi_panel.h"
#include "display/gt911.h"
#include "display/displays_config.h"
#include "Logging.h"

static esp_lcd_touch_handle_t tp_handle = nullptr;
#define MAX_TOUCH_POINTS 5

// Owned by the panel driver (esp_lcd_dpi_panel_get_frame_buffer), not us --
// dsi_panel_init() just hands us the pointer.
static uint16_t* panel_framebuffer = nullptr;

#define LVGL_TICK_PERIOD 5  // ms
#define DRAW_BUF_HEIGHT 50
static lv_display_t* lv_display;
static lv_indev_t*   indev_touchpad;
static lv_color_t*   lv_draw_buf1;
static lv_color_t*   lv_draw_buf2;
static uint16_t      touch_x[MAX_TOUCH_POINTS] = { 0 };
static uint16_t      touch_y[MAX_TOUCH_POINTS] = { 0 };
static uint16_t      touch_strength[MAX_TOUCH_POINTS] = { 0 };
static uint8_t       touch_cnt     = 0;
static bool          touch_pressed = false;

// Copies LVGL's small partial-render buffer into the panel's full-frame DMA
// framebuffer and flushes the CPU cache over just that region, so the DPI
// DMA engine (which reads the framebuffer directly, bypassing the CPU
// cache) sees the update. This replaces what Arduino_DSI_Display::
// draw16bitRGBBitmap did -- simplified because we only need the
// no-rotation case (display_cfg.rotation is always 0 here).
static void my_disp_flush(lv_display_t* disp, const lv_area_t* area, uint8_t* px_map) {
    uint32_t        w  = (area->x2 - area->x1 + 1);
    uint32_t        h  = (area->y2 - area->y1 + 1);
    const uint16_t*  src = (const uint16_t*)px_map;
    uint16_t*        dst = panel_framebuffer + (area->y1 * display_cfg.width) + area->x1;
    for (uint32_t row = 0; row < h; row++) {
        memcpy(dst, src, w * sizeof(uint16_t));
        src += w;
        dst += display_cfg.width;
    }
    esp_cache_msync(panel_framebuffer + (area->y1 * display_cfg.width) + area->x1,
                     (display_cfg.width * (h - 1) + w) * sizeof(uint16_t),
                     ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
    lv_display_flush_ready(disp);
}

static void my_touchpad_read(lv_indev_t* indev, lv_indev_data_t* data) {
    esp_lcd_touch_read_data(tp_handle);
    touch_pressed = esp_lcd_touch_get_coordinates(tp_handle, touch_x, touch_y, touch_strength, &touch_cnt, MAX_TOUCH_POINTS);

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

// LVGL's timer_handler drives drawing, so it needs task context rather than
// the esp_timer callback (ISR-ish) context used for lv_tick_inc above.
static void lvglServiceTask(void* param) {
    while (true) {
        lv_timer_handler();
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

void fluidnc_display_init() {
    DEV_I2C_Port port = DEV_I2C_Init();
    display_init(port);
    tp_handle = touch_gt911_init(port);

    panel_framebuffer = dsi_panel_init(display_cfg);
    if (!panel_framebuffer) {
        log_error("DSI panel init failed");
        return;
    }

    for (int i = 0; i <= 255; i++) {
        set_display_backlight(port, i);
        delay(3);
    }

    lv_init();

    size_t draw_buf_size = display_cfg.width * DRAW_BUF_HEIGHT;
    lv_draw_buf1         = (lv_color_t*)heap_caps_malloc(draw_buf_size * sizeof(lv_color_t), MALLOC_CAP_SPIRAM);
    lv_draw_buf2         = (lv_color_t*)heap_caps_malloc(draw_buf_size * sizeof(lv_color_t), MALLOC_CAP_SPIRAM);
    if (!lv_draw_buf1 || !lv_draw_buf2) {
        log_error("LVGL draw buffer allocation failed");
        return;
    }

    lv_display = lv_display_create(display_cfg.width, display_cfg.height);
    lv_display_set_flush_cb(lv_display, my_disp_flush);
    lv_display_set_buffers(lv_display, lv_draw_buf1, lv_draw_buf2, draw_buf_size, LV_DISPLAY_RENDER_MODE_PARTIAL);

    indev_touchpad = lv_indev_create();
    lv_indev_set_type(indev_touchpad, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev_touchpad, my_touchpad_read);

    const esp_timer_create_args_t lvgl_timer_args = { .callback = &lvglTick, .name = "lvgl_timer" };
    esp_timer_handle_t             lvgl_timer;
    esp_timer_create(&lvgl_timer_args, &lvgl_timer);
    esp_timer_start_periodic(lvgl_timer, LVGL_TICK_PERIOD * 1000);

    lv_display_set_dpi(lv_display, 150);
    lv_obj_set_style_bg_color(lv_screen_active(), lv_color_black(), 0);

    lv_obj_t* label = lv_label_create(lv_screen_active());
    lv_obj_set_style_text_color(label, lv_color_white(), 0);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_48, 0);
    lv_label_set_text(label, "Welcome to FluidNC");
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(label, display_cfg.width - 40);
    lv_obj_align(label, LV_ALIGN_CENTER, 0, 0);

    xTaskCreate(lvglServiceTask, "lvglService", 8192, nullptr, 2, nullptr);

    log_info("LCD splash screen ready (" << display_cfg.width << "x" << display_cfg.height << ")");
}

void fluidnc_display_poll() {
    // LVGL is serviced by its own task (lvglServiceTask); nothing to do
    // here. Kept as a no-op so callers don't need to know that.
}

#endif  // FLUIDNC_LCD_DISPLAY
