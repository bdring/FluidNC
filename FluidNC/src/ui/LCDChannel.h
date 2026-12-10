#pragma once

// Represents the Waveshare 10.1" DSI touch panel as a FluidNC Channel.
// init() brings up the panel/touch/LVGL, then hands off to a TabletGui
// (the ported Tablet7 UI -- see tablet/TabletGui.h) to build the actual
// screen. Completed lines written to the channel are fed to the
// TabletGui's GrblParser/FluidNCJsonParser, which update the UI; the
// UI's own button/touch handlers send commands back out through
// queueCommand()/handleRealtimeCharacter() (see TabletGui::sendCommand()/
// sendRealtimeChar()) -- not Channel::push(), which is for bytes arriving
// from an actual external device that need reassembling into lines.
// TabletGui generates whole command lines itself, so there's nothing to
// reassemble.
//
// handle() drives LVGL (lv_timer_handler(), TabletGui::poll()) -- the
// *output* direction, displaying FluidNC's messages to the LCD's user.
// There's no input-direction work for read() to do (the UI's own touch
// handling goes through LVGL's event system directly, turning button
// presses into Channel::push()-ed commands), so read() is left at
// Channel's default do-nothing behavior. See the handle()/write()
// comments in LCDChannel.cpp for why LVGL access is confined to whatever
// task calls handle()/pollLine() (polling_loop, per Protocol.cpp) rather
// than needing a mutex shared with write()'s caller (output_loop).
//
// Only built when FLUIDNC_LCD_DISPLAY is defined (see platformio.ini) --
// boards without this panel attached don't pay for the LVGL dependency.
#ifdef FLUIDNC_LCD_DISPLAY

#include "Channel.h"
#include "tablet/TabletGui.h"

class LCDChannel : public Channel {
public:
    LCDChannel() : Channel("lcd", true), _gui(*this) {}

    void init() override;

    // Print methods (Stream inherits from Print). See the write() comment
    // in LCDChannel.cpp for what "display update" means right now.
    size_t write(uint8_t c) override;

    // Channel's per-channel periodic-housekeeping hook, called
    // unconditionally at the top of pollLine() -- see its comment in
    // LCDChannel.cpp for why the display-update work (driving LVGL,
    // handing FluidNC's output to TabletGui) lives here rather than in
    // read().
    void handle() override;

    // Channel's base out()/out_acked() just sendLine() the raw text with
    // no framing -- UartChannel overrides them to wrap it as "[<tag>...]"
    // (e.g. "[JSON:...]"), which is what GrblParser::handle_message()'s
    // "[JSON:" prefix check (and the rest of the bracketed-message
    // convention: "[MSG:...]", "[GC:...]", etc.) expects on the wire.
    // LCDChannel extends Channel directly, not UartChannel, so it needs
    // the same overrides to participate in that convention.
    void out(const std::string& s, const char* tag) override;
    void out_acked(const std::string& s, const char* tag) override;

    // TabletGui::sendCommand() hands a complete, already-formed command
    // line here; pollLine() just dequeues it (see pollLine()'s comment).
    // Safe to call from any task -- guarded the same way pending_lines is.
    void queueCommand(const std::string& line);

    // Channel's base pollLine() is built for interactive terminal input --
    // reassembling a byte stream into lines, CR/CR-LF ambiguity handling,
    // backspace editing. None of that applies here: TabletGui::
    // sendCommand() already hands complete lines to queueCommand(), so
    // this override just dequeues one per call. Realtime characters don't
    // pass through pollLine() at all -- TabletGui::sendRealtimeChar() calls
    // handleRealtimeCharacter() directly.
    Error pollLine(char* line) override;

    // Also discards queued commands, so they cannot run after a reset
    void flushRx() override;

private:
    TabletGui _gui;

    SemaphoreHandle_t        pending_commands_mutex = nullptr;
    std::queue<std::string> pending_commands;

    // write()'s own line accumulator -- see its comment in LCDChannel.cpp
    // for why it doesn't reuse Channel's _line/_linelen either.
    std::string _writeLineBuf;
    bool         _writeLastWasCR = false;
};

extern LCDChannel lcdChannel;

#endif  // FLUIDNC_LCD_DISPLAY
