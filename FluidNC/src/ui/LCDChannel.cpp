// Represents the LCD panel as a FluidNC Channel and hands off to a
// TabletGui (tablet/TabletGui.h, the ported Tablet7 UI) to build the
// actual screen. All panel/touch/board hardware bring-up (I2C, DSI panel,
// touch controller, beeper, backlight) lives behind Driver/lcd_display.h
// (FluidNC/esp32/esp32p4/display/lcd_display_driver.cpp is the only
// implementation today) -- this file only talks to LVGL's portable API
// and the Channel interface, so it carries no ESP32-P4-specific coupling
// of its own; see that header's comment for why no stub is needed
// elsewhere.
//
// The tablet UI is ported at its original 800x480 pixel coordinates
// (a deliberate scope decision -- see the project discussion this
// commit follows from), so on this board's 800x1280 logical screen it
// occupies the top region, with blank space below; rescaling for the
// full panel is later work.
//
// Compiles to nothing unless FLUIDNC_LCD_DISPLAY is defined -- see
// platformio.ini's common_esp32p4 for which envs define it and pull in
// the LVGL lib_dep this needs.
#include "LCDChannel.h"

#ifdef FLUIDNC_LCD_DISPLAY

#include <algorithm>
#include <cstring>
#include <queue>
#include <string>
#include <lvgl.h>

#include "Driver/lcd_display.h"
#include "Logging.h"
#include "Driver/Console.h"
#include "Serial.h"  // allChannels

LCDChannel lcdChannel;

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

void LCDChannel::init() {
    lv_init();

    lv_display_t* display = lcd_display_init();
    if (!display) {
        log_info(name() << ": no display");
        return;
    }

    pending_lines_mutex    = xSemaphoreCreateMutex();
    pending_commands_mutex = xSemaphoreCreateMutex();

    // Drives autoReport() in pollLine() -- see its comment.
    setReportInterval(200);

    _gui.build(lv_screen_active());

    allChannels.registration(this);

    log_info(name() << " ready (" << lv_display_get_horizontal_resolution(display) << "x"
                     << lv_display_get_vertical_resolution(display) << ")");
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
    // Like Channel::pollLine(), hold further commands until the previous
    // one is acked, which for $SD/Run or M6 is when that job finishes.
    if (!line || _pending_ack.load(std::memory_order_acquire)) {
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
    _pending_ack.store(true, std::memory_order_release);
    return Error::Ok;
}

void LCDChannel::flushRx() {
    Channel::flushRx();
    if (pending_commands_mutex) {
        xSemaphoreTake(pending_commands_mutex, portMAX_DELAY);
        std::queue<std::string>().swap(pending_commands);
        xSemaphoreGive(pending_commands_mutex);
    }
}

#endif  // FLUIDNC_LCD_DISPLAY
