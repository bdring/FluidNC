// Copyright (c) 2026 Mitch Bradley
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

#include "Config.h"
#if MAX_N_ETH

#    include "EthPhy.h"
#    include "MachineConfig.h"
#    include "Assertion.h"

#    include <ETH.h>

namespace Machine {
    const EnumItem EthPhy::phyTypes[] = {
        { EthPhy::W5500, "w5500" },
        { EthPhy::KSZ8851, "ksz8851" },
        { EthPhy::DM9051, "dm9051" },
        { EthPhy::IP101, "ip101" },
        EnumItem(EthPhy::W5500),
    };

    static eth_phy_type_t arduinoPhyType(uint32_t phy_type) {
        switch (phy_type) {
            case EthPhy::KSZ8851:
                return ETH_PHY_KSZ8851;
            case EthPhy::DM9051:
                return ETH_PHY_DM9051;
#if CONFIG_ETH_USE_ESP32_EMAC
            case EthPhy::IP101:
                return ETH_PHY_TLK110;  // ETH_PHY_IP101 is #define'd to this in ETH.h
#endif
            case EthPhy::W5500:
            default:
                return ETH_PHY_W5500;
        }
    }

    void EthPhy::validate() {
        if (isRmii(_phy_type)) {
            Assert(_mdc.defined(), "Ethernet mdc_pin must be configured");
            Assert(_mdio.defined(), "Ethernet mdio_pin must be configured");
            // Not strictly required by ETH.begin()'s RMII overload (it accepts
            // power == -1 and just skips managing that pin), but every RMII
            // board we support so far wires a real PHY reset line, and skipping
            // it tends to leave the PHY in an unreliable state, so require it.
            Assert(_rst.defined(), "Ethernet rst_pin must be configured for phy_type: ip101");
            return;
        }
        // config->_spi->defined() cannot be checked here: SPIBus::defined()
        // only becomes true once SPIBus::init() actually runs the hardware
        // init, which happens later in the startup sequence than validate().
        // That check belongs in init(), same as SDCard does it.
        Assert(_cs.defined(), "Ethernet cs_pin must be configured");
    }

    void EthPhy::afterParse() {}

    // RMII-attached PHYs (the ESP32's own on-chip EMAC) go through a
    // completely different ETH.begin() overload than the SPI-attached ones:
    // no SPI bus/cs/int at all, and the RMII data bus pins (TXD0/1, RXD0/1,
    // CRS_DV, TX_EN, REF_CLK) aren't parameters -- Arduino-ESP32 bakes them
    // in per-target via its ETH_RMII_* defaults (see ETH.h), which happen to
    // already match the Waveshare ESP32-P4-ETH's wiring on ESP32-P4. Only
    // MDC/MDIO/reset are actually configurable here.
    //
    // Guarded by CONFIG_ETH_USE_ESP32_EMAC (only classic ESP32 and ESP32-P4
    // have an on-chip EMAC at all -- e.g. S3 doesn't -- and the types/enum
    // values this touches, like EMAC_CLK_EXT_IN and ETH_PHY_TLK110, don't
    // exist in ETH.h's API surface on chips without it) so this stays
    // buildable on every chip even though phy_type: ip101 will only ever be
    // reachable on ones that actually have the hardware for it.
#if CONFIG_ETH_USE_ESP32_EMAC
    static bool initRmii(const EthPhy& phy) {
        log_info("Ethernet PHY " << EthPhy::phyTypes[phy._phy_type].name << " mdc_pin:" << phy._mdc.name()
                                 << " mdio_pin:" << phy._mdio.name() << " rst_pin:" << phy._rst.name());

        Pin&   mdcPin  = const_cast<Pin&>(phy._mdc);
        Pin&   mdioPin = const_cast<Pin&>(phy._mdio);
        Pin&   rstPin  = const_cast<Pin&>(phy._rst);
        mdcPin.setAttr(Pin::Attr::Output);
        mdioPin.setAttr(Pin::Attr::Output);
        rstPin.setAttr(Pin::Attr::Output);
        pinnum_t mdc  = mdcPin.getNative(Pin::Capabilities::Output | Pin::Capabilities::Native);
        pinnum_t mdio = mdioPin.getNative(Pin::Capabilities::Output | Pin::Capabilities::Native);
        pinnum_t rst  = rstPin.getNative(Pin::Capabilities::Output | Pin::Capabilities::Native);

        // ESP32-P4's on-chip EMAC's RMII REF_CLK pin is an input here (this
        // board's PHY generates 50MHz from its own crystal and drives it into
        // the MAC), matching CONFIG_IDF_TARGET_ESP32P4's own EMAC_CLK_EXT_IN
        // default in esp_eth_mac_esp.h -- there's no "internal" alternative to
        // choose between on P4 the way there is on classic ESP32 (which can
        // optionally source the clock itself), so this isn't a config choice.
        return ETH.begin(
            arduinoPhyType(phy._phy_type), ESP_ETH_PHY_ADDR_AUTO, int(mdc), int(mdio), int(rst), EMAC_CLK_EXT_IN);
    }
#endif  // CONFIG_ETH_USE_ESP32_EMAC

