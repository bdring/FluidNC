#include <Driver/gpio_dump.h>
#include <Driver/fluidnc_gpio.h>
#include "driver/gpio.h"
#include "hal/gpio_hal.h"
#include <vector>
#include "Protocol.h"

// Support functions for gpio_dump
static bool exists(gpio_num_t gpio) {
    return GPIO_PIN_MUX_REG[gpio];  // Missing GPIOs have 0 entries in this array
}
static bool output_level(gpio_num_t gpio) {
    if (gpio < 32) {
        return REG_READ(GPIO_OUT_REG) & (1 << gpio);
    } else {
        return REG_READ(GPIO_OUT1_REG) & (1 << (gpio - 32));
    }
}

static bool is_input(gpio_num_t gpio) {
    return GET_PERI_REG_MASK(GPIO_PIN_MUX_REG[gpio], FUN_IE);
}
static bool is_output(gpio_num_t gpio) {
    if (gpio < 32) {
        return GET_PERI_REG_MASK(GPIO_ENABLE_REG, 1 << gpio);
    } else {
        return GET_PERI_REG_MASK(GPIO_ENABLE1_REG, 1 << (gpio - 32));
    }
}
static uint8_t gpio_function(gpio_num_t gpio) {
    return REG_GET_FIELD(GPIO_PIN_MUX_REG[gpio], MCU_SEL);
}
static uint32_t gpio_out_sel(gpio_num_t gpio) {
    return REG_READ(GPIO_FUNC0_OUT_SEL_CFG_REG + (gpio * 4));
}
// Unlike the original ESP32/S3 (whose per-signal GPIO_FUNCn_IN_SEL_CFG_REG
// registers start at n=0), the P4 has no FUNC0_IN_SEL_CFG_REG -- the first
// one is FUNC1, at what would otherwise be FUNC0's address. Verified
// against FluidNC/esp32/esp32p4_es's gpio_reg.h: GPIO_FUNC1_IN_SEL_CFG_REG
// sits right where a FUNC0 register would have been, and FUNCn for n>=1
// are evenly spaced 4 bytes apart after it, so this shifts the index by
// one instead of assuming a FUNC0 base like the older chips do.
static uint32_t gpio_in_sel(uint32_t function) {
    return function == 0 ? 0 : REG_READ(GPIO_FUNC1_IN_SEL_CFG_REG + (function - 1) * 4);
}

// The highest defined GPIO_FUNCn_IN_SEL_CFG_REG index (n=1..255) in
// gpio_reg.h -- i.e. the number of distinct peripheral input signals the
// matrix can route a GPIO to.
static constexpr uint32_t MAX_MATRIX_FUNCTION = 255;

