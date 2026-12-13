#include <Arduino.h>
#include <ESPAsyncWebServer.h>

#include <AsyncTCP.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <vector>
#include "string_util.h"

// Real per-file modification times in PROPFIND responses.  Disabled: it needs
// <chrono>/<ctime> (and ideally <format>), and <chrono> alone pulls libstdc++
// <sstream>/<locale> in - std::ostringstream, std::put_time and the
// time_put/__timepunct/numpunct facet caches, ~4 KB of DRAM.  Define
// ACTUAL_FILE_TIME to build the real implementation in propfind_time_string().
// #define ACTUAL_FILE_TIME
#ifdef ACTUAL_FILE_TIME
#    include <chrono>
#    include <ctime>
// #    include <format>
#endif

#include "WebDAV.h"
#include "Config.h"
#include "System.h"
#include "WebUIServer.h"
#include "FsProbe.h"
#include "FileStream.h"
#include "HashFS.h"
#include "Driver/watchdog.h"  // WatchdogSuspend

#include "Mime.h"

using namespace asyncsrv;

namespace {
    constexpr const char* PART_SUFFIX = ".webdav.part";

    bool webdavBlocked() {
        return WebUI::http_block_during_motion && WebUI::http_block_during_motion->get() &&
               (inMotionState() || state_is(State::Hold));
    }

    FluidPath partPath(const FluidPath& target) {
        FluidPath part(target);
        part += PART_SUFFIX;
        return part;
    }

    bool isPartFile(const stdfs::path& path) {
        const std::string name = path.filename().string();
        const std::string suffix(PART_SUFFIX);
        return name.size() > suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0;
    }

    stdfs::path partTarget(const stdfs::path& part) {
        std::string name = part.filename().string();
        name.resize(name.size() - std::string(PART_SUFFIX).size());
        return part.parent_path() / name;
    }

    // Remove part files left by a reboot or power loss.  Use the volume prefix
    // directly so an unmounted SD/USB volume is skipped instead of being
    // mounted during WebUI startup.  Keep a part whose target is absent: it may
    // be the only copy after a failed final rename.
    void cleanupPartFiles(const Volume& volume) {
        if (volume.prefix.empty()) {
            return;
        }
        std::error_code ec;
        stdfs::recursive_directory_iterator it { volume.prefix, stdfs::directory_options::skip_permission_denied, ec };
        stdfs::recursive_directory_iterator end;
        while (!ec && it != end) {
            std::error_code type_ec;
            if (it->is_regular_file(type_ec) && !type_ec && isPartFile(it->path())) {
                std::error_code exists_ec;
                if (stdfs::exists(partTarget(it->path()), exists_ec) && !exists_ec) {
                    std::error_code remove_ec;
                    stdfs::remove(it->path(), remove_ec);
                }
            }
            it.increment(ec);
        }
    }

    void cleanupUpload(AsyncWebServerRequest* request) {
        auto state = static_cast<RequestState*>(request->_tempObject);
        if (!state) {
            return;
        }
        if (state->outFile) {
            FluidPath fpath = state->outFile->fpath();  // The temporary part file
            delete state->outFile;
            state->outFile = nullptr;
            // Do not touch the filesystem while motion is active.  The target
            // file was never written, so only a part file can be left behind.
            // The next PUT to this target removes it; the boot sweep also
            // removes it when the target exists.
            if (!webdavBlocked()) {
                std::error_code ec;
                stdfs::remove(fpath, ec);
            }
        }
        delete state;
        request->_tempObject = nullptr;
    }
}

WebDAV::WebDAV(const std::string_view url, const Volume& volume, bool reject_metadata) :
    _url(url), _volume(volume), _reject_metadata(reject_metadata) {
    if (!webdavBlocked()) {
        cleanupPartFiles(_volume);
    }
}

bool WebDAV::canHandle(AsyncWebServerRequest* request) const {
    if (request->url().startsWith(_url.c_str())) {
        return true;
    }
    return false;
}

static const char* rootname = "/";
static const char* slashstr = "/";
static const char  slash    = '/';

namespace {
    struct PropfindNodeFrame {
        enum class Stage : uint8_t { Enter, EmitMacMetadata, IterateChildren };

        explicit PropfindNodeFrame(stdfs::path node_path, int remaining_depth) : path(std::move(node_path)), level(remaining_depth) {}

