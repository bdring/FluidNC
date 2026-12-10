#include "Pins/GPIOPinDetail.h"
#include "WebUI/NetSettings.h"  // networkType(), weak
#include "Driver/lcd_panel.h"    // lcd_panel_enabled(), weak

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
// On top of that generic table, the Waveshare ESP32-P4 boards fix some GPIOs
// to on-board peripherals whose pins are not configurable (unlike
// ethernet/mdc_pin, mdio_pin and rst_pin, which a config file can point
// anywhere):
//  - The TF slot on SDMMC slot 0 (see esp32/esp32p4/sdmmc.cpp), on both the
//    ESP32-P4-ETH and the ESP32-P4-WIFI6.
//  - ESP32-P4-ETH: the IP101GR RMII PHY's data/clock lines, fixed by the
//    Arduino core's esp32p4 variant (ETH_RMII_* in pins_arduino.h).
//  - ESP32-P4-WIFI6: the SDIO link to the ESP32-C6 WiFi co-processor and
//    its reset line, ESP-Hosted's defaults in the prebuilt Arduino core.
//  - With $LCD/Enable ON: the 10.1" DSI panel's touch/backlight I2C bus
//    and the ES8311 audio codec's I2S and amplifier-enable lines.
// One build serves both boards, so $network/type picks the network set:
// Ethernet reserves the RMII pins, WiFi the C6 pins.  Builds without
// networking (no WebUI::networkType) reserve neither.
// Set to 0 to fall back to the fully generic, board-agnostic table.
#define RESERVE_WAVESHARE_P4_PINS 1

namespace Pins {
#if RESERVE_WAVESHARE_P4_PINS
    static bool reservedForBoard(pinnum_t index) {
        switch (index) {
            case 39:  // SDMMC D0
            case 40:  // SDMMC D1
            case 41:  // SDMMC D2
            case 42:  // SDMMC D3
            case 43:  // SDMMC CLK
            case 44:  // SDMMC CMD
            case 45:  // SDMMC VDD_EN (P-FET power gate)
                return true;
            default:
                break;
        }
        if (lcd_panel_enabled && lcd_panel_enabled()) {
            switch (index) {
                case 7:   // Panel I2C SDA
                case 8:   // Panel I2C SCL
                case 9:   // ES8311 I2S DOUT
                case 10:  // ES8311 I2S WS
                case 12:  // ES8311 I2S BCLK
                case 13:  // ES8311 I2S MCLK
                case 53:  // Audio amplifier enable
                    return true;
                default:
                    break;
            }
        }
        if (!WebUI::networkType) {
            return false;
        }
        if (WebUI::networkType() == WebUI::NetworkTypeEthernet) {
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
                case 49:  // RMII TX_EN
                case 50:  // RMII CLK
                    return true;
                default:
                    return false;
            }
        }
        switch (index) {
            case 14:  // C6 SDIO D0
            case 15:  // C6 SDIO D1
            case 16:  // C6 SDIO D2
            case 17:  // C6 SDIO D3
            case 18:  // C6 SDIO CLK
            case 19:  // C6 SDIO CMD
            case 54:  // C6 reset (CHIP_PU)
                return true;
            default:
                return false;
        }
    }
#endif

    PinCapabilities GPIOPinDetail::GetDefaultCapabilities(pinnum_t index) {
#if RESERVE_WAVESHARE_P4_PINS
        if (reservedForBoard(index)) {
            return PinCapabilities::Reserved;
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
