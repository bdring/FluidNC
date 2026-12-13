// Copyright (c) 2014 Luc Lebosse. All rights reserved.
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

#include "Platform.h"  // HOSTED
#include "Machine/MachineConfig.h"
#include "Serial.h"    // is_realtime_command()
#include "Settings.h"  // settings_execute_line()
#include "Error.h"     // ErrorException

#include "WebUIServer.h"

#if !HOSTED
#    include "WifiScanAsync.h"  // beginAsyncWifiScan(), pollAsyncWifiScan()
#endif

#include "Driver/fluidnc_mdns.h"
#include "NetSettings.h"

#include <WiFi.h>
// #include <StreamString.h>
#ifdef HAVE_UPDATE
#    include <Update.h>
#    include <esp_wifi_types.h>
#    include <esp_ota_ops.h>
#endif
#ifdef HAVE_DNS
#    include <DNSServer.h>
#endif

#include "WSChannel.h"

#include "WebClient.h"

#include "Protocol.h"  // protocol_send_event
#include "System.h"     // inMotionState()
#include "FluidPath.h"
#include "JSONEncoder.h"

#include "HashFS.h"
#include "Driver/watchdog.h"  // WatchdogSuspend
#include "Driver/random.h"    // random_u32
#include <cstdio>
#include <list>
#include <algorithm>
#include <memory>

#include "Mime.h"  // getContentType

#include <AsyncTCP.h>
#include "WebDAV.h"
#include "UiDir.h"

// Upper bound on concurrent WebSocket clients. Each client carries a WSChannel
// (line-assembly std::string) plus an AsyncWebSocket send queue of up to
// WS_MAX_QUEUED_MESSAGES malloc'd frames, so this directly bounds WS heap use.
// AsyncWebSocket's own default (DEFAULT_MAX_WS_CLIENTS) is 8; a CNC realistically
// needs a browser plus a pendant or phone. cleanupClients() evicts the oldest
// when the count exceeds this.
#ifndef WEBUI_MAX_WS_CLIENTS
#    define WEBUI_MAX_WS_CLIENTS 4
#endif

#ifdef HAVE_DNS
namespace WebUI {
    const byte DNS_PORT = 53;
    DNSServer  dnsServer;
}
#endif

namespace {
    struct FileListChunkState {
        enum class Phase : uint8_t { Begin, FileEntries, Footer, End, Done };

        explicit FileListChunkState(
            FluidPath root,
            std::string request_path,
            std::string response_status,
            std::string total_bytes,
            std::string used_bytes,
            uint8_t occupation_percent) :
            root_path(std::move(root)),
            path(std::move(request_path)),
            status(std::move(response_status)),
            total(std::move(total_bytes)),
            used(std::move(used_bytes)),
            percent(occupation_percent),
            encoder([this](const char* s) { pending += s; }) {}

        FileListChunkState(const FileListChunkState&) = delete;
        FileListChunkState& operator=(const FileListChunkState&) = delete;

        Phase                     phase          = Phase::Begin;
        stdfs::directory_iterator iter;
        stdfs::directory_iterator end;
        FluidPath                 root_path;
        std::string               path;
        std::string               status;
        std::string               total;
        std::string               used;
        std::string               pending;
        size_t                    pending_offset = 0;
        uint8_t                   percent        = 100;
        bool                      emit_files     = false;
        JSONencoder               encoder;
    };

    int32_t file_entry_size(const stdfs::directory_entry& dir_entry) {
        std::error_code ec;

        if (dir_entry.is_directory(ec) || ec) {
            return -1;
        }

        ec = {};
        if (!dir_entry.is_regular_file(ec) || ec) {
            return -1;
        }

        ec = {};
        auto entry_size = dir_entry.file_size(ec);
        if (ec || entry_size == static_cast<uintmax_t>(-1)) {
            return -1;
        }

        return static_cast<int32_t>(entry_size);
    }

    void advance_file_iterator(FileListChunkState& state) {
        std::error_code ec;
        state.iter.increment(ec);
        if (ec) {
            state.iter = state.end;
        }
    }

    void append_file_entry(FileListChunkState& state) {
        const auto& dir_entry = *state.iter;
        std::string name      = dir_entry.path().filename().string();
        int32_t     size      = file_entry_size(dir_entry);

        state.encoder.begin_object();
        state.encoder.member("name", name);
        state.encoder.member("shortname", name);
        state.encoder.member("size", size);
        state.encoder.member("datetime", "");
        state.encoder.end_object();
        advance_file_iterator(state);
    }

    bool advance_file_list_chunk(FileListChunkState& state) {
        switch (state.phase) {
            case FileListChunkState::Phase::Begin:
                state.encoder.begin();
                if (state.emit_files) {
                    state.encoder.begin_array("files");
                    state.phase = FileListChunkState::Phase::FileEntries;
                } else {
                    state.phase = FileListChunkState::Phase::Footer;
                }
                state.encoder.flush();
                return true;

            case FileListChunkState::Phase::FileEntries:
                if (state.iter == state.end) {
                    state.encoder.end_array();
                    state.phase = FileListChunkState::Phase::Footer;
                } else {
                    append_file_entry(state);
                }
                state.encoder.flush();
                return true;

            case FileListChunkState::Phase::Footer:
                state.encoder.member("path", state.path.c_str());
                state.encoder.member("total", state.total.c_str());
                state.encoder.member("used", state.used.c_str());
                state.encoder.member("occupation", state.percent);
                state.encoder.member("status", state.status.c_str());
                state.phase = FileListChunkState::Phase::End;
                state.encoder.flush();
                return true;

            case FileListChunkState::Phase::End:
                state.encoder.end();
                state.phase = FileListChunkState::Phase::Done;
                return true;

            case FileListChunkState::Phase::Done:
                return false;
        }

        return false;
    }

    AsyncWebServerResponse* create_file_list_response(AsyncWebServerRequest* request,
                                                      const FluidPath&          fpath,
                                                      const std::string&        path,
                                                      const std::string&        status,
                                                      bool                      list_files) {
        std::error_code ec;
        auto            space      = stdfs::space(fpath, ec);
        uint64_t        totalspace = space.capacity;
        uint64_t        usedspace  = totalspace - space.available;
        uint8_t         percent    = totalspace ? (usedspace * 100) / totalspace : 100;

        auto state = std::make_shared<FileListChunkState>(
            fpath,
            path,
            status,
            formatBytes(totalspace),
            formatBytes(usedspace),
            percent);

        if (list_files) {
            state->iter       = stdfs::directory_iterator { fpath, stdfs::directory_options::skip_permission_denied, ec };
            state->emit_files = !ec;
        }

        AsyncWebServerResponse* response = request->beginChunkedResponse(
            asyncsrv::T_application_json,
            [state](uint8_t* buffer, size_t maxLen, size_t total) mutable -> size_t {
                // Runs on async_tcp, which the task watchdog watches.  Walking a
                // directory on a slow or failing card can take a long time, and
                // rebooting mid-listing helps nobody.
                feed_watchdog();
                (void)total;

                size_t written = 0;

                while (written < maxLen) {
                    if (state->pending_offset < state->pending.length()) {
                        size_t chunk_len = std::min(maxLen - written, state->pending.length() - state->pending_offset);
                        memcpy(buffer + written, state->pending.data() + state->pending_offset, chunk_len);
                        state->pending_offset += chunk_len;
                        written += chunk_len;
                        continue;
                    }

                    state->pending.clear();
                    state->pending_offset = 0;

                    if (!advance_file_list_chunk(*state)) {
                        break;
                    }
                }

                return written;
            });
        response->addHeader(asyncsrv::T_Cache_Control, asyncsrv::T_no_cache);
        return response;
    }
}

using namespace asyncsrv;

//embedded response file if no files on LocalFS
#include "NoFile.h"

namespace WebUI {
    // Error codes for upload
    const int ESP_ERROR_AUTHENTICATION   = 1;
    const int ESP_ERROR_FILE_CREATION    = 2;
    const int ESP_ERROR_FILE_WRITE       = 3;
    const int ESP_ERROR_UPLOAD           = 4;
    const int ESP_ERROR_NOT_ENOUGH_SPACE = 5;
    const int ESP_ERROR_UPLOAD_CANCELLED = 6;
    const int ESP_ERROR_FILE_CLOSE       = 7;

    static const char LOCATION_HEADER[] = "Location";

    bool     WebUI_Server::_setupdone            = false;
    uint16_t WebUI_Server::_port                 = 0;
    bool     WebUI_Server::_schedule_reboot      = false;
    uint32_t WebUI_Server::_schedule_reboot_time = 0;

    UploadStatus               WebUI_Server::_upload_status   = UploadStatus::NONE;
    AsyncWebServer*            WebUI_Server::_webserver       = NULL;
    AsyncWebServer*            WebUI_Server::_websocketserver = NULL;
    AsyncHeaderFreeMiddleware* WebUI_Server::_headerFilter    = NULL;
    AsyncWebSocket*            WebUI_Server::_socket_server   = NULL;
#ifdef ENABLE_AUTHENTICATION
    AuthenticationIP* WebUI_Server::_head  = NULL;
    uint8_t           WebUI_Server::_nb_ip = 0;
    const int         MAX_AUTH_IP          = 10;
#endif
    FileStream*            WebUI_Server::_uploadFile = nullptr;
    AsyncWebServerRequest* WebUI_Server::_rejectedUpload = nullptr;
    uint32_t               WebUI_Server::_uploadGeneration = 0;
    std::string WebUI_Server::_uploadPath = "";  // Store upload directory path for listing
    uintmax_t   WebUI_Server::_uploadBudget     = UINTMAX_MAX;
    uintmax_t   WebUI_Server::_uploadWritten    = 0;

