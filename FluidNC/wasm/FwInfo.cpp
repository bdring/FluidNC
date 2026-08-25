// A wasm-specific ESP800 (Firmware/Info) handler. WifiConfig.cpp's real
// showFwInfoJSON() depends on WiFi.getHostname()/WiFi.getMode()/
// WebUI_Server::port()/webServerIp(), none of which exist in this build --
// WebUI/ is excluded entirely (see platformio.ini's [env:wasm]
// build_src_filter; the same reason ShimChannel.cpp exists instead of a
// real WSChannel). This mirrors capture/SysStats.cpp's pattern: a
// wasm-specific implementation of a platform-dependent handler, not a
// stub -- every field is either real, pulled from the actual running
// instance (git_info, the live axis count/letters), or a fixed constant
// describing the synthetic network stack the wasm bridge presents
// (WebSocketIP/Port, HostName), matching the values every WebUI bridge
// used to hardcode client-side as FAKE_ESP800_RESPONSE before this
// existed -- one source of truth instead of three, and the axis count in
// particular can no longer drift out of sync with the demo's actual
// config.yaml the way a hardcoded client-side "axis:3" could.

#include "Settings.h"
#include "Machine/MachineConfig.h"
#include "Report.h"  // git_info
#include "Module.h"

namespace WebUI {

    class FwInfo : public Module {
    public:
        FwInfo(const char* name) : Module(name) {}

        static Error showFwInfoJSON(const char* parameter, AuthenticationLevel auth_level, Channel& out) {  // ESP800
            // See WebCommands.cpp's showSysStatsJSON() for why this is
            // tagged.
            JSONencoder j(&out, "FwInfo");
            j.begin();
            j.member("cmd", "800");
            j.member("status", "ok");
            j.begin_member_object("data");
            j.member("FWVersion", git_info);
            j.member("FWTarget", "FluidNC");
            j.member("FWTargetId", "60");
            j.member("WebUpdate", "Disabled");
            j.member("Setup", "Disabled");
            j.member("SDConnection", "direct");
            j.member("SerialProtocol", "Socket");
            j.member("Authentication", "Disabled");
            j.member("WebCommunication", "Synchronous");
            j.member("WebSocketIP", "127.0.0.1");
            j.member("WebSocketPort", "81");
            j.member("HostName", "fluidnc-wasm-demo");
            j.member("WiFiMode", "STA");
            j.member("FlashFileSystem", "LittleFS");
            j.member("HostPath", "/");
            j.member("Time", "none");
            std::string axisLetters;
            for (axis_t axis = X_AXIS; axis < Axes::_numberAxis; axis++) {
                axisLetters += Axes::axisName(axis);
            }
            j.member("Axisletters", axisLetters);
            j.end_object();
            j.end();
            return Error::Ok;
        }

        void init() override { new WebCommand(NULL, WEBCMD, WG, "ESP800", "Firmware/Info", showFwInfoJSON, anyState); }
    };
    ModuleFactory::InstanceBuilder<FwInfo> fw_info_module __attribute__((init_priority(103))) ("fw_info", true);
}
