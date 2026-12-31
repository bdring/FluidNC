#include "HashFS.h"
#include <algorithm>
#include <cctype>
#include "FileStream.h"
#include "SHA256.h"
#include "Driver/watchdog.h"
#include "Driver/macrofs.h"
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

std::map<std::string, std::string> HashFS::localFsHashes;
std::string                        HashFS::_uiDir;
bool                               HashFS::_enabled = false;
uint32_t                           HashFS::_generation = 0;

// The map and _uiDir are used by the web server task and by file
// commands on the protocol task.  The lock is held only for those, never
// across file I/O - hashing a large file on SD takes a while.  Since a
// hash is computed unlocked, every invalidation or store bumps _generation,
// and a hash is only stored if neither happened while it was computed.
namespace {
    SemaphoreHandle_t hash_mutex = xSemaphoreCreateMutex();

    struct Lock {
        Lock() { xSemaphoreTake(hash_mutex, portMAX_DELAY); }
        ~Lock() { xSemaphoreGive(hash_mutex); }
    };
}

static char hexNibble(uint8_t i) {
    return "0123456789ABCDEF"[i & 0xf];
}

static Error hashFile(const std::filesystem::path& ipath, std::string& str) {  // No ESP command
    uint8_t shaResult[32];

    try {
        FileStream inFile { ipath.string(), "r" };
        uint8_t    buf[512];
        int        len;

        SHA256_CTX ctx;
        sha256_init(&ctx);

        // read() returns -1 on an error, which must not become a huge size_t
        while ((len = inFile.read(buf, 512)) > 0) {
            sha256_update(&ctx, buf, len);
            feed_watchdog();
        }
        sha256_final(&ctx, shaResult);
    } catch (const ErrorException& err) {
        log_debug("Cannot hash file " << ipath.string());
        return Error::FsFailedOpenFile;
    }

    str = '"';
    for (int i = 0; i < 32; i++) {
        uint8_t b = shaResult[i];
        str += hexNibble(b >> 4);
        str += hexNibble(b);
    }
    str += '"';

    return Error::Ok;
}

void HashFS::report_change() {
    // A macro-editing WebUI upload (preferences.json/macrocfg.json) is
    // just an ordinary LocalFS write as far as HashFS is concerned --
    // drop the cached macro list so /macros picks up the change on its
    // next directory listing (see macrofs_invalidate()'s comment).
    macrofs_invalidate();
    log_msg("Files changed");
}

// Top-level LocalFS files are keyed by bare filename, which is what
// showLocalFSHashes and the WebUI have always seen.  Files under
// HTTP/UIDir, which can be on SD, are keyed by full path so they cannot
// collide with a top-level LocalFS name.
//
// FAT, on SD, ignores case, so /sd/ui/ABC/app.js and /sd/ui/abc/app.js are
// one file and must be one key.  SD paths are compared in lower case.
static std::string norm(std::string s) {
    if (s == "/sd" || s.rfind("/sd/", 0) == 0) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
    }
    return s;
}

std::string HashFS::key(const std::filesystem::path& path) {
    return file_is_hashable(path) ? path.filename().string() : norm(path.string());
}

// Caller holds the lock
void HashFS::erase_locked(const std::filesystem::path& path) {
    // Only paths that can be cached count as invalidations, so that other
    // SD activity does not abort hashes in progress.
    bool cached = file_is_hashable(path) || in_ui_dir_locked(path);
    localFsHashes.erase(key(path));

    // The path might be a directory that was removed or renamed, so drop
    // any full-path entries beneath it.
    std::string prefix = norm(path.string()) + "/";
    for (auto it = localFsHashes.lower_bound(prefix); it != localFsHashes.end() && it->first.rfind(prefix, 0) == 0;) {
        it     = localFsHashes.erase(it);
        cached = true;
    }
    if (cached) {
        ++_generation;
    }
}

void HashFS::delete_file(const std::filesystem::path& path, bool report) {
    {
        Lock lock;
        erase_locked(path);
    }
    if (report) {
        report_change();
    }
}

