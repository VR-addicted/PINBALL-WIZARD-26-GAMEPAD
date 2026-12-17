#include "profile_mapper.hpp"
#include "config/app_config.hpp"
#include "ble/ble_manager.hpp"
#include "usb/usb_manager.hpp"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs_flash.h"
#include "nvs.h"
#include <unistd.h>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <algorithm>

static const char *TAG = "PROF_MAP";

typedef struct __attribute__((packed)) {
    uint32_t             magic;
    uint16_t             version;
    uint8_t              count;
    uint8_t              active_idx;
    controller_profile_t profiles[MAX_PROFILES_COUNT];
} profiles_storage_t;

// Hardcoded Default Template (Matches Genuine Xbox Series X|S Controller Model 1914)
static const controller_profile_t k_default_template = {
    .name           = "Xbox Wireless Controller",
    .bt_name        = "Xbox Wireless Controller",
    .vid            = 0x045E,
    .pid            = 0x0B13, // Genuine Xbox Wireless Controller Model 1914 Bluetooth PID
    .ps_mode        = 0,
    .xinput_mode    = 1,
    .usb_speed_mode = 0, // 0=White NC, 1=Green Low/Full, 2=Blue High
    .bt_enabled     = 1,
    .shift_hold_ms  = 600,
    .nudge_deadzone = 30, // ~35% deadzone
    .nudge_gain_x   = 35, // ~40% gain
    .nudge_gain_y   = 35, // ~40% gain
    .gyro_tilt_deg  = 20,
    .ble_slot       = 0,
    .plunger_action = ACT_JOY_RY_NEG,
    .slots = {
        /* SLOT_FLIPPER_L_1 */ ACT_GP_LB,
        /* SLOT_FLIPPER_L_2 */ ACT_KB_I,
        /* SLOT_FLIPPER_R_1 */ ACT_GP_RB,
        /* SLOT_FLIPPER_R_2 */ ACT_KB_6,
        /* SLOT_SMALL_L_1   */ ACT_GP_X,
        /* SLOT_SMALL_L_2   */ ACT_KB_5,
        /* SLOT_SMALL_R_1   */ ACT_GP_X,
        /* SLOT_SMALL_R_2   */ ACT_KB_5,
        /* SLOT_FRONT_L_1   */ ACT_GP_B,
        /* SLOT_FRONT_R_1   */ ACT_GP_A,
        /* SLOT_FRONT_R_2   */ ACT_KB_8,
        /* SLOT_NUDGE_UP    */ ACT_JOY_LY_POS,
        /* SLOT_NUDGE_DOWN  */ ACT_JOY_LY_NEG,
        /* SLOT_NUDGE_LEFT  */ ACT_JOY_LX_NEG,
        /* SLOT_NUDGE_RIGHT */ ACT_JOY_LX_POS,
        /* SLOT_GYRO_UP     */ ACT_GYRO_RY_POS,
        /* SLOT_GYRO_DOWN   */ ACT_GYRO_RY_NEG,
        /* SLOT_GYRO_LEFT   */ ACT_KB_MENU,
        /* SLOT_GYRO_RIGHT  */ ACT_GYRO_RT_X
    }
};

// Preset 2: PinballFX Meta Quest X-Arcade Gamepad Mode
static const controller_profile_t k_xarcade_template = {
    .name           = "X-Arcade Gamepad",
    .bt_name        = "X-Arcade",
    .vid            = 0x303A,
    .pid            = 0x8001,
    .ps_mode        = 0,
    .xinput_mode    = 0,
    .usb_speed_mode = 0,
    .bt_enabled     = 1,
    .shift_hold_ms  = 600,
    .nudge_deadzone = 25,
    .nudge_gain_x   = 35,
    .nudge_gain_y   = 45,
    .gyro_tilt_deg  = 20,
    .ble_slot       = 1,
    .plunger_action = ACT_JOY_RY_NEG,
    .slots = {
        /* SLOT_FLIPPER_L_1 */ ACT_KB_U,
        /* SLOT_FLIPPER_L_2 */ ACT_GP_LB,
        /* SLOT_FLIPPER_R_1 */ ACT_KB_6,
        /* SLOT_FLIPPER_R_2 */ ACT_GP_RB,
        /* SLOT_SMALL_L_1   */ ACT_KB_5,
        /* SLOT_SMALL_L_2   */ ACT_GP_X,
        /* SLOT_SMALL_R_1   */ ACT_KB_5,
        /* SLOT_SMALL_R_2   */ ACT_GP_Y,
        /* SLOT_FRONT_L_1   */ ACT_KB_I,
        /* SLOT_FRONT_R_1   */ ACT_KB_8,
        /* SLOT_FRONT_R_2   */ ACT_GP_START,
        /* SLOT_NUDGE_UP    */ ACT_NONE,
        /* SLOT_NUDGE_DOWN  */ ACT_JOY_LY_POS,
        /* SLOT_NUDGE_LEFT  */ ACT_JOY_LX_NEG,
        /* SLOT_NUDGE_RIGHT */ ACT_JOY_LX_POS,
        /* SLOT_GYRO_UP     */ ACT_GP_DPAD_UP,
        /* SLOT_GYRO_DOWN   */ ACT_GP_DPAD_DOWN,
        /* SLOT_GYRO_LEFT   */ ACT_GP_DPAD_LEFT,
        /* SLOT_GYRO_RIGHT  */ ACT_GP_DPAD_RIGHT
    }
};

// Preset 3: StarWars Pinball VR Meta Quest
static const controller_profile_t k_starwars_template = {
    .name           = "StarWars Pinball VR Meta Quest",
    .bt_name        = "StarWars Pinball",
    .vid            = 0x303A,
    .pid            = 0x8003,
    .ps_mode        = 0,
    .xinput_mode    = 0,
    .usb_speed_mode = 0,
    .bt_enabled     = 1,
    .shift_hold_ms  = 600,
    .nudge_deadzone = 25,
    .nudge_gain_x   = 25,
    .nudge_gain_y   = 50,
    .gyro_tilt_deg  = 20,
    .ble_slot       = 2,
    .plunger_action = ACT_JOY_RY_NEG,
    .slots = {
        /* SLOT_FLIPPER_L_1 */ ACT_GP_LB,
        /* SLOT_FLIPPER_L_2 */ ACT_GP_DPAD_LEFT,
        /* SLOT_FLIPPER_R_1 */ ACT_GP_RB,
        /* SLOT_FLIPPER_R_2 */ ACT_GP_DPAD_RIGHT,
        /* SLOT_SMALL_L_1   */ ACT_GP_X,
        /* SLOT_SMALL_L_2   */ ACT_GP_Y,
        /* SLOT_SMALL_R_1   */ ACT_GP_Y,
        /* SLOT_SMALL_R_2   */ ACT_GP_X,
        /* SLOT_FRONT_L_1   */ ACT_GP_B,
        /* SLOT_FRONT_R_1   */ ACT_GP_A,
        /* SLOT_FRONT_R_2   */ ACT_GP_START,
        /* SLOT_NUDGE_UP    */ ACT_JOY_LY_POS,
        /* SLOT_NUDGE_DOWN  */ ACT_JOY_LY_NEG,
        /* SLOT_NUDGE_LEFT  */ ACT_JOY_LX_NEG,
        /* SLOT_NUDGE_RIGHT */ ACT_JOY_LX_POS,
        /* SLOT_GYRO_UP     */ ACT_GP_DPAD_UP,
        /* SLOT_GYRO_DOWN   */ ACT_GP_DPAD_DOWN,
        /* SLOT_GYRO_LEFT   */ ACT_GP_DPAD_LEFT,
        /* SLOT_GYRO_RIGHT  */ ACT_GP_DPAD_RIGHT
    }
};

// Preset 4: USB Standard Pinball Gamepad (Full-Speed 12 Mbps, 1000 Hz Standard Polling)
static const controller_profile_t k_usb_fs_template = {
    .name           = "USB Standard Pinball",
    .bt_name        = "PBWZ USB STD",
    .vid            = 0x303A,
    .pid            = 0x8001,
    .ps_mode        = 0,
    .xinput_mode    = 0,
    .usb_speed_mode = 1, // 1 = Green (Full-Speed 12 Mbps, 1000 Hz)
    .bt_enabled     = 0,
    .shift_hold_ms  = 600,
    .nudge_deadzone = 25,
    .nudge_gain_x   = 35,
    .nudge_gain_y   = 45,
    .gyro_tilt_deg  = 20,
    .ble_slot       = 0,
    .plunger_action = ACT_JOY_RY_NEG,
    .slots = {
        /* SLOT_FLIPPER_L_1 */ ACT_GP_LB,
        /* SLOT_FLIPPER_L_2 */ ACT_KB_I,
        /* SLOT_FLIPPER_R_1 */ ACT_GP_RB,
        /* SLOT_FLIPPER_R_2 */ ACT_KB_6,
        /* SLOT_SMALL_L_1   */ ACT_GP_X,
        /* SLOT_SMALL_L_2   */ ACT_KB_5,
        /* SLOT_SMALL_R_1   */ ACT_GP_Y,
        /* SLOT_SMALL_R_2   */ ACT_KB_5,
        /* SLOT_FRONT_L_1   */ ACT_GP_B,
        /* SLOT_FRONT_R_1   */ ACT_GP_A,
        /* SLOT_FRONT_R_2   */ ACT_GP_START,
        /* SLOT_NUDGE_UP    */ ACT_NONE,
        /* SLOT_NUDGE_DOWN  */ ACT_JOY_LY_POS,
        /* SLOT_NUDGE_LEFT  */ ACT_JOY_LX_NEG,
        /* SLOT_NUDGE_RIGHT */ ACT_JOY_LX_POS,
        /* SLOT_GYRO_UP     */ ACT_GYRO_RY_POS,
        /* SLOT_GYRO_DOWN   */ ACT_GYRO_RY_NEG,
        /* SLOT_GYRO_LEFT   */ ACT_GYRO_RX_NEG,
        /* SLOT_GYRO_RIGHT  */ ACT_GYRO_RX_POS
    }
};

