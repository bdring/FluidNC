// Copyright (c) 2026 Mitch Bradley
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

#pragma once

#include "Configuration/Configurable.h"
#include "EnumItem.h"
#include "Pin.h"

#include <cstdint>

namespace Machine {
    // Ethernet PHY types. Two different wiring/API shapes are supported:
    //
    // SPI-attached (W5500/KSZ8851/DM9051): share the same SPI-bus-plus-CS
    // wiring and ETH.begin() call shape with a different eth_phy_type_t,
    // via cs_pin/int_pin/frequency_hz below and the machine's shared spi:
    // section. W5500 is the one actually tested.
    //
    // RMII-attached (IP101 so far; LAN8720/RTL8201/JL1101/KSZ8041/... use
    // the same shape and could be added the same way): the ESP32's own
    // on-chip EMAC talks to the PHY over MDC/MDIO (management) plus a
    // dedicated RMII data bus (TXD0/1, RXD0/1, CRS_DV, TX_EN, REF_CLK).
    // Only MDC/MDIO/rst_pin are configurable here, via mdc_pin/mdio_pin/
    // rst_pin -- the RMII data bus pins are fixed by the SoC+framework (on
    // ESP32-P4, Arduino-ESP32's ETH_RMII_* defaults), not something
    // config.yaml can vary, so there's nothing to expose for them.
    // cs_pin/int_pin/frequency_hz are meaningless for this type and
    // ignored.
    class EthPhy : public Configuration::Configurable {
    public:
        EthPhy() = default;

        // Chip select pin for the SPI-attached Ethernet controller.
        // The SPI bus itself (sck/mosi/miso) is the machine's shared
        // config->_spi, same as SDCard. Unused for RMII-attached PHYs.
        Pin _cs;

        // Optional. If not defined, ETH.begin() polls instead of using
        // the interrupt pin. Unused for RMII-attached PHYs.
        Pin _int;

        // Optional hardware reset pin (SPI-attached PHYs), or the PHY
        // reset/power pin Arduino-ESP32's RMII ETH.begin() overload calls
        // "power" (RMII-attached PHYs).
        Pin _rst;

        // Management bus pins, RMII-attached PHYs only.
        Pin _mdc;
        Pin _mdio;

        // W5500 is 0; keep numeric values stable since they may end up in
        // saved config round-trips via the enum machinery.
        enum PhyType {
            W5500    = 0,
            KSZ8851  = 1,
            DM9051   = 2,
            IP101    = 3,
        };
        static const EnumItem phyTypes[];

        static bool isRmii(uint32_t phy_type) { return phy_type == IP101; }

        uint32_t _phy_type = W5500;

        uint32_t _phy_addr = 1;

        // Matches SDCard's _frequency_hz naming/units (Hz, not MHz).
        // SPI-attached PHYs only.
        uint32_t _frequency_hz = 20000000;

        bool config_ok = false;

        void group(Configuration::HandlerBase& handler) override {
            // @config cs_pin
            // @default NO_PIN
            // @pin_attributes output
            // SPI chip-select pin for the Ethernet controller. The SPI bus itself
            // (sck/mosi/miso) is the machine's shared spi: section, same as SDCard.
            // Ignored for RMII-attached PHYs (phy_type: ip101).
            handler.item("cs_pin", _cs);

            // @config int_pin
            // @default NO_PIN
            // @pin_attributes input
            // Optional interrupt pin. If not defined, the PHY is polled instead.
            // Ignored for RMII-attached PHYs (phy_type: ip101).
            handler.item("int_pin", _int);

            // @config rst_pin
            // @default NO_PIN
            // @pin_attributes output
            // Optional hardware reset pin (SPI-attached PHYs), or the PHY's
            // reset/power pin (RMII-attached PHYs -- required there, not optional).
            handler.item("rst_pin", _rst);

            // @config mdc_pin
            // @default NO_PIN
            // RMII management bus clock pin. Required for RMII-attached PHYs
            // (phy_type: ip101); unused for SPI-attached ones.
            handler.item("mdc_pin", _mdc);

            // @config mdio_pin
            // @default NO_PIN
            // RMII management bus data pin. Required for RMII-attached PHYs
            // (phy_type: ip101); unused for SPI-attached ones.
            handler.item("mdio_pin", _mdio);

            // @config phy_type
            // @default W5500
            // Which Ethernet PHY chip is present. W5500 is the only SPI-attached one
            // actually tested; KSZ8851/DM9051 use the same SPI+CS wiring and ETH.begin()
            // call shape with a different chip-type constant, so they're offered too.
            // ip101 is RMII-attached (the ESP32's own on-chip EMAC, e.g. on
            // ESP32-P4) -- see mdc_pin/mdio_pin/rst_pin above.
            handler.item("phy_type", _phy_type, phyTypes);

            // @config phy_addr
            // @default 1
            // SPI/management address of the PHY chip. Ignored for RMII-attached
            // PHYs (phy_type: ip101), which always auto-detect their MDIO address
            // instead -- see the comment on EthPhy::init()'s RMII branch.
            handler.item("phy_addr", _phy_addr, 0, 31);

            // @config frequency_hz
            // @default 20000000
            // SPI clock speed used to talk to the Ethernet controller.
            // SPI-attached PHYs only.
            handler.item("frequency_hz", _frequency_hz, 1000000, 80000000);
        }

        void validate() override;
        void afterParse() override;

        // Brings up the PHY via ETH.begin(). Returns true on success.
        bool init();

        ~EthPhy() = default;
    };
}
