// Brings up the Waveshare 10.1" DSI touch panel/touch/LVGL and hands off
// to a TabletGui (tablet/TabletGui.h, the ported Tablet7 UI) to build the
// actual screen, as the LCDChannel's init(). Panel/touch bring-up is
// adapted from waveshareteam/ESP32-P4-Platform's examples/arduino/
// examples/LVGLV9_Arduino sketch (display/*.h, display/*.cpp are copied
// close to verbatim from that repo).
//
// The tablet UI is ported at its original 800x480 pixel coordinates
// (a deliberate scope decision -- see the project discussion this
// commit follows from), so on this board's 1280x800 logical screen it
// occupies the top-left region, with blank space around/below/right;
// rescaling for the full panel is later work.
//
// Compiles to nothing unless FLUIDNC_LCD_DISPLAY is defined (only eth_p4
// does): this file matches common_esp32p4's generic
// +<../esp32/esp32p4/*.cpp> build_src_filter glob, so it's compiled for
// every P4 env, but only eth_p4 pulls in the LVGL lib_dep and the
// display/ include path this needs.
#include "LCDChannel.h"

#ifdef FLUIDNC_LCD_DISPLAY

#include <algorithm>
#include <cstring>
#include <queue>
#include <string>
#include <Arduino.h>
#include <esp_cache.h>
#include <esp_heap_caps.h>
#include <lvgl.h>

#include "display/dsi_panel.h"
#include "display/gt911.h"
#include "display/displays_config.h"
#include "audio/beeper.h"
#include "Logging.h"
#include "Driver/Console.h"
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

// Scratch buffer for rotating a chunk before it's copied into the panel
// framebuffer -- sized once in LCDChannel::init() to the same capacity as
// the draw buffers (logical_width * DRAW_BUF_HEIGHT pixels), since no
// single flush chunk can exceed that.
static uint16_t* rotate_scratch = nullptr;

// Lines written to this channel (LCDChannel::write(), called from
// output_loop/outputTask) are handed off here rather than passed straight
// to TabletGui, and picked up by LCDChannel::handle() (called from
// polling_loop, a different task) -- this is now the ONLY thing that
// needs cross-task synchronization. Everything that actually touches
// LVGL (TabletGui::handleLine(), lv_timer_handler(), TabletGui::poll())
// runs exclusively from handle(), on polling_loop, so there's no longer a
// need for a mutex around LVGL itself the way there was when a separate
// lvglServiceTask ran lv_timer_handler() concurrently with write().
static SemaphoreHandle_t   pending_lines_mutex = nullptr;
static std::queue<std::string> pending_lines;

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

// Drives the LVGL indev; TabletGui's own widgets/event callbacks (built
// in LCDChannel::init()) handle touch through LVGL's normal event
// dispatch from there, turning button presses into
// Channel::push()-ed commands -- see TabletGui.cpp.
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

void LCDChannel::init() {
    DEV_I2C_Port port = DEV_I2C_Init();
    display_init(port);
    tp_handle = touch_gt911_init(port);
    beeper_init();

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
    // stride is fixed to. The tablet UI is 800 wide, matching that native
    // width directly, so no rotation is needed: logical == physical
    // orientation, my_disp_flush's rotation branch (lv_draw_sw_rotate())
    // never triggers, and the touch driver's raw coordinates pass through
    // unmodified. (An earlier version rotated 270 degrees to landscape,
    // matching the panel's usual mounting -- rotate back to that if this
    // board ends up mounted landscape instead of portrait.)
    lv_display = lv_display_create(display_cfg.width, display_cfg.height);
    lv_display_set_flush_cb(lv_display, my_disp_flush);
    lv_display_set_rotation(lv_display, LV_DISPLAY_ROTATION_0);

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
    lv_indev_add_event_cb(indev_touchpad, onIndevClicked, LV_EVENT_CLICKED, nullptr);

    const esp_timer_create_args_t lvgl_timer_args = { .callback = &lvglTick, .name = "lvgl_timer" };
    esp_timer_handle_t            lvgl_timer;
    esp_timer_create(&lvgl_timer_args, &lvgl_timer);
    esp_timer_start_periodic(lvgl_timer, LVGL_TICK_PERIOD * 1000);

    lv_display_set_dpi(lv_display, 150);
    lv_obj_set_style_bg_color(lv_screen_active(), lv_color_black(), 0);

    pending_lines_mutex    = xSemaphoreCreateMutex();
    pending_commands_mutex = xSemaphoreCreateMutex();

    // Drives autoReport() in pollLine() -- see its comment.
    setReportInterval(200);

    _gui.build(lv_screen_active());

    allChannels.registration(this);

    log_info(name() << " ready (" << logical_width << "x" << lv_display_get_vertical_resolution(lv_display) << ")");
}

