// Copyright (c) 2026 Mitch Bradley
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

// A read-only ESP-IDF VFS driver, mounted at "/macros" (see
// Driver/macrofs.h and FluidPath.h's MacrosFS), that presents the macro
// buttons configured via WebUI as ordinary "<name>.nc" files. Because
// it's a real esp_vfs_t registered the same way SD/LocalFS's own
// filesystems are, every existing std::filesystem-based code path
// (listGCodeFiles(), openFile()/showFile(), runFile()/InputFile()/
// Job::nest() in FileCommands.cpp) lists, previews, and runs macros
// with no changes of their own -- that's the whole point of doing this
// as a mountable filesystem instead of scattering "/macros" special
// cases through those functions.
//
// Two macro sources are merged, v3 taking precedence on a name clash
// (the clashing v2 entry gets "_v2" appended to its name so both stay
// reachable):
//   - /preferences.json (WebUI v3): {"settings": {"...", "macros":
//     [{"name":, "action":, "type": "FS"|"SD"|"CMD"}, ...], ...}}
//   - /macrocfg.json (WebUI v2): [{"name":, "filename":, "target":
//     "ESP"|"SD"|"URI"}, ...] -- URI entries are skipped; there's
//     nothing gcode-like to run for a URI target.
// Neither file present is not an error -- the macro list is just empty.
//
// A macro's synthetic file content depends on its type: FS/SD-type
// macros already name a real file, so opening "/macros/<name>.nc"
// passes reads straight through to that real file (via a raw POSIX
// fd, not a full read-into-RAM copy, so large gcode files stream fine).
// CMD-type macros have no backing file -- their "content" is the
// literal command text itself, served as if it were a one-line gcode
// file.
//
// The parsed macro list is cached (reparsing on every single directory
// listing would be wasteful, if harmless) and dropped by
// macrofs_invalidate(), called from HashFS::report_change() -- which
// already fires whenever a LocalFS file is written, including a WebUI
// upload of a new preferences.json/macrocfg.json.
#include "Driver/macrofs.h"

#include "FluidPath.h"
#include "FileStream.h"
#include "string_util.h"
#include "Logging.h"

#include <JsonListener.h>
#include <JsonStreamingParser.h>

#include "esp_vfs.h"

// Not declared in every ESP-IDF version this file gets built against
// (present on the P4 envs' newer pioarduino/espressif core, absent on
// plain esp32/esp32s3's older-pinned one) -- defining it as a no-op bit
// when missing keeps macrofs_mount() portable; macrofs_open_p() enforces
// read-only itself directly rather than depending on this flag's dispatcher-
// level rejection, since it isn't available everywhere.
#ifndef ESP_VFS_FLAG_READONLY_FS
#    define ESP_VFS_FLAG_READONLY_FS 0
#endif

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>

#include <string>
#include <vector>

namespace {
    struct MacroEntry {
        std::string name;
        bool        isCmd;   // true: `content` is the literal payload; false: `content` is a real path to proxy ("/sd/..." or "/localfs/...")
        std::string content;
    };

    std::vector<MacroEntry> s_macros;
    bool                    s_loaded = false;

    void upsert(std::vector<MacroEntry>& list, const std::string& name, bool isCmd, const std::string& content) {
        // Last-one-wins for a duplicate name within the same source file.
        for (auto& m : list) {
            if (m.name == name) {
                m.isCmd   = isCmd;
                m.content = content;
                return;
            }
        }
        list.push_back({ name, isCmd, content });
    }

    // Joins a Volume root ("/sd" or "/localfs") with a macro's own
    // filename/action field, which some sources give with a leading
    // slash and others without.
    std::string joinRoot(const std::string& root, const std::string& tail) {
        if (!tail.empty() && tail.front() == '/') {
            return root + tail;
        }
        return root + "/" + tail;
    }

    // preferences.json (WebUI v3): a single object whose top-level
    // "settings" key holds (amongst everything else) a "macros" array
    // of {name, action, type} objects -- i.e. "macros" is at depth 2,
    // not depth 1: {"settings": {..., "macros": [{...}, ...], ...}}.
    class PreferencesListener : public JsonListener {
    public:
        explicit PreferencesListener(std::vector<MacroEntry>& out) : _out(out) {}

