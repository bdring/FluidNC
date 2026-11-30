// Copyright (c) 2021 -	Mitch Bradley
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

#include "FileStream.h"
#include "Machine/MachineConfig.h"  // config->
#include "Driver/FlashSession.h"

#include <cstring>  // strchr
#include <optional>

// Writes reach this class in small pieces -- a WebUI upload arrives at about
// the TCP segment size -- and stdio coalesces them into buffer-sized calls
// down to the filesystem.  Four sectors is enough for FATFS to see runs of
// whole sectors and issue them as SD multi-block writes rather than a shorter
// transfer per stdio flush.
//
// Only for streams opened for writing, and deliberately modest.  The buffer is
// heap, and the reasoning above is about coalescing writes, so there is no case
// for spending it on reads -- which is where it would cost most, since a job's
// file stays open for the whole job.  The earlier version applied 4 KiB to
// every stream, so a job plus an upload plus a WebUI read held three times that
// for as long as the job ran.
//
// Sized down from 4 KiB on the same evidence that set it: on the host the call
// count per megabyte is within a few percent of the larger buffer, and on the
// device neither was separable from run-to-run variation in the card.  Given
// that, the smaller number is the honest one.
static constexpr size_t WRITE_BUFFER_SIZE = 2048;

// fopen() modes that write.  "r" is the common case here and gets nothing.
static bool mode_writes(const char* mode) {
    return strchr(mode, 'w') || strchr(mode, 'a') || strchr(mode, '+');
}

std::string FileStream::path() {
    return _fpath.string();
}

std::string FileStream::name() {
    return path();
}

int FileStream::available() {
    return size() - position();
}

int FileStream::read() {
    if (!_fd) {
        return -1;
    }
    char   data;
    size_t res = fread(&data, 1, 1, _fd);
    return res == 1 ? data : -1;
}

bool FileStream::read_failed() {
    return _io_error || (_fd && ferror(_fd) != 0);
}

int FileStream::peek() {
    return -1;
}

void FileStream::flush() {
    // Was a no-op, so nothing could force buffered data out early.  Best
    // effort: Stream::flush() cannot report failure.  close() is what tells a
    // caller whether the data was written.
    if (_fd) {
        std::optional<FlashSession> flash;
        if (_fpath.isFlash() && mode_writes(_mode)) {
            flash.emplace();
            if (!*flash) {
                _io_error = true;
                return;
            }
        }
        fflush(_fd);
    }
}

bool FileStream::close() {
    if (!_fd) {
        return !_io_error;
    }
    std::optional<FlashSession> flash;
    if (_fpath.isFlash() && mode_writes(_mode)) {
        flash.emplace();
        if (!*flash) {
            _io_error = true;
            return false;
        }
    }
    // fwrite() only fills the stdio buffer, so it reports success for data that
    // has not been written yet.  The flush is where a full filesystem actually
    // shows up, and fclose() flushes too - check both, and check the stream's
    // error flag, which is sticky across the whole stream.  A failure in
    // fclose() alone counts as incomplete too, deliberately: the caller cannot
    // then vouch for the file, and for an upload that means discarding it.
    bool ok = fflush(_fd) == 0 && ferror(_fd) == 0;
    if (fclose(_fd) != 0) {
        ok = false;
    }
    _fd = nullptr;
    return ok && !_io_error;
}

int FileStream::read(char* buffer, size_t length) {
    if (!_fd) {
        return -1;
    }
    size_t got = fread(buffer, 1, length, _fd);
    // Report the failure once the buffered data has been handed back, so
    // callers that check for a negative return actually see one.  Previously
    // this could only ever return >= 0, which made those checks dead code.
    if (got == 0 && read_failed()) {
        return -1;
    }
    return static_cast<int>(got);
}

size_t FileStream::write(uint8_t c) {
    return FileStream::write(&c, 1);
}

size_t FileStream::write(const uint8_t* buffer, size_t length) {
    if (!_fd || !length) {
        return 0;
    }
    std::optional<FlashSession> flash;
    if (_fpath.isFlash() && mode_writes(_mode)) {
        flash.emplace();
        if (!*flash) {
            _io_error = true;
            return 0;
        }
    }
    return fwrite(buffer, 1, length, _fd);
}