// Preset 5: USB High-Speed Pinball Gamepad (High-Speed 480 Mbps, 2000 Hz Pro Polling)
static const controller_profile_t k_usb_hs_template = {
    .name           = "USB High-Speed Pinball",
    .bt_name        = "PBWZ USB HS",
    .vid            = 0x303A,
    .pid            = 0x8002,
    .ps_mode        = 0,
    .xinput_mode    = 0,
    .usb_speed_mode = 2, // 2 = Blue (High-Speed 480 Mbps, 2000 Hz)
    .bt_enabled     = 0,
    .shift_hold_ms  = 600,
    .nudge_deadzone = 25,
    .nudge_gain_x   = 35,
    .nudge_gain_y   = 45,
    .gyro_tilt_deg  = 20,
    .ble_slot       = 0,
    .plunger_action = ACT_JOY_RY_NEG,
    .slots = {
        /* SLOT_FLIPPER_L_1 */ ACT_GP_LB,
        /* SLOT_FLIPPER_L_2 */ ACT_KB_I,
        /* SLOT_FLIPPER_R_1 */ ACT_GP_RB,
        /* SLOT_FLIPPER_R_2 */ ACT_KB_6,
        /* SLOT_SMALL_L_1   */ ACT_GP_X,
        /* SLOT_SMALL_L_2   */ ACT_KB_5,
        /* SLOT_SMALL_R_1   */ ACT_GP_Y,
        /* SLOT_SMALL_R_2   */ ACT_KB_5,
        /* SLOT_FRONT_L_1   */ ACT_GP_B,
        /* SLOT_FRONT_R_1   */ ACT_GP_A,
        /* SLOT_FRONT_R_2   */ ACT_GP_START,
        /* SLOT_NUDGE_UP    */ ACT_NONE,
        /* SLOT_NUDGE_DOWN  */ ACT_JOY_LY_POS,
        /* SLOT_NUDGE_LEFT  */ ACT_JOY_LX_NEG,
        /* SLOT_NUDGE_RIGHT */ ACT_JOY_LX_POS,
        /* SLOT_GYRO_UP     */ ACT_GYRO_RY_POS,
        /* SLOT_GYRO_DOWN   */ ACT_GYRO_RY_NEG,
        /* SLOT_GYRO_LEFT   */ ACT_GYRO_RX_NEG,
        /* SLOT_GYRO_RIGHT  */ ACT_GYRO_RX_POS
    }
};

static controller_profile_t s_profiles[MAX_PROFILES_COUNT];
static uint8_t              s_profile_count = 5;
static uint8_t              s_active_idx    = 0;
static uint8_t              s_editing_idx   = 0;

// Shift & Front Left ("B") Stopwatch State
static bool    s_prev_front_l            = false;
static int64_t s_front_l_press_us        = 0;
static bool    s_shift_active            = false;
static int64_t s_front_l_short_pulse_us  = 0; // Non-zero while sending post-release short B pulse

// Nudge & Gyro Real-Time State
static volatile float s_live_pitch_deg = 0.0f;
static volatile float s_live_roll_deg  = 0.0f;

// Real-Time Strike Dot
static volatile int  s_pending_strike_x   = 0;
static volatile int  s_pending_strike_y   = 0;
static volatile bool s_has_pending_strike = false;

// Nudge 10-sample Peak Window & Anti-Gegenschwinger Lockout (PBWZ25 Architecture)
static int     s_window_cnt_lx = 0;
static float   s_window_peak_lx = 0.0f;
static int64_t s_lockout_lx_until_us = 0;

static int     s_window_cnt_rx = 0;
static float   s_window_peak_rx = 0.0f;
static int64_t s_lockout_rx_until_us = 0;

static int     s_window_cnt_uy = 0;
static float   s_window_peak_uy = 0.0f;
static int64_t s_lockout_uy_until_us = 0;

static int     s_window_cnt_dy = 0;
static float   s_window_peak_dy = 0.0f;
static int64_t s_lockout_dy_until_us = 0;

static int64_t s_ui_flash_until_us[4] = {0, 0, 0, 0}; // Up=0, Down=1, Left=2, Right=3

// Live meter levels for UI sliders (0.0f .. 1.0f)
static volatile float s_meter_dz = 0.0f;
static volatile float s_meter_gx = 0.0f;
static volatile float s_meter_gy = 0.0f;

static int64_t s_nudge_hold_until_us[4] = {0, 0, 0, 0}; // Up, Down, Left, Right digital hold timers
static float   s_nudge_latched_val[4]   = {0, 0, 0, 0};

static void sync_legacy_cfg_from_active(void) {
    const controller_profile_t &p = s_profiles[s_active_idx];
    g_cfg.gamepad_profile = p.xinput_mode ? PROFILE_XINPUT : PROFILE_STD_HID;
    if (p.vid == 0x045E) {
        g_cfg.vid_pid_preset = VID_PID_XBOX_360;
    } else if (p.vid == 0x054C || p.ps_mode) {
        g_cfg.vid_pid_preset = VID_PID_SONY_DS4;
    } else if (p.vid == 0x303A && p.pid == 0x8002) {
        g_cfg.vid_pid_preset = VID_PID_PBWZ_USB_HS;
    } else {
        g_cfg.vid_pid_preset = VID_PID_DEFAULT_PINBALL;
    }
    if (p.usb_speed_mode == 2) {
        g_cfg.usb_mode = p.xinput_mode ? USB_MODE_XINPUT : USB_MODE_HID_GAMEPAD;
    } else if (p.usb_speed_mode == 1) {
        g_cfg.usb_mode = p.xinput_mode ? USB_MODE_XINPUT : USB_MODE_HID_GAMEPAD;
    } else {
        g_cfg.usb_mode = USB_MODE_HIGHSPEED_CDC;
    }
}

static void init_default_profiles(void) {
    memset(s_profiles, 0, sizeof(s_profiles));
    s_profiles[0] = k_default_template;
    s_profiles[1] = k_xarcade_template;
    s_profiles[2] = k_starwars_template;
    s_profiles[3] = k_usb_fs_template;
    s_profiles[4] = k_usb_hs_template;
    s_profile_count = 5;
    s_active_idx = 3;     // Default active profile: Map 04 (USB Standard Pinball, 1000 Hz)
    s_editing_idx = 3;
    sync_legacy_cfg_from_active();
}