bool HashFS::file_is_hashable(const std::filesystem::path& path) {
    uint32_t count = 0;
    for (auto it = path.begin(); it != path.end(); ++it) {
        ++count;
    }
    // The first component is "/", then e.g. "littlefs", then
    // the filename.  If there are more components, there is
    // a subdirectory and we do not hash it.
    if (count != 3) {
        return false;
    }
    auto fsname = *++path.begin();
    return fsname == "littlefs" || fsname == "spiffs" || fsname == "localfs";
}

// Caller holds the lock
bool HashFS::in_ui_dir_locked(const std::filesystem::path& path) {
    if (_uiDir.empty()) {
        return false;
    }
    return norm(path.string()).rfind(_uiDir + "/", 0) == 0;
}

bool HashFS::in_ui_dir(const std::filesystem::path& path) {
    Lock lock;
    return in_ui_dir_locked(path);
}

// Caller holds the lock.  Under HTTP/UIDir each WebUI's index is always
// cached -- the / redirect and a reload during motion need it.  A WebUI's
// other files are cached too, so that its assets can also be revalidated
// (304) during motion and aren't read twice per request, but only up to
// maxUiFiles of them in all, so that many or uniquely named files can't
// grow the cache without bound.
static constexpr size_t maxUiFiles = 64;

bool HashFS::ui_index_locked(const std::filesystem::path& path) {
    if (!in_ui_dir_locked(path)) {
        return false;
    }
    std::string rest  = norm(path.string()).substr(_uiDir.length() + 1);  // "<name>/<file>"
    auto        slash = rest.find('/');
    if (slash == 0 || slash == std::string::npos) {
        return false;
    }
    std::string file = rest.substr(slash + 1);
    return file == "index.html" || file == "index.html.gz";
}

// Caller holds the lock
bool HashFS::cacheable_locked(const std::filesystem::path& path) {
    if (!_enabled) {
        return false;
    }
    if (file_is_hashable(path) || ui_index_locked(path)) {
        return true;
    }
    if (!in_ui_dir_locked(path)) {
        return false;
    }
    if (localFsHashes.count(key(path))) {
        return true;  // already counted
    }
    std::string prefix = _uiDir + "/";
    size_t      count  = 0;
    for (auto it = localFsHashes.lower_bound(prefix); it != localFsHashes.end() && it->first.rfind(prefix, 0) == 0; ++it) {
        if (!ui_index_locked(it->first)) {
            ++count;
        }
    }
    return count < maxUiFiles;
}

std::string HashFS::ui_dir() {
    Lock lock;
    return _uiDir;
}

// Each WebUI's index.html[.gz] is hashed ahead of time, like top-level
// LocalFS files, so that a reload can be answered with a 304 - including
// during motion - without reading the file.
void HashFS::hash_ui_indexes() {
    auto dir = ui_dir();
    if (dir.empty()) {
        return;
    }
    // The FluidPath keeps an SD volume mounted while hashing
    std::error_code ec;
    FluidPath       fpath { dir, LocalFS, ec };
    if (ec) {
        return;
    }
    stdfs::directory_iterator it { fpath, ec }, end;
    if (ec) {
        log_debug("HashFS: cannot list " << dir);
        return;
    }
    // The error_code forms throughout: a card pulled mid-walk must not
    // throw, since this can run in an async_tcp callback.
    for (; !ec && it != end; it.increment(ec)) {
        std::error_code fec;
        if (it->is_directory(fec)) {
            for (const char* name : { "index.html", "index.html.gz" }) {
                auto index = it->path() / name;
                if (stdfs::exists(index, fec)) {
                    rehash_file(index, false);
                }
            }
        }
    }
}

void HashFS::set_ui_dir(const std::string& path) {
    {
        Lock lock;
        if (norm(path) == _uiDir) {
            return;
        }
        ++_generation;
        // Forget the old directory's hashes, so they are neither listed nor
        // reused if it is selected again later.
        if (!_uiDir.empty()) {
            std::string prefix = _uiDir + "/";
            for (auto it = localFsHashes.lower_bound(prefix); it != localFsHashes.end() && it->first.rfind(prefix, 0) == 0;) {
                it = localFsHashes.erase(it);
            }
        }
        _uiDir = norm(path);
    }
    // The indexes are hashed by hash_all() at startup.  After a change,
    // each is hashed on its first request - not here, since this can be
    // called during motion, when the files must not be read.
}

