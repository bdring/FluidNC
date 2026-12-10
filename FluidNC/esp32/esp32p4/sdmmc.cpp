// Copyright (c) 2026 Mitch Bradley
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

// SD card driver for boards whose TF/microSD slot is wired to the ESP32-P4's
// SDMMC peripheral (native 4-bit SD bus: CLK/CMD/D0-D3) instead of SPI mode
// -- e.g. the Waveshare ESP32-P4-ETH and ESP32-P4-WIFI6, whose docs say the
// slot uses "SDIO 3.0 interface protocol". This replaces esp32/sdspi.cpp for P4 (excluded from
// the P4 build_src_filter in platformio.ini) rather than extending it,
// since the two peripherals don't share an API shape (SPI has a chip-select
// and shares a bus with other devices; SDMMC doesn't). Same public
// interface (Driver/sdspi.h) so Machine/SDCard.cpp doesn't need to change,
// but cs_pin/cd_pin/wp_pin are unused here -- SDMMC has no chip-select, and
// this board's slot has no card-detect/write-protect lines broken out.
//
// TODO: pins/config below are hardcoded, not yet wired to Configuration
// (deliberately, for initial bring-up -- see conversation). Revisit once
// the config side is designed.

#include <esp_log.h>
#undef CONFIG_LOG_MAXIMUM_LEVEL
#define CONFIG_LOG_MAXIMUM_LEVEL CORE_DEBUG_LEVEL

#include <vfs_api.h>
#include <esp_vfs_fat.h>
#include <diskio_impl.h>
#include <diskio_sdmmc.h>
#include <ff.h>
#include <sdmmc_cmd.h>
#include <driver/sdmmc_host.h>
#include <soc/sdmmc_pins.h>
#include <driver/gpio.h>
#include <sd_pwr_ctrl_by_on_chip_ldo.h>
#include <esp_error.hpp>

#include "Driver/sdspi.h"
#include "Driver/delay_usecs.h"
#include "Config.h"

// Confirmed against the real Waveshare ESP32-P4-ETH board; the ESP32-P4-WIFI6
// uses the same pins.  They are SDMMC slot 0's IOMUX pins, so slot 0 is used
// with no GPIO-matrix routing.  Slot 1 must stay free: ESP-Hosted uses it for
// the SDIO link to the WiFi co-processor (ESP32-C6) on boards that have one.
// Arduino's SD_MMC makes the same choice on P4 (BOARD_SDMMC_SLOT 0).  The
// constants document the wiring; the IOMUX fixes the actual pins.
static constexpr gpio_num_t SD_PIN_CLK = GPIO_NUM_43;
static constexpr gpio_num_t SD_PIN_CMD = GPIO_NUM_44;
static constexpr gpio_num_t SD_PIN_D0  = GPIO_NUM_39;
static constexpr gpio_num_t SD_PIN_D1  = GPIO_NUM_40;
static constexpr gpio_num_t SD_PIN_D2  = GPIO_NUM_41;
static constexpr gpio_num_t SD_PIN_D3  = GPIO_NUM_42;

// The GPIOs above are on the P4's LDO_VO4 rail, which must be powered up
// via the on-chip LDO power-control driver before the SDMMC peripheral can
// use them -- see sd_pwr_ctrl_by_on_chip_ldo.h. This isn't optional wiring
// choice; it's how the P4 itself supplies these specific IOs.
static constexpr int SD_LDO_CHAN_ID = 4;

// Separately, GPIO45 gates the card slot's VDD through a P-channel MOSFET
// high-side switch. The gate sits on a 10K/10K divider from 3V3, so when
// GPIO45 is left floating (its power-on-reset state is high-Z input) the
// gate sees ~1.65V against a 3.3V source -- Vgs ~= -1.65V, past the FET's
// ~-1V threshold -- so the switch is ON BY DEFAULT until firmware actively
// drives GPIO45 high to match the source and turn it off. Active low, in
// other words, but with "unconfigured" meaning on, not off: we must drive
// it high at least once before relying on "off" as a resting state (see
// sd_vdd_gpio_init() below, which does this once, and sd_vdd_on()/
// sd_vdd_off(), which then toggle it around every mount). This
// is distinct from (and in addition to) the LDO_VO4 rail above, which
// powers the P4's own SDMMC IO pins, not the card's supply pin.
static constexpr gpio_num_t SD_PIN_VDD_EN     = GPIO_NUM_45;
static constexpr int        SD_VDD_EN_ACTIVE  = 0;  // active low (P-FET gate)
static constexpr int32_t    SD_VDD_SETTLE_US  = 10000;  // let VDD ramp up before talking to the card