        stdfs::path               path;
        std::string               display_name;
        std::string               timestr;
        int32_t                   size            = -1;
        int                       level           = 0;
        bool                      is_dir          = false;
        bool                      initialized     = false;
        bool                      iter_initialized = false;
        Stage                     stage           = Stage::Enter;
        stdfs::directory_iterator iter;
        stdfs::directory_iterator end;
    };

    struct PropfindChunkState {
        enum class Phase : uint8_t { Start, Traverse, End, Done };

        PropfindChunkState(FluidPath                                      root,
                   bool                                           want_json_response,
                           bool                                           is_macos_request,
                           std::function<stdfs::path(const stdfs::path&)> replace_fs_name_fn,
                           std::function<bool(const stdfs::path&)>        is_fs_root_fn) :
            root_path(std::move(root)),
            want_json(want_json_response),
            is_macos(is_macos_request),
            replace_fs_name(std::move(replace_fs_name_fn)),
            is_fs_root(std::move(is_fs_root_fn)) {
            if (want_json) {
                encoder = std::make_unique<JSONencoder>([this](const char* s) { pending += s; });
            }
        }

        Phase                                             phase          = Phase::Start;
        FluidPath                                         root_path;
        bool                                              want_json      = false;
        bool                                              is_macos       = false;
        std::string                                       pending;
        size_t                                            pending_offset = 0;
        std::vector<PropfindNodeFrame>                    stack;
        std::unique_ptr<JSONencoder>                      encoder;
        std::function<stdfs::path(const stdfs::path&)>    replace_fs_name;
        std::function<bool(const stdfs::path&)>           is_fs_root;
    };

    std::string propfind_time_string(const stdfs::path& fpath) {
        static const char* const kEpochFallback = "Fri, 05 Sep 2014 19:00:00 GMT";

#ifdef ACTUAL_FILE_TIME
        std::error_code ec;
        auto            ftime = stdfs::last_write_time(fpath, ec);
        if (ec) {
            return kEpochFallback;
        }
#    if defined(__cpp_lib_format)
        return std::format("{:%c}", ftime);
#    elif defined(__cpp_lib_chrono) && __cpp_lib_chrono >= 201907L
        // std::chrono::file_clock and to_sys() are C++20.
        std::time_t cftime  = std::chrono::system_clock::to_time_t(std::chrono::file_clock::to_sys(ftime));
        std::string timestr = std::asctime(std::localtime(&cftime));
        timestr.pop_back();  // rm the trailing '\n' put by `asctime`
        return timestr;
#    else
#        error "ACTUAL_FILE_TIME needs C++20 <chrono> (file_clock::to_sys) or std::format; \
no C++17 file-time -> time_t conversion is implemented here."
#    endif
#else
        (void)fpath;
        return kEpochFallback;
#endif
    }

    void initialize_propfind_frame(PropfindChunkState& state, PropfindNodeFrame& frame) {
        if (frame.initialized) {
            return;
        }

        std::error_code ec;
        frame.is_dir = stdfs::is_directory(frame.path, ec) && !ec;

        ec = {};
        auto file_size = frame.is_dir ? static_cast<uintmax_t>(-1) : stdfs::file_size(frame.path, ec);
        frame.size     = (ec || file_size == static_cast<uintmax_t>(-1)) ? -1 : static_cast<int32_t>(file_size);
        frame.display_name = state.replace_fs_name(frame.path).string();
        frame.timestr      = propfind_time_string(frame.path);
        frame.initialized  = true;
    }

    std::string xml_escape(std::string_view text) {
        std::string escaped;
        escaped.reserve(text.size());

        for (char ch : text) {
            switch (ch) {
                case '&':
                    escaped += "&amp;";
                    break;
                case '<':
                    escaped += "&lt;";
                    break;
                case '>':
                    escaped += "&gt;";
                    break;
                case '\"':
                    escaped += "&quot;";
                    break;
                case '\'':
                    escaped += "&apos;";
                    break;
                default:
                    escaped += ch;
                    break;
            }
        }

        return escaped;
    }