// The hashes are only used by the HTTP server, so there is no point
// computing them unless it is running.
void HashFS::enable(bool on) {
    Lock lock;
    ++_generation;
    _enabled = on;
    if (!on) {
        localFsHashes.clear();
    }
}

void HashFS::rehash_file(const std::filesystem::path& path, bool report) {
    // Retry if something was invalidated while hashing - the file itself
    // may have changed.  Invalidations are rare, so a few tries is plenty,
    // and giving up leaves no hash, which is safe: no ETag, never a stale one.
    bool done = false;
    for (int tries = 0; !done && tries < 3; ++tries) {
        uint32_t generation;
        {
            Lock lock;
            if (!cacheable_locked(path)) {
                erase_locked(path);
                done = true;
                break;
            }
            generation = _generation;
        }
        std::string hash;
        bool        hashed = hashFile(path, hash) == Error::Ok;

        Lock lock;
        if (generation == _generation) {
            if (hashed) {
                // A store counts as an invalidation too: another hash of
                // this file that started earlier, possibly while it was
                // still being written, must not overwrite this one.
                ++_generation;
                localFsHashes[key(path)] = hash;
            } else {
                erase_locked(path);
            }
            done = true;
        }
    }
    if (!done) {
        Lock lock;
        erase_locked(path);  // Do not leave an older hash behind
    }
    if (report) {
        report_change();
    }
}
void HashFS::rename_file(const std::filesystem::path& ipath, const std::filesystem::path& opath, bool report) {
    delete_file(ipath, false);
    std::error_code ec;
    if (stdfs::is_directory(opath, ec)) {
        delete_file(opath, false);
        // The renamed directory might be, contain, or be inside HTTP/UIDir
        auto dir = ui_dir() + "/";
        auto o   = norm(opath.string()) + "/";
        if (dir != "/" && (dir.rfind(o, 0) == 0 || o.rfind(dir, 0) == 0)) {
            hash_ui_indexes();
        }
        if (report) {
            report_change();
        }
    } else {
        rehash_file(opath, report);
    }
}

void HashFS::hash_all() {
    {
        Lock lock;
        ++_generation;
        localFsHashes.clear();
        if (!_enabled) {
            return;
        }
    }

    std::error_code ec;
    {
        FluidPath lfspath { "", LocalFS, ec };
        if (!ec) {
            auto iter = stdfs::directory_iterator { lfspath, ec };
            if (ec) {
                if (ec == std::errc::no_such_file_or_directory) {
                    log_debug("HashFS: LocalFS unavailable at " << lfspath.string());
                } else {
                    log_error(lfspath.string() << " " << ec.message());
                }
            } else {
                for (auto const& dir_entry : iter) {
                    if (!dir_entry.is_directory()) {
                        rehash_file(dir_entry, false);
                    }
                }
            }
        }
    }

    hash_ui_indexes();
}

std::map<std::string, std::string> HashFS::hashes() {
    Lock lock;
    return localFsHashes;
}

std::string HashFS::hash(const std::filesystem::path& path, bool useCacheOnly /*= false*/) {
    bool     on;
    uint32_t generation;
    {
        Lock lock;
        auto it = localFsHashes.find(key(path));
        if (it != localFsHashes.end()) {
            return it->second;
        }
        on         = _enabled;
        generation = _generation;
    }
    // Top-level LocalFS files are normally all cached, so a miss means the
    // file does not exist - unless caching is disabled.
    if ((!on || !file_is_hashable(path)) && !useCacheOnly) {
        std::string theHash;
        if (hashFile(path, theHash) == Error::Ok && on) {
            // First request for a file under HTTP/UIDir, or an index
            // missed because the card was absent at startup.
            Lock lock;
            // Never overwrite: an entry that appeared meanwhile came from
            // rehash_file(), whose caller has just changed the file, so it
            // is newer than what was read here.
            if (generation == _generation && cacheable_locked(path) && localFsHashes.try_emplace(key(path), theHash).second) {
                ++_generation;
            }
        }
        return theHash;
    }
    return std::string();
}
