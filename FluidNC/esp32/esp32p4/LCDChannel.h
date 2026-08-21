#pragma once

// Represents the Waveshare 10.1" DSI touch panel as a FluidNC Channel.
// init() brings up the panel/touch/LVGL, then hands off to a TabletGui
// (the ported Tablet7 UI -- see tablet/TabletGui.h) to build the actual
// screen. Completed lines written to the channel are fed to the
// TabletGui's GrblParser/FluidNCJsonParser, which update the UI; the
// UI's own button/touch handlers push commands back out through this
// channel via Channel::push(), the same as any other channel's input.
//
// read() also drives LVGL itself (lv_timer_handler(), TabletGui::poll())
// and returns a bare '?' realtime status-report request once per
// touch-down (edge-triggered) as a fallback/watchdog nudge -- harmless
// alongside the UI's own touch handling, which goes through LVGL's event
// system directly. See the read()/write() comments in LCDChannel.cpp for
// why LVGL access is now confined to whatever task calls read()
// (polling_loop, per Protocol.cpp) rather than needing a mutex shared
// with write()'s caller (output_loop).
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

    // Stream methods (Channel inherits from Stream). See the read()
    // comment in LCDChannel.cpp for what "touch event" means right now.
    int read() override;

private:
    TabletGui _gui;
};

extern LCDChannel lcdChannel;

#endif  // FLUIDNC_LCD_DISPLAY