    void append_propfind_xml_response(PropfindChunkState& state, const PropfindNodeFrame& frame) {
        auto escaped_name = xml_escape(frame.display_name);

        state.pending += "<d:response>";
        state.pending += "<d:href>";
        state.pending += escaped_name;
        state.pending += "</d:href>";
        state.pending += "<d:propstat>";
        state.pending += "<d:prop>";
        if (frame.is_dir) {
            state.pending += "<d:resourcetype><d:collection/></d:resourcetype>";
        } else {
            state.pending += "<d:getlastmodified>";
            state.pending += xml_escape(frame.timestr);
            state.pending += "</d:getlastmodified>";
            state.pending += "<d:resourcetype/>";
            state.pending += "<d:getcontentlength>";
            state.pending += std::to_string(frame.size);
            state.pending += "</d:getcontentlength>";
            state.pending += "<d:getcontenttype>";
            state.pending += xml_escape(getContentType(frame.display_name.c_str()));
            state.pending += "</d:getcontenttype>";
        }
        state.pending += "</d:prop>";
        state.pending += "<d:status>HTTP/1.1 200 OK</d:status>";
        state.pending += "</d:propstat>";
        state.pending += "</d:response>";
    }

    void append_macos_metadata_response(PropfindChunkState& state, const PropfindNodeFrame& frame) {
        PropfindNodeFrame metadata_frame(frame.path / ".metadata_never_index", 0);
        metadata_frame.display_name = state.replace_fs_name(metadata_frame.path).string();
        metadata_frame.timestr      = frame.timestr;
        metadata_frame.size         = 0;
        metadata_frame.initialized  = true;
        append_propfind_xml_response(state, metadata_frame);
    }

    void initialize_propfind_iterator(PropfindNodeFrame& frame) {
        if (frame.iter_initialized) {
            return;
        }

        std::error_code ec;
        frame.iter = stdfs::directory_iterator { frame.path, ec };
        if (ec) {
            frame.iter = frame.end;
        }
        frame.iter_initialized = true;
    }

    bool advance_propfind_json_chunk(PropfindChunkState& state) {
        auto& frame = state.stack.back();
        initialize_propfind_frame(state, frame);

        switch (frame.stage) {
            case PropfindNodeFrame::Stage::Enter:
                state.encoder->begin_object();
                state.encoder->member("name", frame.display_name);
                state.encoder->member("size", frame.size);
                state.encoder->member("datetime", frame.timestr);
                if (frame.is_dir && frame.level > 0) {
                    state.encoder->begin_array("files");
                    frame.stage = PropfindNodeFrame::Stage::IterateChildren;
                } else {
                    state.encoder->end_object();
                    state.stack.pop_back();
                }
                state.encoder->flush();
                return true;

            case PropfindNodeFrame::Stage::EmitMacMetadata:
                state.stack.back().stage = PropfindNodeFrame::Stage::IterateChildren;
                return true;

            case PropfindNodeFrame::Stage::IterateChildren:
                initialize_propfind_iterator(frame);
                if (frame.iter == frame.end) {
                    state.encoder->end_array();
                    state.encoder->end_object();
                    state.stack.pop_back();
                    state.encoder->flush();
                } else {
                    stdfs::path child_path = frame.iter->path();
                    ++frame.iter;
                    state.stack.emplace_back(std::move(child_path), frame.level - 1);
                }
                return true;
        }

        return false;
    }

    bool advance_propfind_xml_chunk(PropfindChunkState& state) {
        auto& frame = state.stack.back();
        initialize_propfind_frame(state, frame);

        switch (frame.stage) {
            case PropfindNodeFrame::Stage::Enter:
                append_propfind_xml_response(state, frame);
                if (frame.is_dir && frame.level > 0) {
                    frame.stage = state.is_macos && state.is_fs_root(frame.path) ? PropfindNodeFrame::Stage::EmitMacMetadata :
                                                                                PropfindNodeFrame::Stage::IterateChildren;
                } else {
                    state.stack.pop_back();
                }
                return true;

            case PropfindNodeFrame::Stage::EmitMacMetadata:
                append_macos_metadata_response(state, frame);
                frame.stage = PropfindNodeFrame::Stage::IterateChildren;
                return true;

            case PropfindNodeFrame::Stage::IterateChildren:
                initialize_propfind_iterator(frame);
                if (frame.iter == frame.end) {
                    state.stack.pop_back();
                } else {
                    stdfs::path child_path = frame.iter->path();
                    ++frame.iter;
                    state.stack.emplace_back(std::move(child_path), frame.level - 1);
                }
                return true;
        }

        return false;
    }