#define CHECK_EXECUTE_RESULT(err, str)                                                                                                     \
    do {                                                                                                                                   \
        if ((err) != ESP_OK) {                                                                                                             \
            log_error(str << " code " << to_hex(err));                                                                                     \
            goto cleanup;                                                                                                                  \
        }                                                                                                                                  \
    } while (0)

static esp_err_t mount_to_vfs_fat(uint32_t max_files, sdmmc_card_t* card, uint8_t pdrv, const char* base_path) {
    FATFS*    fs = NULL;
    esp_err_t err;
    ff_diskio_register_sdmmc(pdrv, card);

    // Drive names are "0:", "1:", etc.
    const char drv[3] = { (char)('0' + pdrv), ':', 0 };

    FRESULT res;

    // connect FATFS to VFS
    err = esp_vfs_fat_register(base_path, drv, max_files, &fs);
    if (err == ESP_ERR_INVALID_STATE) {
        // it's okay, already registered with VFS
    } else if (err != ESP_OK) {
        goto fail;
    }

    // Try to mount partition
    res = f_mount(fs, drv, 1);
    if (res != FR_OK) {
        err = ESP_FAIL;
        goto fail;
    }
    return ESP_OK;

fail:
    if (fs) {
        f_mount(NULL, drv, 0);
    }
    esp_vfs_fat_unregister_path(base_path);
    ff_diskio_unregister(pdrv);
    return err;
}

sdmmc_host_t host_config = []() {
    sdmmc_host_t h = SDMMC_HOST_DEFAULT();
    h.slot         = SDMMC_HOST_SLOT_0;
    return h;
}();

// Built once and applied to the host via sdmmc_host_init_slot() once, in
// sd_init_slot() -- slot/GPIO-matrix configuration isn't designed to be
// repeatedly torn down and rebuilt per mount (that was tried and produced
// its own ESP_ERR_INVALID_STATE; see sd_mount()'s bus-width reset instead,
// which targets the actual stale state without touching the slot).
static sdmmc_slot_config_t slot_config = []() {
    // Slot 0 pins are fixed by the IOMUX (CLK 43, CMD 44, D0-D3 39-42).
    // Leaving the pin fields unset (0, not GPIO_NUM_NC, which IDF's
    // s_check_pin_not_set() would treat as set) selects the IOMUX path, as
    // Arduino's SD_MMC does.
    static_assert(SD_PIN_CLK == SDMMC_SLOT0_IOMUX_PIN_NUM_CLK && SD_PIN_CMD == SDMMC_SLOT0_IOMUX_PIN_NUM_CMD &&
                      SD_PIN_D0 == SDMMC_SLOT0_IOMUX_PIN_NUM_D0 && SD_PIN_D1 == SDMMC_SLOT0_IOMUX_PIN_NUM_D1 &&
                      SD_PIN_D2 == SDMMC_SLOT0_IOMUX_PIN_NUM_D2 && SD_PIN_D3 == SDMMC_SLOT0_IOMUX_PIN_NUM_D3,
                  "SD pins must be SDMMC slot 0's IOMUX pins");
    sdmmc_slot_config_t c = SDMMC_SLOT_CONFIG_DEFAULT();
    c.clk                 = GPIO_NUM_0;
    c.cmd                 = GPIO_NUM_0;
    c.d0                  = GPIO_NUM_0;
    c.d1                  = GPIO_NUM_0;
    c.d2                  = GPIO_NUM_0;
    c.d3                  = GPIO_NUM_0;
    c.d4                  = GPIO_NUM_0;
    c.d5                  = GPIO_NUM_0;
    c.d6                  = GPIO_NUM_0;
    c.d7                  = GPIO_NUM_0;
    c.width               = 4;
    // The internal pullups are not sufficient for reliable operation --
    // this board's slot has real pullups on the bus -- but enabling them
    // too doesn't hurt.
    c.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    return c;
}();

sdmmc_card_t* card      = NULL;
const char*   base_path = "/sd";