    EnumSetting *  http_enable, *http_block_during_motion;
    IntSetting*    http_port;

    // The value of the named cookie, or empty
    std::string getCookie(AsyncWebServerRequest* request, std::string_view name) {
        if (!request->hasHeader("Cookie")) {
            return "";
        }
        std::string_view cookies = request->getHeader("Cookie")->value().c_str();
        while (!cookies.empty()) {
            auto             pos    = cookies.find(';');
            std::string_view cookie = cookies.substr(0, pos);
            while (!cookie.empty() && cookie[0] == ' ') {
                cookie.remove_prefix(1);
            }
            if (cookie.size() > name.size() && cookie[name.size()] == '=' && cookie.substr(0, name.size()) == name) {
                return std::string(cookie.substr(name.size() + 1));
            }
            if (pos == std::string_view::npos) {
                break;
            }
            cookies.remove_prefix(pos + 1);
        }
        return "";
    }

    WebUI_Server::~WebUI_Server() {
        deinit();
    }

    void WebUI_Server::init() {
        http_port   = new IntSetting("HTTP Port", WEBSET, WA, "ESP121", "HTTP/Port", DEFAULT_HTTP_PORT, MIN_HTTP_PORT, MAX_HTTP_PORT);
        http_enable = new EnumSetting("HTTP Enable", WEBSET, WA, "ESP120", "HTTP/Enable", DEFAULT_HTTP_STATE, &onoffOptions);
        http_block_during_motion = new EnumSetting("Block serving HTTP content during motion",
                                                   WEBSET,
                                                   WA,
                                                   NULL,
                                                   "HTTP/BlockDuringMotion",
                                                   DEFAULT_HTTP_BLOCKED_DURING_MOTION,
                                                   &onoffOptions);
        UiDir::init();

        _setupdone = false;

        if (!networkEnabled() || !http_enable->get()) {
            return;
        }

        _port = http_port->get();

        //create instance
        _webserver    = new AsyncWebServer(_port);
        _headerFilter = new AsyncHeaderFreeMiddleware();

        //here the list of headers to be recorded
        _headerFilter->keep("Accept");
        _headerFilter->keep("Accept-Encoding");
        _headerFilter->keep("Cookie");
        _headerFilter->keep("If-None-Match");
        _headerFilter->keep("User-Agent");
        // A chunked PUT under /ui has a body even with no Content-Length
        _headerFilter->keep("Transfer-Encoding");

        //For websockets we need to keep these headers, otherwise this wouldn't work!
        _headerFilter->keep("Upgrade");
        _headerFilter->keep("Connection");
        _headerFilter->keep("Sec-WebSocket-Key");
        _headerFilter->keep("Sec-WebSocket-Version");
        _headerFilter->keep("Sec-WebSocket-Protocol");
        _headerFilter->keep("Sec-WebSocket-Extensions");

        // WebDAV needs these
        _headerFilter->keep("Depth");
        _headerFilter->keep("Destination");

        _webserver->addMiddlewares({ _headerFilter });

        // No metadata on the FLASH filesystem; it consumes too much space
        auto flash_dav = new WebDAV("/flash", LocalFS, true);
        auto sd_dav    = new WebDAV("/sd", SDVolume, true);

        _webserver->addHandler(flash_dav);
        _webserver->addHandler(sd_dav);

        // The only major difference with websockets for v2 webui vs v3 seems to be the currentID vs CURRENT_ID and activeID vs ACTIVE_ID
        // In order to only have one websocket server (for simplicity and maintability reasons) we could:
        // 1 - Send both messages types all the time
        // 2 - Don't do anything and just send v3 payloads, since at this point it seems we don't rely on this pageId mechanism anymore with
        // our async and cookie session implementation
        // 3 - Remove all of these active and current IDs altogether since again, we may have no need for this anymore
        // 4 - Potentially check for a difference in requests headers of v2 vs v3 to dynamically send the proper payload in the same handler
        // For now, I've settled with #3
        _socket_server = new AsyncWebSocket("/");
        _socket_server->onEvent(
            [](AsyncWebSocket* server, AsyncWebSocketClient* client, AwsEventType type, void* arg, uint8_t* data, size_t len) {
                WSChannels::handleEvent(server, client, type, arg, data, len);
            });

        _webserver->addHandler(_socket_server);

        //events functions
        //_web_events->onConnect(handle_onevent_connect);
        //events management
        // _webserver->addHandler(_web_events);

        //Web server handlers
        //trick to catch command line on "/" before file being processed
        _webserver->on("/", HTTP_ANY, handle_root);

        // WebUIs in HTTP/UIDir
        UiDir::addHandlers(_webserver, _socket_server);

        //Page not found handler
        _webserver->onNotFound(handle_not_found);

        //need to be there even no authentication to say to UI no authentication
        _webserver->on("/login", HTTP_ANY, handle_login);

        //web commands
        _webserver->on("/command", HTTP_ANY, handle_web_command);
        _webserver->on("/command_silent", HTTP_ANY, handle_web_command_silent);
        _webserver->on("/trace", HTTP_ANY, handle_trace);
        _webserver->on("/feedhold_reload", HTTP_ANY, handleFeedholdReload);
        _webserver->on("/cyclestart_reload", HTTP_ANY, handleCyclestartReload);
        _webserver->on("/restart_reload", HTTP_ANY, handleRestartReload);
        _webserver->on("/did_restart", HTTP_ANY, handleDidRestart);

        //LocalFS
        _webserver->on("/files", HTTP_ANY, handleFileList, LocalFSFileupload);

#ifdef HAVE_UPDATE
        //web update
        _webserver->on("/updatefw", HTTP_ANY, handleUpdate, WebUpdateUpload);
#endif

        //Direct SD management
        _webserver->on("/upload", HTTP_ANY, handle_direct_SDFileList, SDFileUpload);
        //_webserver->on("/SD", HTTP_ANY, handle_SDCARD);

#ifdef HAVE_DNS
        if (WiFi.getMode() == WIFI_AP) {
            // if DNSServer is started with "*" for domain name, it will reply with
            // provided IP to all DNS request
            dnsServer.start(DNS_PORT, "*", WiFi.softAPIP());
            log_info("Captive Portal Started");
            _webserver->on("/generate_204", HTTP_ANY, handle_root);
            _webserver->on("/gconnectivitycheck.gstatic.com", HTTP_ANY, handle_root);
            //do not forget the / at the end
            _webserver->on("/fwlink/", HTTP_ANY, handle_root);
        }
#endif
        Mdns::add("_http", "_tcp", _port);

        log_info("HTTP started on port " << WebUI::http_port->get());
        //start webserver
        _webserver->begin();

        UiDir::announce();  // Tell HashFS about the WebUI directory
        HashFS::enable(true);
        HashFS::hash_all();

        _setupdone = true;
    }

    void WebUI_Server::deinit() {
        _setupdone = false;
        HashFS::enable(false);

        //        SSDP.end();

        Mdns::remove("_http", "_tcp");

        if (_socket_server) {
            delete _socket_server;
            _socket_server = NULL;
        }

        if (_webserver) {
            delete _webserver;
            _webserver = NULL;
        }

        if (_websocketserver) {
            delete _websocketserver;
            _websocketserver = NULL;
        }

        if (_headerFilter) {
            delete _headerFilter;
            _headerFilter = NULL;
        }

#ifdef ENABLE_AUTHENTICATION
        while (_head) {
            AuthenticationIP* current = _head;
            _head                     = _head->_next;
            delete current;
        }
        _nb_ip = 0;
#endif
    }

    // A WebUI under /ui that uses relative URLs for its WebSocket and
    // commands gets a uiSession cookie scoped to its own directory, so its
    // channels are separate from those of other WebUIs in the same browser.
    // Otherwise, the browser-wide sessionId cookie identifies the session.
    std::string WebUI_Server::getSessionCookie(AsyncWebServerRequest* request) {
        auto session = getCookie(request, "uiSession");
        return session.empty() ? getCookie(request, "sessionId") : session;
    }

    std::string WebUI_Server::getWebSocketSession(AsyncWebServerRequest* request, AsyncWebSocketClient* client) {
        if (request->hasParam("independent_session")) {
            return client ? getSession(client) : getSession(request->client());
        }
        return getSessionCookie(request);
    }

    // Session IDs must differ between clients, so draw them from the platform
    // entropy source rather than from rand() reseeded with the wall-clock
    // second, which gave every client that loaded a page in the same second
    // the same cookie.
    static void get_random_string(char* str, unsigned int len) {
        static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
        for (unsigned int i = 0; i < len; i++) {
            str[i] = alphabet[random_u32() % (sizeof(alphabet) - 1)];
        }
        str[len] = '\0';
    }

