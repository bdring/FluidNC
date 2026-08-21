// Brings up the Waveshare 10.1" DSI touch panel and shows a
// "Welcome to FluidNC" splash screen via LVGL, as the LCDChannel's init().
// Adapted from waveshareteam/ESP32-P4-Platform's examples/arduino/examples/
// LVGLV9_Arduino sketch, trimmed down from the full lv_demo_widgets()
// showcase to a single splash label -- the display/touch/backlight
// bring-up code (display/*.h, display/*.cpp) is copied close to verbatim
// from that repo.
//
// Compiles to nothing unless FLUIDNC_LCD_DISPLAY is defined (only eth_p4
// does): this file matches common_esp32p4's generic
// +<../esp32/esp32p4/*.cpp> build_src_filter glob, so it's compiled for
// every P4 env, but only eth_p4 pulls in the LVGL lib_dep and the
// display/ include path this needs.
#include "LCDChannel.h"

#ifdef FLUIDNC_LCD_DISPLAY

#include <atomic>
#include <cstring>
#include <Arduino.h>
#include <esp_cache.h>
#include <esp_heap_caps.h>
#include <lvgl.h>

#include "display/dsi_panel.h"
#include "display/gt911.h"
#include "display/displays_config.h"
#include "Logging.h"
#include "Serial.h"  // allChannels

LCDChannel lcdChannel;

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

// Set by my_touchpad_read(), which runs under lvgl_mutex on
// lvglServiceTask; read by LCDChannel::read(), which runs on whatever
// task polls this channel. Neither side takes lvgl_mutex for this flag
// alone (that would serialize the poller against LVGL's own timer
// handler for no reason), so it's atomic rather than a plain bool.
static std::atomic<bool> touch_pressed { false };

// Scratch buffer for rotating a chunk before it's copied into the panel
// framebuffer -- sized once in LCDChannel::init() to the same capacity as
// the draw buffers (logical_width * DRAW_BUF_HEIGHT pixels), since no
// single flush chunk can exceed that.
static uint16_t* rotate_scratch = nullptr;

// The label currently used to show the most recently completed line
// written to this channel (see LCDChannel::write() below). Same object
// init() creates for the initial "Welcome to FluidNC" text.
static lv_obj_t* status_label = nullptr;

// LVGL's API isn't thread-safe: lv_timer_handler() (called from
// lvglServiceTask) walks/redraws the widget tree, so any other task that
// touches a widget -- like LCDChannel::write() updating status_label,
// possibly from the logging output task -- has to serialize with it.
static SemaphoreHandle_t lvgl_mutex = nullptr;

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

// TODO: this drives the LVGL indev, but nothing yet turns touch events
// into FluidNC commands sent back through the channel (push()/read()) --
// that's a later step, per the project's Channel-abstraction plan.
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
        xSemaphoreTake(lvgl_mutex, portMAX_DELAY);
        lv_timer_handler();
        xSemaphoreGive(lvgl_mutex);
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