esp_err_t ProfileMapper::init(void) {
    nvs_handle_t nvs_h;
    uint32_t stored_epoch = 0;
    bool force_epoch_reset = false;
    esp_err_t nvs_err = nvs_open("pbwz_sys", NVS_READWRITE, &nvs_h);
    if (nvs_err == ESP_OK) {
        if (nvs_get_u32(nvs_h, "cfg_epoch", &stored_epoch) != ESP_OK || stored_epoch != PBWZ_CONFIG_BUILD_EPOCH) {
            ESP_LOGW(TAG, "Config epoch update required (stored=%lu, current=%lu). Deploying base templates...",
                     (unsigned long)stored_epoch, (unsigned long)PBWZ_CONFIG_BUILD_EPOCH);
            force_epoch_reset = true;
        }
    } else {
        force_epoch_reset = true;
    }

    if (force_epoch_reset) {
        init_default_profiles();
        save_all();
        unlink("/littlefs/ble_slots.bin"); // Force fresh BLE slots with locked base slots
        if (nvs_err == ESP_OK) {
            nvs_set_u32(nvs_h, "cfg_epoch", PBWZ_CONFIG_BUILD_EPOCH);
            nvs_commit(nvs_h);
            nvs_close(nvs_h);
        }
        ESP_LOGI(TAG, "Factory default base templates (Xbox & X-Arcade) deployed successfully.");
        return ESP_OK;
    }

    if (nvs_err == ESP_OK) {
        nvs_close(nvs_h);
    }

    FILE *f = fopen(PROFILES_FILE_PATH, "rb");
    if (!f) {
        ESP_LOGI(TAG, "No %s found. Creating default controller profiles...", PROFILES_FILE_PATH);
        init_default_profiles();
        return save_all();
    }

    profiles_storage_t st;
    size_t r = fread(&st, 1, sizeof(st), f);

    // Migration support: check if existing file is v1.7 (0x0107), v1.6 (0x0106), v1.5 (0x0105) or v1 (0x0101)
    if (r != sizeof(st) || st.version != PROFILES_VERSION) {
        fseek(f, 0, SEEK_SET);
        typedef struct __attribute__((packed)) {
            char     name[40];
            char     bt_name[28];
            uint16_t vid;
            uint16_t pid;
            uint8_t  ps_mode;
            uint8_t  xinput_mode;
            uint8_t  usb_speed_mode;
            uint8_t  bt_enabled;
            uint16_t shift_hold_ms;
            uint8_t  nudge_deadzone;
            uint8_t  nudge_gain_x;
            uint8_t  nudge_gain_y;
            uint8_t  gyro_tilt_deg;
            uint8_t  ble_slot;
            uint8_t  slots[SLOT_COUNT];
        } controller_profile_v107_t;

        typedef struct __attribute__((packed)) {
            uint32_t magic;
            uint16_t version;
            uint8_t  count;
            uint8_t  active_idx;
            controller_profile_v107_t profiles[MAX_PROFILES_COUNT];
        } profiles_storage_v107_t;

        profiles_storage_v107_t st_v107;
        size_t r_v107 = fread(&st_v107, 1, sizeof(st_v107), f);
        if (r_v107 == sizeof(st_v107) && st_v107.magic == PROFILES_MAGIC && st_v107.version == 0x0107 &&
            st_v107.count >= 1 && st_v107.count <= MAX_PROFILES_COUNT) {
            ESP_LOGI(TAG, "Migrating profiles from v1.7 (0x0107) to v1.8 (0x%04X)...", PROFILES_VERSION);
            s_profile_count = st_v107.count;
            s_active_idx = (st_v107.active_idx < s_profile_count) ? st_v107.active_idx : 0;
            s_editing_idx = s_active_idx;
            memset(s_profiles, 0, sizeof(s_profiles));
            for (uint8_t i = 0; i < s_profile_count; i++) {
                memcpy(s_profiles[i].name, st_v107.profiles[i].name, 40);
                memcpy(s_profiles[i].bt_name, st_v107.profiles[i].bt_name, 28);
                s_profiles[i].vid = st_v107.profiles[i].vid;
                s_profiles[i].pid = st_v107.profiles[i].pid;
                s_profiles[i].ps_mode = st_v107.profiles[i].ps_mode;
                s_profiles[i].xinput_mode = st_v107.profiles[i].xinput_mode;
                s_profiles[i].usb_speed_mode = st_v107.profiles[i].usb_speed_mode;
                s_profiles[i].bt_enabled = st_v107.profiles[i].bt_enabled;
                s_profiles[i].shift_hold_ms = st_v107.profiles[i].shift_hold_ms;
                s_profiles[i].nudge_deadzone = st_v107.profiles[i].nudge_deadzone;
                s_profiles[i].nudge_gain_x = st_v107.profiles[i].nudge_gain_x;
                s_profiles[i].nudge_gain_y = st_v107.profiles[i].nudge_gain_y;
                s_profiles[i].gyro_tilt_deg = st_v107.profiles[i].gyro_tilt_deg;
                s_profiles[i].ble_slot = st_v107.profiles[i].ble_slot;
                s_profiles[i].plunger_action = ACT_JOY_RY_NEG;
                memcpy(s_profiles[i].slots, st_v107.profiles[i].slots, SLOT_COUNT);
            }
            fclose(f);
            save_all();
            sync_legacy_cfg_from_active();
            BleManager::set_device_name(s_profiles[s_active_idx].bt_name);
            return ESP_OK;
        }

        fseek(f, 0, SEEK_SET);
        typedef struct __attribute__((packed)) {
            char     name[40];
            char     bt_name[28];
            uint16_t vid;
            uint16_t pid;
            uint8_t  ps_mode;
            uint8_t  xinput_mode;
            uint8_t  usb_speed_mode;
            uint8_t  bt_enabled;
            uint16_t shift_hold_ms;
            uint8_t  nudge_deadzone;
            uint8_t  nudge_gain_x;
            uint8_t  nudge_gain_y;
            uint8_t  gyro_tilt_deg;
            uint8_t  slots[SLOT_COUNT];
        } controller_profile_v106_t;

        typedef struct __attribute__((packed)) {
            uint32_t magic;
            uint16_t version;
            uint8_t  count;
            uint8_t  active_idx;
            controller_profile_v106_t profiles[MAX_PROFILES_COUNT];
        } profiles_storage_v106_t;

        profiles_storage_v106_t st_v106;
        size_t r_v106 = fread(&st_v106, 1, sizeof(st_v106), f);
        if (r_v106 == sizeof(st_v106) && st_v106.magic == PROFILES_MAGIC && st_v106.version == 0x0106 &&
            st_v106.count >= 1 && st_v106.count <= MAX_PROFILES_COUNT) {
            ESP_LOGI(TAG, "Migrating profiles from v1.6 (0x0106) to v1.7 (0x%04X)...", PROFILES_VERSION);
            s_profile_count = st_v106.count;
            s_active_idx = (st_v106.active_idx < s_profile_count) ? st_v106.active_idx : 0;
            s_editing_idx = s_active_idx;
            memset(s_profiles, 0, sizeof(s_profiles));
            for (uint8_t i = 0; i < s_profile_count; i++) {
                memcpy(s_profiles[i].name, st_v106.profiles[i].name, 40);
                memcpy(s_profiles[i].bt_name, st_v106.profiles[i].bt_name, 28);
                s_profiles[i].vid = st_v106.profiles[i].vid;
                s_profiles[i].pid = st_v106.profiles[i].pid;
                s_profiles[i].ps_mode = st_v106.profiles[i].ps_mode;
                s_profiles[i].xinput_mode = st_v106.profiles[i].xinput_mode;
                s_profiles[i].usb_speed_mode = st_v106.profiles[i].usb_speed_mode;
                s_profiles[i].bt_enabled = st_v106.profiles[i].bt_enabled;
                s_profiles[i].shift_hold_ms = st_v106.profiles[i].shift_hold_ms;
                s_profiles[i].nudge_deadzone = st_v106.profiles[i].nudge_deadzone;
                s_profiles[i].nudge_gain_x = st_v106.profiles[i].nudge_gain_x;
                s_profiles[i].nudge_gain_y = st_v106.profiles[i].nudge_gain_y;
                s_profiles[i].gyro_tilt_deg = st_v106.profiles[i].gyro_tilt_deg;
                s_profiles[i].ble_slot = (i < BLE_SLOT_MAX) ? i : 0;
                memcpy(s_profiles[i].slots, st_v106.profiles[i].slots, SLOT_COUNT);
            }
            fclose(f);
            save_all();
            sync_legacy_cfg_from_active();
            BleManager::set_device_name(s_profiles[s_active_idx].bt_name);
            return ESP_OK;
        }
        if (r == sizeof(st) && st.magic == PROFILES_MAGIC && st.version == 0x0105 &&
            st.count >= 1 && st.count <= MAX_PROFILES_COUNT) {
            ESP_LOGI(TAG, "Migrating profiles from v1.5 (0x0105) to v1.6 (0x%04X)...", PROFILES_VERSION);
            s_profile_count = st.count;
            s_active_idx = (st.active_idx < s_profile_count) ? st.active_idx : 0;
            s_editing_idx = s_active_idx;
            memcpy(s_profiles, st.profiles, sizeof(s_profiles));
            for (uint8_t i = 0; i < s_profile_count; i++) {
                s_profiles[i].name[PROFILE_NAME_MAX_LEN] = '\0';
                s_profiles[i].bt_name[PROFILE_BT_NAME_MAX_LEN] = '\0';
                for (int s = 0; s < SLOT_COUNT; s++) {
                    if (s_profiles[i].slots[s] >= 32) {
                        s_profiles[i].slots[s] += 4;
                    }
                }
            }
            fclose(f);
            save_all();
            sync_legacy_cfg_from_active();
            BleManager::set_device_name(s_profiles[s_active_idx].bt_name);
            return ESP_OK;
        }

        fseek(f, 0, SEEK_SET);
        typedef struct __attribute__((packed)) {
            char     name[40];
            uint16_t vid;
            uint16_t pid;
            uint8_t  ps_mode;
            uint8_t  xinput_mode;
            uint8_t  usb_speed_mode;
            uint8_t  bt_enabled;
            uint16_t shift_hold_ms;
            uint8_t  nudge_deadzone;
            uint8_t  nudge_gain_x;
            uint8_t  nudge_gain_y;
            uint8_t  gyro_tilt_deg;
            uint8_t  slots[SLOT_COUNT];
        } controller_profile_v1_t;

        typedef struct __attribute__((packed)) {
            uint32_t                magic;
            uint16_t                version;
            uint8_t                 count;
            uint8_t                 active_idx;
            controller_profile_v1_t profiles[MAX_PROFILES_COUNT];
        } profiles_storage_v1_t;

        profiles_storage_v1_t st_v1;
        size_t r_v1 = fread(&st_v1, 1, sizeof(st_v1), f);
        fclose(f);

        if (r_v1 == sizeof(st_v1) && st_v1.magic == PROFILES_MAGIC && st_v1.version == 0x0101 &&
            st_v1.count >= 1 && st_v1.count <= MAX_PROFILES_COUNT) {
            ESP_LOGI(TAG, "Migrating profiles from v1 (0x0101) to v2 (0x%04X)...", PROFILES_VERSION);
            s_profile_count = st_v1.count;
            s_active_idx = (st_v1.active_idx < s_profile_count) ? st_v1.active_idx : 0;
            s_editing_idx = s_active_idx;
            memset(s_profiles, 0, sizeof(s_profiles));
            for (uint8_t i = 0; i < s_profile_count; i++) {
                memcpy(s_profiles[i].name, st_v1.profiles[i].name, 40);
                s_profiles[i].vid = st_v1.profiles[i].vid;
                s_profiles[i].pid = st_v1.profiles[i].pid;
                s_profiles[i].ps_mode = st_v1.profiles[i].ps_mode;
                s_profiles[i].xinput_mode = st_v1.profiles[i].xinput_mode;
                s_profiles[i].usb_speed_mode = st_v1.profiles[i].usb_speed_mode;
                s_profiles[i].bt_enabled = st_v1.profiles[i].bt_enabled;
                s_profiles[i].shift_hold_ms = st_v1.profiles[i].shift_hold_ms;
                s_profiles[i].nudge_deadzone = st_v1.profiles[i].nudge_deadzone;
                s_profiles[i].nudge_gain_x = st_v1.profiles[i].nudge_gain_x;
                s_profiles[i].nudge_gain_y = st_v1.profiles[i].nudge_gain_y;
                s_profiles[i].gyro_tilt_deg = st_v1.profiles[i].gyro_tilt_deg;
                memcpy(s_profiles[i].slots, st_v1.profiles[i].slots, SLOT_COUNT);

                if (i == 0) {
                    strncpy(s_profiles[i].bt_name, "Xbox Series X Controller", sizeof(s_profiles[i].bt_name) - 1);
                } else if (i == 1) {
                    strncpy(s_profiles[i].bt_name, "X-Arcade", sizeof(s_profiles[i].bt_name) - 1);
                } else if (i == 2) {
                    strncpy(s_profiles[i].bt_name, "Xbox Series X Controller", sizeof(s_profiles[i].bt_name) - 1);
                } else {
                    if (s_profiles[i].bt_name[0] == '\0') {
                        const char *f_name = s_profiles[i].name[0] ? s_profiles[i].name : "profile-error";
                        snprintf(s_profiles[i].bt_name, sizeof(s_profiles[i].bt_name), "%.24s", f_name);
                    }
                }
            }
            save_all();
            sync_legacy_cfg_from_active();
            BleManager::set_device_name(s_profiles[s_active_idx].bt_name);
            return ESP_OK;
        }
        ESP_LOGW(TAG, "Profile storage corrupt. Resetting to defaults...");
        init_default_profiles();
        return save_all();
    }
    fclose(f);

    if (r == sizeof(st) && st.magic == PROFILES_MAGIC && st.version == PROFILES_VERSION &&
        st.count >= 1 && st.count <= MAX_PROFILES_COUNT) {
        s_profile_count = st.count;
        s_active_idx = (st.active_idx < s_profile_count) ? st.active_idx : 0;
        s_editing_idx = s_active_idx;
        memcpy(s_profiles, st.profiles, sizeof(s_profiles));
        for (uint8_t i = 0; i < s_profile_count; i++) {
            s_profiles[i].name[PROFILE_NAME_MAX_LEN] = '\0';
            s_profiles[i].bt_name[PROFILE_BT_NAME_MAX_LEN] = '\0';
            if (s_profiles[i].bt_name[0] == '\0') {
                if (i == 0) strncpy(s_profiles[i].bt_name, "Xbox Series X Controller", sizeof(s_profiles[i].bt_name) - 1);
                else if (i == 1) strncpy(s_profiles[i].bt_name, "X-Arcade", sizeof(s_profiles[i].bt_name) - 1);
                else if (i == 2) strncpy(s_profiles[i].bt_name, "Xbox Series X Controller", sizeof(s_profiles[i].bt_name) - 1);
                else {
                    const char *f_name = s_profiles[i].name[0] ? s_profiles[i].name : "profile-error";
                    snprintf(s_profiles[i].bt_name, sizeof(s_profiles[i].bt_name), "%.24s", f_name);
                }
            }
            s_profiles[i].gyro_tilt_deg = (uint8_t)std::clamp((int)s_profiles[i].gyro_tilt_deg, 10, 45);
            // Enforce mutual exclusivity: USB and BT cannot be active simultaneously
            if (s_profiles[i].bt_enabled && s_profiles[i].usb_speed_mode > 0) {
                s_profiles[i].usb_speed_mode = 0;
            } else if (!s_profiles[i].bt_enabled && s_profiles[i].usb_speed_mode == 0) {
                s_profiles[i].bt_enabled = 1;
            }
        }

        // Ensure Base Templates strictly match locked defaults unless Debug UART mode >= 10
        bool needs_save = false;

        // Sanitize any previously cloned Xbox profiles that had VID/PID erroneously altered to 0x303A:0x800x
        for (uint8_t i = 0; i < s_profile_count; i++) {
            if (strstr(s_profiles[i].name, "Copy of Map 01") != nullptr ||
                (strcmp(s_profiles[i].bt_name, "Xbox Wireless Controller") == 0 && s_profiles[i].vid == 0x303A)) {
                s_profiles[i].vid = 0x045E;
                s_profiles[i].pid = 0x0B13;
                s_profiles[i].xinput_mode = 1;
                s_profiles[i].ps_mode = 0;
                if (s_profiles[i].ble_slot < 2) {
                    s_profiles[i].ble_slot = 2;
                }
                needs_save = true;
                ESP_LOGI(TAG, "Restored genuine Xbox VID:PID on Map %02d ('%s')", i + 1, s_profiles[i].name);
            }
        }
        if (s_profile_count < 5) {
            for (uint8_t i = s_profile_count; i < 5; i++) {
                if (i == 1)      s_profiles[i] = k_xarcade_template;
                else if (i == 2) s_profiles[i] = k_starwars_template;
                else if (i == 3) s_profiles[i] = k_usb_fs_template;
                else if (i == 4) s_profiles[i] = k_usb_hs_template;
            }
            s_profile_count = 5;
            save_all();
        }

        if (g_cfg.debug_uart_level < 10) {
            // Profile 1: Genuine Xbox Wireless Controller (Model 1914 / Series X|S)
            if (s_profiles[0].vid != 0x045E || s_profiles[0].pid != 0x0B13 ||
                s_profiles[0].xinput_mode != 1 || s_profiles[0].bt_enabled != 1 ||
                strcmp(s_profiles[0].name, "Xbox Wireless Controller") != 0 ||
                strcmp(s_profiles[0].bt_name, "Xbox Wireless Controller") != 0) {
                s_profiles[0] = k_default_template;
                needs_save = true;
            }

            // Profile 2: BLE Base Template (Pinball FX Meta Quest X-Arcade KB)
            if (s_profiles[1].vid != 0x303A || s_profiles[1].pid != 0x8001 ||
                s_profiles[1].xinput_mode != 0 || s_profiles[1].bt_enabled != 1 ||
                strcmp(s_profiles[1].bt_name, "X-Arcade") != 0 ||
                s_profiles[1].slots[SLOT_NUDGE_UP] != ACT_NONE ||
                s_profiles[1].slots[SLOT_NUDGE_DOWN] != ACT_JOY_LY_POS ||
                s_profiles[1].slots[SLOT_NUDGE_LEFT] != ACT_JOY_LX_NEG ||
                s_profiles[1].slots[SLOT_NUDGE_RIGHT] != ACT_JOY_LX_POS) {
                s_profiles[1] = k_xarcade_template;
                needs_save = true;
            }

            // Profile 4: USB Standard Pinball Gamepad (Full-Speed 12 Mbps, 1000 Hz)
            if (s_profile_count > 3 && (s_profiles[3].vid != 0x303A || s_profiles[3].pid != 0x8001 ||
                s_profiles[3].usb_speed_mode != 1 || s_profiles[3].bt_enabled != 0)) {
                s_profiles[3] = k_usb_fs_template;
                needs_save = true;
            }

            // Profile 5: USB High-Speed Pinball Gamepad (High-Speed 480 Mbps, 2000 Hz)
            if (s_profile_count > 4 && (s_profiles[4].vid != 0x303A || s_profiles[4].pid != 0x8002 ||
                s_profiles[4].usb_speed_mode != 2 || s_profiles[4].bt_enabled != 0)) {
                s_profiles[4] = k_usb_hs_template;
                needs_save = true;
            }
        }

        if (needs_save) {
            save_all();
            ESP_LOGI(TAG, "Controller profiles sanitized and persisted.");
        }

        // Bootstrap Active Map & Slot Resolution:
        uint8_t saved_map_idx = (st.active_idx < s_profile_count) ? st.active_idx : 0;
        s_active_idx = saved_map_idx;
        s_editing_idx = saved_map_idx;
        ESP_LOGI(TAG, "[BOOTSTRAP] Preserved selected Map %02d ('%s') from profiles storage.",
                 s_active_idx + 1, s_profiles[s_active_idx].name);

        sync_legacy_cfg_from_active();
        BleManager::set_device_name(s_profiles[s_active_idx].bt_name);
        ESP_LOGI(TAG, "Loaded %d profiles. Active Map %02d: '%s' [BT: '%s'] (%04X:%04X)",
                 s_profile_count, s_active_idx + 1,
                 s_profiles[s_active_idx].name,
                 s_profiles[s_active_idx].bt_name,
                 s_profiles[s_active_idx].vid,
                 s_profiles[s_active_idx].pid);
        return ESP_OK;
    }

    ESP_LOGW(TAG, "Profile storage version mismatch or corrupt. Resetting to defaults...");
    init_default_profiles();
    return save_all();
}