    // Set the browser-wide session cookie if it is missing, and for a WebUI
    // under /ui, that WebUI's own session cookie.  The explicit Path keeps
    // sessionId from defaulting to the directory of a /ui page.
    static void addSessionCookies(AsyncWebServerRequest* request, AsyncWebServerResponse* response, const char* uiName) {
        char session[17];
        if (getCookie(request, "sessionId").empty()) {
            get_random_string(session, sizeof(session) - 1);
            response->addHeader("Set-Cookie", ("sessionId=" + std::string(session) + "; Path=/").c_str(), false);
        }
        if (uiName && getCookie(request, "uiSession").empty()) {
            get_random_string(session, sizeof(session) - 1);
            response->addHeader("Set-Cookie", ("uiSession=" + std::string(session) + "; Path=/ui/" + uiName + "/").c_str(), false);
        }
    }

    // Send a file, either the specified path or path.gz
    bool WebUI_Server::myStreamFile(AsyncWebServerRequest* request,
                                    const char*            path,
                                    bool                   download,
                                    bool                   setSession,
                                    const char*            uiName,
                                    std::function<void()>  onDone) {
        if (onDone) {
            // Whatever is sent - a file, a 304, a refusal - or the caller's
            // reply if this returns false.  A file response replaces it below.
            request->onDisconnect(onDone);
        }
        bool acceptGz = false;
        if (request->hasHeader("Accept-Encoding")) {
            auto encodings = std::string(request->getHeader("Accept-Encoding")->value().c_str());
            if (encodings.find("gzip") != std::string::npos) {
                acceptGz = true;
            }
        }

        std::string hash;

        // If you load or reload WebUI while a program is running, there is a high
        // risk of stalling the motion because serving a file from
        // the local FLASH filesystem takes away a lot of CPU cycles.  If we get
        // a request for a file when running, reject it to preserve the motion
        // integrity.
        // This can make it hard to debug ISR IRAM problems, because the easiest
        // way to trigger such problems is to refresh WebUI during motion.
        if (http_block_during_motion->get() && inMotionState()) {
            // Check to see if we have a cached hash of the file that can be retrieved without accessing FLASH.
            // Use the canonical name rather than a FluidPath, whose constructor would mount an SD card.
            std::filesystem::path cpath { FluidPath::canonPath(path, LocalFS) };
            hash = HashFS::hash(cpath, true);
            if (!hash.length() && acceptGz) {
                std::filesystem::path gzpath(cpath);
                gzpath += ".gz";
                hash = HashFS::hash(gzpath, true);
            }

            if (hash.length() && request->hasHeader("If-None-Match") &&
                std::string(request->getHeader("If-None-Match")->value().c_str()) == hash) {
                request->send(304);
                return true;
            }

            WebUI_Server::handleReloadBlocked(request);
            return true;
        }

        std::error_code ec;
        FluidPath       fpath { path, LocalFS, ec };
        if (ec) {
            return false;
        }

        // Check for browser cache match
        hash = HashFS::hash(fpath);
        if (!hash.length() && acceptGz) {
            std::filesystem::path gzpath(fpath);
            gzpath += ".gz";
            hash = HashFS::hash(gzpath);
        }
        if (hash.length() && request->hasHeader("If-None-Match") &&
            std::string(request->getHeader("If-None-Match")->value().c_str()) == hash) {
            AsyncWebServerResponse* response = request->beginResponse(304);
            if (setSession) {
                addSessionCookies(request, response, uiName);
            }
            request->send(response);
            return true;
        }

        bool        isGzip = false;
        FileStream* file   = NULL;
        try {
            file = new FileStream(fpath, "r");
        } catch (const ErrorException& err) {
            if (acceptGz) {
                try {
                    fpath += ".gz";
                    file   = new FileStream(fpath, "r");
                    isGzip = true;
                } catch (const ErrorException& err) {}
            }
        }
        if (!file) {
            log_debug(path << " not found");
            return false;
        }

        AsyncWebServerResponse* response = request->beginResponse(
            getContentType(path), file->size(), [file, request](uint8_t* buffer, size_t maxLen, size_t total) mutable -> size_t {
                if (!file) {
                    request->client()->close();
                    return 0;  //RESPONSE_TRY_AGAIN; // This only works for ChunkedResponse
                }
                feed_watchdog();
                if (total >= file->size() || request->method() != HTTP_GET) {
                    file = nullptr;
                    return 0;
                }
                size_t bytes  = min(file->size() - total, maxLen);
                int    actual = file->read(buffer, bytes);  // return 0 even when no bytes were loaded
                if (actual == 0 || (actual + total) >= file->size()) {
                    file = nullptr;
                }
                return actual;  // Return actual bytes read, not requested bytes
            });

        request->onDisconnect([file, onDone]() {
            delete file;
            if (onDone) {
                onDone();
            }
        });

        if (setSession) {
            addSessionCookies(request, response, uiName);
        }
        if (download) {
            response->addHeader("Content-Disposition", "attachment");
        }
        if (hash.length()) {
            response->addHeader("ETag", hash.c_str());
        }
        // content length is set automatically
        // response->setContentLength(file->size());
        if (isGzip) {
            response->addHeader(T_Content_Encoding, T_gzip);
        }
        request->send(response);

        return true;
    }
    void WebUI_Server::sendWithOurAddress(AsyncWebServerRequest* request, const char* content, uint16_t code) {
        std::string ipstr = webServerIp();
        if (_port != 80) {
            ipstr += ":";
            ipstr += std::to_string(_port);
        }

        std::string scontent(content);
        replace_string_in_place(scontent, "$WEB_ADDRESS$", ipstr);
        replace_string_in_place(scontent, "$QUERY$", request->url().c_str());
        request->send(code, "text/html", scontent.c_str());
    }

    // Captive Portal Page for use in AP mode
    const char PAGE_CAPTIVE[] =
        "<HTML>\n<HEAD>\n<title>Captive Portal</title> \n</HEAD>\n<BODY>\n<CENTER>Captive Portal page : $QUERY$- you will be "
        "redirected...\n<BR><BR>\nif not redirected, <a href='http://$WEB_ADDRESS$'>click here</a>\n<BR><BR>\n<PROGRESS name='prg' "
        "id='prg'></PROGRESS>\n\n<script>\nvar i = 0; \nvar x = document.getElementById(\"prg\"); \nx.max=5; \nvar "
        "interval=setInterval(function(){\ni=i+1; \nvar x = document.getElementById(\"prg\"); \nx.value=i; \nif (i>5) "
        "\n{\nclearInterval(interval);\nwindow.location.href='/';\n}\n},1000);\n</script>\n</CENTER>\n</BODY>\n</HTML>\n\n";

    void WebUI_Server::sendCaptivePortal(AsyncWebServerRequest* request) {
        sendWithOurAddress(request, PAGE_CAPTIVE, 200);
    }

    //Default 404 page that is sent when a request cannot be satisfied
    const char PAGE_404[] =
        "<HTML>\n<HEAD>\n<title>Redirecting...</title> \n</HEAD>\n<BODY>\n<CENTER>Unknown page : $QUERY$- you will be "
        "redirected...\n<BR><BR>\nif not redirected, <a href='http://$WEB_ADDRESS$'>click here</a>\n<BR><BR>\n<PROGRESS name='prg' "
        "id='prg'></PROGRESS>\n\n<script>\nvar i = 0; \nvar x = document.getElementById(\"prg\"); \nx.max=5; \nvar "
        "interval=setInterval(function(){\ni=i+1; \nvar x = document.getElementById(\"prg\"); \nx.value=i; \nif (i>5) "
        "\n{\nclearInterval(interval);\nwindow.location.href='/';\n}\n},1000);\n</script>\n</CENTER>\n</BODY>\n</HTML>\n\n";

    void WebUI_Server::send404Page(AsyncWebServerRequest* request) {
        sendWithOurAddress(request, PAGE_404, 404);
    }

    void WebUI_Server::handle_root(AsyncWebServerRequest* request) {
        log_info("WebUI: Request from " << request->client()->remoteIP());
        const char* referer    = request->hasHeader("Referer") ? request->getHeader("Referer")->value().c_str() : "";
        const char* fetch_mode = request->hasHeader("Sec-Fetch-Mode") ? request->getHeader("Sec-Fetch-Mode")->value().c_str() : "";
        const char* fetch_dest = request->hasHeader("Sec-Fetch-Dest") ? request->getHeader("Sec-Fetch-Dest")->value().c_str() : "";
        const char* fetch_site = request->hasHeader("Sec-Fetch-Site") ? request->getHeader("Sec-Fetch-Site")->value().c_str() : "";
        bool forceFallback = request->hasParam("forcefallback") && request->getParam("forcefallback")->value() == "yes";
        if (!forceFallback && UiDir::redirectToDefault(request)) {
            return;
        }
        auto session = getSessionCookie(request);
        if (!session.empty()) {
            WSChannels::closeSessionChannels(session);
        }
        if (!forceFallback) {
            if (myStreamFile(request, "index.html", false, true)) {
                return;
            }
        }

        // If we did not send index.html, send the default content that provides simple localfs file management
        AsyncWebServerResponse* response = request->beginResponse(200, "text/html", (const uint8_t*)PAGE_NOFILES, PAGE_NOFILES_SIZE);
        response->addHeader("Content-Encoding", "gzip");
        request->send(response);
    }

    void WebUI_Server::handle_trace(AsyncWebServerRequest* request) {
        std::string msg;
        if (request->hasParam("msg")) {
            msg = request->getParam("msg")->value().c_str();
        }
        std::printf("[WEBUI_BROWSER] session=%s pageid=%lu msg=%s\n",
                    getSessionCookie(request).c_str(),
                    (unsigned long)getPageid(request),
                    msg.c_str());
        request->send(200, "text/plain", "");
    }

