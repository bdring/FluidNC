// Copyright (c) 2026 Mitch Bradley
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

// Settings and types shared between the WiFi and Ethernet network modules
// (WifiConfig.cpp and EthConfig.cpp).  This module must init() before either
// of those, so it is registered at a lower init_priority.

#pragma once

#include "Config.h"
#include "Settings.h"
#include <string>

namespace WebUI {
    // Selects which network module actually brings up an interface.
    // Both WifiConfig and EthConfig check this before starting their
    // respective hardware, so only one of them is ever active at a time.
    enum NetworkType {
        NetworkTypeWiFi     = 0,
        NetworkTypeEthernet = 1,
    };

    extern EnumSetting* _network_type;

    // The selected interface.  Valid from settings_init() on, including
    // during config load, before the $network/type setting object exists:
    // board pin reservations (esp32/esp32p4/GPIOCapabilities.cpp) depend on
    // it.  Weak for the same reason as networkReady() below.
    NetworkType networkType() __attribute__((weak));

    // True if the currently-selected network interface ($network/type) is
    // turned on, regardless of link/IP state. Services like TelnetServer
    // and WebUIServer should gate startup on this instead of checking
    // WiFi.getMode() directly, so they work unmodified regardless of
    // whether WiFi or Ethernet is the active interface.
    bool networkEnabled();

    // True if the currently-selected interface currently has a usable IP
    // address / active connection. For logic that cares about live
    // connectivity, not just "the interface is configured on."
    bool networkConnected();

    // True if the selected interface is up as a client on a real network:
    // WiFi in STA mode, or Ethernet selected with the PHY initialized.  Does
    // not require an IP yet - mDNS and OTA bind to the interface and pick the
    // address up when it arrives.  For mDNS and OTA, which must not start on
    // an AP-only WiFi.  Weak because esp32/Mdns.cpp and esp32/OTA.cpp are also
    // built into noradio variants, where this file is absent; callers must
    // check the function address before calling it.
    bool networkReady() __attribute__((weak));

    // Ethernet IP address as a string (EthConfig.cpp).
    std::string ethIp();

    // Hostname is meaningful regardless of which interface is active, so
    // it is shared rather than duplicated as e.g. Ethernet/Hostname.
    class HostnameSetting : public StringSetting {
    public:
        HostnameSetting(const char* description, const char* grblName, const char* name, const char* defVal);
        Error setStringValue(std::string_view s) override;
    };
    extern HostnameSetting* _hostname;

#if MAX_N_ETH
    // Defined in EthConfig.cpp. Declared here (rather than only defined
    // there) so webServerIp() in WifiConfig.cpp can use it -- the ESP800/
    // WebSocketIP and ESP111/System-IP responses are handled by whichever
    // of WifiConfig/EthConfig actually got compiled in for the "wifi"-
    // shaped WebUI build (see the header comment on EthConfig.cpp), and
    // need to report the *active* interface's IP regardless of which one
    // that is.
    std::string ethIp();
#endif

    // Safe accessor for _hostname->get(): falls back to the same literal
    // default HostnameSetting itself would use ("fluidnc") if
    // NetSettingsModule::init() hasn't run yet. In principle it always has
    // by the time WifiConfig/EthConfig use this (see the init_priority
    // ordering comment above), but that ordering was observed not to hold
    // on an ESP32-P4 build -- StartEth() dereferenced a still-null
    // _hostname and crashed. Root cause (why init_priority-based ordering
    // didn't hold there) is still open; this makes the dependency
    // non-fatal regardless of it.
    const char* hostname();
}
