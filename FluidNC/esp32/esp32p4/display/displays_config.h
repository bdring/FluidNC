// display_config.h
//
// Trimmed from Waveshare's ESP32-P4-Platform repo
// (examples/arduino/libraries/displays/displays_config.h) down to just the
// 10.1" DSI touch panel config -- the original file's #elif chain selects
// between 10.1"/8"/7" variants via a CURRENT_SCREEN macro, none of which
// apply here.
#pragma once
#ifndef DISPLAYS_CONFIG_H
#define DISPLAYS_CONFIG_H
// Deliberately narrow includes instead of the master <Arduino_GFX_Library.h>
// aggregator: that header unconditionally pulls in every databus backend
// (SPI/parallel/etc. for every supported MCU family), and one of them
// (Arduino_ESP32SPIDMA.cpp) fails to compile against this pioarduino core's
// esp32-hal-spi.h (spiFrequencyToClockDiv() signature mismatch) -- a real
// upstream incompatibility, not something we use anyway since this board's
// panel is DSI-only. lcd_init_cmd_t lives in Arduino_ESP32DSIPanel.h.
#include <databus/Arduino_ESP32DSIPanel.h>
#include "i2c.h"

struct DisplayConfig {
    const char* name;

    uint32_t hsync_pulse_width;
    uint32_t hsync_back_porch;
    uint32_t hsync_front_porch;
    uint32_t vsync_pulse_width;
    uint32_t vsync_back_porch;
    uint32_t vsync_front_porch;
    uint32_t prefer_speed;
    uint32_t lane_bit_rate;

    uint16_t width;
    uint16_t height;
    int8_t   rotation;
    bool     auto_flush;
    int8_t   rst_pin;

    const lcd_init_cmd_t* init_cmds;
    size_t                init_cmds_size;

    uint8_t         i2c_address;
    int8_t          i2c_sda_pin;
    int8_t          i2c_scl_pin;
    uint32_t        i2c_clock_speed;
    const uint8_t (*i2c_init_seq)[2];
    size_t          i2c_init_seq_size;
};

