#include "Pins/GPIOPinDetail.h"

// TODO: this is a permissive stub for initial bring-up. It grants every
// GPIO the same generic capability set, including ADC, without regard to
// the P4's actual ADC-capable pin ranges or any reserved/strapping pins
// (e.g. those used for flash/PSRAM or the on-chip EMAC). Replace with a
// real per-pin table once the Waveshare ESP32-P4-ETH pinout is confirmed.
namespace Pins {
    PinCapabilities GPIOPinDetail::GetDefaultCapabilities(pinnum_t index) {
        if (index < MAX_N_GPIO) {
            return PinCapabilities::Native | PinCapabilities::Input | PinCapabilities::Output | PinCapabilities::PullUp |
                   PinCapabilities::PullDown | PinCapabilities::PWM | PinCapabilities::ISR | PinCapabilities::UART |
                   PinCapabilities::ADC;
        } else {
            return PinCapabilities::None;
        }
    }
}