    bool advance_propfind_chunk(PropfindChunkState& state) {
        switch (state.phase) {
            case PropfindChunkState::Phase::Start:
                if (state.want_json) {
                    state.encoder->flush();
                } else {
                    state.pending += "<?xml version=\"1.0\"?>";
                    state.pending += "<d:multistatus xmlns:d=\"DAV:\">";
                }
                state.phase = PropfindChunkState::Phase::Traverse;
                return true;

            case PropfindChunkState::Phase::Traverse:
                if (state.stack.empty()) {
                    state.phase = PropfindChunkState::Phase::End;
                    return true;
                }
                return state.want_json ? advance_propfind_json_chunk(state) : advance_propfind_xml_chunk(state);

            case PropfindChunkState::Phase::End:
                if (state.want_json) {
                } else {
                    state.pending += "</d:multistatus>";
                }
                state.phase = PropfindChunkState::Phase::Done;
                return true;

            case PropfindChunkState::Phase::Done:
                return false;
        }

        return false;
    }
}

// Mac command to prevent .DS_Store files:
//  defaults write com.apple.desktopservices DSDontWriteNetworkStores -bool TRUE
// Mac metadata files:
//  .metadata_never_index_unless_rootfs
//  .metadata_never_index
//  .Spotlight-V100
//  .DS_Store
//  ._* (metadata for the file *)
//  .hidden

bool WebDAV::isMacOS(AsyncWebServerRequest* request) {
    return request->hasHeader("User-Agent") && request->getHeader("User-Agent")->value().indexOf("Darwin") != -1;
}

// We can reject attempts to create or access MacOS metadata files, which
// waste precious space on FLASH filesystems and can waste time on SD filesystems,
// especially when MacOS tries to access a lot of them.
bool WebDAV::rejectMacMetadata(AsyncWebServerRequest* request, stdfs::path& path) {
    return _reject_metadata && isMacOS(request) &&
           (path.filename() == ".DS_Store" || string_util::starts_with_ignore_case(path.filename().string(), "._"));
}