void LCDChannel::init() {
    DEV_I2C_Port port = DEV_I2C_Init();
    display_init(port);
    tp_handle = touch_gt911_init(port);

    panel_framebuffer = dsi_panel_init(display_cfg);
    if (!panel_framebuffer) {
        log_error(name() << ": DSI panel init failed");
        return;
    }

    for (int i = 0; i <= 255; i++) {
        set_display_backlight(port, i);
        delay(3);
    }

    lv_init();

    // display_cfg.width/height (800x1280) is the panel's native, physical
    // orientation -- what dsi_panel_init()/my_disp_flush's framebuffer
    // stride is fixed to. The tablet UI we're porting is landscape, so we
    // ask LVGL to rotate: it swaps the *logical* resolution it hands to
    // widgets/layout (lv_display_get_horizontal_resolution() below becomes
    // 1280) and transparently rotates the touch driver's raw coordinates
    // (see lv_indev.c's indev_pointer_proc), so my_touchpad_read needed no
    // change -- but the rendered *pixels* are only rotated because
    // my_disp_flush explicitly calls lv_draw_sw_rotate() on them; LVGL
    // does not do that part automatically for a custom flush_cb.
    lv_display = lv_display_create(display_cfg.width, display_cfg.height);
    lv_display_set_flush_cb(lv_display, my_disp_flush);
    lv_display_set_rotation(lv_display, LV_DISPLAY_ROTATION_270);

    int32_t logical_width = lv_display_get_horizontal_resolution(lv_display);
    size_t  draw_buf_size = logical_width * DRAW_BUF_HEIGHT;
    lv_draw_buf1          = (lv_color_t*)heap_caps_malloc(draw_buf_size * sizeof(lv_color_t), MALLOC_CAP_SPIRAM);
    lv_draw_buf2          = (lv_color_t*)heap_caps_malloc(draw_buf_size * sizeof(lv_color_t), MALLOC_CAP_SPIRAM);
    rotate_scratch         = (uint16_t*)heap_caps_malloc(draw_buf_size * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
    if (!lv_draw_buf1 || !lv_draw_buf2 || !rotate_scratch) {
        log_error(name() << ": LVGL draw buffer allocation failed");
        return;
    }
    lv_display_set_buffers(lv_display, lv_draw_buf1, lv_draw_buf2, draw_buf_size, LV_DISPLAY_RENDER_MODE_PARTIAL);

    indev_touchpad = lv_indev_create();
    lv_indev_set_type(indev_touchpad, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev_touchpad, my_touchpad_read);

    const esp_timer_create_args_t lvgl_timer_args = { .callback = &lvglTick, .name = "lvgl_timer" };
    esp_timer_handle_t            lvgl_timer;
    esp_timer_create(&lvgl_timer_args, &lvgl_timer);
    esp_timer_start_periodic(lvgl_timer, LVGL_TICK_PERIOD * 1000);

    lv_display_set_dpi(lv_display, 150);
    lv_obj_set_style_bg_color(lv_screen_active(), lv_color_black(), 0);

    status_label = lv_label_create(lv_screen_active());
    lv_obj_set_style_text_color(status_label, lv_color_white(), 0);
    lv_obj_set_style_text_font(status_label, &lv_font_montserrat_48, 0);
    lv_label_set_text(status_label, "Welcome to FluidNC");
    lv_obj_set_style_text_align(status_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(status_label, logical_width - 40);
    lv_obj_align(status_label, LV_ALIGN_CENTER, 0, 0);

    lvgl_mutex = xSemaphoreCreateMutex();
    xTaskCreate(lvglServiceTask, "lvglService", 8192, nullptr, 2, nullptr);

    allChannels.registration(this);

    log_info(name() << " ready (" << logical_width << "x" << lv_display_get_vertical_resolution(lv_display) << ")");
}

size_t LCDChannel::write(uint8_t c) {
    // Reuses Channel's own line accumulator (_line/_linelen/_lastWasCR,
    // normally used on the *input* side to collect a line from a sender)
    // to collect a line of *output* here instead -- it already handles
    // CR, LF, and CR-LF as a single line ending, which is exactly what we
    // need. TODO: this only ever shows the latest complete line, replacing
    // whatever was there before; a real display update protocol (scrolling
    // log, positioned text, etc.) is a later step.
    char line[maxLine];
    if (lineComplete(line, char(c)) && status_label) {
        xSemaphoreTake(lvgl_mutex, portMAX_DELAY);
        lv_label_set_text(status_label, line);
        xSemaphoreGive(lvgl_mutex);
    }
    return 1;
}

int LCDChannel::read() {
    // Edge-triggered on purpose, not "'?' for as long as the screen is
    // held down": Channel::pollLine() calls read() in a tight loop until
    // it gets -1 back, so a level-triggered version would busy-loop the
    // polling task for as long as a finger stayed on the glass. One '?'
    // per touch-down is enough to plumb the input direction for now --
    // real gesture/command handling is a later step, per write()'s TODO.
    static bool was_pressed = false;
    bool        now_pressed = touch_pressed.load();
    if (now_pressed && !was_pressed) {
        was_pressed = true;
        return '?';
    }
    was_pressed = now_pressed;
    return -1;
}

#endif  // FLUIDNC_LCD_DISPLAY
