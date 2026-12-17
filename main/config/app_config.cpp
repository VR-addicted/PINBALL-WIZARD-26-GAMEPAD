#include "app_config.hpp"
#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs_flash.h"
#include "esp_littlefs.h"

static const char *TAG = "APP_CONFIG";

app_config_t g_cfg;

static const app_config_t k_default_cfg = {
    .magic                  = CONFIG_MAGIC,
    .version                = CONFIG_VERSION_CURR,
    .rebuild_token          = CONFIG_REBUILD_TOKEN,
    .touch_hz               = 60, // 60 Hz default (raised from 30 Hz for ultra-low latency)
    .display_hz             = 60, // 60 Hz default
    .active_ble_slot        = 0,  // Bank 1
    .gamepad_profile        = PROFILE_STD_HID,
    .usb_mode               = USB_MODE_HIGHSPEED_CDC,
    .vid_pid_preset         = VID_PID_DEFAULT_PINBALL,
    .ble_device_name        = "PBWZ26",
    .display_brightness_pct = 80,
    .display_idle_timeout_s = 60,
    .deep_sleep_timeout_m   = 30,
    .menu0_timeout_s        = 20,
    .user_std_menu          = 1,
    .debounce_ms            = 5, // 5 ms eager debounce default (5..20 ms)
    .debug_overlay_enabled  = false,
    .debug_uart_level       = 5, // Default raised by 2 steps for verbose pairing/BT diagnostics
    .debug_overlay_level    = 1,
    .remap_btn_y_to_x       = false,
    .audio_volume_pct       = 70,
    .speaker_enabled        = true,
    .led_segments           = {
        { .start_idx = 0,  .count = 4,  .reversed = 0, .brightness = 255 }, // SEG_SIDE_L (idx 0..3)
        { .start_idx = 4,  .count = 1,  .reversed = 0, .brightness = 255 }, // SEG_FRONT_L (Btn B, idx 4)
        { .start_idx = 5,  .count = 10, .reversed = 0, .brightness = 255 }, // SEG_TOP_L (Outer..Inner, idx 5..14)
        { .start_idx = 15, .count = 1,  .reversed = 0, .brightness = 255 }, // SEG_UNDER_L (idx 15)
        { .start_idx = 16, .count = 4,  .reversed = 0, .brightness = 255 }, // SEG_SIDE_R (idx 16..19)
        { .start_idx = 20, .count = 1,  .reversed = 0, .brightness = 255 }, // SEG_FRONT_R (Btn A, idx 20)
        { .start_idx = 21, .count = 10, .reversed = 0, .brightness = 255 }, // SEG_TOP_R (Outer..Inner, idx 21..30)
        { .start_idx = 31, .count = 1,  .reversed = 0, .brightness = 255 }, // SEG_UNDER_R (idx 31)
    },
    .led_press_effect       = LED_PRESS_SHOCKWAVE,
    .led_release_effect     = LED_RELEASE_DECAY,
    .led_theme              = LED_THEME_AMBER_GOLD,
    .led_idle_timeout_s     = 20,
};

static int64_t s_config_save_scheduled_us = 0;

void app_config_schedule_save(uint32_t delay_ms) {
    s_config_save_scheduled_us = esp_timer_get_time() + ((int64_t)delay_ms * 1000LL);
}

void app_config_flush_save(void) {
    if (s_config_save_scheduled_us > 0) {
        s_config_save_scheduled_us = 0;
        app_config_save();
    }
}

void app_config_update(void) {
    if (s_config_save_scheduled_us > 0 && esp_timer_get_time() >= s_config_save_scheduled_us) {
        s_config_save_scheduled_us = 0;
        app_config_save();
    }
}

