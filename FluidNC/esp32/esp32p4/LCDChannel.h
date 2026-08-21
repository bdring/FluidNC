#pragma once

// Represents the Waveshare 10.1" DSI touch panel as a FluidNC Channel.
// init() brings up the panel/touch/LVGL and shows the welcome message.
// Writes to the channel show the most recently completed line on the
// screen (see LCDChannel.cpp's write()) -- a placeholder for a real
// display-update protocol, not the final behavior. Touches are turned
// into a bare '?' realtime status-report request via read() -- a
// placeholder for real gesture/command handling, not the final behavior.
//
// Only built when FLUIDNC_LCD_DISPLAY is defined (see platformio.ini) --
// boards without this panel attached don't pay for the LVGL dependency.
#ifdef FLUIDNC_LCD_DISPLAY

#include "Channel.h"

class LCDChannel : public Channel {
public:
    LCDChannel() : Channel("lcd", true) {}

    void init() override;

    // Print methods (Stream inherits from Print). See the write() comment
    // in LCDChannel.cpp for what "display update" means right now.
    size_t write(uint8_t c) override;

    // Stream methods (Channel inherits from Stream). See the read()
    // comment in LCDChannel.cpp for what "touch event" means right now.
    int read() override;
};

extern LCDChannel lcdChannel;

#endif  // FLUIDNC_LCD_DISPLAY
