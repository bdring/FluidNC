// Copyright (c) 2026 Mitch Bradley
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

// Parses the JSON messages FluidNC sends wrapped in [JSON:...] lines (see
// GrblParserCallback::handle_json()) -- file lists and file-preview lines.
//
// Ported from Tablet7's fluidnc_json_parser.py. That file also has
// MacrocfgListener/PreferencesListener/MacroListListener, for loading
// macro buttons from an external WebUI2/WebUI3 macrocfg.json/
// preferences.json -- deliberately NOT ported here: gui.py never actually
// wires them up (their setCallback() calls are commented out), and they
// reference globals (macro_menu, MacroItem, onMacrosList,
// try_next_macro_file) that aren't defined anywhere in that checkout, so
// there's nothing concrete to port faithfully. Revisit if/when that
// feature is actually needed.
//
// Unlike GrblParser, this can't be unit tested on the host: it's built on
// FluidNC's existing JsonStreamingParser/JsonListener library, which pulls
// in <Arduino.h> (Arduino String) and so only builds under the ESP32
// toolchain, not the native/googletest env. is_file() is pulled out as a
// free function because it doesn't need any of that, and is tested in
// FluidNCJsonParserTest.cpp.
#pragma once

#include <JsonListener.h>
#include <JsonStreamingParser.h>

#include "is_file.h"

#include <string>
#include <string_view>
#include <vector>

// A parsed file or directory entry. size == -1 means it's a directory,
// matching the Python original's convention (and fileinfoSortKey's DEL-
// prefix trick for making directories sort after regular files).
struct FileInfo {
    std::string name;
    int32_t     size = -1;
};

class FluidNCJsonCallback {
public:
    // error is non-empty (and files meaningless, always empty) when the
    // requested root/directory doesn't actually work (see
    // listGCodeFiles()/FileCommands.cpp's "No volume"/"Bad path").
    // Deliberately one callback, not files-then-separately-error: the
    // "files" array always closes (which is when a value would otherwise
    // be available to report) before "error" is parsed, so reporting
    // them separately would mean acting on "success" first and finding
    // out about the failure a moment later -- same reason onFileLines()
    // below bundles its error with the data instead of splitting them.
    virtual void onFilesList(const std::vector<FileInfo>& files, const std::string& error) {}
    // error is non-empty (and lines/path meaningless) when fileShowSome()
    // (FileCommands.cpp) couldn't open the requested file.
    virtual void onFileLines(int firstLine, const std::vector<std::string>& lines, const std::string& path,
                              const std::string& error) {}

    virtual ~FluidNCJsonCallback() = default;
};

class FluidNCJsonParser {
public:
    explicit FluidNCJsonParser(FluidNCJsonCallback& callback);

    // Feeds one fragment (the bracket-stripped contents of a single
    // [JSON:...] line) into the underlying streaming parser. FluidNC's
    // JSONencoder splits JSON output at the serial line-length limit
    // without regard to JSON syntax, so a single object routinely spans
    // several [JSON:...] lines/calls; this does NOT reset between calls --
    // the streaming parser reassembles the byte stream itself, only
    // returning to a fresh document once a top-level value's endArray()/
    // endObject() fires (see FilesListListener/FileLinesListener).
    //
    // BUT: JsonStreamingParser has no concept of "ready for the next
    // document" -- once a top-level value closes it goes into an internal
    // STATE_DONE that its own parse() never leaves (there's no case for it
    // in that switch), silently discarding every character fed to it after
    // that. So this instance is explicitly reset() the moment
    // InitialListener::endDocument() reports one document just finished,
    // right after the character that completed it -- otherwise the very
    // next JSON message (a different command's response entirely, not a
    // continuation fragment) would just vanish.
    void parse_line(const std::string& json);

private:
    // Swaps the active listener on _parser when it sees a "files" or
    // "file_lines" key at the top level, mirroring the Python
    // InitialListener. cmd/argument/status are tracked but currently
    // unused (kept for fidelity/future use, not dead-code creep). "error"
    // is captured here (it's a top-level member, parsed after "files"
    // closes and control returns here -- see FilesListListener::
    // endArray()) and combined with whatever files FilesListListener saw
    // (_owner._pendingFiles/_owner._sawFilesList) into one onFilesList()
    // call, fired from here at the true end of the document rather than
    // from FilesListListener at the end of the array, specifically so it
    // fires only once "error" is already known one way or the other.
    class InitialListener : public JsonListener {
    public:
        explicit InitialListener(FluidNCJsonParser& owner) : _owner(owner) {}

        void whitespace(char c) override {}
        void startDocument() override;
        void key(String key) override;
        void value(String value) override;
        void endArray() override {}
        void endObject() override {}
        // See parse_line()'s comment: JsonStreamingParser goes into
        // STATE_DONE once the top-level value closes and silently ignores
        // every character fed to it after that (its parse() switch has no
        // case for STATE_DONE) -- there's no public way to reset it from
        // the outside except by noticing this callback, which is always
        // the one that fires for a document's true end (every listener
        // that handles a top-level array/object switches back to
        // InitialListener as part of its own completion handling, before
        // the library checks whether the document is fully closed).
        void endDocument() override {
            if (_owner._sawFilesList) {
                _owner._callback.onFilesList(_owner._pendingFiles, _error);
            }
            _owner._documentComplete = true;
        }
        void startArray() override {}
        void startObject() override {}

    private:
        FluidNCJsonParser& _owner;
        std::string         _currentKey;
        std::string         _cmd;
        std::string         _argument;
        std::string         _status = "ok";
        std::string         _error;
    };

    class FilesListListener : public JsonListener {
    public:
        explicit FilesListListener(FluidNCJsonParser& owner) : _owner(owner) {}

        void whitespace(char c) override {}
        void startDocument() override {}
        void key(String key) override;
        void value(String value) override;
        void endArray() override;
        void endObject() override;
        void endDocument() override {}
        void startArray() override;
        void startObject() override {}

    private:
        FluidNCJsonParser& _owner;
        bool                 _haveNewFile = false;
        std::string          _currentKey;
        std::vector<FileInfo> _fileVector;
        std::string          _name;
        int32_t              _size = -1;
    };

    class FileLinesListener : public JsonListener {
    public:
        explicit FileLinesListener(FluidNCJsonParser& owner) : _owner(owner) {}

        void whitespace(char c) override {}
        void startDocument() override {}
        void key(String key) override;
        void value(String value) override;
        void endArray() override;
        void endObject() override;
        void endDocument() override {}
        void startArray() override;
        void startObject() override {}

    private:
        FluidNCJsonParser& _owner;
        bool                _inArray = false;
        std::string         _key;
        std::vector<std::string> _lines;
        int                 _firstLine = 0;
        std::string         _path;
        std::string         _error;
    };

    JsonStreamingParser _parser;
    FluidNCJsonCallback& _callback;
    bool                 _documentComplete = false;
    // Set by FilesListListener::endArray(), read by InitialListener::
    // endDocument() -- see its comment for why onFilesList() fires from
    // there instead of directly from endArray().
    std::vector<FileInfo> _pendingFiles;
    bool                   _sawFilesList = false;

    InitialListener   _initialListener { *this };
    FilesListListener _filesListListener { *this };
    FileLinesListener _fileLinesListener { *this };

    void toInitialListener() { _parser.setListener(&_initialListener); }
};
