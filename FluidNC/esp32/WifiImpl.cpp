#include "../src/WebUI/WifiImpl.h"

#if defined(ESP32) && __has_include(<esp_wifi.h>) && __has_include(<esp_ota_ops.h>) && __has_include(<esp_idf_version.h>)

#    include "../src/Settings.h"
#    include "../src/JSONEncoder.h"
#    include "../src/Channel.h"
#    include "../src/Logging.h"
#    include "Driver/Console.h"
#    include "../src/Main.h"

#    include <WiFi.h>
#    include <esp_wifi.h>
#    include <esp_ota_ops.h>
#    include <esp_idf_version.h>
#    include <cstring>
#    ifdef CONFIG_ESP_WIFI_REMOTE_ENABLED
#        include <esp32-hal-hosted.h>
#        include <memory>
#        include "../src/FileStream.h"
#        include "Driver/watchdog.h"  // feed_watchdog(), WatchdogSuspend
#    endif

#    if ESP_IDF_VERSION_MAJOR >= 5
#        include <esp_wifi.h>
#        include "esp_wifi_ap_get_sta_list.h"

#        define tcpip_adapter_sta_list_t wifi_sta_list_t
#        define tcpip_adapter_get_sta_list(station, list) esp_wifi_ap_get_sta_list(list)
#        define SYSTEM_EVENT_STA_GOT_IP IP_EVENT_STA_GOT_IP
#        define WIFI_EVENT_STA_DISCONNECTED WIFI_EVENT_STA_DISCONNECTED
#        define WIFI_EVENT_STA_START WIFI_EVENT_STA_START
#        define WIFI_EVENT_STA_STOP WIFI_EVENT_STA_STOP
#        define WIFI_EVENT_STA_CONNECTED WIFI_EVENT_STA_CONNECTED
#        define GetIPAddr(x) "0.0.0.0"
#    else
#        define GetIPAddr(x) IP_string(IPAddress(x.ip.addr))
#    endif

namespace WebUI {
    static const enum_opt_t esp32PsModeOptions = {
        { "None", WIFI_PS_NONE },
        { "Min", WIFI_PS_MIN_MODEM },
        { "Max", WIFI_PS_MAX_MODEM },
    };

    static const enum_opt_t esp32StaSecurityOptions = {
        { "OPEN", WIFI_AUTH_OPEN },
        { "WEP", WIFI_AUTH_WEP },
        { "WPA-PSK", WIFI_AUTH_WPA_PSK },
        { "WPA2-PSK", WIFI_AUTH_WPA2_PSK },
        { "WPA-WPA2-PSK", WIFI_AUTH_WPA_WPA2_PSK },
        { "WPA2-ENTERPRISE", WIFI_AUTH_WPA2_ENTERPRISE },
        { "WPA3-PSK", WIFI_AUTH_WPA3_PSK },
        { "WPA2-WPA3-PSK", WIFI_AUTH_WPA2_WPA3_PSK },
        { "WAPI-PSK", WIFI_AUTH_WAPI_PSK },
        { "WPA3-ENT-192", WIFI_AUTH_WPA3_ENT_192 },
    };