    // Handle filenames and other things that are not explicitly registered
    void WebUI_Server::handle_not_found(AsyncWebServerRequest* request) {
        const char* upgrade    = request->hasHeader("Upgrade") ? request->getHeader("Upgrade")->value().c_str() : "";
        const char* connection = request->hasHeader("Connection") ? request->getHeader("Connection")->value().c_str() : "";
        const char* protocol =
            request->hasHeader("Sec-WebSocket-Protocol") ? request->getHeader("Sec-WebSocket-Protocol")->value().c_str() : "";
        if (is_authenticated() == AuthenticationLevel::LEVEL_GUEST) {
            request->redirect("/");
            //_webserver->client().stop();
            return;
        }

        std::string path(request->url().c_str());  //request->urlDecode(request->url()).c_str());
        if (path.rfind("/api/", 0) == 0) {
            request->send(404);
            return;
        }

        // Download a file.  The true forces a download instead of displaying the file
        if (myStreamFile(request, path.c_str(), true)) {
            return;
        }

        if (WiFi.getMode() == WIFI_AP) {
            sendCaptivePortal(request);
            return;
        }

        // This lets the user customize the not-found page by
        // putting a "404.htm" file on the local filesystem
        if (myStreamFile(request, "404.htm")) {
            return;
        }

        send404Page(request);
    }

    // WebUI sends a PAGEID arg to identify the websocket it is using
    uint32_t WebUI_Server::getPageid(AsyncWebServerRequest* request) {
        if (request->hasParam("PAGEID")) {
            return request->getParam("PAGEID")->value().toInt();
        }
        return 0;  // ID 0 means none
    }

    void WebUI_Server::synchronousCommand(
        AsyncWebServerRequest* request, const char* cmd, bool silent, AuthenticationLevel auth_level, bool allowedInMotion) {
        // Can we do this with async?
        if (http_block_during_motion->get() && inMotionState() && !allowedInMotion) {  // ESP800 is to allow a cached paged reload on webui3
            request->send(503, "text/plain", "Try again when not moving\n");
            return;
        }
#if !HOSTED
        // A WiFi AP scan is slow; run it asynchronously so it does not stall
        // the command task or trip the connection watchdog.  The response is
        // sent later from poll() -> pollAsyncWifiScan().
        if (request->method() == HTTP_GET && beginAsyncWifiScan(request, cmd)) {
            return;
        }
#endif
        char line[256];
        strncpy(line, cmd, 255);
        AsyncWebServerResponse* response;
        if (request->method() == HTTP_GET) {
            WebClient* webClient = new WebClient();
            webClient->attachWS(silent);
            webClient->deliverCommand(line);
            // Registered like any other channel; the polling task picks up the
            // queued command line and runs it through execute_line().
            allChannels.registration(webClient);
            response = request->beginChunkedResponse("", [webClient, request](uint8_t* buffer, size_t maxLen, size_t total) mutable -> size_t {
                // The method can change before the end... not good
                //if(request->method() != HTTP_GET)
                //    return 0;
                auto ret = webClient->copyBufferSafe(buffer, min((int)maxLen, 1024), total);
                return ret;
            });
            // onDisconnect MUST always happen, otherwise commands being processed will wait indefinitly to be read
            // by the callback that may never happen if the client is dead
            // We rely on AsyncWebServer to take care of that
            request->onDisconnect([webClient]() {
                webClient->detachWS();
                // Should not delete here, kill() takes care of that once no refs remain
                if (!allChannels.kill(webClient)) {
                    log_error("Could not queue HTTP command channel for deletion, leaking it");
                }
            });
        } else
            response = request->beginResponse(200, "", "");
        response->addHeader(T_Cache_Control, T_no_cache);
        request->send(response);
        return;
    }

    std::string getSession(AsyncClient* client) {
        if (!client) {
            return "";
        }
        return (std::to_string((uint32_t)IPAddress(client->getRemoteAddress())) + ":" + std::to_string(client->getRemotePort()));
    }
    std::string getSession(AsyncWebSocketClient* client) {
        if (!client) {
            return "";
        }
        return (std::to_string((uint32_t)client->remoteIP()) + ":" + std::to_string(client->remotePort()));
    }
    void WebUI_Server::websocketCommand(AsyncWebServerRequest* request, const char* cmd, uint32_t pageid, AuthenticationLevel auth_level) {
        if (auth_level == AuthenticationLevel::LEVEL_GUEST) {
            request->send(401, "text/plain", "Authentication failed\n");
            return;
        }
        std::string session = getSessionCookie(request);
        bool hasError = WSChannels::runGCode(pageid, cmd, session);
        request->send(hasError ? 500 : 200, "text/plain", hasError ? "WebSocket dead" : "");
    }

    bool WebUI_Server::isAllowedInMotion(String cmd) {
        if (cmd.startsWith("[ESP800]"))
            return true;

        return false;
    }
    void WebUI_Server::_handle_web_command(AsyncWebServerRequest* request, bool silent) {
        AuthenticationLevel auth_level = is_authenticated();
        if (request->hasParam("cmd") || request->hasParam("commandText")) {
            String cmd;
            if (request->hasParam("cmd"))
                cmd = request->getParam("cmd")->value();
            else
                cmd = request->getParam("commandText")->value();
            // [ESPXXX] commands expect data in the HTTP response
            String cmdUpper = cmd;
            cmdUpper.toUpperCase();
            if (cmdUpper.startsWith("[ESP") || cmdUpper.startsWith("$/")) {
                synchronousCommand(request, cmd.c_str(), silent, auth_level, isAllowedInMotion(cmdUpper));
            } else {
                websocketCommand(request, cmd.c_str(), getPageid(request), auth_level);
            }
            return;
        }
        if (request->hasParam("plain")) {
            synchronousCommand(request, request->getParam("plain")->value().c_str(), silent, auth_level);
            return;
        }
        request->send(500, "text/plain", "Invalid command");
    }

    //login status check
    void WebUI_Server::handle_login(AsyncWebServerRequest* request) {
#ifdef ENABLE_AUTHENTICATION
        const char* smsg;
        std::string sUser, sPassword;
        const char* auths;
        uint16_t    code            = 200;
        bool        msg_alert_error = false;
        //disconnect can be done anytime no need to check credential
        if (_webserver->hasArg("DISCONNECT")) {
            std::string cookie(_webserver->header("Cookie").c_str());
            size_t      pos = cookie.find("ESPSESSIONID=");
            std::string sessionID;
            if (pos != std::string::npos) {
                size_t pos2 = cookie.find(";", pos);
                sessionID   = cookie.substr(pos + strlen("ESPSESSIONID="), pos2);
            }
            ClearAuthIP(_webserver->client().remoteIP(), sessionID);
            _webserver->sendHeader("Set-Cookie", "ESPSESSIONID=0");
            _webserver->sendHeader(T_Cache_Control, T_no_cache);
            sendAuth("Ok", "guest", "");
            //_webserver->client().stop();
            return;
        }

        AuthenticationLevel auth_level = is_authenticated();
        if (auth_level == AuthenticationLevel::LEVEL_GUEST) {
            auths = "guest";
        } else if (auth_level == AuthenticationLevel::LEVEL_USER) {
            auths = "user";
        } else if (auth_level == AuthenticationLevel::LEVEL_ADMIN) {
            auths = "admin";
        } else {
            auths = "???";
        }

        //check is it is a submission or a query
        if (_webserver->hasArg("SUBMIT")) {
            //is there a correct list of query?
            if (_webserver->hasArg("PASSWORD") && _webserver->hasArg("USER")) {
                //USER
                sUser = _webserver->arg("USER").c_str();
                if (!((sUser == DEFAULT_ADMIN_LOGIN) || (sUser == DEFAULT_USER_LOGIN))) {
                    msg_alert_error = true;
                    smsg            = "Error : Incorrect User";
                    code            = 401;
                }

                if (msg_alert_error == false) {
                    //Password
                    sPassword = _webserver->arg("PASSWORD").c_str();
                    std::string sadminPassword(admin_password->get());
                    std::string suserPassword(user_password->get());

                    if (!(sUser == DEFAULT_ADMIN_LOGIN && sPassword == sadminPassword) ||
                        (sUser == DEFAULT_USER_LOGIN && sPassword == suserPassword)) {
                        msg_alert_error = true;
                        smsg            = "Error: Incorrect password";
                        code            = 401;
                    }
                }
            } else {
                msg_alert_error = true;
                smsg            = "Error: Missing data";
                code            = 500;
            }
            //change password
            if (_webserver->hasArg("PASSWORD") && _webserver->hasArg("USER") && _webserver->hasArg("NEWPASSWORD") &&
                (msg_alert_error == false)) {
                std::string newpassword(_webserver->arg("NEWPASSWORD").c_str());

                char pwdbuf[MAX_LOCAL_PASSWORD_LENGTH + 1];
                newpassword.toCharArray(pwdbuf, MAX_LOCAL_PASSWORD_LENGTH + 1);

                Error err;

                if (sUser == DEFAULT_ADMIN_LOGIN) {
                    err = admin_password->setStringValue(pwdbuf);
                } else {
                    err = user_password->setStringValue(pwdbuf);
                }
                if (err != Error::Ok) {
                    msg_alert_error = true;
                    smsg            = "Error: Password cannot contain spaces";
                    code            = 500;
                }
            }
            if ((code == 200) || (code == 500)) {
                AuthenticationLevel current_auth_level;
                if (sUser == DEFAULT_ADMIN_LOGIN) {
                    current_auth_level = AuthenticationLevel::LEVEL_ADMIN;
                } else if (sUser == DEFAULT_USER_LOGIN) {
                    current_auth_level = AuthenticationLevel::LEVEL_USER;
                } else {
                    current_auth_level = AuthenticationLevel::LEVEL_GUEST;
                }
                //create Session
                if ((current_auth_level != auth_level) || (auth_level == AuthenticationLevel::LEVEL_GUEST)) {
                    AuthenticationIP* current_auth = new AuthenticationIP;
                    current_auth->level            = current_auth_level;
                    current_auth->ip               = _webserver->client().remoteIP();
                    strcpy(current_auth->sessionID, create_session_ID());
                    strcpy(current_auth->userID, sUser.c_str());
                    current_auth->last_time = millis();
                    if (AddAuthIP(current_auth)) {
                        std::string tmps = "ESPSESSIONID=";
                        tmps += current_auth->sessionID.c_str();
                        _webserver->sendHeader("Set-Cookie", tmps);
                        _webserver->sendHeader(T_Cache_Control, T_no_cache);
                        switch (current_auth->level) {
                            case AuthenticationLevel::LEVEL_ADMIN:
                                auths = "admin";
                                break;
                            case AuthenticationLevel::LEVEL_USER:
                                auths = "user";
                                break;
                            default:
                                auths = "guest";
                                break;
                        }
                    } else {
                        delete current_auth;
                        msg_alert_error = true;
                        code            = 500;
                        smsg            = "Error: Too many connections";
                    }
                }
            }
            if (code == 200) {
                smsg = "Ok";
            }

            sendAuth("Ok", "guest", "");
        } else {
            if (auth_level != AuthenticationLevel::LEVEL_GUEST) {
                std::string cookie(_webserver->header("Cookie").c_str());
                size_t      pos = cookie.find("ESPSESSIONID=");
                std::string sessionID;
                if (pos != std::string::npos) {
                    size_t pos2                         = cookie.find(";", pos);
                    sessionID                           = cookie.substr(pos + strlen("ESPSESSIONID="), pos2);
                    AuthenticationIP* current_auth_info = GetAuth(_webserver->client().remoteIP(), sessionID.c_str());
                    if (current_auth_info != NULL) {
                        sUser = current_auth_info->userID;
                    }
                }
            }
            sendAuth(smsg, auths, "");
        }
#else
        sendAuth(request, "Ok", "admin", "");
#endif
    }