static const lcd_init_cmd_t vendor_specific_init_default[] = {
    { 0xE0, (uint8_t[]) { 0x00 }, 1, 0 },
    { 0xE1, (uint8_t[]) { 0x93 }, 1, 0 },
    { 0xE2, (uint8_t[]) { 0x65 }, 1, 0 },
    { 0xE3, (uint8_t[]) { 0xF8 }, 1, 0 },
    { 0x80, (uint8_t[]) { 0x01 }, 1, 0 },

    { 0xE0, (uint8_t[]) { 0x01 }, 1, 0 },
    { 0x00, (uint8_t[]) { 0x00 }, 1, 0 },
    { 0x01, (uint8_t[]) { 0x38 }, 1, 0 },
    { 0x03, (uint8_t[]) { 0x10 }, 1, 0 },
    { 0x04, (uint8_t[]) { 0x38 }, 1, 0 },

    { 0x0C, (uint8_t[]) { 0x74 }, 1, 0 },

    { 0x17, (uint8_t[]) { 0x00 }, 1, 0 },
    { 0x18, (uint8_t[]) { 0xAF }, 1, 0 },
    { 0x19, (uint8_t[]) { 0x00 }, 1, 0 },
    { 0x1A, (uint8_t[]) { 0x00 }, 1, 0 },
    { 0x1B, (uint8_t[]) { 0xAF }, 1, 0 },
    { 0x1C, (uint8_t[]) { 0x00 }, 1, 0 },

    { 0x35, (uint8_t[]) { 0x26 }, 1, 0 },

    { 0x37, (uint8_t[]) { 0x09 }, 1, 0 },

    { 0x38, (uint8_t[]) { 0x04 }, 1, 0 },
    { 0x39, (uint8_t[]) { 0x00 }, 1, 0 },
    { 0x3A, (uint8_t[]) { 0x01 }, 1, 0 },
    { 0x3C, (uint8_t[]) { 0x78 }, 1, 0 },
    { 0x3D, (uint8_t[]) { 0xFF }, 1, 0 },
    { 0x3E, (uint8_t[]) { 0xFF }, 1, 0 },
    { 0x3F, (uint8_t[]) { 0x7F }, 1, 0 },

    { 0x40, (uint8_t[]) { 0x06 }, 1, 0 },
    { 0x41, (uint8_t[]) { 0xA0 }, 1, 0 },
    { 0x42, (uint8_t[]) { 0x81 }, 1, 0 },
    { 0x43, (uint8_t[]) { 0x1E }, 1, 0 },
    { 0x44, (uint8_t[]) { 0x0D }, 1, 0 },
    { 0x45, (uint8_t[]) { 0x28 }, 1, 0 },

    { 0x55, (uint8_t[]) { 0x02 }, 1, 0 },
    { 0x57, (uint8_t[]) { 0x69 }, 1, 0 },
    { 0x59, (uint8_t[]) { 0x0A }, 1, 0 },
    { 0x5A, (uint8_t[]) { 0x2A }, 1, 0 },
    { 0x5B, (uint8_t[]) { 0x17 }, 1, 0 },

    { 0x5D, (uint8_t[]) { 0x7F }, 1, 0 },
    { 0x5E, (uint8_t[]) { 0x6A }, 1, 0 },
    { 0x5F, (uint8_t[]) { 0x5B }, 1, 0 },
    { 0x60, (uint8_t[]) { 0x4F }, 1, 0 },
    { 0x61, (uint8_t[]) { 0x4A }, 1, 0 },
    { 0x62, (uint8_t[]) { 0x3D }, 1, 0 },
    { 0x63, (uint8_t[]) { 0x41 }, 1, 0 },
    { 0x64, (uint8_t[]) { 0x2A }, 1, 0 },
    { 0x65, (uint8_t[]) { 0x44 }, 1, 0 },
    { 0x66, (uint8_t[]) { 0x43 }, 1, 0 },
    { 0x67, (uint8_t[]) { 0x44 }, 1, 0 },
    { 0x68, (uint8_t[]) { 0x62 }, 1, 0 },
    { 0x69, (uint8_t[]) { 0x52 }, 1, 0 },
    { 0x6A, (uint8_t[]) { 0x59 }, 1, 0 },
    { 0x6B, (uint8_t[]) { 0x4C }, 1, 0 },
    { 0x6C, (uint8_t[]) { 0x48 }, 1, 0 },
    { 0x6D, (uint8_t[]) { 0x3A }, 1, 0 },
    { 0x6E, (uint8_t[]) { 0x26 }, 1, 0 },
    { 0x6F, (uint8_t[]) { 0x00 }, 1, 0 },
    { 0x70, (uint8_t[]) { 0x7F }, 1, 0 },
    { 0x71, (uint8_t[]) { 0x6A }, 1, 0 },
    { 0x72, (uint8_t[]) { 0x5B }, 1, 0 },
    { 0x73, (uint8_t[]) { 0x4F }, 1, 0 },
    { 0x74, (uint8_t[]) { 0x4A }, 1, 0 },
    { 0x75, (uint8_t[]) { 0x3D }, 1, 0 },
    { 0x76, (uint8_t[]) { 0x41 }, 1, 0 },
    { 0x77, (uint8_t[]) { 0x2A }, 1, 0 },
    { 0x78, (uint8_t[]) { 0x44 }, 1, 0 },
    { 0x79, (uint8_t[]) { 0x43 }, 1, 0 },
    { 0x7A, (uint8_t[]) { 0x44 }, 1, 0 },
    { 0x7B, (uint8_t[]) { 0x62 }, 1, 0 },
    { 0x7C, (uint8_t[]) { 0x52 }, 1, 0 },
    { 0x7D, (uint8_t[]) { 0x59 }, 1, 0 },
    { 0x7E, (uint8_t[]) { 0x4C }, 1, 0 },
    { 0x7F, (uint8_t[]) { 0x48 }, 1, 0 },
    { 0x80, (uint8_t[]) { 0x3A }, 1, 0 },
    { 0x81, (uint8_t[]) { 0x26 }, 1, 0 },
    { 0x82, (uint8_t[]) { 0x00 }, 1, 0 },

    { 0xE0, (uint8_t[]) { 0x02 }, 1, 0 },
    { 0x00, (uint8_t[]) { 0x42 }, 1, 0 },
    { 0x01, (uint8_t[]) { 0x42 }, 1, 0 },
    { 0x02, (uint8_t[]) { 0x40 }, 1, 0 },
    { 0x03, (uint8_t[]) { 0x40 }, 1, 0 },
    { 0x04, (uint8_t[]) { 0x5E }, 1, 0 },
    { 0x05, (uint8_t[]) { 0x5E }, 1, 0 },
    { 0x06, (uint8_t[]) { 0x5F }, 1, 0 },
    { 0x07, (uint8_t[]) { 0x5F }, 1, 0 },
    { 0x08, (uint8_t[]) { 0x5F }, 1, 0 },
    { 0x09, (uint8_t[]) { 0x57 }, 1, 0 },
    { 0x0A, (uint8_t[]) { 0x57 }, 1, 0 },
    { 0x0B, (uint8_t[]) { 0x77 }, 1, 0 },
    { 0x0C, (uint8_t[]) { 0x77 }, 1, 0 },
    { 0x0D, (uint8_t[]) { 0x47 }, 1, 0 },
    { 0x0E, (uint8_t[]) { 0x47 }, 1, 0 },
    { 0x0F, (uint8_t[]) { 0x45 }, 1, 0 },
    { 0x10, (uint8_t[]) { 0x45 }, 1, 0 },
    { 0x11, (uint8_t[]) { 0x4B }, 1, 0 },
    { 0x12, (uint8_t[]) { 0x4B }, 1, 0 },
    { 0x13, (uint8_t[]) { 0x49 }, 1, 0 },
    { 0x14, (uint8_t[]) { 0x49 }, 1, 0 },
    { 0x15, (uint8_t[]) { 0x5F }, 1, 0 },

    { 0x16, (uint8_t[]) { 0x41 }, 1, 0 },
    { 0x17, (uint8_t[]) { 0x41 }, 1, 0 },
    { 0x18, (uint8_t[]) { 0x40 }, 1, 0 },
    { 0x19, (uint8_t[]) { 0x40 }, 1, 0 },
    { 0x1A, (uint8_t[]) { 0x5E }, 1, 0 },
    { 0x1B, (uint8_t[]) { 0x5E }, 1, 0 },
    { 0x1C, (uint8_t[]) { 0x5F }, 1, 0 },
    { 0x1D, (uint8_t[]) { 0x5F }, 1, 0 },
    { 0x1E, (uint8_t[]) { 0x5F }, 1, 0 },
    { 0x1F, (uint8_t[]) { 0x57 }, 1, 0 },
    { 0x20, (uint8_t[]) { 0x57 }, 1, 0 },
    { 0x21, (uint8_t[]) { 0x77 }, 1, 0 },
    { 0x22, (uint8_t[]) { 0x77 }, 1, 0 },
    { 0x23, (uint8_t[]) { 0x46 }, 1, 0 },
    { 0x24, (uint8_t[]) { 0x46 }, 1, 0 },
    { 0x25, (uint8_t[]) { 0x44 }, 1, 0 },
    { 0x26, (uint8_t[]) { 0x44 }, 1, 0 },
    { 0x27, (uint8_t[]) { 0x4A }, 1, 0 },
    { 0x28, (uint8_t[]) { 0x4A }, 1, 0 },
    { 0x29, (uint8_t[]) { 0x48 }, 1, 0 },
    { 0x2A, (uint8_t[]) { 0x48 }, 1, 0 },
    { 0x2B, (uint8_t[]) { 0x5F }, 1, 0 },

    { 0x2C, (uint8_t[]) { 0x01 }, 1, 0 },
    { 0x2D, (uint8_t[]) { 0x01 }, 1, 0 },
    { 0x2E, (uint8_t[]) { 0x00 }, 1, 0 },
    { 0x2F, (uint8_t[]) { 0x00 }, 1, 0 },
    { 0x30, (uint8_t[]) { 0x1F }, 1, 0 },
    { 0x31, (uint8_t[]) { 0x1F }, 1, 0 },
    { 0x32, (uint8_t[]) { 0x1E }, 1, 0 },
    { 0x33, (uint8_t[]) { 0x1E }, 1, 0 },
    { 0x34, (uint8_t[]) { 0x1F }, 1, 0 },
    { 0x35, (uint8_t[]) { 0x17 }, 1, 0 },
    { 0x36, (uint8_t[]) { 0x17 }, 1, 0 },
    { 0x37, (uint8_t[]) { 0x37 }, 1, 0 },
    { 0x38, (uint8_t[]) { 0x37 }, 1, 0 },
    { 0x39, (uint8_t[]) { 0x08 }, 1, 0 },
    { 0x3A, (uint8_t[]) { 0x08 }, 1, 0 },
    { 0x3B, (uint8_t[]) { 0x0A }, 1, 0 },
    { 0x3C, (uint8_t[]) { 0x0A }, 1, 0 },
    { 0x3D, (uint8_t[]) { 0x04 }, 1, 0 },
    { 0x3E, (uint8_t[]) { 0x04 }, 1, 0 },
    { 0x3F, (uint8_t[]) { 0x06 }, 1, 0 },
    { 0x40, (uint8_t[]) { 0x06 }, 1, 0 },
    { 0x41, (uint8_t[]) { 0x1F }, 1, 0 },

    { 0x42, (uint8_t[]) { 0x02 }, 1, 0 },
    { 0x43, (uint8_t[]) { 0x02 }, 1, 0 },
    { 0x44, (uint8_t[]) { 0x00 }, 1, 0 },
    { 0x45, (uint8_t[]) { 0x00 }, 1, 0 },
    { 0x46, (uint8_t[]) { 0x1F }, 1, 0 },
    { 0x47, (uint8_t[]) { 0x1F }, 1, 0 },
    { 0x48, (uint8_t[]) { 0x1E }, 1, 0 },
    { 0x49, (uint8_t[]) { 0x1E }, 1, 0 },
    { 0x4A, (uint8_t[]) { 0x1F }, 1, 0 },
    { 0x4B, (uint8_t[]) { 0x17 }, 1, 0 },
    { 0x4C, (uint8_t[]) { 0x17 }, 1, 0 },
    { 0x4D, (uint8_t[]) { 0x37 }, 1, 0 },
    { 0x4E, (uint8_t[]) { 0x37 }, 1, 0 },
    { 0x4F, (uint8_t[]) { 0x09 }, 1, 0 },
    { 0x50, (uint8_t[]) { 0x09 }, 1, 0 },
    { 0x51, (uint8_t[]) { 0x0B }, 1, 0 },
    { 0x52, (uint8_t[]) { 0x0B }, 1, 0 },
    { 0x53, (uint8_t[]) { 0x05 }, 1, 0 },
    { 0x54, (uint8_t[]) { 0x05 }, 1, 0 },
    { 0x55, (uint8_t[]) { 0x07 }, 1, 0 },
    { 0x56, (uint8_t[]) { 0x07 }, 1, 0 },
    { 0x57, (uint8_t[]) { 0x1F }, 1, 0 },

    { 0x58, (uint8_t[]) { 0x40 }, 1, 0 },
    { 0x5B, (uint8_t[]) { 0x30 }, 1, 0 },
    { 0x5C, (uint8_t[]) { 0x00 }, 1, 0 },
    { 0x5D, (uint8_t[]) { 0x34 }, 1, 0 },
    { 0x5E, (uint8_t[]) { 0x05 }, 1, 0 },
    { 0x5F, (uint8_t[]) { 0x02 }, 1, 0 },
    { 0x63, (uint8_t[]) { 0x00 }, 1, 0 },
    { 0x64, (uint8_t[]) { 0x6A }, 1, 0 },
    { 0x67, (uint8_t[]) { 0x73 }, 1, 0 },
    { 0x68, (uint8_t[]) { 0x07 }, 1, 0 },
    { 0x69, (uint8_t[]) { 0x08 }, 1, 0 },
    { 0x6A, (uint8_t[]) { 0x6A }, 1, 0 },
    { 0x6B, (uint8_t[]) { 0x08 }, 1, 0 },

    { 0x6C, (uint8_t[]) { 0x00 }, 1, 0 },
    { 0x6D, (uint8_t[]) { 0x00 }, 1, 0 },
    { 0x6E, (uint8_t[]) { 0x00 }, 1, 0 },
    { 0x6F, (uint8_t[]) { 0x88 }, 1, 0 },

    { 0x75, (uint8_t[]) { 0xFF }, 1, 0 },
    { 0x77, (uint8_t[]) { 0xDD }, 1, 0 },
    { 0x78, (uint8_t[]) { 0x2C }, 1, 0 },
    { 0x79, (uint8_t[]) { 0x15 }, 1, 0 },
    { 0x7A, (uint8_t[]) { 0x17 }, 1, 0 },
    { 0x7D, (uint8_t[]) { 0x14 }, 1, 0 },
    { 0x7E, (uint8_t[]) { 0x82 }, 1, 0 },

    { 0xE0, (uint8_t[]) { 0x04 }, 1, 0 },
    { 0x00, (uint8_t[]) { 0x0E }, 1, 0 },
    { 0x02, (uint8_t[]) { 0xB3 }, 1, 0 },
    { 0x09, (uint8_t[]) { 0x61 }, 1, 0 },
    { 0x0E, (uint8_t[]) { 0x48 }, 1, 0 },
    { 0x37, (uint8_t[]) { 0x58 }, 1, 0 },
    { 0x2B, (uint8_t[]) { 0x0F }, 1, 0 },

    { 0xE0, (uint8_t[]) { 0x00 }, 1, 0 },

    { 0xE6, (uint8_t[]) { 0x02 }, 1, 0 },
    { 0xE7, (uint8_t[]) { 0x0C }, 1, 0 },

    { 0x11, (uint8_t[]) { 0x00 }, 1, 120 },

    { 0x29, (uint8_t[]) { 0x00 }, 1, 20 },
};