void WebDAV::handleRequest(AsyncWebServerRequest* request) {
    if (webdavBlocked()) {
        auto state   = static_cast<RequestState*>(request->_tempObject);
        bool already = state && state->blocked;
        cleanupUpload(request);
        if (!already) {
            request->send(503);
        }
        return;
    }

    // Check if handleBody already did the work
    auto state = static_cast<RequestState*>(request->_tempObject);
    if (state) {
        if (state->outFile) {
            // handleBody wrote to a temporary part file.  Close it and move it
            // into place only now that the complete body has arrived.
            FluidPath part = state->outFile->fpath();  // Keeps the volume mounted
            delete state->outFile;
            state->outFile = nullptr;

            stdfs::path     path { request->url().substring(_url.length()).c_str() };
            std::error_code ec;
            FluidPath       fpath(path.string(), _volume, ec);
            if (ec) {
                stdfs::remove(part, ec);
                request->send(500);
            } else if (webdavBlocked()) {
                // Motion started at the very end of the PUT.  Leave the part
                // file for the next PUT or the boot sweep.
                request->send(503);
            } else {
                bool existed  = stdfs::exists(fpath, ec);
                bool keepPart = false;
                stdfs::rename(part, fpath, ec);
                if (ec && existed) {
                    // FAT will not rename over an existing file.  Once the
                    // target is removed, the part file is the only copy.
                    std::error_code remove_ec;
                    stdfs::remove(fpath, remove_ec);
                    if (!remove_ec) {
                        stdfs::rename(part, fpath, ec);
                        keepPart = static_cast<bool>(ec);
                    }
                }
                if (ec) {
                    log_debug("Cannot rename " << part << " to " << fpath << ": " << ec.message());
                    if (!keepPart) {
                        std::error_code remove_ec;
                        stdfs::remove(part, remove_ec);
                    }
                    request->send(500);
                } else {
                    HashFS::rehash_file(fpath, false);
                    request->send(201);  // Created
                }
            }
        }
        // If state was non-null but state->outFile was null, handleBody
        // rejected the operation and already sent the response code.

        delete state;
        request->_tempObject = nullptr;
        return;
    }

    // parse the url to a proper path
    stdfs::path path { request->url().substring(_url.length()).c_str() };
    DavResource resource = DavResource::NONE;

    if (rejectMacMetadata(request, path)) {
        // Reject MacOS metadata filenames right away.  We do not want
        // to clutter the FLASH filesystem with them, nor do we want
        // to read the filesystem, lest we interfere with motion.
        return request->send((request->method() == HTTP_PROPFIND || request->method() == HTTP_GET) ? 404 : 403);
    }
    //    if (request->method() != HTTP_PROPFIND && request->method() != HTTP_LOCK && request->method() != HTTP_UNLOCK) {
    if (request->method() == HTTP_LOCK) {
        return handleLock(path, request);
    }
    if (request->method() == HTTP_UNLOCK) {
        return handleUnlock(path, request);
    }
    if (request->method() == HTTP_HEAD || request->method() == HTTP_OPTIONS) {
        return handleHead(resource, request);
    }

    std::error_code ec;

    log_verbose("fpath with method " << request->methodToString() << " on " << path);

    FluidPath fpath { path.string(), _volume, ec };
    // The throwing overloads of is_regular_file() / is_directory() must not be
    // used here.  This runs in the async web server task, where nothing
    // catches the exception: an SD card that fails to answer aborted the
    // firmware instead of returning an HTTP error.  See FsProbe.h for how the
    // outcomes are told apart.
    if (!ec) {
        auto st = stdfs::status(fpath, ec);
        switch (fs_probe(st, ec)) {
            case FsProbe::FILE:
                resource = DavResource::FILE;
                break;
            case FsProbe::DIR:
                resource = DavResource::DIR;
                break;
            case FsProbe::UNAVAILABLE:
                return handleUnavailable(path, ec, request);
            case FsProbe::NONE:
                // Missing, or a path error: the method decides (PUT and MKCOL
                // create it, the others answer 404).
                break;
        }
    }

    if (request->method() == HTTP_MKCOL) {
        return handleMkcol(fpath, resource, request);
    }
    if (request->method() == HTTP_PUT) {
        log_verbose("PUT empty " << fpath);

        try {
            // Create the file and close it immediately.
            // A later PUT request with a body might populate it.
            // MacOS tends to create an empty file first, then
            // lock it and write to it.
            FileStream file(fpath, "w");
        } catch (const ErrorException& err) {
            log_debug(fpath << " cannot be opened");
            return request->send(403);
        }
        HashFS::rehash_file(fpath, false);
        return request->send(201);
    }

    if (request->method() == HTTP_GET) {
        return handleGet(fpath, resource, request);
    }

    // If we are not creating the resource it must already exist
    if (resource == DavResource::NONE) {
        return handleNotFound(request);
    }

    if (request->method() == HTTP_PROPFIND || request->method() == HTTP_PROPPATCH) {
        return handlePropfind(fpath, resource, request);
    }
    if (request->method() == HTTP_MOVE) {
        return handleMove(fpath, resource, request);
    }
    if (request->method() == HTTP_DELETE) {
        return handleDelete(fpath, resource, request);
    }

    return handleNotFound(request);
}