    // This page is used when you try to reload WebUI during motion,
    // to avoid interrupting that motion.  It lets you wait until
    // motion is finished.
    void WebUI_Server::handleReloadBlocked(AsyncWebServerRequest* request) {
        request->send(503,
                      "text/html",
                      "<!DOCTYPE html><html><body>"
                      "<h3>Cannot load WebUI while GCode Program is Running</h3>"

                      "<button onclick='window.location.replace(\"/feedhold_reload\")'>Pause</button>"
                      "&nbsp;Pause the GCode program with feedhold<br><br>"

                      "<button onclick='window.location.replace(\"/restart_reload\")'>Stop</button>"
                      "&nbsp;Stop the GCode Program with reset<br><br>"

                      "<button onclick='window.location.reload()'>Reload WebUI</button>"
                      "&nbsp;(You must first stop the GCode program or wait for it to finish)<br><br>"

                      "</body></html>");
    }
    void WebUI_Server::handleDidRestart(AsyncWebServerRequest* request) {
        request->send(503,
                      "text/html",
                      "<!DOCTYPE html><html><body>"
                      "<h3>GCode Program has been stopped</h3>"
                      "<button onclick='window.location.replace(\"/\")'>Reload WebUI</button>"
                      "</body></html>");
    }
    // This page issues a feedhold to pause the motion then retries the WebUI reload
    void WebUI_Server::handleFeedholdReload(AsyncWebServerRequest* request) {
        protocol_send_event(&feedHoldEvent);
        //        delay(100);
        //        delay(100);
        // Go to the main page
        request->redirect("/");
    }
    // This page issues a feedhold to pause the motion then retries the WebUI reload
    void WebUI_Server::handleCyclestartReload(AsyncWebServerRequest* request) {
        protocol_send_event(&cycleStartEvent);
        //        delay(100);
        //        delay(100);
        // Go to the main page
        request->redirect("/");
    }
    // This page issues a feedhold to pause the motion then retries the WebUI reload
    void WebUI_Server::handleRestartReload(AsyncWebServerRequest* request) {
        protocol_send_event(&rtResetEvent);
        //        delay(100);
        //        delay(100);
        // Go to the main page
        request->redirect("/did_restart");
    }

    // push error code and message to websocket.  Used by upload code
    void WebUI_Server::pushError(AsyncWebServerRequest* request, uint16_t code, const char* st, int32_t web_error, uint16_t timeout) {
        if (_socket_server && st) {
            std::string s("ERROR:");
            s += std::to_string(code) + ":";
            s += st;

            WSChannels::sendError(getPageid(request), st, getSessionCookie(request));

            if (web_error != 0 && request) {
                request->send(web_error, "text/xml", st);
            }
        }
    }

    //abort reception of packages
    void WebUI_Server::cancelUpload(AsyncWebServerRequest* request) {
        request->client()->close();
        delay(100);
    }

    // WebUI sends a part's size as path + name + "S", but a part's filename can
    // arrive without the directory, which is given separately in the "path"
    // field.  Put it back from there, or the size is never found - which skips
    // the up-front free-space check - and the file lands in the root.  A name
    // that already starts with "/" is used as-is.
    static std::string uploadFullName(AsyncWebServerRequest* request, const String& filename) {
        if (filename.startsWith("/") || !request->hasParam("path", true)) {
            return filename.c_str();
        }
        std::string fullname(request->getParam("path", true)->value().c_str());
        if (fullname.empty() || fullname.back() != '/') {
            fullname += '/';
        }
        return fullname + filename.c_str();
    }

    // ESP3D-WEBUI and WebUI-mm's file manager send the size as path + name + "S";
    // WebUI-mm's extension upload sends it as name + "S" with no path.  Try the
    // full name first, then the bare one.  0 means no size was declared.
    // strtoull rather than String::toInt(), which stops at 2 GiB.
    static uintmax_t uploadFileSize(AsyncWebServerRequest* request, const std::string& fullname, const String& filename) {
        for (const std::string& name : { fullname, std::string(filename.c_str()) }) {
            std::string sizeargname = name + "S";
            if (request->hasParam(sizeargname.c_str(), true)) {
                return strtoull(request->getParam(sizeargname.c_str(), true)->value().c_str(), nullptr, 10);
            }
        }
        return 0;
    }

    //LocalFS files uploader handle
    void WebUI_Server::fileUpload(
        AsyncWebServerRequest* request, const Volume& fs, String filename, size_t index, uint8_t* data, size_t len, bool final) {
        std::string fullname = uploadFullName(request, filename);
        if (!index) {
            uploadStart(request, fullname.c_str(), uploadFileSize(request, fullname, filename), fs);
        }
        if (_upload_status == UploadStatus::ONGOING) {
            uploadWrite(request, data, len);
            if (final) {
                uploadEnd(request, uploadFileSize(request, fullname, filename));
            }
        } else {
            uploadStop();
            return;
        }

        uploadCheck(request);

        return;
    }

    void WebUI_Server::sendJSON(AsyncWebServerRequest* request, uint16_t code, const char* s) {
        AsyncWebServerResponse* response = request->beginResponse(code, T_application_json, s);
        response->addHeader(T_Cache_Control, T_no_cache);
        request->send(response);
    }

    void WebUI_Server::sendAuth(AsyncWebServerRequest* request, const char* status, const char* level, const char* user) {
        AsyncResponseStream* response = request->beginResponseStream(T_application_json);
        response->setCode(200);
        response->addHeader(T_Cache_Control, T_no_cache);

        JSONencoder j([response](const char* s) { response->print(s); });
        j.begin();
        j.member("status", status);
        if (*level != '\0') {
            j.member("authentication_lvl", level);
        }
        if (*user != '\0') {
            j.member("user", user);
        }
        j.end();
        request->send(response);
    }

    void WebUI_Server::sendStatus(AsyncWebServerRequest* request, uint16_t code, const char* status) {
        AsyncResponseStream* response = request->beginResponseStream(T_application_json);
        response->setCode(code);
        response->addHeader(T_Cache_Control, T_no_cache);

        JSONencoder j([response](const char* s) { response->print(s); });
        j.begin();
        j.member("status", status);
        j.end();
        request->send(response);
    }

    void WebUI_Server::sendAuthFailed(AsyncWebServerRequest* request) {
        sendStatus(request, 401, "Authentication failed");
    }

    void WebUI_Server::LocalFSFileupload(AsyncWebServerRequest* request, String filename, size_t index, uint8_t* data, size_t len, bool final) {
        fileUpload(request, LocalFS, filename, index, data, len, final);
    }
    void WebUI_Server::SDFileUpload(AsyncWebServerRequest* request, String filename, size_t index, uint8_t* data, size_t len, bool final) {
        fileUpload(request, SDVolume, filename, index, data, len, final);
    }