esp_err_t ProfileMapper::save_all(void) {
    profiles_storage_t st = {};
    st.magic = PROFILES_MAGIC;
    st.version = PROFILES_VERSION;
    st.count = s_profile_count;
    st.active_idx = s_active_idx;
    memcpy(st.profiles, s_profiles, sizeof(s_profiles));

    FILE *f = fopen(PROFILES_FILE_PATH, "wb");
    if (!f) {
        ESP_LOGE(TAG, "Failed to open %s for writing!", PROFILES_FILE_PATH);
        return ESP_FAIL;
    }
    size_t w = fwrite(&st, 1, sizeof(st), f);
    fclose(f);
    return (w == sizeof(st)) ? ESP_OK : ESP_FAIL;
}

bool ProfileMapper::is_profile_locked(uint8_t idx) {
    // Backdoor: If debug UART level is set to maximum (10), unlock all base templates for fine-tuning
    if (g_cfg.debug_uart_level >= 10) {
        return false;
    }
    return (idx == 0 || idx == 1 || idx == 3 || idx == 4); // Map 01 (Xbox), Map 02 (X-Arcade), Map 04 (USB FS), Map 05 (USB HS) are locked base templates
}

uint8_t ProfileMapper::get_profile_count(void) {
    return s_profile_count;
}

uint8_t ProfileMapper::get_active_index(void) {
    return s_active_idx;
}

uint8_t ProfileMapper::get_editing_index(void) {
    return s_editing_idx;
}

void ProfileMapper::set_editing_index(uint8_t idx) {
    if (idx < s_profile_count) {
        s_editing_idx = idx;
    }
}

void ProfileMapper::step_editing_index(int delta) {
    if (s_profile_count == 0) return;
    int next = (int)s_editing_idx + delta;
    while (next < 0) next += s_profile_count;
    next %= s_profile_count;
    s_editing_idx = (uint8_t)next;
}

controller_profile_t& ProfileMapper::get_editing_profile(void) {
    return s_profiles[s_editing_idx];
}

const controller_profile_t& ProfileMapper::get_active_profile(void) {
    return s_profiles[s_active_idx];
}

void ProfileMapper::action_new_profile(void) {
    if (s_profile_count < MAX_PROFILES_COUNT) {
        uint8_t new_idx = s_profile_count;
        // Take current editing profile as base copy
        s_profiles[new_idx] = s_profiles[s_editing_idx];
        char copy_name[PROFILE_NAME_MAX_LEN + 1];
        snprintf(copy_name, sizeof(copy_name), "Copy of Map %02d", s_editing_idx + 1);
        strncpy(s_profiles[new_idx].name, copy_name, sizeof(s_profiles[new_idx].name) - 1);
        s_profiles[new_idx].name[sizeof(s_profiles[new_idx].name) - 1] = '\0';

        // Keep the exact Bluetooth broadcast device name from the cloned source profile!
        // If the source had no bt_name set, fall back to the source profile name or a default.
        if (s_profiles[s_editing_idx].bt_name[0] != '\0') {
            strncpy(s_profiles[new_idx].bt_name, s_profiles[s_editing_idx].bt_name, sizeof(s_profiles[new_idx].bt_name) - 1);
        } else {
            strncpy(s_profiles[new_idx].bt_name, s_profiles[s_editing_idx].name, sizeof(s_profiles[new_idx].bt_name) - 1);
        }
        s_profiles[new_idx].bt_name[sizeof(s_profiles[new_idx].bt_name) - 1] = '\0';

        // NOTE: The cloned profile faithfully retains all source properties including VID, PID,
        // xinput_mode, ps_mode, and rumble configuration.

        // Cloned custom profile on Slots 3..4:
        // Set ble_slot to 2 (Slot 3) or 3 (Slot 4), never locked Slot 1 or 2!
        const ble_slot_state_t *st2 = BleManager::get_slot_state(2);
        if (st2 && !st2->has_bond) {
            s_profiles[new_idx].ble_slot = 2; // Slot 3 is free
        } else {
            s_profiles[new_idx].ble_slot = 3; // Slot 4
        }
        s_profile_count++;
        s_editing_idx = new_idx;
        save_all();
    }
}

uint8_t ProfileMapper::get_active_profile_ble_slot(void) {
    if (s_active_idx < s_profile_count) {
        return s_profiles[s_active_idx].ble_slot % BLE_SLOT_MAX;
    }
    return 0;
}

void ProfileMapper::set_active_profile_ble_slot(uint8_t slot) {
    if (slot >= BLE_SLOT_MAX) return;
    if (s_active_idx < s_profile_count) {
        if (s_profiles[s_active_idx].ble_slot != slot) {
            s_profiles[s_active_idx].ble_slot = slot;
            save_all();
            ESP_LOGI(TAG, "Persisted BLE Slot %d in active Map %02d ('%s')",
                     slot + 1, s_active_idx + 1, s_profiles[s_active_idx].name);
        }
    }
}