static sd_pwr_ctrl_handle_t pwr_ctrl_handle = NULL;

// One-time setup: claim the pin and leave the switch off. Not a no-op --
// unlike a typical pull-up-to-off gate, this one defaults ON while floating
// (see the comment on SD_PIN_VDD_EN), so this is what actually turns a
// default-on switch off for the first time, before sd_vdd_on() ever runs.
static void sd_vdd_gpio_init() {
    gpio_config_t conf = {};
    conf.pin_bit_mask = 1ULL << SD_PIN_VDD_EN;
    conf.mode         = GPIO_MODE_OUTPUT;
    conf.pull_up_en   = GPIO_PULLUP_DISABLE;
    conf.pull_down_en = GPIO_PULLDOWN_DISABLE;
    conf.intr_type    = GPIO_INTR_DISABLE;
    gpio_config(&conf);
    gpio_set_level(SD_PIN_VDD_EN, !SD_VDD_EN_ACTIVE);
}

// Power-cycled around every sd_mount()/sd_unmount() pair (not just once at
// sd_init_slot()/sd_deinit_slot() time): a card that ends up wedged --
// e.g. by falling back into SPI-mode command interpretation because of a
// D3 glitch, a documented SD/MMC failure mode whose only recovery is a
// real power cycle -- would otherwise stay wedged for the life of the
// session after the first bad transaction, instead of just until the next
// file access.
static void sd_vdd_on() {
    gpio_set_level(SD_PIN_VDD_EN, SD_VDD_EN_ACTIVE);
    delay_us(SD_VDD_SETTLE_US);
}

static void sd_vdd_off() {
    gpio_set_level(SD_PIN_VDD_EN, !SD_VDD_EN_ACTIVE);
}

// cppcheck-suppress unusedFunction
bool sd_init_slot(uint32_t freq_hz, pinnum_t cs_pin, pinnum_t cd_pin, pinnum_t wp_pin) {
    esp_err_t err;

    esp_log_level_set("sdmmc_sd", ESP_LOG_NONE);
    esp_log_level_set("sdmmc_common", ESP_LOG_NONE);

    sd_vdd_gpio_init();

    bool pwr_ctrl_inited = false;
    bool host_inited     = false;

    sd_pwr_ctrl_ldo_config_t ldo_config = { .ldo_chan_id = SD_LDO_CHAN_ID };

    host_config.max_freq_khz = freq_hz / 1000;

    err = sd_pwr_ctrl_new_on_chip_ldo(&ldo_config, &pwr_ctrl_handle);
    CHECK_EXECUTE_RESULT(err, "SD card LDO power control init failed");
    pwr_ctrl_inited              = true;
    host_config.pwr_ctrl_handle = pwr_ctrl_handle;

    err = host_config.init();
    CHECK_EXECUTE_RESULT(err, "host init failed");
    host_inited = true;

    err = sdmmc_host_init_slot(host_config.slot, &slot_config);
    CHECK_EXECUTE_RESULT(err, "slot init failed");

    return true;

cleanup:
    if (host_inited) {
        sdmmc_host_deinit_slot(host_config.slot);
    }
    if (pwr_ctrl_inited) {
        sd_pwr_ctrl_del_on_chip_ldo(pwr_ctrl_handle);
        pwr_ctrl_handle = NULL;
    }
    return false;
}

// Whether the card is currently (successfully) mounted. Unlike the SPI-mode
// driver, we don't attempt to support hot-plugging: this board's slot has no
// usable card-detect signal (its socket's CD switch pin isn't wired to any
// GPIO -- confirmed against the schematic) and is physically awkward to
// reach anyway, so there's no real hot-plug use case to support even if we
// could detect it. Given that, sd_mount()/sd_unmount() being called around
// every /sd/ access (see FluidPath.cpp, shared with the SPI-mode boards
// where that's the only way to notice a card coming and going) doesn't buy
// us anything here -- it's just repeated, unnecessary work and the thing
// that made the bus-width/power-cycle issues above worth chasing in the
// first place. So: do the real mount once, then make sd_mount() a cheap
// success no-op and sd_unmount() do nothing, leaving the card mounted for
// the life of the session.
static bool s_mounted = false;

