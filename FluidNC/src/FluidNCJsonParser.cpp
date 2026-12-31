// Copyright (c) 2026 Mitch Bradley
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

#include "FluidNCJsonParser.h"

#include <algorithm>

FluidNCJsonParser::FluidNCJsonParser(FluidNCJsonCallback& callback) : _callback(callback) {
    toInitialListener();
}

void FluidNCJsonParser::parse_line(const std::string& json) {
    // NOT a reset-per-call: FluidNC's JSONencoder splits JSON output into
    // fragments sized to the serial line limit, without regard to JSON
    // syntax (a single object can span several [JSON:...] lines, breaking
    // mid-token). Each fragment here is just the bracket-stripped raw text
    // of one such piece, so it's fed straight into the streaming parser,
    // which reassembles the byte stream across calls. FilesListListener::
    // endArray() and FileLinesListener::endObject() already switch back to
    // _initialListener once their respective top-level value completes,
    // which is what makes the next document (not fragment) start clean.
    for (char c : json) {
        _parser.parse(c);
        if (_documentComplete) {
            _documentComplete = false;
            _parser.reset();
            toInitialListener();
        }
    }
}

void FluidNCJsonParser::InitialListener::startDocument() {
    _currentKey         = "";
    _cmd                = "";
    _argument           = "";
    _status             = "ok";
    _error              = "";
    _owner._sawFilesList = false;
}

void FluidNCJsonParser::InitialListener::key(String key) {
    std::string k(key.c_str());
    if (k == "files") {
        _owner._parser.setListener(&_owner._filesListListener);
    } else if (k == "file_lines") {
        _owner._parser.setListener(&_owner._fileLinesListener);
    } else {
        _currentKey = k;
    }
}

void FluidNCJsonParser::InitialListener::value(String value) {
    std::string v(value.c_str());
    if (_currentKey == "cmd") {
        _cmd = v;
    } else if (_currentKey == "argument") {
        _argument = v;
    } else if (_currentKey == "status") {
        _status = v;
    } else if (_currentKey == "error") {
        _error = v;
    }
    _currentKey = "";
}

void FluidNCJsonParser::FilesListListener::startArray() {
    _fileVector.clear();
    _haveNewFile = false;
}

void FluidNCJsonParser::FilesListListener::key(String key) {
    _currentKey = std::string(key.c_str());
    if (_currentKey == "name") {
        _haveNewFile = true;
    }
}

void FluidNCJsonParser::FilesListListener::value(String value) {
    if (_currentKey == "name") {
        _name = std::string(value.c_str());
    } else if (_currentKey == "size") {
        _size = value.toInt();
    }
}

void FluidNCJsonParser::FilesListListener::endArray() {
    // fileinfoSortKey() in the Python original prepends a DEL (0x7f)
    // character to directory names so they collate after regular file
    // names; sorting on (isDir, name) as a tuple is equivalent and
    // avoids allocating a throwaway sort-key string per entry.
    std::sort(_fileVector.begin(), _fileVector.end(), [](const FileInfo& a, const FileInfo& b) {
        bool aDir = a.size == -1;
        bool bDir = b.size == -1;
        if (aDir != bDir) {
            return !aDir;
        }
        return a.name < b.name;
    });
    // Handed off rather than reported directly -- see InitialListener::
    // endDocument()'s comment for why onFilesList() itself fires from
    // there, once "error" (a top-level member parsed after this array
    // closes) is known too.
    _owner._pendingFiles = _fileVector;
    _owner._sawFilesList  = true;
    _owner.toInitialListener();
}

void FluidNCJsonParser::FilesListListener::endObject() {
    if (_haveNewFile) {
        _fileVector.push_back({ _name, _size });
        _haveNewFile = false;
    }
}

void FluidNCJsonParser::FileLinesListener::startArray() {
    // "file_lines" is always the first key fileShowSome() (FileCommands.cpp)
    // emits, so this is the reliable "start of a new response" hook --
    // clear everything else here too, or a stale _error from a previous
    // failed fetch would leak into the next successful one.
    _lines.clear();
    _inArray   = true;
    _firstLine = 0;
    _path.clear();
    _error.clear();
}

void FluidNCJsonParser::FileLinesListener::endArray() {
    _inArray = false;
}

void FluidNCJsonParser::FileLinesListener::key(String key) {
    _key = std::string(key.c_str());
}

void FluidNCJsonParser::FileLinesListener::value(String value) {
    std::string v(value.c_str());
    if (_inArray) {
        _lines.push_back(v);
    }
    if (_key == "firstline") {
        _firstLine = value.toInt();
    } else if (_key == "path") {
        _path = v;
    } else if (_key == "error") {
        _error = v;
    }
    _key = "";
}

void FluidNCJsonParser::FileLinesListener::endObject() {
    _owner.toInitialListener();
    _owner._callback.onFileLines(_firstLine, _lines, _path, _error);
}