void ProfileMapper::action_select_profile(void) {
    s_active_idx = s_editing_idx;
    sync_legacy_cfg_from_active();

    controller_profile_t &act = s_profiles[s_active_idx];
    if (act.bt_enabled) {
        uint8_t target_slot;
        if (s_active_idx == 0) {
            target_slot = 0; // Slot 1 is firmly connected to Map 1
        } else if (s_active_idx == 1) {
            target_slot = 1; // Slot 2 is firmly connected to Map 2
        } else {
            // For custom maps (Map 03..16):
            // Check if this map already holds an active bond on Slot 3 or Slot 4
            const ble_slot_state_t *st2 = BleManager::get_slot_state(2);
            const ble_slot_state_t *st3 = BleManager::get_slot_state(3);
            if (st2 && st2->has_bond && st2->map_idx == (int8_t)s_active_idx) {
                target_slot = 2; // Slot 3 already holds bond for this map
            } else if (st3 && st3->has_bond && st3->map_idx == (int8_t)s_active_idx) {
                target_slot = 3; // Slot 4 already holds bond for this map
            } else if (act.ble_slot == 2 && st2 && !st2->has_bond) {
                target_slot = 2;
            } else if (act.ble_slot == 3 && st3 && !st3->has_bond) {
                target_slot = 3;
            } else if (st2 && !st2->has_bond) {
                target_slot = 2; // Slot 3 is free
            } else if (st3 && !st3->has_bond) {
                target_slot = 3; // Slot 4 is free
            } else {
                target_slot = 2; // Fallback to Slot 3
            }
        }
        act.ble_slot = target_slot;
        save_all();

        // Put USB in CDC idle standby
        UsbManager::init_from_profile(act);

        // Switch to and activate the target BLE slot
        BleManager::activate_profile_slot(target_slot, act.bt_name[0] ? act.bt_name : act.name);
    } else {
        // USB mode active -> stop BLE radio so it idles completely
        BleManager::disconnect();

        // Initialize USB subsystem from profile
        UsbManager::init_from_profile(act);
    }

    app_config_schedule_save(2000);
    save_all();
}

esp_err_t ProfileMapper::action_save_profile(void) {
    if (is_profile_locked(s_editing_idx)) {
        ESP_LOGW(TAG, "Cannot overwrite locked base template (Map %02d).", s_editing_idx + 1);
        return ESP_ERR_NOT_SUPPORTED;
    }
    s_active_idx = s_editing_idx;
    sync_legacy_cfg_from_active();

    const controller_profile_t &act = s_profiles[s_active_idx];
    if (act.bt_enabled) {
        // Keep active BLE slot synchronized (Slots 3 & 4 only)
        uint8_t active_slot = BleManager::get_active_slot();
        if (active_slot >= 2 && active_slot < BLE_SLOT_MAX) {
            const ble_slot_state_t *st = BleManager::get_slot_state(active_slot);
            if (!st || !st->has_bond || st->map_idx == (int8_t)s_active_idx) {
                BleManager::set_slot_map(active_slot, (int8_t)s_active_idx);
            }
        }
        BleManager::set_device_name(act.bt_name[0] ? act.bt_name : act.name);
    } else {
        BleManager::disconnect();
        UsbManager::init_from_profile(act);
    }

    app_config_schedule_save(1000);
    return save_all();
}

void ProfileMapper::delete_profile(uint8_t idx) {
    if (is_profile_locked(idx) || idx >= s_profile_count || s_profile_count <= 2) {
        return; // Protection: base templates can never be deleted
    }
    for (uint8_t i = idx; i < s_profile_count - 1; i++) {
        s_profiles[i] = s_profiles[i + 1];
    }
    s_profile_count--;

    // Update dynamic BLE slot map assignments (Slots 3 & 4)
    for (int s = 2; s < BLE_SLOT_MAX; s++) {
        int8_t m = BleManager::get_slot_map(s);
        if (m == (int8_t)idx) {
            BleManager::set_slot_map(s, -1);
        } else if (m > (int8_t)idx) {
            BleManager::set_slot_map(s, m - 1);
        }
    }
    if (s_active_idx == idx) {
        s_active_idx = 0;
        sync_legacy_cfg_from_active();
    } else if (s_active_idx > idx) {
        s_active_idx--;
    }
    if (s_editing_idx >= s_profile_count) {
        s_editing_idx = s_profile_count - 1;
    }
    const controller_profile_t &act = s_profiles[s_active_idx];
    BleManager::set_device_name(act.bt_name[0] ? act.bt_name : act.name);
    save_all();
}

void ProfileMapper::restore_default_profile(uint8_t idx) {
    if (idx == 0) {
        s_profiles[0] = k_default_template;
    } else if (idx == 1) {
        s_profiles[1] = k_xarcade_template;
    } else if (idx == 2) {
        s_profiles[2] = k_starwars_template;
    } else if (idx == 3) {
        s_profiles[3] = k_usb_fs_template;
    } else if (idx == 4) {
        s_profiles[4] = k_usb_hs_template;
    }
    if (s_active_idx == idx) {
        sync_legacy_cfg_from_active();
        BleManager::set_device_name(s_profiles[idx].bt_name);
    }
    save_all();
}

map_shape_t ProfileMapper::get_action_shape(mapped_action_t act) {
    if (act >= ACT_JOY_LX_NEG && act <= ACT_GYRO_LY_POS) {
        return MAP_SHAPE_PILL_ANALOG;
    }
    if (act >= ACT_KB_A && act < ACT_COUNT) {
        return MAP_SHAPE_RECT_KB;
    }
    return MAP_SHAPE_HALF_ROUND_GP;
}

const char* ProfileMapper::get_action_label(mapped_action_t act) {
    switch (act) {
        case ACT_NONE:          return "OFF (None)";
        // Gamepad
        case ACT_GP_A:          return "GP BUTTON_1 (A)";
        case ACT_GP_B:          return "GP BUTTON_2 (B)";
        case ACT_GP_X:          return "GP BUTTON_3 (X)";
        case ACT_GP_Y:          return "GP BUTTON_4 (Y)";
        case ACT_GP_LB:         return "GP LB (bumperL)";
        case ACT_GP_RB:         return "GP RB (bumperR)";
        case ACT_GP_LT_BTN:     return "GP LT (button)";
        case ACT_GP_RT_BTN:     return "GP RT (button)";
        case ACT_GP_BACK:       return "GP BACK / VIEW";
        case ACT_GP_START:      return "GP START / MENU";
        case ACT_GP_LS:         return "GP L-STICK (L3)";
        case ACT_GP_RS:         return "GP R-STICK (R3)";
        case ACT_GP_HOME:       return "GP HOME / GUIDE";
        case ACT_GP_DPAD_UP:    return "GP D-PAD UP";
        case ACT_GP_DPAD_DOWN:  return "GP D-PAD DOWN";
        case ACT_GP_DPAD_LEFT:  return "GP D-PAD LEFT";
        case ACT_GP_DPAD_RIGHT: return "GP D-PAD RIGHT";
        // Analog
        case ACT_JOY_LX_NEG:    return "Left Stick X-";
        case ACT_JOY_LX_POS:    return "Left Stick X+";
        case ACT_JOY_LY_NEG:    return "Left Stick Y-";
        case ACT_JOY_LY_POS:    return "Left Stick Y+";
        case ACT_JOY_RX_NEG:    return "Right Stick X-";
        case ACT_JOY_RX_POS:    return "Right Stick X+";
        case ACT_JOY_RY_NEG:    return "Right Stick Y-";
        case ACT_JOY_RY_POS:    return "Right Stick Y+";
        case ACT_GYRO_LX_NEG:   return "Gyro Left Stick X-";
        case ACT_GYRO_LX_POS:   return "Gyro Left Stick X+";
        case ACT_GYRO_LY_NEG:   return "Gyro Left Stick Y-";
        case ACT_GYRO_LY_POS:   return "Gyro Left Stick Y+";
        case ACT_GYRO_RX_NEG:   return "Gyro Right Stick X-";
        case ACT_GYRO_RX_POS:   return "Gyro Right Stick X+";
        case ACT_GYRO_RY_NEG:   return "Gyro Right Stick Y-";
        case ACT_GYRO_RY_POS:   return "Gyro Right Stick Y+";
        case ACT_GYRO_LT_X:     return "Gyro Left Trigger";
        case ACT_GYRO_RT_X:     return "Gyro Right Trigger";
        // Keyboard
        case ACT_KB_A:          return "Keyboard key A";
        case ACT_KB_B:          return "Keyboard key B";
        case ACT_KB_C:          return "Keyboard key C";
        case ACT_KB_D:          return "Keyboard key D";
        case ACT_KB_E:          return "Keyboard key E";
        case ACT_KB_F:          return "Keyboard key F";
        case ACT_KB_G:          return "Keyboard key G";
        case ACT_KB_H:          return "Keyboard key H";
        case ACT_KB_I:          return "Keyboard key I";
        case ACT_KB_J:          return "Keyboard key J";
        case ACT_KB_K:          return "Keyboard key K";
        case ACT_KB_L:          return "Keyboard key L";
        case ACT_KB_M:          return "Keyboard key M";
        case ACT_KB_N:          return "Keyboard key N";
        case ACT_KB_O:          return "Keyboard key O";
        case ACT_KB_P:          return "Keyboard key P";
        case ACT_KB_Q:          return "Keyboard key Q";
        case ACT_KB_R:          return "Keyboard key R";
        case ACT_KB_S:          return "Keyboard key S";
        case ACT_KB_T:          return "Keyboard key T";
        case ACT_KB_U:          return "Keyboard key U";
        case ACT_KB_V:          return "Keyboard key V";
        case ACT_KB_W:          return "Keyboard key W";
        case ACT_KB_X:          return "Keyboard key X";
        case ACT_KB_Y:          return "Keyboard key Y";
        case ACT_KB_Z:          return "Keyboard key Z";
        case ACT_KB_1:          return "Keyboard key 1";
        case ACT_KB_2:          return "Keyboard key 2";
        case ACT_KB_3:          return "Keyboard key 3";
        case ACT_KB_4:          return "Keyboard key 4";
        case ACT_KB_5:          return "Keyboard key 5";
        case ACT_KB_6:          return "Keyboard key 6";
        case ACT_KB_7:          return "Keyboard key 7";
        case ACT_KB_8:          return "Keyboard key 8";
        case ACT_KB_9:          return "Keyboard key 9";
        case ACT_KB_0:          return "Keyboard key 0";
        case ACT_KB_SPACE:      return "Keyboard Space";
        case ACT_KB_ENTER:      return "Keyboard Enter";
        case ACT_KB_ESC:        return "Keyboard Esc";
        case ACT_KB_TAB:        return "Keyboard Tab";
        case ACT_KB_MENU:       return "Keyboard Menu";
        case ACT_KB_UP:         return "Keyboard Up";
        case ACT_KB_DOWN:       return "Keyboard Down";
        case ACT_KB_LEFT:       return "Keyboard Left";
        case ACT_KB_RIGHT:      return "Keyboard Right";
        case ACT_KB_LSHIFT:     return "Keyboard LShift";
        case ACT_KB_RSHIFT:     return "Keyboard RShift";
        case ACT_KB_LCTRL:      return "Keyboard LCtrl";
        case ACT_KB_RCTRL:      return "Keyboard RCtrl";
        default:                return "OFF";
    }
}