    //Web Update handler
    void WebUI_Server::handleUpdate(AsyncWebServerRequest* request) {
        if (rejectMotionUpload(request)) {
            return;
        }
        AuthenticationLevel auth_level = is_authenticated();
        if (auth_level != AuthenticationLevel::LEVEL_ADMIN) {
            _upload_status = UploadStatus::NONE;
            request->send(403, "text/plain", "Not allowed, log in first!\n");
            return;
        }

        //if success restart
        if (_upload_status == UploadStatus::SUCCESSFUL) {
            sendStatus(request, 200, std::to_string(int(_upload_status)).c_str());
            _schedule_reboot_time = millis() + 1000;
            _schedule_reboot      = true;
        } else {
            sendStatus(request, 200, std::to_string(int(_upload_status)).c_str());
            _upload_status = UploadStatus::NONE;
        }
    }

#ifdef HAVE_UPDATE
    //File upload for Web update
    void WebUI_Server::WebUpdateUpload(AsyncWebServerRequest* request, String filename, size_t index, uint8_t* data, size_t len, bool final) {
        static size_t   last_upload_update;
        static uint32_t maxSketchSpace = UINT32_MAX;

        //only admin can update FW
        if (is_authenticated() != AuthenticationLevel::LEVEL_ADMIN) {
            _upload_status = UploadStatus::FAILED;
            log_info("Upload rejected");
            sendAuthFailed(request);
            //pushError(request, ESP_ERROR_AUTHENTICATION, "Upload rejected", 401);
        } else {
            if (inMotionState()) {
                if (_upload_status == UploadStatus::ONGOING) {
                    Update.abort();
                }
                _upload_status   = UploadStatus::FAILED;
                _rejectedUpload = request;
                log_info("Update rejected - motion active");
                return;
            }

            //Upload start
            //**************
            if (!index) {  //upload.status == UPLOAD_FILE_START) {
                log_info("Update Firmware");
                _upload_status = UploadStatus::ONGOING;
                std::string sizeargname(filename.c_str());
                sizeargname += "S";
                if (request->hasParam(sizeargname.c_str()))
                    maxSketchSpace = request->getParam(sizeargname.c_str())->value().toInt();
                else if (request->hasHeader("Content-Length"))
                    maxSketchSpace = request->getHeader("Content-Length")->value().toInt();
                //check space
                size_t flashsize = 0;
                if (esp_ota_get_running_partition()) {
                    const esp_partition_t* partition = esp_ota_get_next_update_partition(NULL);
                    if (partition) {
                        flashsize = partition->size;
                    }
                }
                if (flashsize < maxSketchSpace) {
                    String msg = String("Upload rejected, not enough space (needs " + String(maxSketchSpace) + ", has " + String(flashsize));
                    pushError(request, ESP_ERROR_NOT_ENOUGH_SPACE, msg.c_str());
                    _upload_status = UploadStatus::FAILED;
                    log_info("Update cancelled");
                }
                if (_upload_status != UploadStatus::FAILED) {
                    last_upload_update = 0;
                    if (!Update.begin()) {  //start with max available size
                        _upload_status = UploadStatus::FAILED;
                        log_info("Update cancelled");
                        pushError(request, ESP_ERROR_NOT_ENOUGH_SPACE, "Upload rejected, not enough space");
                    } else {
                        log_info("Update 0%");
                    }
                }
            }
            //Upload write
            //**************
            //check if no error
            if (_upload_status == UploadStatus::ONGOING) {
                if (((100 * index) / maxSketchSpace) != last_upload_update) {
                    if (maxSketchSpace > 0) {
                        last_upload_update = (100 * index) / maxSketchSpace;
                    } else {
                        last_upload_update = index;
                    }

                    log_info("Update " << last_upload_update << "%");
                }
                if (Update.write(data, len) != len) {
                    _upload_status = UploadStatus::FAILED;
                    log_info("Update write failed");
                    pushError(request, ESP_ERROR_FILE_WRITE, "File write failed");
                }
            }
            //Upload end
            //**************
            if (final) {
                if (_upload_status == UploadStatus::ONGOING && Update.end(true)) {  //true to set the size to the current progress
                    //Now Reboot
                    log_info("Update 100%");
                    _upload_status = UploadStatus::SUCCESSFUL;
                } else {
                    _upload_status = UploadStatus::FAILED;
                    log_info("Update failed");
                    pushError(request, ESP_ERROR_UPLOAD, "Update upload failed");
                }
            }
        }
    }
#endif

    void WebUI_Server::handleFileOps(AsyncWebServerRequest* request, const Volume& fs) {
        //this is only for admin and user
        if (is_authenticated() == AuthenticationLevel::LEVEL_GUEST) {
            _upload_status = UploadStatus::NONE;
            sendAuthFailed(request);
            return;
        }

        std::error_code ec;

        std::string path("");
        std::string sstatus("Ok");
        if ((_upload_status == UploadStatus::FAILED) || (_upload_status == UploadStatus::FAILED)) {
            sstatus = "Upload failed";
        }
        _upload_status      = UploadStatus::NONE;
        bool     list_files = true;

        //get current path
        if (request->hasParam("path")) {
            path += request->getParam("path")->value().c_str();
        } else if (!_uploadPath.empty()) {
            // If no path parameter but we have a stored upload path, use it
            path = _uploadPath;
            _uploadPath.clear();  // Clear it after use
        }

        if (!path.empty()) {
            // path.trim();
            replace_string_in_place(path, "//", "/");
            if (path[path.length() - 1] == '/') {
                path = path.substr(0, path.length() - 1);
            }
            if (path.length() && path[0] == '/') {
                path = path.substr(1);
            }
        }

        // Mounting happens here, and a card that cannot be read - failing, or
        // formatted as exFAT, which this build of FATFS does not support - can
        // take a long time to give up.  This runs on the watchdog-watched
        // async_tcp task, so an unreadable card used to reboot the controller
        // repeatedly instead of simply reporting that there is no usable card.
        feed_watchdog();
        FluidPath fpath { path, fs, ec };
        feed_watchdog();
        if (ec) {
            sendJSON(request, 200, "{\"status\":\"No SD card\"}");
            return;
        }

        // Handle deletions and directory creation
        if (request->hasParam("action") && request->hasParam("filename")) {
            std::string action(request->getParam("action")->value().c_str());
            std::string filename = std::string(request->getParam("filename")->value().c_str());
            if (action == "delete") {
                if (stdfs::remove(fpath / filename, ec)) {
                    sstatus = filename + " deleted";
                    HashFS::delete_file(fpath / filename);
                } else {
                    sstatus = "Cannot delete ";
                    sstatus += filename + " " + ec.message();
                }
            } else if (action == "deletedir") {
                stdfs::path dirpath { fpath / filename };
                log_debug("Deleting directory " << dirpath.string().c_str());
                size_t count;
                {
                    // remove_all walks the whole tree with no place to feed the
                    // watchdog, and this runs on the watched async_tcp task.
                    WatchdogSuspend wdt_off;
                    count = stdfs::remove_all(dirpath, ec);
                }
                if (count > 0) {
                    sstatus = filename + " deleted";
                    HashFS::delete_file(dirpath);
                } else {
                    log_debug("remove_all returned " << count);
                    sstatus = "Cannot delete ";
                    sstatus += filename + " " + ec.message();
                }
            } else if (action == "createdir") {
                // Parents too, so that a WebUI can be added before
                // HTTP/UIDir itself exists
                if (stdfs::create_directories(fpath / filename, ec)) {
                    sstatus = filename + " created";
                    HashFS::report_change();
                } else {
                    sstatus = "Cannot create ";
                    sstatus += filename + " " + ec.message();
                }
            } else if (action == "rename") {
                if (!request->hasParam("newname")) {
                    sstatus = "Missing new filename";
                } else {
                    std::string newname = std::string(request->getParam("newname")->value().c_str());
                    std::filesystem::rename(fpath / filename, fpath / newname, ec);
                    if (ec) {
                        sstatus = "Cannot rename ";
                        sstatus += filename + " " + ec.message();
                    } else {
                        sstatus = filename + " renamed to " + newname;
                        HashFS::rename_file(fpath / filename, fpath / newname);
                    }
                }
            }
        }

        //check if no need build file list
        if (request->hasParam("dontlist") && request->getParam("dontlist")->value() == "yes") {
            list_files = false;
        }

        request->send(create_file_list_response(request, fpath, path, sstatus, list_files));
    }

    void WebUI_Server::handle_direct_SDFileList(AsyncWebServerRequest* request) {
        if (rejectMotionUpload(request)) {
            return;
        }
        handleFileOps(request, SDVolume);
    }
    void WebUI_Server::handleFileList(AsyncWebServerRequest* request) {
        if (rejectMotionUpload(request)) {
            return;
        }
        handleFileOps(request, LocalFS);
    }

    bool WebUI_Server::rejectMotionUpload(AsyncWebServerRequest* request) {
        if (_rejectedUpload != request) {
            return false;
        }
        _rejectedUpload = nullptr;
        _upload_status = UploadStatus::NONE;
        request->send(503, "text/plain", "Try again when not moving\n");
        return true;
    }