// clang-format off
// Per-pin IOMUX alternate-function names, extracted directly from
// soc/esp32p4/register/hw_ver1/soc/io_mux_reg.h's FUNC_GPIOn_* macros
// (function index 0-4, selected via the MCU_SEL field) rather than
// hand-transcribed from the technical reference manual, so these are
// exactly what the toolchain's own headers define -- not guesses.
struct pin_mux {
    pinnum_t    pinnum;
    const char* functions[5];
} const pins[] = {
    { 0,  { "GPIO0_0", "GPIO0", "-", "-", "-" } },
    { 1,  { "GPIO1_0", "GPIO1", "-", "-", "-" } },
    { 2,  { "MTCK", "GPIO2", "-", "-", "-" } },
    { 3,  { "MTDI", "GPIO3", "-", "-", "-" } },
    { 4,  { "MTMS", "GPIO4", "-", "-", "-" } },
    { 5,  { "MTDO", "GPIO5", "-", "-", "-" } },
    { 6,  { "GPIO6_0", "GPIO6", "-", "SPI2_HOLD_PAD", "-" } },
    { 7,  { "GPIO7_0", "GPIO7", "-", "SPI2_CS_PAD", "-" } },
    { 8,  { "GPIO8_0", "GPIO8", "UART0_RTS_PAD", "SPI2_D_PAD", "-" } },
    { 9,  { "GPIO9_0", "GPIO9", "UART0_CTS_PAD", "SPI2_CK_PAD", "-" } },
    { 10, { "GPIO10_0", "GPIO10", "UART1_TXD_PAD", "SPI2_Q_PAD", "-" } },
    { 11, { "GPIO11_0", "GPIO11", "UART1_RXD_PAD", "SPI2_WP_PAD", "-" } },
    { 12, { "GPIO12_0", "GPIO12", "UART1_RTS_PAD", "-", "-" } },
    { 13, { "GPIO13_0", "GPIO13", "UART1_CTS_PAD", "-", "-" } },
    { 14, { "GPIO14_0", "GPIO14", "-", "-", "-" } },
    { 15, { "GPIO15_0", "GPIO15", "-", "-", "-" } },
    { 16, { "GPIO16_0", "GPIO16", "-", "-", "-" } },
    { 17, { "GPIO17_0", "GPIO17", "-", "-", "-" } },
    { 18, { "GPIO18_0", "GPIO18", "-", "-", "-" } },
    { 19, { "GPIO19_0", "GPIO19", "-", "-", "-" } },
    { 20, { "GPIO20_0", "GPIO20", "-", "-", "-" } },
    { 21, { "GPIO21_0", "GPIO21", "-", "-", "-" } },
    { 22, { "GPIO22_0", "GPIO22", "-", "-", "DBG_PSRAM_CK_PAD" } },
    { 23, { "GPIO23_0", "GPIO23", "-", "REF_50M_CLK_PAD", "DBG_PSRAM_CS_PAD" } },
    { 24, { "GPIO24_0", "GPIO24", "-", "-", "-" } },
    { 25, { "GPIO25_0", "GPIO25", "-", "-", "-" } },
    { 26, { "GPIO26_0", "GPIO26", "-", "-", "-" } },
    { 27, { "GPIO27_0", "GPIO27", "-", "-", "-" } },
    { 28, { "GPIO28_0", "GPIO28", "SPI2_CS_PAD", "EMAC_PHY_RXDV_PAD", "DBG_PSRAM_D_PAD" } },
    { 29, { "GPIO29_0", "GPIO29", "SPI2_D_PAD", "EMAC_PHY_RXD0_PAD", "DBG_PSRAM_Q_PAD" } },
    { 30, { "GPIO30_0", "GPIO30", "SPI2_CK_PAD", "EMAC_PHY_RXD1_PAD", "DBG_PSRAM_WP_PAD" } },
    { 31, { "GPIO31_0", "GPIO31", "SPI2_Q_PAD", "EMAC_PHY_RXER_PAD", "DBG_PSRAM_HOLD_PAD" } },
    { 32, { "GPIO32_0", "GPIO32", "SPI2_HOLD_PAD", "EMAC_RMII_CLK_PAD", "DBG_PSRAM_DQ4_PAD" } },
    { 33, { "GPIO33_0", "GPIO33", "SPI2_WP_PAD", "EMAC_PHY_TXEN_PAD", "DBG_PSRAM_DQ5_PAD" } },
    { 34, { "GPIO34_0", "GPIO34", "SPI2_IO4_PAD", "EMAC_PHY_TXD0_PAD", "DBG_PSRAM_DQ6_PAD" } },
    { 35, { "GPIO35_0", "GPIO35", "SPI2_IO5_PAD", "EMAC_PHY_TXD1_PAD", "DBG_PSRAM_DQ7_PAD" } },
    { 36, { "GPIO36_0", "GPIO36", "SPI2_IO6_PAD", "EMAC_PHY_TXER_PAD", "DBG_PSRAM_DQS_0_PAD" } },
    { 37, { "UART0_TXD_PAD", "GPIO37", "SPI2_IO7_PAD", "-", "-" } },
    { 38, { "UART0_RXD_PAD", "GPIO38", "SPI2_DQS_PAD", "-", "-" } },
    { 39, { "SD1_CDATA0_PAD", "GPIO39", "BIST_PAD", "REF_50M_CLK_PAD", "DBG_PSRAM_DQ8_PAD" } },
    { 40, { "SD1_CDATA1_PAD", "GPIO40", "BIST_PAD", "EMAC_PHY_TXEN_PAD", "DBG_PSRAM_DQ9_PAD" } },
    { 41, { "SD1_CDATA2_PAD", "GPIO41", "BIST_PAD", "EMAC_PHY_TXD0_PAD", "DBG_PSRAM_DQ10_PAD" } },
    { 42, { "SD1_CDATA3_PAD", "GPIO42", "BIST_PAD", "EMAC_PHY_TXD1_PAD", "DBG_PSRAM_DQ11_PAD" } },
    { 43, { "SD1_CCLK_PAD", "GPIO43", "BIST_PAD", "EMAC_PHY_TXER_PAD", "DBG_PSRAM_DQ12_PAD" } },
    { 44, { "SD1_CCMD_PAD", "GPIO44", "BIST_PAD", "EMAC_RMII_CLK_PAD", "DBG_PSRAM_DQ13_PAD" } },
    { 45, { "SD1_CDATA4_PAD", "GPIO45", "BIST_PAD", "EMAC_PHY_RXDV_PAD", "DBG_PSRAM_DQ14_PAD" } },
    { 46, { "SD1_CDATA5_PAD", "GPIO46", "BIST_PAD", "EMAC_PHY_RXD0_PAD", "DBG_PSRAM_DQ15_PAD" } },
    { 47, { "SD1_CDATA6_PAD", "GPIO47", "BIST_PAD", "EMAC_PHY_RXD1_PAD", "DBG_PSRAM_DQS_1_PAD" } },
    { 48, { "SD1_CDATA7_PAD", "GPIO48", "BIST_PAD", "EMAC_PHY_RXER_PAD", "-" } },
    { 49, { "GPIO49_0", "GPIO49", "-", "EMAC_PHY_TXEN_PAD", "DBG_FLASH_CS_PAD" } },
    { 50, { "GPIO50_0", "GPIO50", "-", "EMAC_RMII_CLK_PAD", "DBG_FLASH_Q_PAD" } },
    { 51, { "GPIO51_0", "GPIO51", "-", "EMAC_PHY_RXDV_PAD", "DBG_FLASH_WP_PAD" } },
    { 52, { "GPIO52_0", "GPIO52", "-", "EMAC_PHY_RXD0_PAD", "DBG_FLASH_HOLD_PAD" } },
    { 53, { "GPIO53_0", "GPIO53", "-", "EMAC_PHY_RXD1_PAD", "DBG_FLASH_CK_PAD" } },
    { 54, { "GPIO54_0", "GPIO54", "-", "EMAC_PHY_RXER_PAD", "DBG_FLASH_D_PAD" } },
    { INVALID_PINNUM, { "" }, },
};
// clang-format on