size_t FileStream::size() {
    return _size;
}

size_t FileStream::position() {
    // While saved, the file is closed and _saved_position is where we left off.
    return _fd ? ftell(_fd) : _saved_position;
}

void FileStream::setup(const char* mode) {
    if (_fpath.isFlash() && mode_writes(mode)) {
        FlashSession flash;
        if (!flash) {
            log_error("Flash write refused during motion: " << _fpath.string());
            throw ErrorException(Error::FsFailedCreateFile);
        }
        _fd = fopen(_fpath.string().c_str(), mode);
    } else {
        _fd = fopen(_fpath.string().c_str(), mode);
    }

    bool opening = strcmp(mode, "w");
    if (!_fd) {
        log_debug("fopen failed for " << _fpath.string() << " mode " << mode << " errno: " << errno);
        throw ErrorException(opening ? Error::FsFailedOpenFile : Error::FsFailedCreateFile);
    }
    // Must happen before any I/O on the stream.  A failure here is not fatal;
    // the stream just keeps the default buffer and runs slower.
    if (mode_writes(mode)) {
        setvbuf(_fd, nullptr, _IOFBF, WRITE_BUFFER_SIZE);
    }
    // Non-throwing: this constructor also runs in the web server task, where a
    // std::filesystem_error is not caught and aborts the firmware.
    std::error_code size_ec;
    _size = stdfs::file_size(_fpath, size_ec);
    if (size_ec) {
        // fopen() can succeed while the card stalls on the size.  Reporting 0
        // would hide that from callers: the web server uses size() as the
        // Content-Length, so a download or backup would store an empty file
        // for one that exists.  Fail the open instead, with the exception the
        // callers already catch.
        log_debug("file_size failed for " << _fpath.string() << ": " << size_ec.message());
        fclose(_fd);
        _fd = nullptr;
        throw ErrorException(opening ? Error::FsFailedOpenFile : Error::FsFailedCreateFile);
    }
}

// Delegates to the FluidPath constructor below so Channel's base-class name
// (Channel::_name, returned by the non-virtual Channel::name()) is set from
// the fully resolved FluidPath, not the raw pre-resolution filename -- code
// that only has a Channel* (e.g. Job::channel()) sees Channel::name(), not
// FileStream::name()/path() below, since name() isn't virtual.
FileStream::FileStream(const char* filename, const char* mode, const Volume& fs) : FileStream(FluidPath(filename, fs), mode) {}

FileStream::FileStream(FluidPath fpath, const char* mode) : Channel(fpath.string()), _mode(mode) {
    std::swap(_fpath, fpath);
    setup(mode);
}

void FileStream::set_position(size_t pos) {
    fseek(_fd, pos, SEEK_SET);
}

void FileStream::save() {
    _saved_position = position();
    if (_fpath.isFlash() && mode_writes(_mode)) {
        FlashSession flash;
        if (!flash) {
            _io_error = true;
            return;
        }
    }
    fclose(_fd);
    _fd = nullptr;
}

void FileStream::restore() {
    if (_fpath.isFlash() && mode_writes(_mode)) {
        FlashSession flash;
        if (!flash) {
            _io_error = true;
            return;
        }
    }
    _fd = fopen(_fpath.string().c_str(), _mode);
    if (_fd) {
        fseek(_fd, _saved_position, SEEK_SET);
    } else {
        // The file could not be reopened - the SD card was pulled, or the
        // mount dropped.  Record it so the next read reports an error.  It
        // used to just leave _fd null, and a read from a null FILE* reports
        // end of file, which the job machinery reads as "program complete":
        // the job would stop partway through and claim it had finished.
        _io_error = true;
        log_error("Cannot reopen " << _fpath.string() << "; the job will be stopped");
    }
}

FileStream::~FileStream() {
    if (_fd) {
        if (_fpath.isFlash() && mode_writes(_mode)) {
            FlashSession flash;
            if (!flash) {
                log_error("Flash file left open because motion is active: " << _fpath.string());
                return;
            }
        }
        fclose(_fd);
    }
}