    // File upload
    void WebUI_Server::uploadStart(AsyncWebServerRequest* request, const char* filename, uintmax_t filesize, const Volume& fs) {
        if (inMotionState()) {
            _upload_status   = UploadStatus::FAILED;
            _rejectedUpload = request;
            log_info("Upload rejected - motion active");
            return;
        }

        std::error_code ec;

        // An upload that never finished leaves its file open.  The onDisconnect
        // handler installed below normally closes it, but if that callback is
        // missed for any reason the descriptor stays held for the rest of the
        // session, and with only two SD descriptors that blocks every later
        // upload until the board is restarted.  Reclaim it here as well:
        // whatever it belonged to cannot still be running, because a new upload
        // is starting and only one is tracked at a time.
        if (_uploadFile) {
            log_info("Reclaiming a previous upload that was never closed");
            // Copy the FluidPath rather than slicing it to a plain path: it
            // carries the SD mount, and deleting the stream can otherwise drop
            // the last reference and unmount the card before remove() runs.
            FluidPath stranded = _uploadFile->fpath();
            delete _uploadFile;
            _uploadFile = nullptr;
            // What it left behind is a partial file.  Half a GCode file is
            // worse than none - it will run, and stop somewhere arbitrary - so
            // drop it rather than leave it to be found later.
            std::error_code rec;
            stdfs::remove(stranded, rec);
            HashFS::delete_file(stranded);
        }

        FluidPath fpath { filename, fs, ec };
        if (ec) {
            _upload_status = UploadStatus::FAILED;
            log_info("Upload filesystem inaccessible");
            pushError(request, ESP_ERROR_FILE_CREATION, "Upload rejected, filesystem inaccessible");
            return;
        }

        // Store the directory path of the uploaded file for later listing
        stdfs::path filepath(filename);
        _uploadPath = filepath.parent_path().string();
        if (_uploadPath == ".") {
            _uploadPath = "";  // Root directory
        }

        // LittleFS needs blocks beyond the file's own size for metadata and
        // copy-on-write, so "available" overstates what a write can use.  Keep a
        // reserve: when littlefs does run out, the build we link panics with a
        // divide by zero in its out-of-space log message instead of returning
        // an error, taking the controller down in the middle of the upload.
        // Four blocks of 4096 bytes, the fixed LittleFS block size on ESP32
        // (one flash sector); revisit if the block size ever changes.  SD
        // runs out with an ordinary write error, so it needs no reserve.
        static constexpr size_t UPLOAD_SPACE_RESERVE = 4 * 4096;
        const size_t            reserve              = &fs == &LocalFS ? UPLOAD_SPACE_RESERVE : 0;

        // The free count reads the mounted driver directly, so it fails only
        // when the volume is in trouble - no state to start writing into
        // without knowing how far is safe.
        auto space = stdfs::space(fpath, ec);
        if (ec) {
            _upload_status = UploadStatus::FAILED;
            log_info("Upload cannot determine free space");
            pushError(request, ESP_ERROR_UPLOAD, "Upload rejected, cannot determine free space");
            return;
        }

        // Refuse a declared size that can never fit, even counting what
        // replacing an existing file would give back, before touching that
        // file.  Subtracting the reserve, rather than adding it to filesize,
        // keeps a bogus filesize from wrapping past the comparison.
        std::error_code size_ec;
        auto            existing_size = stdfs::file_size(fpath, size_ec);
        bool            replacing     = !size_ec;
        auto            reclaimable   = space.available + (replacing ? existing_size : 0);
        if (reclaimable < reserve || filesize > reclaimable - reserve) {
            _upload_status = UploadStatus::FAILED;
            log_info("Upload not enough space");
            pushError(request, ESP_ERROR_NOT_ENOUGH_SPACE, "Upload rejected, not enough space");
            return;
        }

        // Remove a file being replaced before opening the new one, and measure
        // the budget after that.  On LittleFS, opening with "w" does not free
        // the old file's blocks: the on-disk metadata keeps referencing them
        // until the new file is closed, so counting them as free let a large
        // replacement run the filesystem dry.  On FAT, "w" truncates on open,
        // so the old contents are gone once the upload starts either way.
        if (replacing) {
            stdfs::remove(fpath, ec);
            if (ec) {
                _upload_status = UploadStatus::FAILED;
                log_info("Upload cannot replace existing file");
                pushError(request, ESP_ERROR_FILE_CREATION, "Upload rejected, cannot replace existing file");
                return;
            }
            HashFS::delete_file(fpath);
            space = stdfs::space(fpath, ec);
            if (ec) {
                _upload_status = UploadStatus::FAILED;
                log_info("Upload cannot determine free space");
                pushError(request, ESP_ERROR_UPLOAD, "Upload rejected, cannot determine free space");
                return;
            }
        }
        if (space.available < reserve || filesize > space.available - reserve) {
            _upload_status = UploadStatus::FAILED;
            log_info("Upload not enough space");
            pushError(request, ESP_ERROR_NOT_ENOUGH_SPACE, "Upload rejected, not enough space");
            return;
        }

        // The budget is enforced as the data arrives (uploadWrite), so it
        // holds whether or not the client declared a size and whether or not
        // the declared size was honest.  It is measured once, so it guards
        // against the upload itself, not against something else writing to
        // the same volume meanwhile; the reserve absorbs small writes such as
        // a settings save, nothing more.
        _uploadBudget  = space.available - reserve;
        _uploadWritten = 0;

        if (_upload_status != UploadStatus::FAILED) {
            //Create file for writing
            try {
                _uploadFile    = new FileStream(fpath, "w");
                _upload_status = UploadStatus::ONGOING;

                // The upload handler is only called while chunks are arriving.
                // If the client goes away mid-transfer - the browser cancels, or
                // the connection drops - it is never called again, so neither
                // uploadEnd() nor uploadStop() runs, and the open file is
                // stranded.  There are only two SD file descriptors and a
                // running job holds one, so a single abandoned upload makes
                // every later upload fail with "no free file descriptors" until
                // the board is restarted.
                //
                // Identify this upload by generation, not by pointer.  By the
                // time the callback runs a later upload may be in progress, and
                // tearing that one down would be worse than the leak - and the
                // pointer cannot tell them apart, because the allocator readily
                // returns the just-freed block for the next upload's stream.
                const uint32_t thisUpload = ++_uploadGeneration;
                request->onDisconnect([thisUpload]() {
                    if (!_uploadFile || _uploadGeneration != thisUpload) {
                        return;  // already finished, or superseded by a later upload
                    }
                    log_info("Upload aborted - discarding partial file");
                    _upload_status = UploadStatus::FAILED;
                    _uploadPath.clear();
                    // If motion is active, discardUploadFile() defers the
                    // close/remove; the next upload reclaims the stranded file.
                    discardUploadFile();
                });
            } catch (const ErrorException& err) {
                _uploadFile    = nullptr;
                _upload_status = UploadStatus::FAILED;
                log_info("Upload failed - cannot create file");
                pushError(request, ESP_ERROR_FILE_CREATION, "File creation failed");
            }
        }
    }

    // Chunks arrive at roughly the TCP segment size, so delaying on every one
    // costs about a millisecond per kilobyte -- seconds on a large file.
    // Bound the gap by elapsed time rather than by a chunk count: how long a
    // chunk takes to write is a property of the card, so a fixed count can run
    // arbitrarily long on a slow one, which is exactly the case this path has
    // to survive.  Time keeps the yield interval the same on any card.
    static constexpr uint32_t UPLOAD_YIELD_INTERVAL_MS = 20;

    void WebUI_Server::uploadWrite(AsyncWebServerRequest* request, uint8_t* buffer, size_t length) {
        if (inMotionState()) {
            _upload_status   = UploadStatus::FAILED;
            _rejectedUpload = request;
            log_info("Upload failed - motion active");
            return;
        }

        static uint32_t last_yield = 0;
        uint32_t        now        = millis();
        if ((uint32_t)(now - last_yield) >= UPLOAD_YIELD_INTERVAL_MS) {
            last_yield = now;
            delay_ms(1);
        }
        if (_uploadFile && _upload_status == UploadStatus::ONGOING) {
            // Stop before the filesystem runs out rather than at it - on
            // LittleFS running out is a panic, not an error.
            if (length > _uploadBudget - _uploadWritten) {
                discardUploadFile();
                _upload_status = UploadStatus::FAILED;
                log_info("Upload failed - not enough space");
                pushError(request, ESP_ERROR_NOT_ENOUGH_SPACE, "Upload failed, not enough space");
                return;
            }
            //no error write post data
            if (length == _uploadFile->write(buffer, length)) {
                _uploadWritten += length;
            } else {
                _upload_status = UploadStatus::FAILED;
                log_info("Upload failed - file write failed");
                pushError(request, ESP_ERROR_FILE_WRITE, "File write failed");
            }
        } else {  //if error set flag UploadStatus::FAILED
            _upload_status = UploadStatus::FAILED;
            log_info("Upload failed - file not open");
            pushError(request, ESP_ERROR_FILE_WRITE, "File not open");
        }
    }