        void whitespace(char c) override {}
        void startDocument() override {
            _level    = 0;
            _inMacros = false;
        }
        void startArray() override {}
        void endArray() override {
            if (_level == 2) {
                _inMacros = false;
            }
        }
        void startObject() override {
            if (_inMacros && _level == 2) {
                // Entering one element of the macros array -- clear
                // per-entry state so a field missing from this entry
                // can't leak a stale value from the previous one.
                _name.clear();
                _action.clear();
                _type.clear();
            }
            ++_level;
        }
        void endObject() override {
            --_level;
            if (_inMacros && _level == 2) {
                if (_type == "FS") {
                    upsert(_out, _name, false, joinRoot("/localfs", _action));
                } else if (_type == "SD") {
                    upsert(_out, _name, false, joinRoot("/sd", _action));
                } else if (_type == "CMD") {
                    std::string cmd = _action;
                    if (cmd.empty() || cmd.back() != '\n') {
                        cmd += '\n';
                    }
                    upsert(_out, _name, true, cmd);
                }
                // Anything else (unrecognized type, or a malformed
                // entry missing "name") is silently skipped.
            }
        }
        void key(String key) override {
            _key = key;
            if (_level == 2 && _key == "macros") {
                _inMacros = true;
            }
        }
        void value(String value) override {
            if (!_inMacros || _level != 3) {
                return;
            }
            std::string v = value.c_str();
            if (_key == "name") {
                _name = v;
            } else if (_key == "action") {
                _action = v;
            } else if (_key == "type") {
                _type = v;
            }
        }
        void endDocument() override {}

    private:
        std::vector<MacroEntry>& _out;
        int                      _level    = 0;
        bool                     _inMacros = false;
        String                   _key;
        std::string              _name, _action, _type;
    };

    // macrocfg.json (WebUI v2): a flat array of {name, filename, target}
    // objects -- no wrapping object, unlike preferences.json.
    class MacroCfgListener : public JsonListener {
    public:
        explicit MacroCfgListener(std::vector<MacroEntry>& out) : _out(out) {}

        void whitespace(char c) override {}
        void startDocument() override { _level = 0; }
        void startArray() override {}
        void endArray() override {}
        void startObject() override {
            if (_level == 0) {
                _name.clear();
                _filename.clear();
                _target.clear();
            }
            ++_level;
        }
        void endObject() override {
            --_level;
            if (_level == 0) {
                if (_target == "ESP") {
                    upsert(_out, _name, false, joinRoot("/localfs", _filename));
                } else if (_target == "SD") {
                    upsert(_out, _name, false, joinRoot("/sd", _filename));
                }
                // URI (or anything else): skip -- no gcode-like content
                // to run for a URI target.
            }
        }
        void key(String key) override { _key = key; }
        void value(String value) override {
            if (_level != 1) {
                return;
            }
            std::string v = value.c_str();
            if (_key == "name") {
                _name = v;
            } else if (_key == "filename") {
                _filename = v;
            } else if (_key == "target") {
                _target = v;
            }
        }
        void endDocument() override {}

    private:
        std::vector<MacroEntry>& _out;
        int                      _level = 0;
        String                   _key;
        std::string              _name, _filename, _target;
    };

    // Feeds `path` (a plain LocalFS path -- see FileStream's default
    // Volume) through `listener` a byte at a time. A missing/unreadable
    // file just means "no macros from this source", not an error.
    void parseJsonFile(const char* path, JsonListener& listener) {
        try {
            FileStream           file { path, "r" };
            JsonStreamingParser  parser;
            parser.setListener(&listener);
            char c;
            while (file.read(&c, 1) == 1) {
                parser.parse(c);
            }
        } catch (...) {}
    }

    void macrofsLoad() {
        std::vector<MacroEntry> v3;
        PreferencesListener     p3(v3);
        parseJsonFile("/preferences.json", p3);

        std::vector<MacroEntry> v2;
        MacroCfgListener        p2(v2);
        parseJsonFile("/macrocfg.json", p2);

        s_macros = std::move(v3);
        for (auto& m : v2) {
            for (auto& existing : s_macros) {
                if (existing.name == m.name) {
                    m.name += "_v2";
                    break;
                }
            }
            s_macros.push_back(std::move(m));
        }
        s_loaded = true;
    }

    void ensureLoaded() {
        if (!s_loaded) {
            macrofsLoad();
        }
    }

    // Strips the leading '/' and a trailing ".nc" (added by
    // macrofs_readdir_p() below) from a path handed to us by the VFS
    // dispatcher, e.g. "/Home.nc" -> "Home".
    std::string macroNameFromPath(const char* path) {
        std::string s(path);
        if (!s.empty() && s.front() == '/') {
            s.erase(0, 1);
        }
        if (string_util::ends_with_ignore_case(s, ".nc")) {
            s.erase(s.size() - 3);
        }
        return s;
    }

    const MacroEntry* findMacro(const std::string& name) {
        ensureLoaded();
        for (auto& m : s_macros) {
            if (m.name == name) {
                return &m;
            }
        }
        return nullptr;
    }