static const char* pin_function_name(gpio_num_t gpio, uint8_t function) {
    for (const pin_mux* p = pins; p->pinnum != INVALID_PINNUM; ++p) {
        if (p->pinnum == gpio) {
            return p->functions[function];
        }
    }
    return "";
}

// Unlike the esp32/esp32s3 versions of this file, we don't have a verified
// signal-name table for the ~255 GPIO matrix input signals (that would
// mean hand-transcribing the P4 technical reference manual's matrix
// chapter, which we can't verify from the toolchain headers alone the way
// the per-pin IOMUX table above was built). So the matrix dump below shows
// raw signal numbers instead of names -- still useful for seeing which
// signals are actively routed and to which GPIO, just not self-describing.
static void show_matrix(Print& out) {
    for (uint32_t function = 1; function <= MAX_MATRIX_FUNCTION; ++function) {
        uint32_t in_sel = gpio_in_sel(function);
        if (in_sel & 0x80) {
            out << "signal " << function << " <- GPIO" << (in_sel & 0x3f);
            if (in_sel & 0x40) {
                out << " invert";
            }
            out << '\n';
        }
    }
}

void gpio_dump(Print& out) {
    for (uint32_t gpio = 0; gpio < SOC_GPIO_PIN_COUNT; ++gpio) {
        gpio_num_t gpio_num = static_cast<gpio_num_t>(gpio);
        if (exists(gpio_num)) {
            out << gpio_num << " ";
            const char* function_name = pin_function_name(gpio_num, gpio_function(gpio_num));
            out << function_name;
            if (!strncmp(function_name, "GPIO", 4)) {
                if (is_output(gpio_num)) {
                    out << " O" << output_level(gpio_num);
                }
                if (is_input(gpio_num)) {
                    out << " I" << gpio_get_level(gpio_num);
                }
            }
            uint32_t out_sel = gpio_out_sel(gpio_num);
            if (out_sel != 256) {
                out << " -> signal " << out_sel;
            }
            out << '\n';
        }
    }
    out << "Input Matrix\n";
    show_matrix(out);
}
