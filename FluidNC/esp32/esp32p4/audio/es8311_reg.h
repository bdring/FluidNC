// Register addresses for the ES8311 audio codec, vendored verbatim from
// Espressif's driver (Apache-2.0):
// https://github.com/espressif/esp-bsp/blob/master/components/es8311/priv_include/es8311_reg.h
#pragma once

#define ES8311_RESET_REG00 0x00 /* reset digital,csm,clock manager etc. */

#define ES8311_CLK_MANAGER_REG01 0x01 /* select clk src for mclk, enable clock for codec */
#define ES8311_CLK_MANAGER_REG02 0x02 /* clk divider and clk multiplier */
#define ES8311_CLK_MANAGER_REG03 0x03 /* adc fsmode and osr */
#define ES8311_CLK_MANAGER_REG04 0x04 /* dac osr */
#define ES8311_CLK_MANAGER_REG05 0x05 /* clk divier for adc and dac */
#define ES8311_CLK_MANAGER_REG06 0x06 /* bclk inverter and divider */
#define ES8311_CLK_MANAGER_REG07 0x07 /* tri-state, lrck divider */
#define ES8311_CLK_MANAGER_REG08 0x08 /* lrck divider */

#define ES8311_SDPIN_REG09 0x09  /* dac serial digital port */
#define ES8311_SDPOUT_REG0A 0x0A /* adc serial digital port */

#define ES8311_SYSTEM_REG0D 0x0D /* system, power up/down */
#define ES8311_SYSTEM_REG0E 0x0E /* system, power up/down */
#define ES8311_SYSTEM_REG12 0x12 /* system, Enable DAC */
#define ES8311_SYSTEM_REG13 0x13 /* system */

#define ES8311_DAC_REG32 0x32 /* dac volume */
#define ES8311_DAC_REG37 0x37 /* dac equalizer */

#define ES8311_ADC_REG1C 0x1C /* adc equalizer bypass */