const char* ProfileMapper::get_action_short_cell(mapped_action_t act) {
    switch (act) {
        case ACT_NONE:          return "OFF";
        case ACT_GP_A:          return "GP 1 (A)";
        case ACT_GP_B:          return "GP 2 (B)";
        case ACT_GP_X:          return "GP 3 (X)";
        case ACT_GP_Y:          return "GP 4 (Y)";
        case ACT_GP_LB:         return "GP LB";
        case ACT_GP_RB:         return "GP RB";
        case ACT_GP_LT_BTN:     return "GP LT";
        case ACT_GP_RT_BTN:     return "GP RT";
        case ACT_GP_BACK:       return "BACK";
        case ACT_GP_START:      return "MENU";
        case ACT_GP_LS:         return "L-STK";
        case ACT_GP_RS:         return "R-STK";
        case ACT_GP_HOME:       return "HOME";
        case ACT_GP_DPAD_UP:    return "DP UP";
        case ACT_GP_DPAD_DOWN:  return "DP DN";
        case ACT_GP_DPAD_LEFT:  return "DP LT";
        case ACT_GP_DPAD_RIGHT: return "DP RT";
        case ACT_JOY_LX_NEG:    return "Joy LX-";
        case ACT_JOY_LX_POS:    return "Joy LX+";
        case ACT_JOY_LY_NEG:    return "Joy LY-";
        case ACT_JOY_LY_POS:    return "Joy LY+";
        case ACT_JOY_RX_NEG:    return "Joy RX-";
        case ACT_JOY_RX_POS:    return "Joy RX+";
        case ACT_JOY_RY_NEG:    return "Joy RY-";
        case ACT_JOY_RY_POS:    return "Joy RY+";
        case ACT_GYRO_LX_NEG:   return "Gyr LX-";
        case ACT_GYRO_LX_POS:   return "Gyr LX+";
        case ACT_GYRO_LY_NEG:   return "Gyr LY-";
        case ACT_GYRO_LY_POS:   return "Gyr LY+";
        case ACT_GYRO_RX_NEG:   return "Gyr RX-";
        case ACT_GYRO_RX_POS:   return "Gyr RX+";
        case ACT_GYRO_RY_NEG:   return "Gyr RY-";
        case ACT_GYRO_RY_POS:   return "Gyr RY+";
        case ACT_GYRO_LT_X:     return "Gyr LT";
        case ACT_GYRO_RT_X:     return "Gyr RT";
        default:                return "KEY";
    }
}

uint8_t ProfileMapper::get_hid_keycode(mapped_action_t act, uint8_t *out_mod) {
    if (out_mod) *out_mod = 0;
    if (act >= ACT_KB_A && act <= ACT_KB_Z) {
        return (uint8_t)(0x04 + (act - ACT_KB_A));
    }
    if (act >= ACT_KB_1 && act <= ACT_KB_0) {
        return (uint8_t)(0x1E + (act - ACT_KB_1));
    }
    switch (act) {
        case ACT_KB_ENTER:  return 0x28;
        case ACT_KB_ESC:    return 0x29;
        case ACT_KB_TAB:    return 0x2B;
        case ACT_KB_SPACE:  return 0x2C;
        case ACT_KB_MENU:   return 0x65; // Keyboard Application / Menu key (or 0x76)
        case ACT_KB_RIGHT:  return 0x4F;
        case ACT_KB_LEFT:   return 0x50;
        case ACT_KB_DOWN:   return 0x51;
        case ACT_KB_UP:     return 0x52;
        case ACT_KB_LCTRL:  if (out_mod) *out_mod |= 0x01; return 0xE0;
        case ACT_KB_LSHIFT: if (out_mod) *out_mod |= 0x02; return 0xE1;
        case ACT_KB_RCTRL:  if (out_mod) *out_mod |= 0x10; return 0xE4;
        case ACT_KB_RSHIFT: if (out_mod) *out_mod |= 0x20; return 0xE5;
        default:            return 0;
    }
}

bool ProfileMapper::is_shift_mode_active(void) {
    return s_shift_active;
}

float ProfileMapper::get_live_pitch_deg(void) {
    return s_live_pitch_deg;
}

float ProfileMapper::get_live_roll_deg(void) {
    return s_live_roll_deg;
}

void ProfileMapper::feed_imu_sample(int16_t raw_ax, int16_t raw_ay, int16_t raw_az,
                                    float lp_ax, float lp_ay,
                                    float pitch_rad, float roll_rad) {
    (void)raw_az;
    (void)lp_ax;
    (void)lp_ay;
    int64_t now_us = esp_timer_get_time();
    const controller_profile_t &prof = s_profiles[s_editing_idx];

    // Ultra-slow gravity baseline tracking (alpha = 0.001f at 1000 Hz, ~0.15 Hz cutoff).
    // Preserves static table tilt without following fast 10ms strikes,
    // completely eliminating artificial reverse recoil / undershoot.
    static float s_base_ax = 0.0f;
    static float s_base_ay = 0.0f;
    static bool  s_base_init = false;
    if (!s_base_init) {
        s_base_ax = (float)raw_ax;
        s_base_ay = (float)raw_ay;
        s_base_init = true;
    } else {
        s_base_ax = s_base_ax * 0.999f + (float)raw_ax * 0.001f;
        s_base_ay = s_base_ay * 0.999f + (float)raw_ay * 0.001f;
    }

    float dx = (float)raw_ax - s_base_ax;
    float dy = (float)raw_ay - s_base_ay;

    // Gain multipliers: user slider 0..86 maps to 0.25x .. 2.25x (50% slider = ~1.25x)
    float gain_mult_x = 0.25f + ((float)prof.nudge_gain_x / 86.0f) * 2.0f;
    float gain_mult_y = 0.25f + ((float)prof.nudge_gain_y / 86.0f) * 2.0f;

    // Gain MUST be applied BEFORE deadzone threshold!
    float scaled_x = dx * gain_mult_x;
    float scaled_y = dy * gain_mult_y;

    // Deadzone threshold (range ~800 .. 5000 LSB; at ±8g where 1g=4096, 50% slider ≈ 2900 LSB ≈ 0.7g)
    float dz_thresh = 800.0f + ((float)prof.nudge_deadzone / 86.0f) * 4200.0f;

    // Live VU meter levels for UI sliders (using 5000.0f as reference ceiling)
    float abs_sx = fabsf(scaled_x);
    float abs_sy = fabsf(scaled_y);
    float max_s  = std::max(abs_sx, abs_sy);

    float inst_gx = std::clamp(abs_sx / 5000.0f, 0.0f, 1.0f);
    float inst_gy = std::clamp(abs_sy / 5000.0f, 0.0f, 1.0f);
    float inst_dz = std::clamp(max_s  / 5000.0f, 0.0f, 1.0f);

    s_meter_gx = (inst_gx > s_meter_gx) ? inst_gx : std::max(0.0f, s_meter_gx - 0.003f);
    s_meter_gy = (inst_gy > s_meter_gy) ? inst_gy : std::max(0.0f, s_meter_gy - 0.003f);
    s_meter_dz = (inst_dz > s_meter_dz) ? inst_dz : std::max(0.0f, s_meter_dz - 0.003f);

    // Cross-Axis Dominance Suppression:
    // If a strike is predominantly on one axis (e.g. front slap along Y),
    // cabinet vibration along the perpendicular axis (X) is suppressed unless
    // it exceeds 65% of the primary axis (genuine diagonal nudge).
    bool allow_x = true;
    bool allow_y = true;
    if (abs_sy > dz_thresh && abs_sy > (abs_sx * 1.5f)) {
        allow_x = false; // Suppress parasitic X vibration from strong Y strike
    } else if (abs_sx > dz_thresh && abs_sx > (abs_sy * 1.5f)) {
        allow_y = false; // Suppress parasitic Y vibration from strong X strike
    }

    // ========================================================================
    // PBWZ25 10-SAMPLE PEAK WINDOW + IMMEDIATE ANTI-GEGENSCHWINGER RECOIL LOCKOUT
    // ========================================================================
    if (!s_shift_active) {
        // --- X AXIS (LEFT vs RIGHT) ---
        // Left Hit: cabinet pushed left (scaled_x < -dz_thresh) from right strike
        if (allow_x && scaled_x < -dz_thresh && now_us >= s_lockout_lx_until_us) {
            s_lockout_rx_until_us = now_us + 250000LL; // Lock out opposing Right immediately on first sample!
            if (s_window_cnt_lx == 0) s_window_peak_lx = 0.0f;
            s_window_peak_lx = std::max(s_window_peak_lx, -scaled_x);
            s_window_cnt_lx = 10; // 10 samples (10ms)
        }
        if (s_window_cnt_lx > 0) {
            s_window_cnt_lx--;
            if (s_window_cnt_lx == 0 && s_window_peak_lx > 0.0f) {
                // Peak window finished: commit Left hit!
                float norm = std::clamp((s_window_peak_lx - dz_thresh) / 3000.0f, 0.20f, 1.0f);
                s_nudge_latched_val[2] = norm; // Left
                s_nudge_hold_until_us[2] = now_us + 75000LL;
                s_nudge_hold_until_us[3] = 0;
                s_lockout_rx_until_us = now_us + 250000LL; // Lock out Right
                s_ui_flash_until_us[2] = now_us + 300000LL; // 300ms UI flash for Left slot
                // Strike dot on Nudge sphere: flies left!
                float dist_px = 2.0f + norm * 10.0f;
                s_pending_strike_x = -(int)lroundf(dist_px);
                s_has_pending_strike = true;
                s_window_peak_lx = 0.0f;
            }
        }

        // Right Hit: cabinet pushed right (scaled_x > dz_thresh) from left strike
        if (allow_x && scaled_x > dz_thresh && now_us >= s_lockout_rx_until_us) {
            s_lockout_lx_until_us = now_us + 250000LL; // Lock out opposing Left immediately on first sample!
            if (s_window_cnt_rx == 0) s_window_peak_rx = 0.0f;
            s_window_peak_rx = std::max(s_window_peak_rx, scaled_x);
            s_window_cnt_rx = 10;
        }
        if (s_window_cnt_rx > 0) {
            s_window_cnt_rx--;
            if (s_window_cnt_rx == 0 && s_window_peak_rx > 0.0f) {
                float norm = std::clamp((s_window_peak_rx - dz_thresh) / 3000.0f, 0.20f, 1.0f);
                s_nudge_latched_val[3] = norm; // Right
                s_nudge_hold_until_us[3] = now_us + 75000LL;
                s_nudge_hold_until_us[2] = 0;
                s_lockout_lx_until_us = now_us + 250000LL; // Lock out Left
                s_ui_flash_until_us[3] = now_us + 300000LL; // 300ms UI flash for Right slot
                float dist_px = 2.0f + norm * 10.0f;
                s_pending_strike_x = +(int)lroundf(dist_px);
                s_has_pending_strike = true;
                s_window_peak_rx = 0.0f;
            }
        }

        // --- Y AXIS (UP vs DOWN) ---
        // Up Hit: cabinet pushed forward (scaled_y > dz_thresh) from front strike
        if (allow_y && scaled_y > dz_thresh && now_us >= s_lockout_uy_until_us) {
            s_lockout_dy_until_us = now_us + 250000LL; // Lock out opposing Down immediately on first sample!
            if (s_window_cnt_uy == 0) s_window_peak_uy = 0.0f;
            s_window_peak_uy = std::max(s_window_peak_uy, scaled_y);
            s_window_cnt_uy = 10;
        }
        if (s_window_cnt_uy > 0) {
            s_window_cnt_uy--;
            if (s_window_cnt_uy == 0 && s_window_peak_uy > 0.0f) {
                float norm = std::clamp((s_window_peak_uy - dz_thresh) / 3000.0f, 0.20f, 1.0f);
                s_nudge_latched_val[0] = norm; // Up
                s_nudge_hold_until_us[0] = now_us + 75000LL;
                s_nudge_hold_until_us[1] = 0;
                s_lockout_dy_until_us = now_us + 250000LL; // Lock out Down
                s_ui_flash_until_us[0] = now_us + 300000LL; // 300ms UI flash for Up slot
                float dist_px = 2.0f + norm * 10.0f;
                s_pending_strike_y = -(int)lroundf(dist_px); // flies up
                s_has_pending_strike = true;
                s_window_peak_uy = 0.0f;
            }
        }

        // Down Hit: cabinet pushed backward (scaled_y < -dz_thresh)
        if (allow_y && scaled_y < -dz_thresh && now_us >= s_lockout_dy_until_us) {
            s_lockout_uy_until_us = now_us + 250000LL; // Lock out opposing Up immediately on first sample!
            if (s_window_cnt_dy == 0) s_window_peak_dy = 0.0f;
            s_window_peak_dy = std::max(s_window_peak_dy, -scaled_y);
            s_window_cnt_dy = 10;
        }
        if (s_window_cnt_dy > 0) {
            s_window_cnt_dy--;
            if (s_window_cnt_dy == 0 && s_window_peak_dy > 0.0f) {
                float norm = std::clamp((s_window_peak_dy - dz_thresh) / 3000.0f, 0.20f, 1.0f);
                s_nudge_latched_val[1] = norm; // Down
                s_nudge_hold_until_us[1] = now_us + 75000LL;
                s_nudge_hold_until_us[0] = 0;
                s_lockout_uy_until_us = now_us + 250000LL; // Lock out Up
                s_ui_flash_until_us[1] = now_us + 300000LL; // 300ms UI flash for Down slot
                float dist_px = 2.0f + norm * 10.0f;
                s_pending_strike_y = +(int)lroundf(dist_px); // flies down
                s_has_pending_strike = true;
                s_window_peak_dy = 0.0f;
            }
        }
    }

    s_live_pitch_deg = pitch_rad * 57.2957795f;
    s_live_roll_deg  = roll_rad  * 57.2957795f;
}