void WebDAV::handleBody(AsyncWebServerRequest* request, unsigned char* data, size_t len, size_t index, size_t total) {
    // The other requests with a body are LOCK and PROPFIND, where the body data is the XML
    // schema for their replies.  For now, we just ignore that data and hardcode the reply
    // schema.  It might be useful to decode the schema to, for example, omit some reply fields,
    // but that doesn't appear to be necessary at the moment.
    if (request->method() == HTTP_PUT) {
        if (webdavBlocked()) {
            auto state = static_cast<RequestState*>(request->_tempObject);
            if (state && state->blocked) {
                return;
            }
            cleanupUpload(request);
            state                = new RequestState { nullptr };
            state->blocked       = true;
            request->_tempObject = static_cast<void*>(state);
            return request->send(503);
        }

        auto state = static_cast<RequestState*>(request->_tempObject);

        if (index == 0 && state == nullptr) {
            state                = new RequestState { nullptr };
            request->_tempObject = static_cast<void*>(state);
        }
        if (state->outFile == nullptr) {
            // parse the url to a proper path
            stdfs::path path { request->url().substring(_url.length()).c_str() };

            if (rejectMacMetadata(request, path)) {
                return request->send(403);
            }

            std::error_code ec;
            FluidPath       fpath(path.string(), _volume, ec);

            if (ec) {
                return request->send(403);
            }

            FluidPath part = partPath(fpath);

            if (total) {
                auto avail = stdfs::space(part, ec).available;
                avail -= 4096;  // Reserve a block for overhead
                if (total > avail) {
                    log_debug("PUT " << total << " bytes will not fit in available space (" << avail << ")\n");
                    request->send(507);  // Insufficient storage
                    return;
                }
            }

            // Non-throwing, see handleRequest().  handleRequest() already
            // answered 503 for a volume that does not answer; do the same
            // here rather than going on to open and write the file.
            auto st = stdfs::status(fpath, ec);
            switch (fs_probe(st, ec)) {
                case FsProbe::DIR:
                    log_error("Cannot PUT to a directory");
                    return request->send(403);
                case FsProbe::UNAVAILABLE:
                    return handleUnavailable(path, ec, request);
                case FsProbe::FILE:
                case FsProbe::NONE:
                    break;
            }

            // Remove a part file left by an interrupted upload of this target.
            // This only runs when motion is not blocked.
            std::error_code remove_ec;
            stdfs::remove(part, remove_ec);

            // If we ever handle LOCK properly, we might need
            // to open for appending instead of recreating the
            // file if it already exists.
            try {
                state->outFile = new FileStream(part, "w");
            } catch (const ErrorException& err) {
                log_debug(part << " cannot be opened");
                return request->send(500);
            }
        }
        if (state && state->outFile) {
            auto actual = state->outFile->write(data, len);
            if (actual != len) {
                log_debug("WebDAV write failed.  Deleting part file.");
                FluidPath part = state->outFile->fpath();
                delete state->outFile;  // Closes file
                state->outFile = nullptr;

                if (!webdavBlocked()) {
                    std::error_code ec;
                    stdfs::remove(part, ec);
                }

                return request->send(507);  // Insufficient storage
            }
        }
    }
}

void WebDAV::handleUpload(AsyncWebServerRequest* request, const String& filename, size_t index, uint8_t* data, size_t len, bool final) {
    handleBody(request, data, len, index, 0);
}

bool WebDAV::acceptsEncoding(AsyncWebServerRequest* request, const char* encoding) {
    if (request->hasHeader("Accept-Encoding")) {
        auto encodings = std::string(request->getHeader("Accept-Encoding")->value().c_str());
        return encodings.find(encoding) != std::string::npos;
    }
    return false;
}

bool WebDAV::acceptsType(AsyncWebServerRequest* request, const char* type) {
    if (request->hasHeader(T_ACCEPT)) {
        auto types = std::string(request->getHeader(T_ACCEPT)->value().c_str());
        return types.find(type) != std::string::npos;
    }
    return false;
}

void WebDAV::handlePropfind(const FluidPath& fpath, DavResource resource, AsyncWebServerRequest* request) {
    (void)resource;

    // check depth header
    auto depth = DavDepth::NONE;

    bool noroot = false;

    const AsyncWebHeader* depthHeader = request->getHeader("Depth");
    if (depthHeader) {
        if (depthHeader->value().equals("1")) {
            depth = DavDepth::CHILD;
        } else if (depthHeader->value().equals("1,noroot")) {
            depth  = DavDepth::CHILD;
            noroot = true;
        } else if (depthHeader->value().equals("infinity")) {
            depth = DavDepth::ALL;
        } else if (depthHeader->value().equals("infinity,noroot")) {
            depth  = DavDepth::ALL;
            noroot = true;
        }
    }
    bool wantJSON = acceptsType(request, T_application_json);

    auto state = std::make_shared<PropfindChunkState>(
        fpath,
        wantJSON,
        _isMacOS,
        [this](const stdfs::path& path) { return replace_fs_name(path); },
        [this](const stdfs::path& path) { return is_fs_root(path); });
    state->stack.emplace_back(fpath, static_cast<int>(depth));

    AsyncWebServerResponse* response = request->beginChunkedResponse(
        wantJSON ? T_application_json : "application/xml",
        [state](uint8_t* buffer, size_t maxLen, size_t total) mutable -> size_t {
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

                if (!advance_propfind_chunk(*state)) {
                    break;
                }
            }

            return written;
        });
    response->setCode(207);

    return request->send(response);
}

