# GFX Library for Arduino (moononournation/Arduino_GFX, still true as of the
# latest v1.6.7 tag and even unreleased master) ships an
# Arduino_ESP32SPIDMA.cpp that calls the old single-argument
# spiFrequencyToClockDiv(freq), but this pioarduino arduino-esp32 3.3.9 core's
# esp32-hal-spi.h declares the newer two-argument
# spiFrequencyToClockDiv(spi_t *spi, uint32_t freq) -- a real upstream
# incompatibility, not a version we can just bump our way out of.
#
# PlatformIO's chain LDF pulls in this file as part of the whole library
# (Arduino_GFX_Library.h transitively references it) even though our board's
# panel is DSI-only and never touches this SPI databus backend, so it just
# needs to compile, not behave correctly. Patch the one broken call site with
# a matching-arity stub argument.
Import("env")

import os

lib_dir = os.path.join(env.subst("$PROJECT_LIBDEPS_DIR"), env["PIOENV"], "GFX Library for Arduino", "src", "databus")
target = os.path.join(lib_dir, "Arduino_ESP32SPIDMA.cpp")

if os.path.isfile(target):
    with open(target, "r") as f:
        content = f.read()
    broken = "_div = spiFrequencyToClockDiv(_speed);"
    fixed = "_div = spiFrequencyToClockDiv(nullptr, _speed);"
    if broken in content:
        content = content.replace(broken, fixed)
        with open(target, "w") as f:
            f.write(content)
        print("patch_gfx_spidma.py: patched " + target)
