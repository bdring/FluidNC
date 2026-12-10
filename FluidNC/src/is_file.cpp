// Copyright (c) 2026 Mitch Bradley
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

#include "is_file.h"

bool is_file(std::string_view path, std::string_view filename) {
    auto pos = path.find(filename);
    if (pos == std::string_view::npos) {
        return false;
    }
    // Faithful to the Python original's is_file(), including its
    // limitation: this only matches if `filename`'s *first* occurrence in
    // `path` happens to also be the point where the remaining length
    // equals len(filename) -- i.e. it's really an "ends with" check, but
    // one that can miss a real match if `filename` also appears earlier
    // as a substring than its final occurrence.
    return (path.size() - pos) == filename.size();
}
