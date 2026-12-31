# Hijacks PlatformIO's "native" platform (the same one env:macos/env:linux/
# env:windows_x86 use) to build with the Emscripten toolchain instead of the
# system compiler. There is no well-maintained official PlatformIO platform
# for Emscripten, so this swaps the tool names or the native platform after
# PlatformIO has done its normal SCons setup.
#
# Requires `source ~/emsdk/emsdk_env.sh` (or equivalent) to have put
# emcc/em++/emar/emranlib on PATH before `pio run -e wasm` is invoked.

Import("env")
# Project source files (FluidNC/**, FluidNC/wasm/**) compile under projenv,
# not env -- env is used for library sources. Both need the toolchain swap.
try:
    Import("projenv")
except Exception:
    projenv = None

emsdk_tools = ["emcc", "em++", "emar", "emranlib"]
missing = [t for t in emsdk_tools if not env.WhereIs(t)]
if missing:
    print(
        "[env:wasm] Missing on PATH: {}. Run `source ~/emsdk/emsdk_env.sh` "
        "(installed at ~/emsdk) before building this environment.".format(", ".join(missing))
    )
    Exit(1)

toolchain = dict(
    CC="emcc",
    CXX="em++",
    LINK="em++",
    AR="emar",
    RANLIB="emranlib",
    PROGSUFFIX=".js",
)

# Flags that must be present at both compile and link time for a pthread
# build; kept here (rather than platformio.ini build_flags) since native
# platform doesn't reliably forward build_flags to the link step.
#
# -fexceptions: Emscripten disables C++ exception catching by default (for
# code size/speed); without it, FluidNC's own try/catch blocks (e.g.
# setup()'s around config loading) compile fine but abort the whole runtime
# the first time something actually throws, instead of being caught.
pthread_flags = ["-pthread", "-fexceptions"]
# -sUSE_SDL=2: Emscripten's own SDL2 port (source-built from Emscripten's
# vendored copy, not a system library) -- needed at compile time too, not
# just link time, since it's what makes `#include <SDL2/SDL.h>`
# (LVGL's SDL driver, LV_SDL_INCLUDE_PATH in FluidNC/wasm/lv_conf.h)
# resolve at all.
sdl_flags = ["-sUSE_SDL=2"]
link_flags = [
    # No PROXY_TO_PTHREAD: per the direct-JS-bridge design there is no
    # blocking main()/loop() -- JS instantiates the module, then calls an
    # exported start function that spawns FreeRTOS-emulated tasks as real
    # pthreads and returns immediately, keeping the browser main thread free.
    #
    # --no-entry: there is no main() to link against -- capture/main.cpp is
    # excluded (see platformio.ini) and wasm_main.cpp only exports
    # fluidnc_start(). Without this, emcc's default link expects a main
    # symbol and fails with "undefined symbol: main".
    "--no-entry",
    "-sPTHREAD_POOL_SIZE=8",
    "-sALLOW_MEMORY_GROWTH=1",
    "-sMODULARIZE=1",
    "-sEXPORT_NAME=FluidNCModule",
    # FS + -lidbfs.js: demo/index.html mounts IDBFS (IndexedDB-backed) on
    # native_localfs/native_sd/native_nvs so files and NVS settings persist
    # across page reloads -- see restorePersistentFs() in demo/index.html.
    "-sEXPORTED_RUNTIME_METHODS=ccall,cwrap,FS",
    "-lidbfs.js",
    "-sEXIT_RUNTIME=0",
    # LVGL/SDL (lcd_display_driver.cpp) runs on a FreeRTOS-emulated task,
    # i.e. a real pthread, not the main browser thread -- SDL_CreateWindow
    # therefore needs the <canvas> transferred to a worker via
    # OffscreenCanvas, which these two enable. #canvas matches the id set
    # on Module.canvas in wasm/demo/index.html.
    "-sOFFSCREENCANVAS_SUPPORT=1",
    "-sOFFSCREENCANVASES_TO_PTHREAD=#canvas",
]

for e in [env, projenv]:
    if e is None:
        continue
    e.Replace(**toolchain)
    e.Append(CCFLAGS=pthread_flags + sdl_flags, LINKFLAGS=pthread_flags + sdl_flags + link_flags)

# Library builders (lib_deps, e.g. ESPAsyncWebServer) clone
# env before this post-script runs, so the swap above doesn't reach them and
# they would silently compile with the host compiler.  Swap each one too.
for lb in env.GetLibBuilders():
    lb.env.Replace(**toolchain)
    lb.env.Append(CCFLAGS=pthread_flags + sdl_flags)

# PROGSUFFIX gets reset to "" downstream by the native platform's own
# builder setup (unix binaries have no suffix), so the link step still
# writes an unsuffixed file even though it's actually the JS glue emcc
# produces alongside program.wasm. Copy it to program.js after linking
# rather than fighting that override.
import shutil


def _add_js_suffix(source, target, env):
    for t in target:
        src = str(t)
        shutil.copyfile(src, src + ".js")


# PROGSUFFIX/PROGPATH get re-substituted by BuildProgram() using whatever
# value is current at that later point in the build, which empirically
# isn't our override (still ends up "" as native unix binaries want) --
# so target the literal $BUILD_DIR/$PROGNAME path instead of relying on
# PROGSUFFIX or the "buildprog" alias resolving through it.
import os

prog_path = os.path.join(env.subst("$BUILD_DIR"), env.subst("$PROGNAME"))
env.AddPostAction(prog_path, _add_js_suffix)
