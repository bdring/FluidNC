// Copyright (c) 2026 Mitch Bradley
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

#include "ToolpathProgram.h"

#include <cctype>
#include <set>

namespace {
    // Case-insensitive prefix match, matching `strippedLine` against a
    // fixed, already-uppercase `prefix`.
    bool matchesPrefixIgnoreCase(const std::string& line, const char* prefix) {
        size_t n = 0;
        while (prefix[n] != '\0') {
            n++;
        }
        if (line.size() < n) {
            return false;
        }
        for (size_t i = 0; i < n; i++) {
            if (std::toupper((unsigned char)line[i]) != prefix[i]) {
                return false;
            }
        }
        return true;
    }

    std::string qualify(const std::string& name, const char* volumeRoot) {
        if (!name.empty() && name[0] == '/') {
            // Already absolute -- possibly naming the other volume
            // explicitly (e.g. "$sd/run=/localfs/foo.gcode"), which
            // $File/ShowSome='s own path resolution (FluidPath::canonPath())
            // honors regardless of which command named it, exactly like
            // real hardware's runFile() would.
            return name;
        }
        return std::string(volumeRoot) + "/" + name;
    }
}

std::optional<SubFileRef> matchSubFileRun(const std::string& strippedLine) {
    static const char* kSdPrefix      = "$SD/RUN=";
    static const char* kLocalfsPrefix = "$LOCALFS/RUN=";

    if (matchesPrefixIgnoreCase(strippedLine, kSdPrefix)) {
        std::string name = strippedLine.substr(8);
        if (name.empty()) {
            return std::nullopt;
        }
        return SubFileRef { qualify(name, "/sd") };
    }
    if (matchesPrefixIgnoreCase(strippedLine, kLocalfsPrefix)) {
        std::string name = strippedLine.substr(13);
        if (name.empty()) {
            return std::nullopt;
        }
        return SubFileRef { qualify(name, "/localfs") };
    }
    return std::nullopt;
}

namespace {
    std::vector<ToolpathProgramLine> expandProgramImpl(const std::vector<std::string>&                        lines,
                                                         const std::map<std::string, std::vector<std::string>>& cache,
                                                         std::set<std::string>&                                  active) {
        std::vector<ToolpathProgramLine> out;
        for (auto& raw : lines) {
            std::string stripped = Toolpath::stripComments(raw);
            auto        ref      = stripped.empty() ? std::nullopt : matchSubFileRun(stripped);
            if (!ref) {
                out.push_back(ToolpathProgramLine::line(raw));
                continue;
            }
            out.push_back(ToolpathProgramLine::pushJobScope());
            auto it = cache.find(ref->qualifiedPath);
            if (it != cache.end() && !active.count(ref->qualifiedPath)) {
                active.insert(ref->qualifiedPath);
                auto expandedSub = expandProgramImpl(it->second, cache, active);
                active.erase(ref->qualifiedPath);
                for (auto& e : expandedSub) {
                    out.push_back(std::move(e));
                }
            }
            out.push_back(ToolpathProgramLine::popJobScope());
        }
        return out;
    }
}

std::vector<ToolpathProgramLine> expandProgram(const std::vector<std::string>&                        lines,
                                                const std::map<std::string, std::vector<std::string>>& cache) {
    std::set<std::string> active;
    return expandProgramImpl(lines, cache, active);
}