// adapted from vfs_fat_sdmmc.c:esp_vfs_fat_sdmmc_mount()
// cppcheck-suppress unusedFunction
std::error_code sd_mount(uint32_t max_files) {
    if (s_mounted) {
        return {};
    }

    log_verbose("Mount_sd");
    esp_err_t err;

    // Power-cycle the card for every mount, not just once at boot -- see
    // sd_vdd_on()'s comment. sd_vdd_off() below on every exit path mirrors
    // this: the card is only ever powered while actually mounted.
    sd_vdd_on();

    // A power-cycled card always resets to 1-bit mode per spec, but the
    // host's hardware DAT-width register stays wherever sdmmc_card_init()
    // last left it (4-bit, after a successful prior mount reads the card's
    // SCR and switches up). Force it back to 1-bit before every mount so
    // the two agree again; sdmmc_card_init() will switch it back to 4-bit
    // itself once it reads the (freshly reset) card's SCR. This is the
    // actual fix for a second-mount ESP_ERR_TIMEOUT on ACMD51 (SEND_SCR,
    // the first DAT-line command) -- a full slot re-init/deinit per mount
    // was tried first and made things worse (ESP_ERR_INVALID_STATE), since
    // slot/GPIO-matrix config isn't meant to be repeatedly torn down.
    host_config.set_bus_width(host_config.slot, 1);

    if ((err = host_config.set_card_clk(host_config.slot, host_config.max_freq_khz)) != ESP_OK) {
        log_debug("sdmmc_host_set_card_clk failed");
        sd_vdd_off();
        return esp_error::make_error_code(err);
    }

    // mount_prepare_mem() ... minus the strdup of base_path
    // Search for a free drive slot
    BYTE pdrv = FF_DRV_NOT_USED;
    if ((err = ff_diskio_get_drive(&pdrv)) != ESP_OK) {
        log_debug("ff_diskio_get_drive failed");
        sd_vdd_off();
        return esp_error::make_error_code(err);
    }
    if (pdrv == FF_DRV_NOT_USED) {
        log_debug("the maximum count of volumes is already mounted");
        sd_vdd_off();
        return esp_error::make_error_code(ESP_FAIL);
    }
    // pdrv is now the index of the unused drive slot

    // not using ff_memalloc here, as allocation in internal RAM is preferred
    card = static_cast<sdmmc_card_t*>(malloc(sizeof(sdmmc_card_t)));
    if (card == NULL) {
        log_debug("could not allocate new sdmmc_card_t");
        sd_vdd_off();
        return esp_error::make_error_code(ESP_ERR_NO_MEM);
    }
    // /mount_prepare_mem()

    // probe and initialize card
    err = sdmmc_card_init(&host_config, card);
    if (err != ESP_OK) {
        // Some cards fail the first time after they are inserted, but then succeed,
        // so we retry this step once.
        err = sdmmc_card_init(&host_config, card);
    }
    CHECK_EXECUTE_RESULT(err, "sdmmc_card_init failed");

    err = mount_to_vfs_fat(max_files, card, pdrv, base_path);
    CHECK_EXECUTE_RESULT(err, "mount_to_vfs failed");

    s_mounted = true;
    return {};
cleanup:
    free(card);
    card = NULL;
    sd_vdd_off();
    return esp_error::make_error_code(err);
}

// Deliberately does nothing -- see s_mounted's comment. The card stays
// mounted and powered for the life of the session once sd_mount() has
// succeeded once; sd_deinit_slot() (not normally called during operation,
// only at a real shutdown) is the actual teardown path.
// cppcheck-suppress unusedFunction
void sd_unmount() {}

// cppcheck-suppress unusedFunction
void sd_deinit_slot() {
    s_mounted = false;
    BYTE pdrv = ff_diskio_get_pdrv_card(card);
    if (pdrv != 0xff) {
        const char drv[3] = { (char)('0' + pdrv), ':', 0 };
        f_mount(NULL, drv, 0);
        esp_vfs_fat_unregister_path(base_path);
        ff_diskio_unregister(pdrv);
        free(card);
        card = NULL;
    }
    sdmmc_host_deinit_slot(host_config.slot);
    if (pwr_ctrl_handle) {
        sd_pwr_ctrl_del_on_chip_ldo(pwr_ctrl_handle);
        pwr_ctrl_handle = NULL;
    }
    sd_vdd_off();
}
