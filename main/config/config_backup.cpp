#include "config_backup.hpp"
#include "app_config.hpp"
#include "profile_mapper.hpp"
#include "ui/ui_manager.hpp"
#include "cJSON.h"
#include "esp_log.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static const char *TAG = "CONFIG_BACKUP";
static char s_last_status[64] = "";

const char* config_backup_get_last_status(void) {
    return s_last_status;
}

void config_backup_clear_last_status(void) {
    s_last_status[0] = '\0';
}

esp_err_t config_backup_save_json(const char *filepath) {
    app_config_flush_save();

    cJSON *root = cJSON_CreateObject();
    if (!root) {
        snprintf(s_last_status, sizeof(s_last_status), "JSON ALLOC FAILED");
        return ESP_ERR_NO_MEM;
    }

    cJSON_AddStringToObject(root, "magic", "PBWZ26_BACKUP");
    cJSON_AddNumberToObject(root, "version", 1);

    // 1. System Settings
    cJSON *sys = cJSON_CreateObject();
    cJSON_AddNumberToObject(sys, "touch_hz", g_cfg.touch_hz);
    cJSON_AddNumberToObject(sys, "display_hz", g_cfg.display_hz);
    cJSON_AddNumberToObject(sys, "active_ble_slot", g_cfg.active_ble_slot);
    cJSON_AddNumberToObject(sys, "gamepad_profile", g_cfg.gamepad_profile);
    cJSON_AddNumberToObject(sys, "usb_mode", g_cfg.usb_mode);
    cJSON_AddNumberToObject(sys, "vid_pid_preset", g_cfg.vid_pid_preset);
    cJSON_AddStringToObject(sys, "ble_device_name", g_cfg.ble_device_name);
    cJSON_AddNumberToObject(sys, "display_brightness_pct", g_cfg.display_brightness_pct);
    cJSON_AddNumberToObject(sys, "display_idle_timeout_s", g_cfg.display_idle_timeout_s);
    cJSON_AddNumberToObject(sys, "deep_sleep_timeout_m", g_cfg.deep_sleep_timeout_m);
    cJSON_AddNumberToObject(sys, "menu0_timeout_s", g_cfg.menu0_timeout_s);
    cJSON_AddNumberToObject(sys, "user_std_menu", g_cfg.user_std_menu);
    cJSON_AddNumberToObject(sys, "debounce_ms", g_cfg.debounce_ms);
    cJSON_AddBoolToObject(sys, "debug_overlay_enabled", g_cfg.debug_overlay_enabled);
    cJSON_AddNumberToObject(sys, "debug_uart_level", g_cfg.debug_uart_level);
    cJSON_AddNumberToObject(sys, "debug_overlay_level", g_cfg.debug_overlay_level);
    cJSON_AddBoolToObject(sys, "remap_btn_y_to_x", g_cfg.remap_btn_y_to_x);
    cJSON_AddNumberToObject(sys, "audio_volume_pct", g_cfg.audio_volume_pct);
    cJSON_AddBoolToObject(sys, "speaker_enabled", g_cfg.speaker_enabled);
    cJSON_AddNumberToObject(sys, "led_press_effect", g_cfg.led_press_effect);
    cJSON_AddNumberToObject(sys, "led_release_effect", g_cfg.led_release_effect);
    cJSON_AddNumberToObject(sys, "led_theme", g_cfg.led_theme);
    cJSON_AddNumberToObject(sys, "led_idle_timeout_s", g_cfg.led_idle_timeout_s);

    cJSON *segs = cJSON_CreateArray();
    for (int i = 0; i < SEG_COUNT; i++) {
        cJSON *seg = cJSON_CreateObject();
        cJSON_AddNumberToObject(seg, "start_idx", g_cfg.led_segments[i].start_idx);
        cJSON_AddNumberToObject(seg, "count", g_cfg.led_segments[i].count);
        cJSON_AddNumberToObject(seg, "reversed", g_cfg.led_segments[i].reversed);
        cJSON_AddNumberToObject(seg, "brightness", g_cfg.led_segments[i].brightness);
        cJSON_AddItemToArray(segs, seg);
    }
    cJSON_AddItemToObject(sys, "led_segments", segs);
    cJSON_AddItemToObject(root, "system_config", sys);

    // 2. Controller Profiles
    uint8_t prof_count = ProfileMapper::get_profile_count();
    cJSON_AddNumberToObject(root, "profile_count", prof_count);
    cJSON_AddNumberToObject(root, "active_profile_index", ProfileMapper::get_active_index());

    cJSON *profs_arr = cJSON_CreateArray();
    for (uint8_t i = 0; i < prof_count; i++) {
        const controller_profile_t &p = ProfileMapper::get_profile_at(i);
        cJSON *prof_obj = cJSON_CreateObject();
        cJSON_AddStringToObject(prof_obj, "name", p.name);
        cJSON_AddNumberToObject(prof_obj, "vid", p.vid);
        cJSON_AddNumberToObject(prof_obj, "pid", p.pid);
        cJSON_AddNumberToObject(prof_obj, "ps_mode", p.ps_mode);
        cJSON_AddNumberToObject(prof_obj, "xinput_mode", p.xinput_mode);
        cJSON_AddNumberToObject(prof_obj, "usb_speed_mode", p.usb_speed_mode);
        cJSON_AddNumberToObject(prof_obj, "bt_enabled", p.bt_enabled);
        cJSON_AddNumberToObject(prof_obj, "shift_hold_ms", p.shift_hold_ms);
        cJSON_AddNumberToObject(prof_obj, "nudge_deadzone", p.nudge_deadzone);
        cJSON_AddNumberToObject(prof_obj, "nudge_gain_x", p.nudge_gain_x);
        cJSON_AddNumberToObject(prof_obj, "nudge_gain_y", p.nudge_gain_y);
        cJSON_AddNumberToObject(prof_obj, "gyro_tilt_deg", p.gyro_tilt_deg);
        cJSON_AddNumberToObject(prof_obj, "plunger_action", p.plunger_action);

        cJSON *slots_arr = cJSON_CreateArray();
        for (int s = 0; s < SLOT_COUNT; s++) {
            cJSON_AddItemToArray(slots_arr, cJSON_CreateNumber(p.slots[s]));
        }
        cJSON_AddItemToObject(prof_obj, "slots", slots_arr);

        cJSON_AddItemToArray(profs_arr, prof_obj);
    }
    cJSON_AddItemToObject(root, "profiles", profs_arr);

    char *json_str = cJSON_Print(root);
    cJSON_Delete(root);

    if (!json_str) {
        snprintf(s_last_status, sizeof(s_last_status), "JSON SERIALIZE ERROR");
        return ESP_ERR_NO_MEM;
    }

    FILE *f = fopen(filepath, "w");
    if (!f) {
        ESP_LOGE(TAG, "Failed to open %s for writing!", filepath);
        snprintf(s_last_status, sizeof(s_last_status), "FILE WRITE ERROR");
        cJSON_free(json_str);
        return ESP_FAIL;
    }

    size_t len = strlen(json_str);
    size_t written = fwrite(json_str, 1, len, f);
    fclose(f);
    cJSON_free(json_str);

    if (written != len) {
        ESP_LOGE(TAG, "Incomplete write to %s (%u / %u)", filepath, (unsigned int)written, (unsigned int)len);
        snprintf(s_last_status, sizeof(s_last_status), "INCOMPLETE WRITE");
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Full config backup saved to %s (%u bytes)", filepath, (unsigned int)len);
    snprintf(s_last_status, sizeof(s_last_status), "BACKUP SAVED (JSON)");
    return ESP_OK;
}

esp_err_t config_backup_restore_json(const char *filepath) {
    FILE *f = fopen(filepath, "r");
    if (!f) {
        ESP_LOGW(TAG, "Backup file %s not found!", filepath);
        snprintf(s_last_status, sizeof(s_last_status), "NO BACKUP FILE FOUND");
        return ESP_ERR_NOT_FOUND;
    }

    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);

    if (sz <= 10 || sz > 128 * 1024) {
        fclose(f);
        ESP_LOGE(TAG, "Invalid backup file size: %ld bytes", sz);
        snprintf(s_last_status, sizeof(s_last_status), "INVALID BACKUP FILE");
        return ESP_ERR_INVALID_SIZE;
    }

    char *buf = (char *)malloc(sz + 1);
    if (!buf) {
        fclose(f);
        snprintf(s_last_status, sizeof(s_last_status), "RESTORE OUT OF MEM");
        return ESP_ERR_NO_MEM;
    }

    size_t rd = fread(buf, 1, sz, f);
    fclose(f);
    buf[rd] = '\0';

    cJSON *root = cJSON_Parse(buf);
    free(buf);

    if (!root) {
        ESP_LOGE(TAG, "Failed to parse JSON backup file!");
        snprintf(s_last_status, sizeof(s_last_status), "JSON PARSE FAILED");
        return ESP_FAIL;
    }

    // 1. Restore System Config
    cJSON *sys = cJSON_GetObjectItem(root, "system_config");
    if (sys) {
        cJSON *item = NULL;
        if ((item = cJSON_GetObjectItem(sys, "touch_hz"))) g_cfg.touch_hz = (uint8_t)item->valueint;
        if ((item = cJSON_GetObjectItem(sys, "display_hz"))) g_cfg.display_hz = (uint8_t)item->valueint;
        if ((item = cJSON_GetObjectItem(sys, "active_ble_slot"))) g_cfg.active_ble_slot = (uint8_t)item->valueint;
        if ((item = cJSON_GetObjectItem(sys, "gamepad_profile"))) g_cfg.gamepad_profile = (uint8_t)item->valueint;
        if ((item = cJSON_GetObjectItem(sys, "usb_mode"))) g_cfg.usb_mode = (uint8_t)item->valueint;
        if ((item = cJSON_GetObjectItem(sys, "vid_pid_preset"))) g_cfg.vid_pid_preset = (uint8_t)item->valueint;
        if ((item = cJSON_GetObjectItem(sys, "ble_device_name")) && item->valuestring) {
            strncpy(g_cfg.ble_device_name, item->valuestring, sizeof(g_cfg.ble_device_name) - 1);
            g_cfg.ble_device_name[sizeof(g_cfg.ble_device_name) - 1] = '\0';
        }
        if ((item = cJSON_GetObjectItem(sys, "display_brightness_pct"))) g_cfg.display_brightness_pct = (uint8_t)item->valueint;
        if ((item = cJSON_GetObjectItem(sys, "display_idle_timeout_s"))) g_cfg.display_idle_timeout_s = (uint16_t)item->valueint;
        if ((item = cJSON_GetObjectItem(sys, "deep_sleep_timeout_m"))) g_cfg.deep_sleep_timeout_m = (uint8_t)std::clamp(item->valueint, 5, 120);
        if ((item = cJSON_GetObjectItem(sys, "menu0_timeout_s"))) g_cfg.menu0_timeout_s = (uint16_t)item->valueint;
        if ((item = cJSON_GetObjectItem(sys, "user_std_menu"))) g_cfg.user_std_menu = (uint8_t)item->valueint;
        if ((item = cJSON_GetObjectItem(sys, "debounce_ms"))) g_cfg.debounce_ms = (uint8_t)item->valueint;
        if ((item = cJSON_GetObjectItem(sys, "debug_overlay_enabled"))) g_cfg.debug_overlay_enabled = cJSON_IsTrue(item);
        if ((item = cJSON_GetObjectItem(sys, "debug_uart_level"))) g_cfg.debug_uart_level = (uint8_t)item->valueint;
        if ((item = cJSON_GetObjectItem(sys, "debug_overlay_level"))) g_cfg.debug_overlay_level = (uint8_t)item->valueint;
        if ((item = cJSON_GetObjectItem(sys, "remap_btn_y_to_x"))) g_cfg.remap_btn_y_to_x = cJSON_IsTrue(item);
        if ((item = cJSON_GetObjectItem(sys, "audio_volume_pct"))) g_cfg.audio_volume_pct = (uint8_t)item->valueint;
        if ((item = cJSON_GetObjectItem(sys, "speaker_enabled"))) g_cfg.speaker_enabled = cJSON_IsTrue(item);
        if ((item = cJSON_GetObjectItem(sys, "led_press_effect"))) g_cfg.led_press_effect = (uint8_t)item->valueint;
        if ((item = cJSON_GetObjectItem(sys, "led_release_effect"))) g_cfg.led_release_effect = (uint8_t)item->valueint;
        if ((item = cJSON_GetObjectItem(sys, "led_theme"))) g_cfg.led_theme = (uint8_t)item->valueint;
        if ((item = cJSON_GetObjectItem(sys, "led_idle_timeout_s"))) g_cfg.led_idle_timeout_s = (uint16_t)item->valueint;

        cJSON *segs = cJSON_GetObjectItem(sys, "led_segments");
        if (segs && cJSON_IsArray(segs)) {
            int seg_len = cJSON_GetArraySize(segs);
            for (int i = 0; i < seg_len && i < SEG_COUNT; i++) {
                cJSON *seg = cJSON_GetArrayItem(segs, i);
                if (seg) {
                    cJSON *si = cJSON_GetObjectItem(seg, "start_idx");
                    cJSON *sc = cJSON_GetObjectItem(seg, "count");
                    cJSON *sr = cJSON_GetObjectItem(seg, "reversed");
                    cJSON *sb = cJSON_GetObjectItem(seg, "brightness");
                    if (si) g_cfg.led_segments[i].start_idx = (uint8_t)si->valueint;
                    if (sc) g_cfg.led_segments[i].count = (uint8_t)sc->valueint;
                    if (sr) g_cfg.led_segments[i].reversed = (uint8_t)sr->valueint;
                    if (sb) g_cfg.led_segments[i].brightness = (uint8_t)sb->valueint;
                }
            }
        }
    }

    // 2. Restore Profiles
    cJSON *profs_arr = cJSON_GetObjectItem(root, "profiles");
    if (profs_arr && cJSON_IsArray(profs_arr)) {
        int count = cJSON_GetArraySize(profs_arr);
        if (count > MAX_PROFILES_COUNT) count = MAX_PROFILES_COUNT;
        if (count > 0) {
            ProfileMapper::set_profile_count((uint8_t)count);
            for (int i = 0; i < count; i++) {
                cJSON *prof_obj = cJSON_GetArrayItem(profs_arr, i);
                if (!prof_obj) continue;
                controller_profile_t &p = ProfileMapper::get_profile_at(i);

                cJSON *item = NULL;
                if ((item = cJSON_GetObjectItem(prof_obj, "name")) && item->valuestring) {
                    strncpy(p.name, item->valuestring, sizeof(p.name) - 1);
                    p.name[sizeof(p.name) - 1] = '\0';
                }
                if ((item = cJSON_GetObjectItem(prof_obj, "vid"))) p.vid = (uint16_t)item->valueint;
                if ((item = cJSON_GetObjectItem(prof_obj, "pid"))) p.pid = (uint16_t)item->valueint;
                if ((item = cJSON_GetObjectItem(prof_obj, "ps_mode"))) p.ps_mode = (uint8_t)item->valueint;
                if ((item = cJSON_GetObjectItem(prof_obj, "xinput_mode"))) p.xinput_mode = (uint8_t)item->valueint;
                if ((item = cJSON_GetObjectItem(prof_obj, "usb_speed_mode"))) p.usb_speed_mode = (uint8_t)item->valueint;
                if ((item = cJSON_GetObjectItem(prof_obj, "bt_enabled"))) p.bt_enabled = (uint8_t)item->valueint;
                if ((item = cJSON_GetObjectItem(prof_obj, "shift_hold_ms"))) p.shift_hold_ms = (uint16_t)item->valueint;
                if ((item = cJSON_GetObjectItem(prof_obj, "nudge_deadzone"))) p.nudge_deadzone = (uint8_t)item->valueint;
                if ((item = cJSON_GetObjectItem(prof_obj, "nudge_gain_x"))) p.nudge_gain_x = (uint8_t)item->valueint;
                if ((item = cJSON_GetObjectItem(prof_obj, "nudge_gain_y"))) p.nudge_gain_y = (uint8_t)item->valueint;
                if ((item = cJSON_GetObjectItem(prof_obj, "gyro_tilt_deg"))) p.gyro_tilt_deg = (uint8_t)item->valueint;
                if ((item = cJSON_GetObjectItem(prof_obj, "plunger_action"))) p.plunger_action = (uint8_t)item->valueint;
                else p.plunger_action = (uint8_t)ACT_JOY_RY_NEG;

                cJSON *slots_arr = cJSON_GetObjectItem(prof_obj, "slots");
                if (slots_arr && cJSON_IsArray(slots_arr)) {
                    int slot_cnt = cJSON_GetArraySize(slots_arr);
                    for (int s = 0; s < slot_cnt && s < SLOT_COUNT; s++) {
                        cJSON *slot_item = cJSON_GetArrayItem(slots_arr, s);
                        if (slot_item) p.slots[s] = (uint8_t)slot_item->valueint;
                    }
                }
            }
        }
    }

    cJSON *act_idx_item = cJSON_GetObjectItem(root, "active_profile_index");
    if (act_idx_item) {
        ProfileMapper::set_active_index((uint8_t)act_idx_item->valueint);
    }

    cJSON_Delete(root);

    // Persist restored configurations
    app_config_save();
    ProfileMapper::save_all();

    // Reapply runtime settings
    UIManager::apply_brightness(g_cfg.display_brightness_pct);
    app_config_apply_logging_level();

    ESP_LOGI(TAG, "Configuration & profiles successfully restored from %s", filepath);
    snprintf(s_last_status, sizeof(s_last_status), "CONFIG & PROFILES RESTORED!");
    return ESP_OK;
}
