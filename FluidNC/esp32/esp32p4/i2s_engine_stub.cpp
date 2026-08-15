#include "Driver/i2s_out.h"

// TODO: stub for initial bring-up. The esp32/esp32 and esp32/esp32s3
// i2s_engine*.cpp files drive a real I2S peripheral in LCD/parallel mode to
// shift out an expanded GPIO word (used for I2SO(n) pins driving external
// shift registers). That hasn't been ported to P4 yet, so this just tracks
// the requested bit pattern in RAM without ever physically shifting it out.
// Any config that references I2SO(n) pins will silently do nothing until a
// real engine is written.
static uint32_t s_state = 0;

void i2s_out_init(i2s_out_init_t* init_param) {
    s_state = init_param->init_val;
}

uint8_t i2s_out_read(pinnum_t pin) {
    return (s_state >> pin) & 1;
}

void i2s_out_write(pinnum_t pin, uint8_t val) {
    if (val) {
        s_state |= (uint32_t(1) << pin);
    } else {
        s_state &= ~(uint32_t(1) << pin);
    }
}

void i2s_out_delay() {}