size_t LCDChannel::write(uint8_t c) {
    // Collects a line of *output* (text FluidNC is sending to this
    // channel) into its own buffer -- entirely separate from Channel's
    // _line/_linelen/_lastWasCR, which are for the *input* side and are
    // also used by pollLine() (see its comment). write() runs on
    // output_loop/outputTask, a different task from the one that calls
    // pollLine() (polling_loop), so sharing state between them would be
    // an unsynchronized cross-task collision. Treats CR, LF, or CR-LF as
    // a single line ending, same as Channel::lineComplete() does, but
    // without touching any of Channel's own input-side bookkeeping.
    char ch = char(c);
    if (ch == '\n') {
        if (_writeLastWasCR) {
            _writeLastWasCR = false;
            return 1;
        }
    } else {
        _writeLastWasCR = (ch == '\r');
    }
    if (ch == '\n' || ch == '\r') {
        // Channel::sendLine() only queues through output_loop once
        // outputTask exists; until then (all of FluidNC's own setup(),
        // which is most of its startup sequence -- polling_loop/
        // output_loop aren't created until protocol_main_loop() runs,
        // from loop(), after setup() returns) it calls print_msg()/
        // write() synchronously on whatever task is doing the logging,
        // i.e. the setup() task itself. Nothing else touches LVGL during
        // that window (polling_loop doesn't exist yet to call handle()),
        // so it's safe -- and means FluidNC's boot log can actually
        // render live on the otherwise-idle screen instead of silently
        // piling up in pending_lines until polling starts and dumping
        // out all at once.
        if (!outputTask) {
            _gui.handleLine(_writeLineBuf);
            lv_timer_handler();
        } else {
            xSemaphoreTake(pending_lines_mutex, portMAX_DELAY);
            pending_lines.push(_writeLineBuf);
            xSemaphoreGive(pending_lines_mutex);
        }
        _writeLineBuf.clear();
        return 1;
    }
    _writeLineBuf += ch;
    return 1;
}

// See the comment on these overrides in LCDChannel.h -- matches
// UartChannel::out()/out_acked() so bracketed messages (notably
// "[JSON:...]", which GrblParser::handle_message() specifically looks
// for) actually get the wrapping GrblParser expects.
void LCDChannel::out(const std::string& s, const char* tag) {
    log_stream(*this, "[" << tag << s);
}

void LCDChannel::out_acked(const std::string& s, const char* tag) {
    log_stream(*this, "[" << tag << s);
}

void LCDChannel::handle() {
    // handle() is Channel's hook for periodic per-channel housekeeping
    // that isn't about accepting input characters -- called unconditionally
    // at the top of pollLine() (both the realtime-only and line-collecting
    // forms), in turn called from polling_loop (Protocol.cpp) at roughly
    // 1ms cadence for every registered channel. That's what this piggybacks
    // LVGL's own periodic work on, instead of running a separate
    // lvglServiceTask the way earlier versions of this file did: draining
    // pending_lines (FluidNC's output, queued by write() on output_loop)
    // to TabletGui::handleLine(), then lv_timer_handler()/TabletGui::poll()
    // to actually render and drive the UI. This is the *output* direction
    // (FluidNC -> the LCD's user); it does NOT belong in read(), which is
    // the *input* direction (the LCD, as the outside agent, -> FluidNC) --
    // read() has no input of its own to report right now, so it's left at
    // Channel's default do-nothing behavior. Since this and pollLine()
    // both run exclusively on polling_loop, no other task ever touches
    // LVGL directly (see write()), so no mutex is needed around LVGL
    // itself, only around the small pending_lines handoff between the two
    // tasks.
    std::queue<std::string> lines;
    xSemaphoreTake(pending_lines_mutex, portMAX_DELAY);
    std::swap(lines, pending_lines);
    xSemaphoreGive(pending_lines_mutex);
    while (!lines.empty()) {
        _gui.handleLine(lines.front());
        lines.pop();
    }

    lv_timer_handler();
    _gui.poll();
}

void LCDChannel::queueCommand(const std::string& line) {
    xSemaphoreTake(pending_commands_mutex, portMAX_DELAY);
    pending_commands.push(line);
    xSemaphoreGive(pending_commands_mutex);
}

Error LCDChannel::pollLine(char* line) {
    // See the override's comment in LCDChannel.h: TabletGui::sendCommand()
    // already hands complete lines to queueCommand(), so there's no byte
    // stream to reassemble here -- just dequeue one command per call, if
    // there is one and the caller wants it (a null line means this poll
    // is realtime-only; nothing to do here since realtime characters
    // don't go through this queue at all -- see sendRealtimeChar()).
    handle();
    // Periodic status reports (throttled to the 200ms interval set in
    // init() -- autoReport() is a no-op between intervals, so it's cheap
    // to call unconditionally here) keep the DRO/toolpath tool marker
    // live without relying on the touch-triggered '?' or the connection
    // watchdog's own manual '?' polling.
    autoReport();
    if (!line) {
        return Error::NoData;
    }
    xSemaphoreTake(pending_commands_mutex, portMAX_DELAY);
    if (pending_commands.empty()) {
        xSemaphoreGive(pending_commands_mutex);
        return Error::NoData;
    }
    std::string cmd = std::move(pending_commands.front());
    pending_commands.pop();
    xSemaphoreGive(pending_commands_mutex);

    size_t len = std::min(cmd.size(), size_t(maxLine - 1));
    memcpy(line, cmd.data(), len);
    line[len] = '\0';
    return Error::Ok;
}

#endif  // FLUIDNC_LCD_DISPLAY
