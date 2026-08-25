#include "UartChannel.h"

#ifdef FLUIDNC_LCD_DISPLAY
#    include "ui/LCDChannel.h"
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

#ifdef FLUIDNC_LCD_DISPLAY
        lcdChannel.init();
#endif
    }
};
UartConsole Uart0;
Channel&    Console = Uart0;