    // ---- Open file table ----
    // Macro files are opened rarely (a gcode preview, or "run this
    // macro") and briefly, so a small fixed table is plenty; unlike
    // SD/LocalFS there's no expectation of many macros open at once.
    constexpr int kMaxOpenMacroFiles = 4;

    struct OpenMacroFile {
        bool inUse = false;
        bool isCmd = false;
        // Passthrough (FS/SD-backed) state:
        int       realFd = -1;
        FluidPath realPath;  // keeps the volume mounted for the fd's lifetime -- see FileStream's own _fpath member for the same reasoning
        // Synthetic (CMD) state:
        std::string content;
        size_t      pos = 0;
    };

    OpenMacroFile s_open[kMaxOpenMacroFiles];

    // A DIR* handed back by opendir_p() must have this generic DIR as
    // its first member -- see sys/dirent.h's comment that "remaining
    // fields are defined by VFS implementation".
    struct MacrosDir {
        DIR           dir;
        size_t        index = 0;
        struct dirent entry;
    };

    int macrofs_open_p(void* ctx, const char* path, int flags, int mode) {
        (void)ctx;
        (void)mode;
        // On IDF versions new enough to have ESP_VFS_FLAG_READONLY_FS (see
        // macrofs_mount()'s comment), the dispatcher already rejects
        // O_WRONLY/O_RDWR/O_CREAT before this is even called -- but check
        // directly too rather than depending on that, since the flag isn't
        // available everywhere this file gets built.
        if ((flags & O_ACCMODE) != O_RDONLY) {
            errno = EROFS;
            return -1;
        }

        const MacroEntry* m = findMacro(macroNameFromPath(path));
        if (!m) {
            errno = ENOENT;
            return -1;
        }

        int slot = -1;
        for (int i = 0; i < kMaxOpenMacroFiles; ++i) {
            if (!s_open[i].inUse) {
                slot = i;
                break;
            }
        }
        if (slot < 0) {
            errno = ENFILE;
            return -1;
        }

        OpenMacroFile& f = s_open[slot];
        f                = OpenMacroFile {};

        if (m->isCmd) {
            f.isCmd   = true;
            f.content = m->content;
        } else {
            std::error_code ec;
            FluidPath       real { m->content, LocalFS, ec };
            if (ec) {
                errno = ENOENT;
                return -1;
            }
            int realFd = ::open(real.string().c_str(), O_RDONLY);
            if (realFd < 0) {
                return -1;  // errno already set by open()
            }
            f.isCmd    = false;
            f.realFd   = realFd;
            f.realPath = std::move(real);
        }
        f.inUse = true;
        return slot;
    }

    int macrofs_close_p(void* ctx, int fd) {
        (void)ctx;
        if (fd < 0 || fd >= kMaxOpenMacroFiles || !s_open[fd].inUse) {
            errno = EBADF;
            return -1;
        }
        OpenMacroFile& f   = s_open[fd];
        int            ret = 0;
        if (!f.isCmd) {
            ret = ::close(f.realFd);
        }
        f = OpenMacroFile {};
        return ret;
    }

    ssize_t macrofs_read_p(void* ctx, int fd, void* dst, size_t size) {
        (void)ctx;
        if (fd < 0 || fd >= kMaxOpenMacroFiles || !s_open[fd].inUse) {
            errno = EBADF;
            return -1;
        }
        OpenMacroFile& f = s_open[fd];
        if (!f.isCmd) {
            return ::read(f.realFd, dst, size);
        }
        size_t remaining = f.content.size() - f.pos;
        size_t n         = size < remaining ? size : remaining;
        memcpy(dst, f.content.data() + f.pos, n);
        f.pos += n;
        return (ssize_t)n;
    }

    // FileStream::save()/restore() (see Job::save()/Job::restore(), used
    // when a running job is interrupted for something like a tool
    // change) close and later reopen the current file, calling
    // ftell()/fseek() to resume where it left off -- so a real lseek is
    // needed here too, not just open/read/close, in case the job
    // currently running happens to be a macro.
    off_t macrofs_lseek_p(void* ctx, int fd, off_t offset, int whence) {
        (void)ctx;
        if (fd < 0 || fd >= kMaxOpenMacroFiles || !s_open[fd].inUse) {
            errno = EBADF;
            return (off_t)-1;
        }
        OpenMacroFile& f = s_open[fd];
        if (!f.isCmd) {
            return ::lseek(f.realFd, offset, whence);
        }
        off_t base;
        switch (whence) {
            case SEEK_SET: base = 0; break;
            case SEEK_CUR: base = (off_t)f.pos; break;
            case SEEK_END: base = (off_t)f.content.size(); break;
            default: errno = EINVAL; return (off_t)-1;
        }
        off_t newPos = base + offset;
        if (newPos < 0 || (size_t)newPos > f.content.size()) {
            errno = EINVAL;
            return (off_t)-1;
        }
        f.pos = (size_t)newPos;
        return newPos;
    }