    bool EthPhy::init() {
        if (isRmii(_phy_type)) {
#if CONFIG_ETH_USE_ESP32_EMAC
            if (!_mdc.defined() || !_mdio.defined() || !_rst.defined()) {
                log_debug("Ethernet not configured (mdc_pin/mdio_pin/rst_pin required for phy_type: ip101)");
                return false;
            }
            if (!initRmii(*this)) {
                log_error("Ethernet PHY init failed");
                return false;
            }
            config_ok = true;
            return true;
#else
            log_error("Ethernet phy_type: ip101 (RMII) is not supported on this chip -- it has no on-chip EMAC");
            return false;
#endif
        }

        if (!_cs.defined()) {
            log_debug("Ethernet not configured (no cs_pin)");
            return false;
        }
        if (!config->_spi->defined()) {
            log_error("Ethernet needs SPI defined");
            return false;
        }

        log_info("Ethernet PHY " << phyTypes[_phy_type].name << " cs_pin:" << _cs.name() << " int_pin:" << _int.name()
                                 << " rst_pin:" << _rst.name());

        _cs.setAttr(Pin::Attr::Output);
        pinnum_t csPin = _cs.getNative(Pin::Capabilities::Output | Pin::Capabilities::Native);

        int intPin = -1;
        if (_int.defined()) {
            _int.setAttr(Pin::Attr::Input);
            intPin = _int.getNative(Pin::Capabilities::Input | Pin::Capabilities::Native);
        }

        int rstPin = -1;
        if (_rst.defined()) {
            _rst.setAttr(Pin::Attr::Output);
            rstPin = _rst.getNative(Pin::Capabilities::Output | Pin::Capabilities::Native);
        }

        // config->_spi holds Pin objects for the shared SPI bus (sck/mosi/miso).
        // ETH.begin()'s SPI-Ethernet overload takes raw pin numbers and manages
        // its own ESP-IDF spi_master device on the host we give it; it does not
        // require config->_spi->init() to have been called first. We reuse the
        // same physical bus pins that SDCard and other SPI peripherals use, on
        // a separate SPI host (FSPI/SPI2) so it doesn't fight over the bus with
        // whatever host FluidNC's own spi_init_bus() uses for those.
        pinnum_t sckPin  = config->_spi->_sck.getNative(Pin::Capabilities::Output | Pin::Capabilities::Native);
        pinnum_t mosiPin = config->_spi->_mosi.getNative(Pin::Capabilities::Output | Pin::Capabilities::Native);
        pinnum_t misoPin = config->_spi->_miso.getNative(Pin::Capabilities::Input | Pin::Capabilities::Native);

        bool ok = ETH.begin(arduinoPhyType(_phy_type),
                            _phy_addr,
                            int(csPin),
                            intPin,
                            rstPin,
                            SPI2_HOST,
                            int(sckPin),
                            int(misoPin),
                            int(mosiPin),
                            uint8_t(_frequency_hz / 1000000));
        if (!ok) {
            log_error("Ethernet PHY init failed");
            return false;
        }
        config_ok = true;
        return true;
    }
}
#endif
