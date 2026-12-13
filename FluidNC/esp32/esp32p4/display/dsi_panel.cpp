#include "dsi_panel.h"

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_check.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_vendor.h>
#include <esp_lcd_mipi_dsi.h>
#include <esp_lcd_panel_io.h>
#include <esp_ldo_regulator.h>
#include <esp_log.h>

static const char* TAG = "dsi_panel";

// LDO_VO3 feeds VDD_MIPI_DPHY on this board (same channel/voltage
// Arduino_ESP32DSIPanel used, per its EXAMPLE_MIPI_DSI_PHY_PWR_LDO_*
// macros -- this isn't board-specific tuning, it's fixed by which LDO
// output the P4's DSI PHY rail is wired to across this whole board
// family).
static constexpr int MIPI_DSI_PHY_PWR_LDO_CHAN       = 3;
static constexpr int MIPI_DSI_PHY_PWR_LDO_VOLTAGE_MV = 2500;
static constexpr int MIPI_DSI_NUM_DATA_LANES         = 2;

uint16_t* dsi_panel_init(const DisplayConfig& cfg) {
    esp_ldo_channel_handle_t      ldo_mipi_phy        = nullptr;
    esp_ldo_channel_config_t      ldo_mipi_phy_config = {
        .chan_id    = MIPI_DSI_PHY_PWR_LDO_CHAN,
        .voltage_mv = MIPI_DSI_PHY_PWR_LDO_VOLTAGE_MV,
    };
    if (esp_ldo_acquire_channel(&ldo_mipi_phy_config, &ldo_mipi_phy) != ESP_OK) {
        ESP_LOGE(TAG, "MIPI DSI PHY LDO acquire failed");
        return nullptr;
    }
    ESP_LOGI(TAG, "MIPI DSI PHY powered on");

    esp_lcd_dsi_bus_config_t bus_config = {
        .bus_id             = 0,
        .num_data_lanes     = MIPI_DSI_NUM_DATA_LANES,
        .phy_clk_src        = MIPI_DSI_PHY_CLK_SRC_DEFAULT,
        .lane_bit_rate_mbps = float(cfg.lane_bit_rate),
    };
    esp_lcd_dsi_bus_handle_t mipi_dsi_bus = nullptr;
    if (esp_lcd_new_dsi_bus(&bus_config, &mipi_dsi_bus) != ESP_OK) {
        ESP_LOGE(TAG, "esp_lcd_new_dsi_bus failed");
        return nullptr;
    }

    esp_lcd_dbi_io_config_t dbi_config = {
        .virtual_channel = 0,
        .lcd_cmd_bits    = 8,
        .lcd_param_bits  = 8,
    };
    esp_lcd_panel_io_handle_t io_handle = nullptr;
    if (esp_lcd_new_panel_io_dbi(mipi_dsi_bus, &dbi_config, &io_handle) != ESP_OK) {
        ESP_LOGE(TAG, "esp_lcd_new_panel_io_dbi failed");
        return nullptr;
    }

    esp_lcd_dpi_panel_config_t dpi_config = {
        .virtual_channel    = 0,
        .dpi_clk_src        = MIPI_DSI_DPI_CLK_SRC_DEFAULT,
        .dpi_clock_freq_mhz = float(cfg.prefer_speed / 1000000),
        .pixel_format       = LCD_COLOR_PIXEL_FORMAT_RGB565,
        .num_fbs            = 1,
        .video_timing =
            {
                .h_size             = cfg.width,
                .v_size             = cfg.height,
                .hsync_pulse_width  = cfg.hsync_pulse_width,
                .hsync_back_porch   = cfg.hsync_back_porch,
                .hsync_front_porch  = cfg.hsync_front_porch,
                .vsync_pulse_width  = cfg.vsync_pulse_width,
                .vsync_back_porch   = cfg.vsync_back_porch,
                .vsync_front_porch  = cfg.vsync_front_porch,
            },
        .flags = { .use_dma2d = true },
    };

    esp_lcd_panel_handle_t panel_handle = nullptr;
    if (esp_lcd_new_panel_dpi(mipi_dsi_bus, &dpi_config, &panel_handle) != ESP_OK) {
        ESP_LOGE(TAG, "esp_lcd_new_panel_dpi failed");
        return nullptr;
    }

    for (size_t i = 0; i < cfg.init_cmds_size; i++) {
        const lcd_init_cmd_t& op = cfg.init_cmds[i];
        if (esp_lcd_panel_io_tx_param(io_handle, op.cmd, op.data, op.data_bytes) != ESP_OK) {
            ESP_LOGE(TAG, "panel init command 0x%02x failed", op.cmd);
            return nullptr;
        }
        vTaskDelay(pdMS_TO_TICKS(op.delay_ms));
    }

    if (esp_lcd_panel_init(panel_handle) != ESP_OK) {
        ESP_LOGE(TAG, "esp_lcd_panel_init failed");
        return nullptr;
    }

    void* frame_buffer = nullptr;
    if (esp_lcd_dpi_panel_get_frame_buffer(panel_handle, 1, &frame_buffer) != ESP_OK || !frame_buffer) {
        ESP_LOGE(TAG, "esp_lcd_dpi_panel_get_frame_buffer failed");
        return nullptr;
    }

    return static_cast<uint16_t*>(frame_buffer);
}