void app_config_apply_logging_level(void) {
    if (g_cfg.debug_uart_level < 1) g_cfg.debug_uart_level = 1;
    if (g_cfg.debug_uart_level > 10) g_cfg.debug_uart_level = 10;

    esp_log_level_t level = ESP_LOG_INFO;
    if (g_cfg.debug_uart_level <= 1) level = ESP_LOG_ERROR;
    else if (g_cfg.debug_uart_level == 2) level = ESP_LOG_WARN;
    else level = ESP_LOG_INFO; // Cap wildcard at INFO even for levels 5..10 to prevent UART/DMA starvation

    esp_log_level_set("*", level);
    // Suppress high-frequency spam from internal ESP-IDF drivers to prevent MIPI-DSI DMA underruns
    esp_log_level_set("H_SDIO_DRV", ESP_LOG_WARN);
    esp_log_level_set("rpc_core", ESP_LOG_WARN);
    esp_log_level_set("rpc_wrap", ESP_LOG_WARN);
    esp_log_level_set("H_TRANS", ESP_LOG_WARN);
    esp_log_level_set("H_API", ESP_LOG_WARN);
    esp_log_level_set("i2c.master", ESP_LOG_ERROR);
    esp_log_level_set("NimBLE", ESP_LOG_WARN);
    esp_log_level_set("sdmmc_req", ESP_LOG_WARN);
    esp_log_level_set("rmt", ESP_LOG_WARN);
    esp_log_level_set("cache", ESP_LOG_WARN);

    ESP_LOGI(TAG, "Dynamic UART Log Level set to %d/10 (%s)", g_cfg.debug_uart_level,
             (level == ESP_LOG_VERBOSE) ? "VERBOSE" :
             (level == ESP_LOG_DEBUG)   ? "DEBUG" :
             (level == ESP_LOG_INFO)    ? "INFO" :
             (level == ESP_LOG_WARN)    ? "WARN" : "ERROR");
}

void app_config_reset_defaults(void) {
    memcpy(&g_cfg, &k_default_cfg, sizeof(app_config_t));
    ESP_LOGI(TAG, "Config restored to factory defaults.");
}

esp_err_t app_config_init(void) {
    FILE *f = fopen(CONFIG_FILE_PATH, "rb");
    if (!f) {
        ESP_LOGW(TAG, "No config file found at %s. Creating new default configuration...", CONFIG_FILE_PATH);
        app_config_reset_defaults();
        app_config_apply_logging_level();
        return app_config_save();
    }

    app_config_t temp;
    size_t read_bytes = fread(&temp, 1, sizeof(app_config_t), f);
    fclose(f);

    if (read_bytes == sizeof(app_config_t) &&
        temp.magic == CONFIG_MAGIC &&
        temp.version == CONFIG_VERSION_CURR &&
        temp.rebuild_token == CONFIG_REBUILD_TOKEN) {
        memcpy(&g_cfg, &temp, sizeof(app_config_t));
        if (g_cfg.debounce_ms < 5 || g_cfg.debounce_ms > 20) {
            g_cfg.debounce_ms = 5;
        }
        if (g_cfg.deep_sleep_timeout_m < 5 || g_cfg.deep_sleep_timeout_m > 120) {
            g_cfg.deep_sleep_timeout_m = 30;
        }
        app_config_apply_logging_level();
        ESP_LOGI(TAG, "Config loaded successfully. Touch=%dHz, Display=%dHz, USB Mode=%d, BLE Slot=%d, Debug UART=%d",
                 g_cfg.touch_hz, g_cfg.display_hz, g_cfg.usb_mode, g_cfg.active_ble_slot + 1, g_cfg.debug_uart_level);
        return ESP_OK;
    }

    ESP_LOGW(TAG, "Config invalid, outdated or corrupted (read %u bytes, magic 0x%08lX, ver 0x%04X, token 0x%08lX).",
             (unsigned int)read_bytes, (unsigned long)temp.magic, temp.version, (unsigned long)temp.rebuild_token);
    app_config_reset_defaults();
    app_config_apply_logging_level();
    return app_config_save();
}