    int macrofs_fstat_p(void* ctx, int fd, struct stat* st) {
        (void)ctx;
        if (fd < 0 || fd >= kMaxOpenMacroFiles || !s_open[fd].inUse) {
            errno = EBADF;
            return -1;
        }
        OpenMacroFile& f = s_open[fd];
        if (!f.isCmd) {
            return ::fstat(f.realFd, st);
        }
        memset(st, 0, sizeof(*st));
        st->st_mode  = S_IFREG | 0444;
        st->st_nlink = 1;
        st->st_size  = (off_t)f.content.size();
        return 0;
    }

    int macrofs_stat_p(void* ctx, const char* path, struct stat* st) {
        (void)ctx;
        memset(st, 0, sizeof(*st));
        st->st_nlink = 1;
        if (strcmp(path, "/") == 0) {
            st->st_mode = S_IFDIR | 0555;
            return 0;
        }
        const MacroEntry* m = findMacro(macroNameFromPath(path));
        if (!m) {
            errno = ENOENT;
            return -1;
        }
        if (m->isCmd) {
            st->st_mode = S_IFREG | 0444;
            st->st_size = (off_t)m->content.size();
            return 0;
        }
        std::error_code ec;
        FluidPath       real { m->content, LocalFS, ec };
        if (!ec && ::stat(real.string().c_str(), st) == 0) {
            st->st_mode = S_IFREG | (st->st_mode & 0777);  // report as a plain file regardless of the real target's own type
            return 0;
        }
        // The macro's target (e.g. a WebUI v2 macro pointing at a
        // filename that was never actually uploaded) doesn't exist.
        // FileCommands.cpp's listGCodeFiles() calls the *throwing*
        // directory_entry::file_size() on every listed entry -- unlike a
        // real SD/LocalFS directory, where a listed name always exists,
        // a dangling macro reference is routine here, so ENOENT would
        // crash the listing with an uncaught filesystem_error. Report a
        // harmless empty file instead; an actual attempt to open/run it
        // still fails normally (and safely -- openFile()/runFile() in
        // FileCommands.cpp already catch that).
        memset(st, 0, sizeof(*st));
        st->st_mode  = S_IFREG | 0444;
        st->st_nlink = 1;
        st->st_size  = 0;
        return 0;
    }

    DIR* macrofs_opendir_p(void* ctx, const char* name) {
        (void)ctx;
        if (strcmp(name, "/") != 0) {
            errno = ENOTDIR;
            return nullptr;
        }
        ensureLoaded();
        auto* d           = new MacrosDir();
        d->dir.dd_vfs_idx = 0;
        return &d->dir;
    }

    struct dirent* macrofs_readdir_p(void* ctx, DIR* pdir) {
        (void)ctx;
        auto* d = reinterpret_cast<MacrosDir*>(pdir);
        if (d->index >= s_macros.size()) {
            return nullptr;
        }
        const MacroEntry& m = s_macros[d->index++];
        memset(&d->entry, 0, sizeof(d->entry));
        d->entry.d_type = DT_REG;
        snprintf(d->entry.d_name, sizeof(d->entry.d_name), "%s.nc", m.name.c_str());
        return &d->entry;
    }

    int macrofs_closedir_p(void* ctx, DIR* pdir) {
        (void)ctx;
        delete reinterpret_cast<MacrosDir*>(pdir);
        return 0;
    }
}

void macrofs_mount() {
    static esp_vfs_t vfs = {};
    vfs.flags            = ESP_VFS_FLAG_CONTEXT_PTR | ESP_VFS_FLAG_READONLY_FS;
    vfs.open_p           = &macrofs_open_p;
    vfs.close_p          = &macrofs_close_p;
    vfs.read_p           = &macrofs_read_p;
    vfs.lseek_p          = &macrofs_lseek_p;
    vfs.fstat_p          = &macrofs_fstat_p;
    vfs.stat_p           = &macrofs_stat_p;
    vfs.opendir_p        = &macrofs_opendir_p;
    vfs.readdir_p        = &macrofs_readdir_p;
    vfs.closedir_p       = &macrofs_closedir_p;

    esp_err_t err = esp_vfs_register(MacrosFS.prefix.c_str(), &vfs, nullptr);
    if (err != ESP_OK) {
        log_error("Cannot register " << MacrosFS.prefix << " filesystem: " << esp_err_to_name(err));
    }
}

void macrofs_invalidate() {
    s_loaded = false;
}
