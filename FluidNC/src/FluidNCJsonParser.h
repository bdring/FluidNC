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
    virtual void onFilesList(const std::vector<FileInfo>& files) {}
    virtual void onFileLines(int firstLine, const std::vector<std::string>& lines, const std::string& path) {}

    virtual ~FluidNCJsonCallback() = default;
};

class FluidNCJsonParser {
public:
    explicit FluidNCJsonParser(FluidNCJsonCallback& callback);

    // Parses one complete JSON value (the bracket-stripped contents of a
    // single [JSON:...] line). Resets the underlying parser and listener
    // first, since this object is reused across many such lines --
    // each call is a fresh top-level document, not a continuation of the
    // previous one.
    void parse_line(const std::string& json);

private:
    // Swaps the active listener on _parser when it sees a "files" or
    // "file_lines" key at the top level, mirroring the Python
    // InitialListener. Everything else (cmd/argument/status/error) is
    // tracked but currently unused, since gui.py never wired up an error
    // callback either (InitialListener.setCallback(onError) is
    // commented out there too) -- kept for fidelity/future use, not
    // dead-code creep.
    class InitialListener : public JsonListener {
    public:
        explicit InitialListener(FluidNCJsonParser& owner) : _owner(owner) {}

        void whitespace(char c) override {}
        void startDocument() override;
        void key(String key) override;
        void value(String value) override;
        void endArray() override {}
        void endObject() override {}
        void endDocument() override {}
        void startArray() override {}
        void startObject() override {}

    private:
        FluidNCJsonParser& _owner;
        std::string         _currentKey;
        std::string         _cmd;
        std::string         _argument;
        std::string         _status = "ok";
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
    };

    JsonStreamingParser _parser;
    FluidNCJsonCallback& _callback;

    InitialListener   _initialListener { *this };
    FilesListListener _filesListListener { *this };
    FileLinesListener _fileLinesListener { *this };

    void toInitialListener() { _parser.setListener(&_initialListener); }
};