void WebDAV::handleGet(const FluidPath& fpath, DavResource resource, AsyncWebServerRequest* request) {
    if (webdavBlocked()) {
        request->send(503);
        return;
    }

    // A collection has no content to GET.  Answer before opening it: some
    // platforms (e.g. POSIX) let fopen() open a directory, and FileStream
    // would only fail afterwards, on file_size().
    if (resource == DavResource::DIR) {
        request->send(404);
        return;
    }

    FileStream* file = nullptr;

    bool isGzip = false;
    if (resource == DavResource::NONE) {
        if (acceptsEncoding(request, T_gzip)) {
            // A copy keeps fpath's volume; FileStream(path, mode, volume)
            // would re-resolve the already-resolved path, which only works
            // when the volume prefix is absolute (as on ESP32).
            FluidPath gzpath(fpath);
            gzpath += ".gz";
            try {
                file   = new FileStream(gzpath, "r");
                isGzip = true;
            } catch (const ErrorException& err) {}
        }
    } else {
        try {
            file = new FileStream(fpath, "r");
        } catch (const ErrorException& err) {}
    }

    if (!file) {
        AsyncWebServerResponse* response = request->beginResponse(404);
        request->send(response);
        return;
    }

    AsyncWebServerResponse* response = request->beginResponse(
        getContentType(fpath.c_str()), file->size(), [file, request](uint8_t* buffer, size_t maxLen, size_t filled) mutable -> size_t {
            if (webdavBlocked()) {
                file = nullptr;
                request->client()->close();
                return 0;
            }
            if (!file) {
                request->client()->close();
                return 0;  //RESPONSE_TRY_AGAIN; // This only works for ChunkedResponse
            }
            int actual = 0;
            if (maxLen) {
                actual = file->read(buffer, maxLen);  // return 0 even when no bytes were loaded
            }
            if (actual == 0) {
                file = nullptr;
            }
            return actual;
        });

    if (isGzip) {
        response->addHeader(T_Content_Encoding, T_gzip, false);
    }

    request->onDisconnect([request, file]() { delete file; });

    //  response->addHeader("Content-Disposition", "attachment");

    request->send(response);
}

void WebDAV::handlePut(
    const FluidPath& fpath, DavResource resource, AsyncWebServerRequest* request, unsigned char* data, size_t len, size_t index, size_t total) {
    if (webdavBlocked()) {
        request->send(503);
        return;
    }
    if (resource == DavResource::DIR) {
        return;
    }

    try {
        FileStream file(fpath, index ? "a" : "w");
        file.write(data, len);
        file.flush();
    } catch (const ErrorException& err) { log_debug(fpath << " cannot be opened"); }
}

void WebDAV::handleLock(const stdfs::path& path, AsyncWebServerRequest* request) {
    std::string lockroot("http://");
    lockroot += request->host().c_str();
    lockroot += replace_fs_name(path);

    AsyncResponseStream* response = request->beginResponseStream("application/xml; charset=utf-8");
    response->setCode(200);
    response->addHeader("Lock-Token", "urn:uuid:26e57cb3-834d-191a-00de-000042bdecf9");

    response->print("<?xml version=\"1.0\" encoding=\"utf-8\"?>");
    response->print("<D:prop xmlns:D=\"DAV:\">");
    response->print("<D:lockdiscovery>");
    response->print("<D:activelock>");
    response->print("<D:locktype><write/></D:locktype>");
    response->print("<D:lockscope><exclusive/></D:lockscope>");
    response->print("<D:locktoken><D:href>urn:uuid:26e57cb3-834d-191a-00de-000042bdecf9</D:href></D:locktoken>");
    response->print("<D:lockroot><D:href>");
    response->print(lockroot.c_str());
    response->print("</D:href></D:lockroot>");
    response->print("<D:depth>infinity</D:depth>");
    response->print("<D:owner><a:href xmlns:a=\"DAV:\">todo</a:href></D:owner>");
    response->print("<D:timeout>Second-3600</D:timeout>");
    response->print("</D:activelock>");
    response->print("</D:lockdiscovery>");
    response->print("</D:prop>");

    request->send(response);
}

void WebDAV::handleUnlock(const stdfs::path& path, AsyncWebServerRequest* request) {
    request->send(204);  // No Content
}

void WebDAV::handleMkcol(const FluidPath& fpath, DavResource resource, AsyncWebServerRequest* request) {
    // does the file/dir already exist?
    int status;
    if (resource != DavResource::NONE) {
        // Already exists
        // I think there is an "Overwrite: {T,F}" header; we should handle it
        status = 405;
    } else {
        // create dir and send response
        std::error_code ec;
        if (stdfs::create_directory(fpath, ec)) {
            status = 201;
        } else {
            status = 405;
        }
    }
    request->send(status);
}