    static const char* mac2str(uint8_t mac[8]) {
        static char macstr[18];
        if (0 > snprintf(macstr, 18, "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5])) {
            strcpy(macstr, "00:00:00:00:00:00");
        }
        return macstr;
    }

    static void wifiEventHandler(WiFiEvent_t event) {
        static bool disconnect_seen = false;
        switch (event) {
            case SYSTEM_EVENT_STA_GOT_IP:
                log_info_to(Console, "Got IP: " << IP_string(WiFi.localIP()));
                break;
            case WIFI_EVENT_STA_DISCONNECTED:
                if (!disconnect_seen) {
                    log_info_to(Console, "WiFi Disconnected");
                    disconnect_seen = true;
                }
                break;
            case WIFI_EVENT_STA_START:
                break;
            case WIFI_EVENT_STA_STOP:
                break;
            case WIFI_EVENT_STA_CONNECTED:
                disconnect_seen = false;
                log_info_to(Console, "WiFi STA Connected");
                break;
            case ARDUINO_EVENT_WIFI_SCAN_DONE:
                // Fired by every WiFi.scanNetworks() (e.g. ESP410 AP scan); nothing to do.
                break;
            default:
                log_debug_to(Console, "WiFi event: " << (int)event);
                break;
        }
    }

    // On chips without a WiFi radio (ESP32-P4), WiFi runs on a co-processor
    // over ESP-Hosted, which WiFi.mode() starts.  Report it once, so a
    // co-processor with no or mismatched firmware is visible at boot.
    static void logWifiCoprocessor() {
#    ifdef CONFIG_ESP_WIFI_REMOTE_ENABLED
        static bool logged = false;
        if (logged) {
            return;
        }
        logged = true;
        if (!hostedIsInitialized()) {
            log_error("WiFi co-processor not responding");
            return;
        }
        uint32_t hmaj, hmin, hpat, smaj, smin, spat;
        hostedGetHostVersion(&hmaj, &hmin, &hpat);
        hostedGetSlaveVersion(&smaj, &smin, &spat);
        log_info("WiFi co-processor " << hostedGetSlaveTargetName() << " fw " << smaj << "." << smin << "." << spat << ", host " << hmaj
                                      << "." << hmin << "." << hpat);
#    endif
    }

    class Esp32WifiImpl : public WifiImpl {
    public:
        const enum_opt_t* staSecurityOptions() const override { return &esp32StaSecurityOptions; }
        int               staSecurityDefault() const override { return WIFI_AUTH_WPA2_PSK; }

        bool              supportsPsMode() const override { return true; }
        const enum_opt_t* psModeOptions() const override { return &esp32PsModeOptions; }
        int               psModeDefault() const override { return WIFI_PS_NONE; }

        bool allowRssiRead() const override { return true; }

        void addWifiStatsPrefix(JSONencoder& j) const override {
            j.id_value_object("Sleep mode", WiFi.getSleep() ? "Modem" : "None");

            size_t flashsize = 0;
            if (esp_ota_get_running_partition()) {
                const esp_partition_t* partition = esp_ota_get_next_update_partition(NULL);
                if (partition) {
                    flashsize = partition->size;
                }
            }
            j.id_value_object("Available Size for update", formatBytes(flashsize));
        }

        void addStaPhyModeJson(JSONencoder& j) const override {
            uint8_t PhyMode;
            esp_wifi_get_protocol(WIFI_IF_STA, &PhyMode);
            const char* modeName;
            switch (PhyMode) {
                case WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N:
                    modeName = "11n";
                    break;
                case WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G:
                    modeName = "11g";
                    break;
                case WIFI_PROTOCOL_11B:
                    modeName = "11b";
                    break;
                default:
                    modeName = "???";
            }

            j.id_value_object("Phy Mode", modeName);
        }

        void addApDetailsJson(JSONencoder& j) const override {
            wifi_config_t  conf;
            wifi_country_t country;
            esp_wifi_get_config(WIFI_IF_AP, &conf);
            esp_wifi_get_country(&country);
            j.id_value_object("SSID", (const char*)conf.ap.ssid);
            j.id_value_object("Visible", (conf.ap.ssid_hidden == 0 ? "Yes" : "No"));
            j.id_value_object("Radio country set",
                              std::string("") + country.cc[0] + country.cc[1] + " (channels " + std::to_string(country.schan) + "-" +
                                  std::to_string((country.schan + country.nchan - 1)) + ", max power " +
                                  std::to_string(country.max_tx_power) + "dBm)");
            const char* mode;
            switch (conf.ap.authmode) {
                case WIFI_AUTH_OPEN:
                    mode = "None";
                    break;
                case WIFI_AUTH_WEP:
                    mode = "WEP";
                    break;
                case WIFI_AUTH_WPA_PSK:
                    mode = "WPA-PSK";
                    break;
                case WIFI_AUTH_WPA2_PSK:
                    mode = "WPA2-PSK";
                    break;
                case WIFI_AUTH_WPA_WPA2_PSK:
                    mode = "WPA-WPA2-PSK";
                    break;
                default:
                    mode = "WPA/WPA2";
            }

            j.id_value_object("Authentication", mode);
            j.id_value_object("Max Connections", conf.ap.max_connection);

#    if defined(IDFBUILD)
            wifi_sta_list_t          station;
            tcpip_adapter_sta_list_t tcpip_sta_list;
            esp_wifi_ap_get_sta_list(&station);
            tcpip_adapter_get_sta_list(&station, &tcpip_sta_list);
            j.id_value_object("Connected channels", station.num);

            for (int i = 0; i < station.num; i++) {
                j.id_value_object("", std::string("") + mac2str(tcpip_sta_list.sta[i].mac) + " " + GetIPAddr(tcpip_sta_list.sta[i]));
            }
#    else
            wifi_sta_list_t station;
            size_t          num_stations = 0;
#        if ESP_IDF_VERSION_MAJOR < 5
            esp_netif_sta_list_t netif_sta_list;
            esp_wifi_ap_get_sta_list(&station);
            esp_netif_get_sta_list(&station, &netif_sta_list);
            num_stations = station.num;

#        else
            wifi_sta_mac_ip_list_t netif_sta_list;
            if (esp_wifi_ap_get_sta_list(&station) == ESP_OK) {
                if (esp_wifi_ap_get_sta_list_with_ip(&station, &netif_sta_list) == ESP_OK) {
                    num_stations = netif_sta_list.num;
                }
            }
#        endif
            j.id_value_object("Connected channels", num_stations);

            for (size_t i = 0; i < num_stations; i++) {
                j.id_value_object(
                    "", std::string("") + mac2str(netif_sta_list.sta[i].mac) + " " + IP_string(IPAddress(netif_sta_list.sta[i].ip.addr)));
            }
#    endif
        }

        void addStatusPrefix(Channel& out) const override {
            log_stream(out, "Sleep mode: " << (WiFi.getSleep() ? "Modem" : "None"));
            size_t flashsize = 0;
            if (esp_ota_get_running_partition()) {
                const esp_partition_t* partition = esp_ota_get_next_update_partition(NULL);
                if (partition) {
                    flashsize = partition->size;
                }
            }
            log_stream(out, "Available Size for update: " << formatBytes(flashsize));
        }

        void addStaPhyModeStatus(Channel& out) const override {
            uint8_t PhyMode;
            esp_wifi_get_protocol(WIFI_IF_STA, &PhyMode);
            const char* phyModeName;
            switch (PhyMode) {
                case WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N:
                    phyModeName = "11n";
                    break;
                case WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G:
                    phyModeName = "11g";
                    break;
                case WIFI_PROTOCOL_11B:
                    phyModeName = "11b";
                    break;
                default:
                    phyModeName = "???";
            }
            log_stream(out, "Phy Mode: " << phyModeName);
        }

        void addApDetailsStatus(Channel& out) const override {
            wifi_config_t  conf;
            wifi_country_t country;
            esp_wifi_get_config(WIFI_IF_AP, &conf);
            esp_wifi_get_country(&country);
            log_stream(out, "SSID: " << (const char*)conf.ap.ssid);
            log_stream(out, "Visible: " << (conf.ap.ssid_hidden == 0 ? "Yes" : "No"));
            log_stream(out,
                       "Radio country set: " << country.cc[0] << country.cc[1] << " (channels " << country.schan << "-"
                                             << (country.schan + country.nchan - 1) << ", max power " << country.max_tx_power << "dBm)");

            const char* mode;
            switch (conf.ap.authmode) {
                case WIFI_AUTH_OPEN:
                    mode = "None";
                    break;
                case WIFI_AUTH_WEP:
                    mode = "WEP";
                    break;
                case WIFI_AUTH_WPA_PSK:
                    mode = "WPA-PSK";
                    break;
                case WIFI_AUTH_WPA2_PSK:
                    mode = "WPA2-PSK";
                    break;
                case WIFI_AUTH_WPA_WPA2_PSK:
                    mode = "WPA-WPA2-PSK";
                    break;
                default:
                    mode = "WPA/WPA2";
            }

            log_stream(out, "Authentication: " << mode);
            log_stream(out, "Max Connections: " << conf.ap.max_connection);

#    if defined(IDFBUILD)
            wifi_sta_list_t          station;
            tcpip_adapter_sta_list_t tcpip_sta_list;
            esp_wifi_ap_get_sta_list(&station);
            tcpip_adapter_get_sta_list(&station, &tcpip_sta_list);
            log_stream(out, "Connected channels: " << station.num);

            for (int i = 0; i < station.num; i++) {
                log_stream(out, mac2str(tcpip_sta_list.sta[i].mac) << " " << GetIPAddr(tcpip_sta_list.sta[i]));
            }
#    else
            wifi_sta_list_t station;
            size_t          num_stations = 0;

#        if ESP_IDF_VERSION_MAJOR < 5
            esp_netif_sta_list_t netif_sta_list;
            esp_wifi_ap_get_sta_list(&station);
            esp_netif_get_sta_list(&station, &netif_sta_list);
            num_stations = station.num;
#        else
            wifi_sta_mac_ip_list_t netif_sta_list;
            if (esp_wifi_ap_get_sta_list(&station) == ESP_OK) {
                if (esp_wifi_ap_get_sta_list_with_ip(&station, &netif_sta_list) == ESP_OK) {
                    num_stations = netif_sta_list.num;
                }
            }
#        endif

            log_stream(out, "Connected channels: " << num_stations);

            for (size_t i = 0; i < num_stations; i++) {
                log_stream(out, mac2str(netif_sta_list.sta[i].mac) << " " << IP_string(IPAddress(netif_sta_list.sta[i].ip.addr)));
            }
#    endif
        }

#    ifdef CONFIG_ESP_WIFI_REMOTE_ENABLED
        bool hasCoprocessor() const override { return true; }

        // Send a co-processor firmware image from a file to the co-processor
        // over the SDIO link, as Arduino's ESP_HostedOTA does after its
        // download.  The controller does not download the image itself: an
        // HTTPS session needs more internal RAM than is free with WiFi up.
        // The co-processor runs the new image after it is reset, i.e. when
        // FluidNC restarts.
        Error updateCoprocessor(const char* path, Channel& out) override {
            if (!hostedIsInitialized()) {
                log_error_to(out, "WiFi co-processor not responding");
                return Error::UploadFailed;
            }
            if (!path || !*path) {
                bool     stale = hostedHasUpdate();  // also refreshes the co-processor version
                uint32_t hmaj, hmin, hpat, smaj, smin, spat;
                hostedGetHostVersion(&hmaj, &hmin, &hpat);
                hostedGetSlaveVersion(&smaj, &smin, &spat);
                log_info_to(out, "WiFi co-processor fw " << smaj << "." << smin << "." << spat << ", host " << hmaj << "." << hmin << "." << hpat);
                log_info_to(out, (stale ? "Update image: " : "Matching image: ") << hostedGetUpdateURL());
                return Error::Ok;
            }

            std::unique_ptr<FileStream> file;
            try {
                file.reset(new FileStream(path, "r", SDVolume));
            } catch (...) {
                log_error_to(out, "Cannot open " << path);
                return Error::FsFailedOpenFile;
            }
            size_t size = file->size();
            if (size == 0) {
                log_error_to(out, path << " is empty");
                return Error::FsFailedRead;
            }

            if (!hostedBeginUpdate()) {
                log_error_to(out, "Co-processor update begin failed");
                return Error::UploadFailed;
            }
            constexpr size_t           chunk = 2048;
            std::unique_ptr<uint8_t[]> buf(new uint8_t[chunk]);
            int                        last_pct = 0;
            for (size_t done = 0; done < size;) {
                int got = file->read(buf.get(), std::min(chunk, size - done));
                if (got <= 0) {
                    log_error_to(out, "Read failed at " << done);
                    return Error::FsFailedRead;
                }
                if (!hostedWriteUpdate(buf.get(), got)) {
                    log_error_to(out, "Co-processor update write failed at " << done);
                    return Error::UploadFailed;
                }
                done += got;
                feed_watchdog();
                int pct = int((uint64_t(done) * 100) / size);
                if (pct / 25 != last_pct / 25) {
                    log_info_to(out, "Co-processor update " << pct << "%");
                    last_pct = pct;
                }
            }
            file.reset();

            // Ending verifies the image on the co-processor, and activating
            // reboots it; firmware older than 2.6 does not answer the
            // activate request, so that waits out the RPC timeout.  Neither
            // can feed the watchdog.
            {
                WatchdogSuspend ws;
                if (!hostedEndUpdate()) {
                    log_error_to(out, "Co-processor update end failed");
                    return Error::UploadFailed;
                }
                if (!hostedActivateUpdate()) {
                    log_error_to(out, "Co-processor update activate failed");
                    return Error::UploadFailed;
                }
            }
            log_info_to(out, "WiFi co-processor updated; restart to use it");
            return Error::Ok;
        }
#    endif

        void prepareStartSta(int staMinSecurity, bool fastScan, const char* apCountry) override {
            (void)apCountry;
            logWifiCoprocessor();
            WiFi.enableAP(false);
            WiFi.setMinSecurity(static_cast<wifi_auth_mode_t>(staMinSecurity));
            WiFi.setScanMethod(fastScan ? WIFI_FAST_SCAN : WIFI_ALL_CHANNEL_SCAN);
            WiFi.setAutoReconnect(true);
        }

        bool getStaBssidForSecurity(const char* ssid, int staMinSecurity, uint8_t outBssid[6], bool& useBssid) override {
            (void)ssid;
            (void)staMinSecurity;
            (void)outBssid;
            useBssid = false;
            return true;
        }

        bool beginSta(const char* ssid, const char* password, const uint8_t* bssid) override {
            (void)bssid;
            return WiFi.begin(ssid, password);
        }

        bool setStaticIP(uint32_t ip, uint32_t dns, uint32_t gateway, uint32_t netmask) override {
            return WiFi.config(ip, gateway, netmask, dns);
        }

        void prepareStartAp(const char* apCountry) override {
            logWifiCoprocessor();
            WiFi.enableSTA(false);
            if (apCountry && ESP_OK != esp_wifi_set_country_code(apCountry, true)) {
                log_error("failed to set Wifi regulatory domain to " << apCountry);
            }
        }

        void onStaFallbackFailure() override { esp_wifi_restore(); }

        void onWifiOn(int wifiPsMode) override {
            static bool eventsRegistered = false;
            if (!eventsRegistered) {
                WiFi.onEvent(wifiEventHandler);
                eventsRegistered = true;
            }
            esp_wifi_set_ps(WIFI_PS_NONE);
            esp_wifi_set_ps(static_cast<wifi_ps_type_t>(wifiPsMode));
        }

        void onWifiOff() override {
            WiFi.enableSTA(false);
            WiFi.enableAP(false);
        }

        std::string webAddressIp() const override {
            auto ip = WiFi.getMode() == WIFI_STA ? WiFi.localIP() : WiFi.softAPIP();
            return IP_string(ip);
        }

        std::string apInfoString() const override {
            std::string result;
            result += "Mode=AP:SSID=";
            wifi_config_t conf;
            esp_wifi_get_config(WIFI_IF_AP, &conf);
            result += (const char*)conf.ap.ssid;
            result += ":IP=";
            result += IP_string(WiFi.softAPIP());
            result += ":MAC=";
            std::string mac(WiFi.softAPmacAddress().c_str());
            std::replace(mac.begin(), mac.end(), ':', '-');
            result += mac;
            return result;
        }

        void startApListScan() override {
            if (WiFi.scanComplete() == WIFI_SCAN_FAILED) {
                // async, hidden=false, passive=false, max milliseconds per channel
                WiFi.scanNetworks(true, false, false, 1000);
            }
        }

        ApScanState apListScanState() override {
            switch (WiFi.scanComplete()) {
                case WIFI_SCAN_RUNNING:
                    return ApScanState::Running;
                case WIFI_SCAN_FAILED:
                    return ApScanState::Failed;
                default:
                    return ApScanState::Done;
            }
        }

        int32_t apListCount() override {
            int16_t n = WiFi.scanComplete();
            return n > 0 ? n : 0;
        }

        bool isApProtected(int index) const override { return WiFi.encryptionType(index) != WIFI_AUTH_OPEN; }

        void finishApListScan() override {
            WiFi.scanDelete();
            WiFi.scanNetworks(true);
        }

        void initNTP() override { configTime(0, 0, "pool.ntp.org", "time.nist.gov"); }

        void poll() override {
            if (WiFi.getMode() == WIFI_AP_STA) {
                if (WiFi.scanComplete() >= 0) {
                    WiFi.enableSTA(false);
                }
            }
        }
    };

    WifiImpl& wifiImpl() {
        static Esp32WifiImpl instance;
        return instance;
    }
}

#endif
