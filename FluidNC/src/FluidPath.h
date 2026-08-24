#pragma once

#include <filesystem>
#include <string_view>
#include <memory>
#include "Driver/localfs.h"

namespace stdfs = std::filesystem;

struct Volume {
    const char* name;
    std::string prefix;
};
// Named SDVolume, not SD -- a plain global variable named "SD" collides at
// link time with Arduino's own global "SD" (fs::SDFS, from the SD library),
// since Itanium mangling doesn't encode type for globals, only the name.
// On boards where LDF pulls that library in, the two "SD" symbols get
// silently merged (especially with -z muldefs, used elsewhere for a
// dirent/libstdc++ reason) and each side ends up reading/writing the
// other's memory as if it were its own type.
extern Volume SDVolume;
extern Volume LocalFS;
// Unlike SDVolume/LocalFS, whose prefix is only known once the real
// underlying filesystem is mounted (see localfs_mount()/sd_mount()),
// MacrosFS's prefix is the mount point of its own VFS driver (see
// Driver/macrofs.h) -- fixed and known up front, so it's set directly at
// definition rather than by a mount function.
extern Volume MacrosFS;

// Helper class to manage SD card mount/unmount lifecycle
class SDMountState {
public:
    SDMountState();
    ~SDMountState();
};

class FluidPath : public stdfs::path {
private:
    FluidPath(const std::string_view name, const Volume& fs, std::error_code*);

    std::shared_ptr<SDMountState> _sd_mount_state;
    bool                          _isSD = false;

public:
    FluidPath(const std::string_view name, const Volume& fs, std::error_code& ec) noexcept : FluidPath(name, fs, &ec) {}
    FluidPath(const std::string_view name, const Volume& fs) : FluidPath(name, fs, nullptr) {}

    ~FluidPath() = default;

    FluidPath() = default;

    FluidPath(const FluidPath& o) = default;             // copy
    FluidPath(FluidPath&& o) = default;                  // move
    FluidPath& operator=(const FluidPath& o) = default;  // copy assignment
    FluidPath& operator=(FluidPath&& o) = default;       // move assignment

    // true if there is something after the mount name.
    // /localfs/foo -> true,  /localfs -> false
    bool hasTail() { return ++(++begin()) != end(); }

    static const std::string canonPath(const std::string_view filename, const Volume& defaultFs);
};

#include <Print.h>
inline Print& operator<<(Print& lhs, FluidPath path) {
    lhs.print(path.string().c_str());
    return lhs;
}
