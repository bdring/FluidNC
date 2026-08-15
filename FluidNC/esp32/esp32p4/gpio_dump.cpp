#include <Driver/gpio_dump.h>
#include "Protocol.h"

// TODO: stub for initial bring-up. The esp32/esp32s3 versions of this file
// dump the chip's GPIO matrix using hand-transcribed signal-name tables
// from that chip's technical reference manual (IOMUX/GPIO matrix register
// layout, which differs on the P4 -- e.g. its LP_GPIO/HP_GPIO split). Port
// a real table once we're past initial bring-up and actually need the
// pin-mux debug dump.
void gpio_dump(Print& out) {
    out << "gpio_dump is not yet implemented for esp32p4\n";
}