bool ProfileMapper::consume_strike(int &out_x, int &out_y) {
    if (!s_has_pending_strike) return false;
    out_x = s_pending_strike_x;
    out_y = s_pending_strike_y;
    s_pending_strike_x = 0;
    s_pending_strike_y = 0;
    s_has_pending_strike = false;
    return true;
}

void ProfileMapper::get_live_nudge_levels(float &out_dz_norm, float &out_gx_norm, float &out_gy_norm) {
    out_dz_norm = s_meter_dz;
    out_gx_norm = s_meter_gx;
    out_gy_norm = s_meter_gy;
}

bool ProfileMapper::is_nudge_slot_flashing(profile_slot_id_t slot, int64_t now_us) {
    int idx = -1;
    if (slot == SLOT_NUDGE_UP) idx = 0;
    else if (slot == SLOT_NUDGE_DOWN) idx = 1;
    else if (slot == SLOT_NUDGE_LEFT) idx = 2;
    else if (slot == SLOT_NUDGE_RIGHT) idx = 3;
    if (idx < 0) return false;
    return (now_us < s_ui_flash_until_us[idx]);
}

controller_profile_t& ProfileMapper::get_profile_at(uint8_t idx) {
    if (idx >= MAX_PROFILES_COUNT) idx = 0;
    return s_profiles[idx];
}

void ProfileMapper::set_profile_count(uint8_t count) {
    if (count > MAX_PROFILES_COUNT) count = MAX_PROFILES_COUNT;
    if (count < 1) count = 1;
    s_profile_count = count;
}

void ProfileMapper::set_active_index(uint8_t idx) {
    if (idx < s_profile_count) s_active_idx = idx;
    s_editing_idx = s_active_idx;
    sync_legacy_cfg_from_active();
    save_all();
}

// Helper to accumulate a single mapped action into the unified loop report state
static void apply_action_to_reports(mapped_action_t act,
                                    float analog_norm, // 0.0f .. 1.0f
                                    uint16_t &gp_buttons,
                                    uint8_t &dpad_mask, // Bit0=Up, Bit1=Down, Bit2=Left, Bit3=Right
                                    int32_t &lx, int32_t &ly,
                                    int32_t &rx, int32_t &ry,
                                    int32_t &lt, int32_t &rt,
                                    hid_keyboard_report_t &kb,
                                    uint8_t &kb_count) {
    if (act == ACT_NONE || analog_norm <= 0.001f) return;

    int32_t stick_val = (int32_t)std::clamp(analog_norm * 32767.0f, 0.0f, 32767.0f);
    int32_t trig_val  = (int32_t)std::clamp(analog_norm * 1023.0f,  0.0f, 1023.0f);

    switch (act) {
        // Gamepad Buttons (Usage Page 0x09 Standard Linux/Android/Quest HID mapping)
        case ACT_GP_A:          gp_buttons |= GP_BTN_BIT_A; break;     // Button 1:  BTN_A
        case ACT_GP_B:          gp_buttons |= GP_BTN_BIT_B; break;     // Button 2:  BTN_B
        case ACT_GP_X:          gp_buttons |= GP_BTN_BIT_X; break;     // Button 4:  BTN_X
        case ACT_GP_Y:          gp_buttons |= GP_BTN_BIT_Y; break;     // Button 5:  BTN_Y
        case ACT_GP_LB:         gp_buttons |= GP_BTN_BIT_LB; break;    // Button 7:  BTN_TL (LB)
        case ACT_GP_RB:         gp_buttons |= GP_BTN_BIT_RB; break;    // Button 8:  BTN_TR (RB)
        case ACT_GP_LT_BTN:     gp_buttons |= GP_BTN_BIT_LT; lt = std::max(lt, (int32_t)1023); break; // Button 9: BTN_TL2
        case ACT_GP_RT_BTN:     gp_buttons |= GP_BTN_BIT_RT; rt = std::max(rt, (int32_t)1023); break; // Button 10: BTN_TR2
        case ACT_GP_BACK:       gp_buttons |= GP_BTN_BIT_BACK; break;  // Button 11: BTN_SELECT
        case ACT_GP_START:      gp_buttons |= GP_BTN_BIT_START; break; // Button 12: BTN_START
        case ACT_GP_LS:         gp_buttons |= GP_BTN_BIT_LS; break;    // Button 14: BTN_THUMBL (L3)
        case ACT_GP_RS:         gp_buttons |= GP_BTN_BIT_RS; break;    // Button 15: BTN_THUMBR (R3)
        case ACT_GP_HOME:       gp_buttons |= GP_BTN_BIT_HOME; break;  // Button 13: BTN_MODE (Home)
        case ACT_GP_DPAD_UP:    dpad_mask  |= 0x01; break;
        case ACT_GP_DPAD_DOWN:  dpad_mask  |= 0x02; break;
        case ACT_GP_DPAD_LEFT:  dpad_mask  |= 0x04; break;
        case ACT_GP_DPAD_RIGHT: dpad_mask  |= 0x08; break;

        // Analog Axes & Triggers
        case ACT_JOY_LX_NEG:
        case ACT_GYRO_LX_NEG:   lx -= stick_val; break;
        case ACT_JOY_LX_POS:
        case ACT_GYRO_LX_POS:   lx += stick_val; break;
        case ACT_JOY_LY_NEG:
        case ACT_GYRO_LY_NEG:   ly -= stick_val; break;
        case ACT_JOY_LY_POS:
        case ACT_GYRO_LY_POS:   ly += stick_val; break;
        case ACT_JOY_RX_NEG:
        case ACT_GYRO_RX_NEG:   rx -= stick_val; break;
        case ACT_JOY_RX_POS:
        case ACT_GYRO_RX_POS:   rx += stick_val; break;
        case ACT_JOY_RY_NEG:
        case ACT_GYRO_RY_NEG:   ry -= stick_val; break;
        case ACT_JOY_RY_POS:
        case ACT_GYRO_RY_POS:   ry += stick_val; break;
        case ACT_GYRO_LT_X:     lt = std::max(lt, trig_val); break;
        case ACT_GYRO_RT_X:     rt = std::max(rt, trig_val); break;

        // Keyboard Keys (up to 6 simultaneous keys in 1 report)
        default: {
            uint8_t mod = 0;
            uint8_t kc = ProfileMapper::get_hid_keycode(act, &mod);
            kb.modifiers |= mod;
            if (kc != 0 && kc < 0xE0 && kb_count < 6) {
                bool dup = false;
                for (uint8_t i = 0; i < kb_count; i++) {
                    if (kb.keys[i] == kc) { dup = true; break; }
                }
                if (!dup) {
                    kb.keys[kb_count++] = kc;
                }
            }
            break;
        }
    }
}

static uint8_t dpad_mask_to_hat_1based(uint8_t mask) {
    // Bit0=Up, Bit1=Down, Bit2=Left, Bit3=Right
    bool u = (mask & 0x01) != 0;
    bool d = (mask & 0x02) != 0;
    bool l = (mask & 0x04) != 0;
    bool r = (mask & 0x08) != 0;
    if (u && d) { u = false; d = false; }
    if (l && r) { l = false; r = false; }
    if (u && r) return 2;
    if (d && r) return 4;
    if (d && l) return 6;
    if (u && l) return 8;
    if (u)      return 1;
    if (r)      return 3;
    if (d)      return 5;
    if (l)      return 7;
    return 0; // Neutral
}