void WebDAV::handleMove(const FluidPath& fpath, DavResource resource, AsyncWebServerRequest* request) {
    const AsyncWebHeader* destinationHeader = request->getHeader("Destination");
    if (!destinationHeader || destinationHeader->value().isEmpty()) {
        return handleNotFound(request);
    }

    std::string newname = std::string(urlToUri(destinationHeader->value().c_str()));

    AsyncWebServerResponse* response;

    // Should handle "Overwrite: {T,F}" header
    std::error_code ec;
    FluidPath       newpath(newname, _volume, ec);
    if (ec) {
        response = request->beginResponse(500, "text/plain", "Unable to move");
    } else {
        std::filesystem::rename(fpath, newpath, ec);
        if (ec) {
            response = request->beginResponse(500, "text/plain", "Unable to move");
        } else {
            HashFS::rename_file(fpath, newpath, false);
            response = request->beginResponse(201);
            // XXX webdav go server adds text/plain "Created" response
        }
    }
    request->send(response);
}

void WebDAV::handleDelete(const FluidPath& fpath, DavResource resource, AsyncWebServerRequest* request) {
    // delete file or dir
    bool            okay;
    std::error_code ec;
    if (resource == DavResource::FILE) {
        okay = stdfs::remove(fpath, ec);
    } else {
        // remove_all walks the whole tree with no place to feed the watchdog,
        // and this runs on async_tcp, which AsyncTCP subscribes to it.
        WatchdogSuspend wdt_off;
        // remove_all returns the number of items that were deleted
        okay = stdfs::remove_all(fpath, ec) != 0;
    }

    if (okay) {
        HashFS::delete_file(fpath, false);
    }
    return request->send(okay ? 204 : 413);
}

void WebDAV::handleHead(DavResource resource, AsyncWebServerRequest* request) {
    AsyncWebServerResponse* response = request->beginResponse(200);
    response->addHeader("Dav", "1,2");
    response->addHeader("Ms-Author-Via", "DAV");
    response->addHeader("Allow", "PROPFIND,OPTIONS,DELETE,COPY,MOVE,HEAD,POST,PUT,GET");
    request->send(response);
}

// The volume did not answer.  503 tells the client the resource may well
// exist and to try again later, as opposed to 404.  WebDAV clients such as
// macOS Finder retry 503 right away; Retry-After asks them to wait.
void WebDAV::handleUnavailable(const stdfs::path& path, const std::error_code& ec, AsyncWebServerRequest* request) {
    // debug, not info: a client retries this while the card is already
    // misbehaving, and each retry would add a line.
    log_debug("WebDAV: cannot access " << path.string() << ": " << ec.message());
    AsyncWebServerResponse* response = request->beginResponse(503);
    response->addHeader("Retry-After", "5");
    request->send(response);
}

void WebDAV::handleNotFound(AsyncWebServerRequest* request) {
    AsyncWebServerResponse* response = request->beginResponse(404);
    request->send(response);
}

std::string WebDAV::urlToUri(std::string url) {
    if (string_util::starts_with_ignore_case(url, "http://")) {
        url.erase(0, 7);
    } else if (string_util::starts_with_ignore_case(url, "https://")) {
        url.erase(0, 8);
    }
    // Now remove the hostname.

    auto pos = url.find('/');
    if (pos != std::string::npos) {
        url.erase(0, pos);
    }
    return url.substr(_url.length());
}

bool WebDAV::is_fs_root(const stdfs::path& p) {
    if (p.empty()) {
        return false;
    }
    auto it = std::next(p.begin(), 2);
    if (it == p.end()) {
        return true;
    }

    return (*it).empty();
}

// Construct a new path with the first component of the incoming URI,
// followed by the remainder of the argument path.  This is necessary
// because the filesystem component of the URI path has been mapped
// to a FluidNC filesystem name and needs to be mapped back.
stdfs::path WebDAV::replace_fs_name(const stdfs::path& p) {
    if (p.empty()) {
        return p;
    }

    stdfs::path new_path;

    stdfs::path uri_path(_url);
    auto        uit = uri_path.begin();
    new_path /= *uit;
    ++uit;
    new_path /= *uit;

    // Add the rest of the components
    for (auto it = std::next(p.begin(), 2); it != p.end(); ++it) {
        new_path /= *it;
    }

    return new_path;
}
