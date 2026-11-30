#include "UartChannel.h"
#include "Logging.h"

#include <Arduino.h>

#ifdef FLUIDNC_LCD_DISPLAY
#    include "ui/LCDChannel.h"
#    include "Settings.h"
#    include "Driver/lcd_panel.h"

// The panel's pins and I2C controller are free for the machine config
// unless this is ON.  Created in UartConsole::init(), after settings_init()
// and before the config is parsed, so pin reservations can depend on it.
static EnumSetting* lcd_enable = nullptr;

bool lcd_panel_enabled() {
    return lcd_enable && lcd_enable->get();
}
#endif

// TODO: switch to native USB (OTG2.0 HS) CDC once the board's console
// wiring is confirmed; see the note in Platform.h. For now this mirrors
// the plain esp32 target and uses UART0.
class UartConsole : public UartChannel {
public:
    UartConsole() : UartChannel(0, true) {}
    void init() override {
        auto uart0 = new Uart(uint32_t(0));
        uart0->begin(BAUD_RATE, UartData::Bits8, UartStop::Bits1, UartParity::None);
        UartChannel::init(uart0);

        // Was in the generic Main.cpp::setup(), but psramFound()/ESP.get*Psram()
        // are Arduino-ESP32-only -- not available on native/wasm builds, which
        // share that same setup() path. Moved here rather than guarded in
        // place since only P4 boards actually have PSRAM to report right now;
        // move it back up (or add it to plain esp32's own Console.cpp too) if
        // another ESP32 target grows PSRAM support.
        log_info("PSRAM found:" << psramFound() << " size:" << ESP.getPsramSize() << " free:" << ESP.getFreePsram());

#ifdef FLUIDNC_LCD_DISPLAY
        lcd_enable = new EnumSetting("LCD panel", WEBSET, WG, NULL, "LCD/Enable", 0, &onoffOptions);
        if (lcd_panel_enabled()) {
            lcdChannel.init();
        }
#endif
    }
};
UartConsole Uart0;
Channel&    Console = Uart0;