esp_err_t app_config_save(void) {
    g_cfg.magic = CONFIG_MAGIC;
    g_cfg.version = CONFIG_VERSION_CURR;
    g_cfg.rebuild_token = CONFIG_REBUILD_TOKEN;

    FILE *f = fopen(CONFIG_FILE_PATH, "wb");
    if (!f) {
        ESP_LOGE(TAG, "Failed to open %s for writing!", CONFIG_FILE_PATH);
        return ESP_FAIL;
    }

    size_t written = fwrite(&g_cfg, 1, sizeof(app_config_t), f);
    fclose(f);

    if (written != sizeof(app_config_t)) {
        ESP_LOGE(TAG, "Incomplete config write (%u / %u bytes)", (unsigned int)written, (unsigned int)sizeof(app_config_t));
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Config successfully persisted to %s", CONFIG_FILE_PATH);
    return ESP_OK;
}

esp_err_t app_config_factory_reset(void) {
    ESP_LOGW(TAG, "Executing full factory reset: wiping NVS and rewriting config defaults...");

    // Format / erase NVS
    esp_err_t err = nvs_flash_erase();
    if (err == ESP_OK) {
        nvs_flash_init();
    } else {
        ESP_LOGE(TAG, "nvs_flash_erase failed: %s", esp_err_to_name(err));
    }

    // Reset LittleFS config to defaults
    app_config_reset_defaults();
    return app_config_save();
}

const char *app_config_get_profile_name(gamepad_profile_t p) {
    switch (p) {
        case PROFILE_STD_HID: return "STD HID GAMEPAD";
        case PROFILE_XINPUT:  return "XINPUT (XBOX 360)";
        default:              return "UNKNOWN";
    }
}

const char *app_config_get_usb_mode_name(usb_mode_t m) {
    switch (m) {
        case USB_MODE_HIGHSPEED_CDC: return "USB HIGH-SPEED CDC";
        case USB_MODE_FULLSPEED_CDC: return "USB FULL-SPEED CDC";
        case USB_MODE_HID_GAMEPAD:   return "USB HID GAMEPAD";
        case USB_MODE_XINPUT:        return "USB XINPUT (XBOX)";
        default:                     return "UNKNOWN";
    }
}

const char *app_config_get_vid_pid_name(vid_pid_preset_t v) {
    switch (v) {
        case VID_PID_DEFAULT_PINBALL: return "PBWZ USB STD (303A:8001)";
        case VID_PID_XBOX_360:        return "XBOX 360 (045E:028E)";
        case VID_PID_PBWZ_USB_HS:     return "PBWZ USB HS (303A:8002)";
        case VID_PID_SONY_DS4:        return "SONY DUALSHOCK 4 (054C:05C4)";
        default:                      return "CUSTOM VID/PID";
    }
}

const char *app_config_get_segment_name(led_segment_id_t seg) {
    switch (seg) {
        case SEG_SIDE_L:    return "SIDE L (4)";
        case SEG_FRONT_L:   return "FRONT L (BTN B)";
        case SEG_TOP_L:     return "TOP FLIPPER L (10)";
        case SEG_UNDER_L:   return "UNDERBODY L (1)";
        case SEG_SIDE_R:    return "SIDE R (4)";
        case SEG_FRONT_R:   return "FRONT R (BTN A)";
        case SEG_TOP_R:     return "TOP FLIPPER R (10)";
        case SEG_UNDER_R:   return "UNDERBODY R (1)";
        default:            return "UNKNOWN";
    }
}

const char *app_config_get_press_effect_name(led_press_effect_t eff) {
    switch (eff) {
        case LED_PRESS_FLASH:     return "FLASH / STROBE";
        case LED_PRESS_SHOCKWAVE: return "SHOCKWAVE WAVE";
        case LED_PRESS_PULSE:     return "RAPID PULSE";
        case LED_PRESS_SOLID:     return "SOLID HIGHLIGHT";
        default:                  return "UNKNOWN";
    }
}

const char *app_config_get_release_effect_name(led_release_effect_t eff) {
    switch (eff) {
        case LED_RELEASE_DECAY: return "EXPONENTIAL DECAY";
        case LED_RELEASE_ECHO:  return "REVERSE ECHO WAVE";
        case LED_RELEASE_OFF:   return "INSTANT OFF";
        default:                return "UNKNOWN";
    }
}

const char *app_config_get_theme_name(led_theme_t thm) {
    switch (thm) {
        case LED_THEME_AMBER_GOLD: return "RETRO AMBER GOLD";
        case LED_THEME_ACID_GREEN: return "ACID TOXIC GREEN";
        case LED_THEME_CYBER_CYAN: return "CYBERPUNK CYAN";
        case LED_THEME_CYLON_KITT: return "K.I.T.T. CYLON RED";
        case LED_THEME_RAINBOW:    return "360 SPECTRAL RAINBOW";
        default:                   return "UNKNOWN";
    }
}