void ProfileMapper::evaluate_loop(const physical_pin_state_t &phys_keys,
                                  int64_t now_us,
                                  ble_gamepad_report_t &out_ble_gp,
                                  usb_gamepad_report_t &out_usb_gp,
                                  xinput_gamepad_report_t &out_xinput,
                                  hid_keyboard_report_t &out_kb,
                                  bool &out_gp_active,
                                  bool &out_kb_active) {
    // Use the currently edited/viewed profile so temporary changes work immediately when exiting via Back button
    const controller_profile_t &prof = s_profiles[s_editing_idx];

    uint16_t gp_buttons = 0;
    uint8_t  dpad_mask  = 0;
    int32_t  lx = 0, ly = 0, rx = 0, ry = 0;
    int32_t  lt = 0, rt = 0;
    uint8_t  kb_count = 0;

    memset(&out_ble_gp, 0, sizeof(out_ble_gp));
    memset(&out_usb_gp, 0, sizeof(out_usb_gp));
    memset(&out_xinput, 0, sizeof(out_xinput));
    memset(&out_kb, 0, sizeof(out_kb));

    // ========================================================================
    // 1. FRONT LEFT BUTTON ("B" / SHIFT STOPWATCH LOGIC)
    // ========================================================================
    int64_t shift_thresh_us = (int64_t)std::clamp((int)prof.shift_hold_ms, 200, 980) * 1000LL;

    if (phys_keys.btn_front_l) {
        if (!s_prev_front_l) {
            // Rising edge: start stopwatch
            s_front_l_press_us = now_us;
            s_shift_active = false;
            s_front_l_short_pulse_us = 0;
        } else {
            // Held: check if stopwatch reached shift_hold_ms (e.g. 600ms)
            if ((now_us - s_front_l_press_us) >= shift_thresh_us) {
                s_shift_active = true;
            }
        }
    } else {
        if (s_prev_front_l) {
            // Falling edge (Released):
            if (!s_shift_active && (now_us - s_front_l_press_us) < shift_thresh_us) {
                // Released BEFORE shift threshold (< 600ms):
                // Send 1st function of Front Left (default "B") and schedule automatic release
                s_front_l_short_pulse_us = now_us + 60000LL; // Hold for 60ms so BLE/USB host registers it reliably
            }
            // If s_shift_active was true (>= 600ms), NO "B" key is sent, and shift mode ends cleanly!
            s_shift_active = false;
        }
    }
    s_prev_front_l = phys_keys.btn_front_l;

    if (s_front_l_short_pulse_us > 0) {
        if (now_us < s_front_l_short_pulse_us) {
            apply_action_to_reports((mapped_action_t)prof.slots[SLOT_FRONT_L_1], 1.0f,
                                    gp_buttons, dpad_mask, lx, ly, rx, ry, lt, rt, out_kb, kb_count);
        } else {
            s_front_l_short_pulse_us = 0;
        }
    }

    // ========================================================================
    // 2. OTHER 5 PHYSICAL BUTTONS (1st Function vs Shift 2nd Function)
    // ========================================================================
    if (phys_keys.flipper_l) {
        mapped_action_t act = (mapped_action_t)prof.slots[s_shift_active ? SLOT_FLIPPER_L_2 : SLOT_FLIPPER_L_1];
        apply_action_to_reports(act, 1.0f, gp_buttons, dpad_mask, lx, ly, rx, ry, lt, rt, out_kb, kb_count);
    }
    if (phys_keys.flipper_r) {
        mapped_action_t act = (mapped_action_t)prof.slots[s_shift_active ? SLOT_FLIPPER_R_2 : SLOT_FLIPPER_R_1];
        apply_action_to_reports(act, 1.0f, gp_buttons, dpad_mask, lx, ly, rx, ry, lt, rt, out_kb, kb_count);
    }
    if (phys_keys.btn_x_l) {
        mapped_action_t act = (mapped_action_t)prof.slots[s_shift_active ? SLOT_SMALL_L_2 : SLOT_SMALL_L_1];
        apply_action_to_reports(act, 1.0f, gp_buttons, dpad_mask, lx, ly, rx, ry, lt, rt, out_kb, kb_count);
    }
    if (phys_keys.btn_y_r) {
        mapped_action_t act = (mapped_action_t)prof.slots[s_shift_active ? SLOT_SMALL_R_2 : SLOT_SMALL_R_1];
        apply_action_to_reports(act, 1.0f, gp_buttons, dpad_mask, lx, ly, rx, ry, lt, rt, out_kb, kb_count);
    }
    if (phys_keys.btn_front_r) {
        mapped_action_t act = (mapped_action_t)prof.slots[s_shift_active ? SLOT_FRONT_R_2 : SLOT_FRONT_R_1];
        apply_action_to_reports(act, 1.0f, gp_buttons, dpad_mask, lx, ly, rx, ry, lt, rt, out_kb, kb_count);
    }

    // ========================================================================
    // 3. NUDGE SENSOR EVALUATION (PBWZ25 10ms Window Peak is latched in 1000Hz Task)
    // ========================================================================
    if (!s_shift_active) {
        const profile_slot_id_t nudge_slots[4] = {
            SLOT_NUDGE_UP, SLOT_NUDGE_DOWN, SLOT_NUDGE_LEFT, SLOT_NUDGE_RIGHT
        };
        for (int i = 0; i < 4; i++) {
            if (now_us < s_nudge_hold_until_us[i]) {
                apply_action_to_reports((mapped_action_t)prof.slots[nudge_slots[i]],
                                        s_nudge_latched_val[i],
                                        gp_buttons, dpad_mask, lx, ly, rx, ry, lt, rt, out_kb, kb_count);
            } else {
                s_nudge_hold_until_us[i] = 0;
                s_nudge_latched_val[i] = 0.0f;
            }
        }
    }

    // ========================================================================
    // 4. GYRO TILT EVALUATION ("hold key B" + Tilt Trigger Degrees 10°..45°)
    // ========================================================================
    if (s_shift_active) {
        float trig_deg = (float)std::clamp((int)prof.gyro_tilt_deg, 10, 45);
        float pitch_d  = s_live_pitch_deg; // Horizontal axis (Left / Right)
        float roll_d   = s_live_roll_deg;  // Vertical axis (Up / Down)

        // Trigger when water bubble reaches/exceeds the selected border angle (10°..45°)
        if (roll_d >= trig_deg) {
            apply_action_to_reports((mapped_action_t)prof.slots[SLOT_GYRO_UP], 1.0f,
                                    gp_buttons, dpad_mask, lx, ly, rx, ry, lt, rt, out_kb, kb_count);
        } else if (roll_d <= -trig_deg) {
            apply_action_to_reports((mapped_action_t)prof.slots[SLOT_GYRO_DOWN], 1.0f,
                                    gp_buttons, dpad_mask, lx, ly, rx, ry, lt, rt, out_kb, kb_count);
        }

        if (pitch_d <= -trig_deg) {
            apply_action_to_reports((mapped_action_t)prof.slots[SLOT_GYRO_LEFT], 1.0f,
                                    gp_buttons, dpad_mask, lx, ly, rx, ry, lt, rt, out_kb, kb_count);
        } else if (pitch_d >= trig_deg) {
            apply_action_to_reports((mapped_action_t)prof.slots[SLOT_GYRO_RIGHT], 1.0f,
                                    gp_buttons, dpad_mask, lx, ly, rx, ry, lt, rt, out_kb, kb_count);
        }
    }

    // ========================================================================
    // 5. PACK UNIFIED SINGLE-PACKET REPORTS (BLE, USB HID, USB XINPUT, KEYBOARD)
    // ========================================================================
    int16_t final_lx = (int16_t)std::clamp(lx, (int32_t)-32767, (int32_t)32767);
    int16_t final_ly = (int16_t)std::clamp(ly, (int32_t)-32767, (int32_t)32767);
    int16_t final_rx = (int16_t)std::clamp(rx, (int32_t)-32767, (int32_t)32767);
    int16_t final_ry = (int16_t)std::clamp(ry, (int32_t)-32767, (int32_t)32767);
    uint16_t final_lt = (uint16_t)std::clamp(lt, (int32_t)0, (int32_t)1023);
    uint16_t final_rt = (uint16_t)std::clamp(rt, (int32_t)0, (int32_t)1023);
    uint8_t  hat_val  = dpad_mask_to_hat_1based(dpad_mask);

    // 1. BLE Gamepad Report (15 bytes, Report ID 1)
    out_ble_gp.left_stick_x  = final_lx;
    out_ble_gp.left_stick_y  = final_ly;
    out_ble_gp.right_stick_x = final_rx;
    out_ble_gp.right_stick_y = final_ry;
    out_ble_gp.brake         = final_lt;
    out_ble_gp.throttle      = final_rt;
    out_ble_gp.dpad          = hat_val;
    out_ble_gp.buttons       = gp_buttons;

    // 2. USB Standard HID Gamepad Report (Report ID 1)
    out_usb_gp.x       = final_lx;
    out_usb_gp.y       = final_ly;
    out_usb_gp.z       = final_rx;
    out_usb_gp.rz      = final_ry;
    out_usb_gp.rx      = final_lt;
    out_usb_gp.ry      = final_rt;
    out_usb_gp.hat     = hat_val;
    out_usb_gp.buttons = gp_buttons;

    // 3. USB XInput Report (20 bytes)
    out_xinput.msg_type = 0x00;
    out_xinput.length   = 0x14;
    out_xinput.dpad_buttons = (dpad_mask & 0x0F) |
                              ((gp_buttons & GP_BTN_BIT_START) ? 0x10 : 0) | // Start
                              ((gp_buttons & GP_BTN_BIT_BACK)  ? 0x20 : 0) | // Back
                              ((gp_buttons & GP_BTN_BIT_LS)    ? 0x40 : 0) | // L3
                              ((gp_buttons & GP_BTN_BIT_RS)    ? 0x80 : 0);  // R3
    out_xinput.main_buttons = ((gp_buttons & GP_BTN_BIT_LB)   ? 0x01 : 0) | // LB
                              ((gp_buttons & GP_BTN_BIT_RB)   ? 0x02 : 0) | // RB
                              ((gp_buttons & GP_BTN_BIT_HOME) ? 0x04 : 0) | // Xbox Home
                              ((gp_buttons & GP_BTN_BIT_A)    ? 0x10 : 0) | // A
                              ((gp_buttons & GP_BTN_BIT_B)    ? 0x20 : 0) | // B
                              ((gp_buttons & GP_BTN_BIT_X)    ? 0x40 : 0) | // X
                              ((gp_buttons & GP_BTN_BIT_Y)    ? 0x80 : 0);  // Y
    out_xinput.trigger_l = (uint8_t)(final_lt >> 2);
    out_xinput.trigger_r = (uint8_t)(final_rt >> 2);
    out_xinput.thumb_lx  = final_lx;
    out_xinput.thumb_ly  = final_ly;
    out_xinput.thumb_rx  = final_rx;
    out_xinput.thumb_ry  = final_ry;

    out_gp_active = (gp_buttons != 0 || dpad_mask != 0 ||
                     final_lx != 0 || final_ly != 0 ||
                     final_rx != 0 || final_ry != 0 ||
                     final_lt != 0 || final_rt != 0);
    out_kb_active = (out_kb.modifiers != 0 || kb_count > 0);
}
