// Copyright (c) 2022 Mitch Bradley
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

#include "FluidPath.h"
#include "Driver/sdspi.h"
#include "Config.h"
#include "Error.h"
#include "Machine/MachineConfig.h"
#include "FluidError.hpp"
#include "HashFS.h"
#include "string_util.h"
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include "Arduino.h"

Volume SDVolume { "sd" };
Volume LocalFS { "localfs" };
Volume MacrosFS { "macros", "/macros" };

namespace {
    SemaphoreHandle_t sd_lifecycle_lock = xSemaphoreCreateMutex();
    uint32_t          sd_mount_users    = 0;

    // Set when a mount attempt fails, so repeated requests do not each pay for
    // a full card initialisation.  Cleared on the next success.
    std::error_code       sd_failed_ec;
    uint32_t              sd_failed_at         = 0;
    constexpr uint32_t    sd_retry_holdoff_ms  = 3000;

    // Waiting forever for this lock is not safe.  It is taken by whichever task
    // wants the card, and a slow or failing card holds it for as long as the
    // mount takes.  A web request blocked behind a mount running on the polling
    // task sat there past the task watchdog timeout and rebooted the board -
    // the watchdog then names async_tcp as the task that failed to check in,
    // while the task actually running is the one holding the lock.  Give up
    // instead, and report the card as unavailable.
    constexpr TickType_t sd_lock_timeout = pdMS_TO_TICKS(2000);

    class SDLock {
    public:
        explicit SDLock(SemaphoreHandle_t lock, TickType_t timeout = sd_lock_timeout) : _lock(lock) {
            _locked = _lock && xSemaphoreTake(_lock, timeout) == pdTRUE;
        }

        SDLock(const SDLock&)            = delete;
        SDLock& operator=(const SDLock&) = delete;
        SDLock(SDLock&&)                 = delete;
        SDLock& operator=(SDLock&&)      = delete;

        ~SDLock() {
            if (_locked) {
                xSemaphoreGive(_lock);
            }
        }

        bool locked() const { return _locked; }

    private:
        SemaphoreHandle_t _lock   = nullptr;
        bool              _locked = false;
    };

    std::error_code sd_lock_error() {
        return std::make_error_code(std::errc::not_enough_memory);
    }
}

// SDMountState manages the SD card mount/unmount lifecycle. FluidPath copies
// share a state, while independently created paths may have separate states.
// The protected user count keeps the card mounted until the last state exits.
SDMountState::SDMountState() {
    SDLock lock(sd_lifecycle_lock);
    if (!lock.locked()) {
        throw stdfs::filesystem_error { "Failed to lock SD card mount state", sd_lock_error() };
    }

    if (sd_mount_users == 0) {
        // A card that cannot be initialised takes a long time to fail, and
        // sd_mount() tries twice.  WebUI asks for a directory listing every few
        // seconds, and each attempt runs on the network task, which the task
        // watchdog watches - so an unreadable card used to reboot the board
        // over and over rather than simply reporting that it is unusable.
        // Remember a failure briefly and fail fast within that window.  The
        // window is short enough that swapping in a working card still gets
        // picked up on the next attempt.
        if (sd_failed_ec && (millis() - sd_failed_at) < sd_retry_holdoff_ms) {
            throw stdfs::filesystem_error { "Failed to mount SD card", sd_failed_ec };
        }
        auto ec = sd_mount();
        if (ec) {
            sd_failed_ec = ec;
            sd_failed_at = millis();
            throw stdfs::filesystem_error { "Failed to mount SD card", ec };
        }
        sd_failed_ec = {};
    }
    ++sd_mount_users;
}

SDMountState::~SDMountState() {
    SDLock lock(sd_lifecycle_lock);
    if (lock.locked() && sd_mount_users && --sd_mount_users == 0) {
        sd_unmount();
    }
}

const std::string FluidPath::canonPath(std::string_view filename, const Volume& defaultFs) {
    std::string ret;
    //    log_debug("fn " << filename << " fs " << defaultFs.name);
    if (filename.empty()) {
        ret = defaultFs.prefix;
        return ret;
    }

    // A std::filesystem::path with a trailing slash (except for just "/")
    // is considered to be a path with an empty final component, not a
    // final directory component.  That causes problems when trying to
    // determine the file type, so we remove trailing slases.
    while (filename.length() > 1 && filename[filename.length() - 1] == '/') {
        filename.remove_suffix(1);
    }

    // A path that already begins with a volume's prefix has been resolved
    // before; return it unchanged, so that resolving is idempotent.  On ESP32
    // the prefixes ("/littlefs", "/sd") are absolute and the volume-name
    // check below already maps them to themselves, but on native ports they
    // are relative ("native_localfs", "native_sd"), and re-resolving one
    // used to prepend the default volume's prefix a second time.
    for (const Volume* v : { &LocalFS, &SDVolume }) {
        const std::string& prefix = v->prefix;
        if (!prefix.empty() && filename.substr(0, prefix.length()) == prefix &&
            (filename.length() == prefix.length() || filename[prefix.length()] == '/')) {
            ret = filename;
            return ret;
        }
    }

    if (filename[0] == '/') {
        auto        pos = filename.find('/', 1);
        std::string fsname;
        std::string tail;
        if (pos != std::string::npos) {
            fsname = filename.substr(1, pos - 1);
            tail   = filename.substr(pos);
        } else {
            fsname = filename.substr(1);
            tail   = "";
        }
        //            log_debug("FS " << fsname << " tail " << tail << " fn " << filename);
        if (string_util::equal_ignore_case(fsname, LocalFS.name) || string_util::equal_ignore_case(fsname, "spiffs") ||
            string_util::equal_ignore_case(fsname, "littlefs")) {
            ret = LocalFS.prefix;
            ret += tail;
            return ret;
        }
        if (string_util::equal_ignore_case(fsname, SDVolume.name)) {
            ret = SDVolume.prefix;
            ret += tail;
            return ret;
        }
        if (string_util::equal_ignore_case(fsname, MacrosFS.name)) {
            ret = MacrosFS.prefix;
            ret += tail;
            return ret;
        }
        ret = defaultFs.prefix;
        ret += filename;
        return ret;
    }

    // The pathname did not begin with /
    ret = defaultFs.prefix;
    ret += "/";
    ret += filename;
    return ret;
}

FluidPath::FluidPath(const std::string_view name, const Volume& fs, std::error_code* ecptr) : stdfs::path(canonPath(name, fs)) {
    // An unmounted volume has an empty prefix, so its paths come out as "" or
    // "/" with no volume component.  Report that instead of reading past the end.
    if (empty() || (has_root_directory() && relative_path().empty())) {
        std::error_code ec = FluidError::FsNotMounted;
        if (ecptr) {
            *ecptr = ec;
            return;
        }
        throw stdfs::filesystem_error { "Filesystem not mounted", name, ec };
    }
    auto it = ++begin();  // The first component after the root, e.g. "sd"
    _isSD   = it != end() && *it == "sd";

    if (_isSD) {
        if (!config->_sdCard->config_ok) {
            std::error_code ec = FluidError::SDNotConfigured;
            if (ecptr) {
                *ecptr = ec;
                return;
            }
            throw stdfs::filesystem_error { "SD card is inaccessible", name, ec };
        }
        try {
            _sd_mount_state = std::make_shared<SDMountState>();
        } catch (const stdfs::filesystem_error& ex) {
            if (ecptr) {
                *ecptr = ex.code();
                return;
            }
            throw stdfs::filesystem_error { "SD card is inaccessible", name, ex.code() };
        }
    }
}