    void WebUI_Server::uploadEnd(AsyncWebServerRequest* request, uintmax_t filesize) {
        if (inMotionState()) {
            _upload_status   = UploadStatus::FAILED;
            _rejectedUpload = request;
            log_info("Upload failed - motion active");
            return;
        }

        //if file is open close it
        if (_uploadFile) {
            //            delete _uploadFile;
            // _uploadFile = nullptr;

            std::string pathname = _uploadFile->fpath();

            // Take the reference to the volume before closing the file, so the
            // mount count never drops to zero here.  Re-establishing it after
            // the close costs a full card re-initialization, and when heap is
            // tight it can fail outright -- which would discard a file that had
            // in fact been written successfully.
            //
            // Copying the file's own FluidPath shares its mount state, so it
            // holds that reference without re-resolving the path.  (Building
            // a new FluidPath from the resolved string re-applied the volume
            // prefix, which is harmless with ESP32's absolute "/littlefs" but
            // doubled the relative "native_localfs" prefix on native ports.)
            FluidPath filepath = _uploadFile->fpath();

            // Ask whether the data actually landed.  write() fills a stdio
            // buffer and reports success for bytes that have not been written
            // yet, so a filesystem that fills up mid-upload is not visible
            // until this flush.  Ignoring it produced a file that stopped
            // half way while the browser was told the upload succeeded.
            bool written_completely = _uploadFile->close();
            if (!written_completely) {
                _upload_status = UploadStatus::FAILED;
                log_info("Upload failed - could not write the whole file");
                pushError(request, ESP_ERROR_FILE_WRITE, "Upload failed, file not completely written");
                // A truncated file is worse than none: half a preferences.json
                // is not something WebUI can read back.
                discardUploadFile();
                return;
            }

            log_debug("pathname " << pathname);

            // Check size.  The stream is closed but kept until here, so a
            // mismatch is discarded the same way as every other failure.
            if (filesize) {
                // file_size() throws std::filesystem_error, which an
                // ErrorException handler does not catch: use the error_code form.
                std::error_code size_ec;
                uintmax_t       actual_size = stdfs::file_size(filepath, size_ec);
                if (size_ec) {
                    actual_size = 0;
                }

                if (filesize != actual_size) {
                    _upload_status = UploadStatus::FAILED;
                    pushError(request, ESP_ERROR_UPLOAD, "File upload mismatch");
                    log_info("Upload failed - size mismatch - exp " << filesize << " got " << actual_size);
                    // Not the file the client sent, so do not leave it to be run.
                    discardUploadFile();
                    return;
                }
            }
            delete _uploadFile;
            _uploadFile = nullptr;
            HashFS::rehash_file(filepath);
        } else {
            _upload_status = UploadStatus::FAILED;
            log_info("Upload failed - file not open");
            pushError(request, ESP_ERROR_FILE_CLOSE, "File close failed");
        }
        if (_upload_status == UploadStatus::ONGOING) {
            _upload_status = UploadStatus::SUCCESSFUL;
        } else {
            _upload_status = UploadStatus::FAILED;
            pushError(request, ESP_ERROR_UPLOAD, "Upload error 8");
        }
    }
    void WebUI_Server::uploadStop() {
        _upload_status = UploadStatus::FAILED;
        _uploadPath.clear();  // Clear stored upload path on failure
        if (_uploadFile && !inMotionState()) {
            log_info("Upload cancelled");
            discardUploadFile();
        }
    }
    void WebUI_Server::uploadCheck(AsyncWebServerRequest* request) {
        if (_upload_status == UploadStatus::FAILED) {
            if (_rejectedUpload != request) {
                cancelUpload(request);
            }
            if (_uploadFile && !inMotionState()) {
                discardUploadFile();
            }
        }
    }

    // Close the upload's file and remove it - a partial upload is worse than
    // none, particularly for GCode.  Hold the FluidPath, not a sliced
    // std::filesystem::path: it carries the SD mount, and deleting the stream
    // can otherwise drop the last reference and unmount the card before
    // remove() runs, leaving the file where it was meant to be removed.
    void WebUI_Server::discardUploadFile() {
        if (!_uploadFile) {
            _upload_status = UploadStatus::FAILED;
            return;
        }
        if (inMotionState()) {
            _upload_status = UploadStatus::FAILED;
            return;
        }

        FluidPath filepath = _uploadFile->fpath();
        delete _uploadFile;
        _uploadFile = nullptr;
        std::error_code ec;
        stdfs::remove(filepath, ec);
        HashFS::delete_file(filepath);
    }

    void WebUI_Server::poll() {
        static uint32_t start_time = millis();
#if !HOSTED
        pollAsyncWifiScan();
#endif
#ifdef HAVE_DNS
        if (WiFi.getMode() == WIFI_AP) {
            dnsServer.processNextRequest();
        }
#endif
        if (_schedule_reboot and _schedule_reboot_time == millis()) {
            _schedule_reboot = false;
            protocol_send_event(&fullResetEvent);
        }
        if ((millis() - start_time) > 10000) {
            uint32_t heapsize = xPortGetFreeHeapSize();
            log_verbose("memory: " << heapsize << " min: " << heapLowWater);
            if (_socket_server) {
                _socket_server->cleanupClients(WEBUI_MAX_WS_CLIENTS);
                WSChannels::sendPing();
                // Clean up channels whose socket died without a DISCONNECT event.
                // Only silent-AND-disconnected channels are reaped, so the 60 s
                // window is just debounce against a slow initial handshake.
                WSChannels::reapStaleChannels(_socket_server, 60 * 1000);
            }
            start_time = millis();
        }
    }

    //check authentication
    AuthenticationLevel WebUI_Server::is_authenticated() {
#ifdef ENABLE_AUTHENTICATION
        if (_webserver->hasHeader("Cookie")) {
            std::string cookie(_webserver->header("Cookie").c_str());
            size_t      pos = cookie.find("ESPSESSIONID=");
            if (pos != std::string::npos) {
                size_t      pos2      = cookie.find(";", pos);
                std::string sessionID = cookie.substr(pos + strlen("ESPSESSIONID="), pos2);
                IPAddress   ip        = _webserver->client().remoteIP();
                //check if cookie can be reset and clean table in same time
                return ResetAuthIP(ip, sessionID.c_str());
            }
        }
        return AuthenticationLevel::LEVEL_GUEST;
#else
        return AuthenticationLevel::LEVEL_ADMIN;
#endif
    }

#ifdef ENABLE_AUTHENTICATION

    //add the information in the linked list if possible
    bool WebUI_Server::AddAuthIP(AuthenticationIP* item) {
        if (_nb_ip > MAX_AUTH_IP) {
            return false;
        }
        item->_next = _head;
        _head       = item;
        _nb_ip++;
        return true;
    }

    //Session ID based on IP and time using 16 char
    const char* WebUI_Server::create_session_ID() {
        static char sessionID[17];
        //reset SESSIONID
        for (size_t i = 0; i < 17; i++) {
            sessionID[i] = '\0';
        }
        //get time
        uint32_t now = millis();
        //get remote IP
        IPAddress remoteIP = _webserver->client().remoteIP();
        //generate SESSIONID
        if (0 > snprintf(sessionID,
                         17,
                         "%02X%02X%02X%02X%02X%02X%02X%02X",
                         remoteIP[0],
                         remoteIP[1],
                         remoteIP[2],
                         remoteIP[3],
                         (uint8_t)((now >> 0) & 0xff),
                         (uint8_t)((now >> 8) & 0xff),
                         (uint8_t)((now >> 16) & 0xff),
                         (uint8_t)((now >> 24) & 0xff))) {
            strcpy(sessionID, "NONE");
        }
        return sessionID;
    }

    bool WebUI_Server::ClearAuthIP(IPAddress ip, const char* sessionID) {
        AuthenticationIP* current  = _head;
        AuthenticationIP* previous = NULL;
        bool              done     = false;
        while (current) {
            if ((ip == current->ip) && (strcmp(sessionID, current->sessionID) == 0)) {
                //remove
                done = true;
                if (current == _head) {
                    _head = current->_next;
                    _nb_ip--;
                    delete current;
                    current = _head;
                } else {
                    previous->_next = current->_next;
                    _nb_ip--;
                    delete current;
                    current = previous->_next;
                }
            } else {
                previous = current;
                current  = current->_next;
            }
        }
        return done;
    }

    //Get info
    AuthenticationIP* WebUI_Server::GetAuth(IPAddress ip, const char* sessionID) {
        AuthenticationIP* current = _head;
        //AuthenticationIP * previous = NULL;
        while (current) {
            if (ip == current->ip) {
                if (strcmp(sessionID, current->sessionID) == 0) {
                    //found
                    return current;
                }
            }
            //previous = current;
            current = current->_next;
        }
        return NULL;
    }

    //Review all IP to reset timers
    AuthenticationLevel WebUI_Server::ResetAuthIP(IPAddress ip, const char* sessionID) {
        AuthenticationIP* current  = _head;
        AuthenticationIP* previous = NULL;
        while (current) {
            if ((millis() - current->last_time) > 360000) {
                //remove
                if (current == _head) {
                    _head = current->_next;
                    _nb_ip--;
                    delete current;
                    current = _head;
                } else {
                    previous->_next = current->_next;
                    _nb_ip--;
                    delete current;
                    current = previous->_next;
                }
            } else {
                if (ip == current->ip && strcmp(sessionID, current->sessionID) == 0) {
                    //reset time
                    current->last_time = millis();
                    return (AuthenticationLevel)current->level;
                }
                previous = current;
                current  = current->_next;
            }
        }
        return AuthenticationLevel::LEVEL_GUEST;
    }
#endif

    ModuleFactory::InstanceBuilder<WebUI_Server> __attribute__((init_priority(108))) webui_server_module("webuiserver", true);
}
