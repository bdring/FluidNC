#pragma once

// Raw ESP-IDF esp_lcd_mipi_dsi bring-up for the Waveshare 10.1" DSI panel,
// replacing what Arduino_GFX's Arduino_ESP32DSIPanel/Arduino_DSI_Display
// classes did. Written directly against esp_lcd_mipi_dsi.h/esp_lcd_panel_*
// rather than through that wrapper -- see the project discussion this
// commit follows from: the wrapper's only real value here was this bus/
// panel setup boilerplate, and pulling in the whole multi-platform GFX
// library to get it caused more trouble (a broken, unused SPI-DMA databus
// backend that PlatformIO's chain LDF force-compiled anyway) than writing
// the ~80 lines ourselves.
#include <cstdint>
#include "displays_config.h"

// Powers up the DSI PHY LDO, brings up the DSI bus/DBI control channel/DPI
// panel, sends the panel's vendor init command sequence, and returns the
// panel's own DMA framebuffer (owned by the panel driver, not us).
// Returns nullptr on failure.
uint16_t* dsi_panel_init(const DisplayConfig& cfg);
