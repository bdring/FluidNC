# The esp32p4_es (pre-rev-3) linker script collects the init_priority
# constructor tables (.init_array.NNNNN) without SORT_BY_INIT_PRIORITY, so
# they run in link order, not priority order.  FluidNC relies on
# init_priority to order Setting::List and Module construction (e.g. WiFi
# at 105 before the web server at 108).  The rev-3 esp32p4 script sorts.
#
# Copy the framework's sections.ld into the build directory with the sort
# added, and put that directory first on the linker search path so
# "-T sections.ld" finds the patched copy.

Import("env")

import os

UNSORTED = "KEEP (*(EXCLUDE_FILE (*crtend.* *crtbegin.*) .init_array.*))"
SORTED = "KEEP (*(SORT_BY_INIT_PRIORITY(EXCLUDE_FILE (*crtend.* *crtbegin.*) .init_array.*)))"


def find_sections_ld():
    # The framework adds its ld directory to LIBPATH when it is built, which
    # can be after this script runs, so locate it from the package instead.
    libs = env.PioPlatform().get_package_dir("framework-arduinoespressif32-libs")
    variant = env.BoardConfig().get("build.chip_variant", env.BoardConfig().get("build.mcu"))
    if libs:
        path = os.path.join(libs, variant, "ld", "sections.ld")
        if os.path.isfile(path):
            return path
    return None


src = find_sections_ld()
if src is None:
    env.Exit("sort_init_priority.py: framework sections.ld not found")

with open(src) as f:
    text = f.read()

# A script that already sorts (e.g. the rev-3 esp32p4 one) is used as is.
if SORTED not in text:
    if text.count(UNSORTED) != 1:
        env.Exit("sort_init_priority.py: unexpected .init_array layout in " + src)
    text = text.replace(UNSORTED, SORTED)

    out_dir = os.path.join(env.subst("$BUILD_DIR"), "ld_sorted_init")
    os.makedirs(out_dir, exist_ok=True)
    out = os.path.join(out_dir, "sections.ld")
    # Rewrite only on change, so the link isn't redone needlessly
    old = None
    if os.path.isfile(out):
        with open(out) as f:
            old = f.read()
    if old != text:
        with open(out, "w") as f:
            f.write(text)
    env.Prepend(LIBPATH=[out_dir])
    # SCons does not track linker scripts, so relink when this one changes
    env.Depends("$BUILD_DIR/${PROGNAME}.elf", out)
