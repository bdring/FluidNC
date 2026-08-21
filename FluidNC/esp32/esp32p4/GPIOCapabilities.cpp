#include "Pins/GPIOPinDetail.h"

// Generic ESP32-P4 capabilities, based on soc_caps.h/adc_channel.h for
// chip_variant esp32p4_es:
//  - All 55 GPIOs (0-54) are full input+output, matrix-routable for
//    PWM/UART/ISR -- unlike the original ESP32, there's no input-only
//    subset here.
//  - Unlike S2/S3, flash and PSRAM use dedicated SPI0/SPI1 pins outside
//    the GPIO matrix entirely (SOC_MEMSPI_FLASH_PSRAM_INDEPENDENT), so
//    there's no fixed GPIO range to exclude for them the way S3 excludes
//    22-34 for octal PSRAM.
//  - No DAC peripheral on this chip at all (unlike the original ESP32).
//  - ADC1 is GPIO16-23 (8 channels), ADC2 is GPIO49-54 (6 channels).
//
// On top of that generic table, the Waveshare ESP32-P4-ETH board fixes a
// handful of GPIOs to two on-board peripherals whose pin assignments are
// NOT user-configurable (unlike ethernet/mdc_pin, mdio_pin, and rst_pin,
// which stay open here since a config file can point them anywhere):
//  - The native SDMMC slot (see esp32/esp32p4/sdmmc.cpp).
//  - The IP101GR RMII PHY's data/clock lines, fixed by the Arduino core's
//    esp32p4 variant pins_arduino.h (ETH_RMII_* macros) -- always in use
//    whenever ethernet/ is configured with phy_type: ip101, regardless of
//    config content.
// Set to 0 to fall back to the fully generic, board-agnostic table.
#define RESERVE_WAVESHARE_P4_ETH_PINS 1

namespace Pins {
    PinCapabilities GPIOPinDetail::GetDefaultCapabilities(pinnum_t index) {
#if RESERVE_WAVESHARE_P4_ETH_PINS
        switch (index) {
            case 28:  // RMII CRS_DV
            case 29:  // RMII RX0
            case 30:  // RMII RX1_EN
            case 34:  // RMII TX0
            // RMII TX1. Also the SPI-boot-mode strapping pin (weak pull-up
            // = SPI Boot, the normal/default mode; externally driven low
            // during the ~3ms post-CHIP_PU hold window instead selects
            // Joint Download Boot). Per the ESP32-P4 datasheet (Table 2-8/
            // 3-1/3-3), confirmed working reliably on this board as wired,
            // but if boot-mode ever looks flaky, this pin sharing RMII
            // TXD1 duty with a chip strap is the documented reason why.
            case 35:
            case 39:  // SDMMC D0
            case 40:  // SDMMC D1
            case 41:  // SDMMC D2
            case 42:  // SDMMC D3
            case 43:  // SDMMC CLK
            case 44:  // SDMMC CMD
            case 45:  // SDMMC VDD_EN (P-FET power gate)
            case 49:  // RMII TX_EN
            case 50:  // RMII CLK
                return PinCapabilities::Reserved;
            default:
                break;
        }
#endif
        if (index < MAX_N_GPIO) {
            bool hasAdc = (index >= 16 && index <= 23) || (index >= 49 && index <= 54);
            return PinCapabilities::Native | PinCapabilities::Input | PinCapabilities::Output | PinCapabilities::PullUp |
                   PinCapabilities::PullDown | PinCapabilities::PWM | PinCapabilities::ISR | PinCapabilities::UART |
                   (hasAdc ? PinCapabilities::ADC : PinCapabilities::None);
        } else {
            return PinCapabilities::None;
        }
    }
}
