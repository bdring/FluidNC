#pragma once

#include <soc/soc_caps.h>

#define WEAK_LINK __attribute__((weak))
#define WITH_MBEDTLS
#define HAVE_UPDATE

#define MAX_N_UARTS SOC_UART_NUM
#define MAX_N_I2C SOC_I2C_NUM

// The Waveshare ESP32-P4-ETH board uses the P4's on-chip EMAC/RMII PHY
// (an IP101GR), not an SPI-attached PHY like W5500 -- see Machine/EthPhy.h
// for the RMII support added there and esp32p4/RmiiEthPins.h for this
// board's specific pin wiring.
#define MAX_N_ETH 1

// TODO: bring up native USB (OTG2.0 HS) console/CDC once the board's actual
// console wiring is confirmed. For initial bring-up, Console.cpp uses plain
// UART0, like the original esp32 target, which should work via whatever
// USB-UART bridge chip (if any) is on the board or via a USB-serial adapter
// wired to UART0's pins.
#define MAX_N_USB_HOST 0

// The number that we support, regardless of how many the chip has
#define MAX_N_DACS 0
// TODO: P4 has RMT (SOC_RMT_GROUPS), but the RMT stepping engine hasn't
// been ported/verified yet. Start with the generic TIMED engine below.
#define MAX_N_RMT 0
#define MAX_N_I2SO 1
#define MAX_N_SPI 1
#define MAX_N_SDCARD 1
// The SD card is on the SDMMC peripheral, not SPI, so it needs no CS pin
#define SDCARD_USES_SDMMC 1
#define MAX_N_SIMULATOR 0

#define MAX_N_GPIO SOC_GPIO_PIN_COUNT
#define DEFAULT_STEPPING_ENGINE Stepping::TIMED

#define STEPPING_FREQUENCY 20000000

// Serial baud rate
// The ESP32 boot text is 115200, so you will not see early startup
// messages from the ESP32 bootloader if you use a different baud rate,
// and some serial monitor programs that assume 115200 might not work.
const int BAUD_RATE = 115200;

#define LAST_ERROR lastError

#include <esp_task_wdt.h>
#include <esp_log.h>

#include "esp32-hal.h"  // disableCore0WDT

#include <esp_idf_version.h>

#include "Logging.h"

// As of ESP-IDF 5.4, the Arduino core's Wire/TwoWire implementation
// (esp32-hal-i2c-ng.c) switched to the new "driver_ng" I2C driver
// (driver/i2c_master.h). ESP-IDF now aborts at startup if the legacy
// driver (driver/i2c.h, used by esp32/i2c.cpp) is also installed
// anywhere in the same firmware ("CONFLICT! driver_ng is not allowed
// to be used with this old driver"). Route FluidNC's own I2C bus
// through Wire (arduino_i2c_driver.cpp) so everything uses driver_ng.
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 4, 0)
#    define USE_ARDUINO_I2C_DRIVER 1
#endif

inline void platform_preinit() {
#if ESP_IDF_VERSION_MAJOR >= 5
    // See esp32s3/Platform.h for why this is suppressed rather than left
    // alone: localfs_mount()/localfs_format() intentionally probe a
    // "littlefs" partition first and fall back to "spiffs", and the first
    // probe logs a benign ESP_LOGE from inside the IDF component.
    esp_log_level_set("esp_littlefs", ESP_LOG_NONE);
#endif

#if ESP_IDF_VERSION_MAJOR < 5
    disableCore0WDT();
#else
    // See esp32s3/Platform.h for the rationale: the loop task must not stay
    // subscribed to the TWDT because setup() legitimately blocks for long
    // stretches (network bring-up, etc.) without feeding any watchdog.
    // Only call esp_task_wdt_delete() if we're actually subscribed --
    // esp_task_wdt_delete() logs its own "task not found" error internally
    // when the current task isn't subscribed, before returning
    // ESP_ERR_NOT_FOUND to us, so checking first (rather than just tolerating
    // that return code below) avoids a spurious log line on every boot where
    // the framework's auto-subscription hasn't happened yet at this point.
    if (esp_task_wdt_status(NULL) == ESP_OK) {
        esp_err_t err = esp_task_wdt_delete(NULL);  // NULL means current task
        if (err != ESP_OK) {
            log_error("esp_task_wdt_delete failed: " << esp_err_to_name(err));
        }
    }
#endif
}

inline bool should_exit() {
    return false;
}

inline BaseType_t xTaskCreateAffinitySet(TaskFunction_t      pvTaskCode,
                                         const char* const   pcName,
                                         const uint32_t      usStackDepth,
                                         void* const         pvParameters,
                                         UBaseType_t         uxPriority,
                                         int                 affinityMask,
                                         TaskHandle_t* const pvCreatedTask) {
    BaseType_t core = tskNO_AFFINITY;
    if (affinityMask & 0x1) {
        core = 0;
    } else if (affinityMask & 0x2) {
        core = 1;
    }
    return xTaskCreateUniversal(pvTaskCode, pcName, usStackDepth, pvParameters, uxPriority, pvCreatedTask, core);
}