static const uint8_t i2c_init_seq_default[][2] = { { 0x95, 0x11 }, { 0x95, 0x17 }, { 0x96, 0x00 }, { 0x96, 0xFF } };

const DisplayConfig SCREEN_DEFAULT = { .name              = "10.1-DSI-TOUCH-A",
                                        .hsync_pulse_width = 20,
                                        .hsync_back_porch  = 20,
                                        .hsync_front_porch = 40,
                                        .vsync_pulse_width = 4,
                                        .vsync_back_porch  = 10,
                                        .vsync_front_porch = 30,
                                        .prefer_speed      = 80000000,
                                        .lane_bit_rate     = 1500,
                                        .width             = 800,
                                        .height            = 1280,
                                        .rotation          = 0,
                                        .auto_flush        = true,
                                        .rst_pin           = -1,
                                        .init_cmds         = vendor_specific_init_default,
                                        .init_cmds_size    = sizeof(vendor_specific_init_default) / sizeof(lcd_init_cmd_t),
                                        .i2c_address       = 0x45,
                                        .i2c_sda_pin       = 7,
                                        .i2c_scl_pin       = 8,
                                        .i2c_clock_speed   = 100000,
                                        .i2c_init_seq      = i2c_init_seq_default,
                                        .i2c_init_seq_size = sizeof(i2c_init_seq_default) / (2 * sizeof(uint8_t)) };

int  set_display_backlight(DEV_I2C_Port port, uint8_t brightness);
bool display_init(DEV_I2C_Port port);

inline const DisplayConfig& display_cfg = SCREEN_DEFAULT;
#endif
