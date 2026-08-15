#include <stdint.h>
#include <esp_attr.h>

// TODO: workaround, not a real fix. Arduino-esp32's precompiled P4 libs
// (esp32p4_es) call into a bootloader_read_flash_id() that takes a
// legacy/auto-detected-dummy-cycle-length path in
// bootloader_flash_execute_command_common(), reading the ROM global
// rom_spiflash_legacy_data -- which is NULL at this point during early
// mspi_init(), causing a load access fault (see investigation notes: crash
// is in call_start_cpu0 -> mspi_init -> bootloader_flash_update_id ->
// bootloader_read_flash_id -> bootloader_flash_execute_command_common).
// A from-source esp-idf v5.5.4 build of the same call chain does NOT hit
// this (bootloader_read_flash_id there uses a hardcoded dummy_len=24, no
// legacy-data dependency), so Arduino's pinned esp-idf commit for P4
// appears to differ here. Unclear yet whether this also bites real
// hardware or is specific to esp-emu's ROM emulation.
//
// This function is not static in upstream esp-idf, so our strong
// definition here (linked before the precompiled .a archives are searched)
// shadows theirs -- -Wl,-z,muldefs (already needed for stdfs17) downgrades
// the resulting multiple-definition to a warning instead of a link error.
// Returns a plausible GD25-family JEDEC ID (matches the "detected chip:
// gd" seen when booting a plain ESP-IDF app in the same emulator) instead
// of actually reading the flash, just to get past this early-boot crash
// for further bring-up testing. Remove once the real cause is understood
// and/or confirmed not to matter on real hardware.
uint32_t IRAM_ATTR bootloader_read_flash_id(void) {
    return 0x00c84018;
}

// Same root cause as above: this function's real implementation stores the
// flash ID into *rom_spiflash_legacy_data, which is NULL here -- a second
// crash site (store access fault) hitting the exact same underlying ROM
// global. No-op it; nothing reads bootloader_flash_update_id()'s effect
// through that global on this path.
void IRAM_ATTR bootloader_flash_update_id(void) {}
