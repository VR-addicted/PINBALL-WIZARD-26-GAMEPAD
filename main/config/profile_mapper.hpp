#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "input/physical_pins.hpp"
#include "ble/ble_hid_std.hpp"
#include "usb/usb_hid_std.hpp"
#include "usb/usb_xinput.hpp"

#ifdef __cplusplus
extern "C" {
#endif

#define PROFILES_FILE_PATH      "/littlefs/profiles.bin"
#define PROFILES_MAGIC          0x50425056 // 'PBPV' (v1.5 Base Templates Locked)
#define PROFILES_VERSION        0x0108
#define MAX_PROFILES_COUNT      16
#define PROFILE_NAME_MAX_LEN    36
#define PROFILE_BT_NAME_MAX_LEN 24

// Visual shape language for UI rendering:
// - Keyboard buttons: Rectangle (r = 0)
// - Gamepad buttons:  Half-rounded corners (r = 8 for h=36, r = 6 for h=25)
// - Analog values:    Completely rounded pill (r = 18 for h=36, r = 12 for h=25)
typedef enum {
    MAP_SHAPE_RECT_KB       = 0,
    MAP_SHAPE_HALF_ROUND_GP = 1,
    MAP_SHAPE_PILL_ANALOG   = 2
} map_shape_t;

// Selectable Output Actions for any Physical Button, Shift-Button, Nudge, or Gyro slot
typedef enum : uint8_t {
    ACT_NONE = 0,

    // --- Gamepad Buttons (Half-Rounded Shape) ---
    ACT_GP_A,           // "GP BUTTON_1 (A)"
    ACT_GP_B,           // "GP BUTTON_2 (B)"
    ACT_GP_X,           // "GP BUTTON_3 (X)"
    ACT_GP_Y,           // "GP BUTTON_4 (Y)"
    ACT_GP_LB,          // "GP LB (bumperL)"
    ACT_GP_RB,          // "GP RB (bumperR)"
    ACT_GP_LT_BTN,      // "GP LT (triggerL)"
    ACT_GP_RT_BTN,      // "GP RT (triggerR)"
    ACT_GP_BACK,        // "GP BACK / VIEW"
    ACT_GP_START,       // "GP START / MENU"
    ACT_GP_LS,          // "GP L-STICK (L3)"
    ACT_GP_RS,          // "GP R-STICK (R3)"
    ACT_GP_HOME,        // "GP HOME / GUIDE"
    ACT_GP_DPAD_UP,     // "GP D-PAD UP"
    ACT_GP_DPAD_DOWN,   // "GP D-PAD DOWN"
    ACT_GP_DPAD_LEFT,   // "GP D-PAD LEFT"
    ACT_GP_DPAD_RIGHT,  // "GP D-PAD RIGHT"

    // --- Analog Axes & Gyro Analog (Completely Rounded Pill Shape) ---
    ACT_JOY_LX_NEG,     // "Joy leftX-"
    ACT_JOY_LX_POS,     // "Joy leftX+"
    ACT_JOY_LY_NEG,     // "Joy leftY-"
    ACT_JOY_LY_POS,     // "Joy leftY+"
    ACT_JOY_RX_NEG,     // "Joy rightX-"
    ACT_JOY_RX_POS,     // "Joy rightX+"
    ACT_JOY_RY_NEG,     // "Joy rightY-"
    ACT_JOY_RY_POS,     // "Joy rightY+"
    ACT_GYRO_RY_POS,    // "Joy rightY=gyroY"
    ACT_GYRO_RY_NEG,    // "Joy rightY=-gyroY"
    ACT_GYRO_RX_POS,    // "Joy rightX=gyroX"
    ACT_GYRO_RX_NEG,    // "Joy rightX=-gyroX"
    ACT_GYRO_LT_X,      // "GP LT (gyroX)"
    ACT_GYRO_RT_X,      // "GP RT (gyroX)"
    ACT_GYRO_LX_NEG,    // "Gyro Left Stick X-"
    ACT_GYRO_LX_POS,    // "Gyro Left Stick X+"
    ACT_GYRO_LY_NEG,    // "Gyro Left Stick Y-"
    ACT_GYRO_LY_POS,    // "Gyro Left Stick Y+"

    // --- Keyboard Keys (Sharp Rectangle Shape) ---
    ACT_KB_A,           // "Keyboard key A"
    ACT_KB_B,           // "Keyboard key B"
    ACT_KB_C,           // "Keyboard key C"
    ACT_KB_D,           // "Keyboard key D"
    ACT_KB_E,           // "Keyboard key E"
    ACT_KB_F,           // "Keyboard key F"
    ACT_KB_G,           // "Keyboard key G"
    ACT_KB_H,           // "Keyboard key H"
    ACT_KB_I,           // "Keyboard key I"
    ACT_KB_J,           // "Keyboard key J"
    ACT_KB_K,           // "Keyboard key K"
    ACT_KB_L,           // "Keyboard key L"
    ACT_KB_M,           // "Keyboard key M"
    ACT_KB_N,           // "Keyboard key N"
    ACT_KB_O,           // "Keyboard key O"
    ACT_KB_P,           // "Keyboard key P"
    ACT_KB_Q,           // "Keyboard key Q"
    ACT_KB_R,           // "Keyboard key R"
    ACT_KB_S,           // "Keyboard key S"
    ACT_KB_T,           // "Keyboard key T"
    ACT_KB_U,           // "Keyboard key U"
    ACT_KB_V,           // "Keyboard key V"
    ACT_KB_W,           // "Keyboard key W"
    ACT_KB_X,           // "Keyboard key X"
    ACT_KB_Y,           // "Keyboard key Y"
    ACT_KB_Z,           // "Keyboard key Z"
    ACT_KB_1,           // "Keyboard key 1"
    ACT_KB_2,           // "Keyboard key 2"
    ACT_KB_3,           // "Keyboard key 3"
    ACT_KB_4,           // "Keyboard key 4"
    ACT_KB_5,           // "Keyboard key 5"
    ACT_KB_6,           // "Keyboard key 6"
    ACT_KB_7,           // "Keyboard key 7"
    ACT_KB_8,           // "Keyboard key 8"
    ACT_KB_9,           // "Keyboard key 9"
    ACT_KB_0,           // "Keyboard key 0"
    ACT_KB_SPACE,       // "Keyboard Space"
    ACT_KB_ENTER,       // "Keyboard Enter"
    ACT_KB_ESC,         // "Keyboard Esc"
    ACT_KB_TAB,         // "Keyboard Tab"
    ACT_KB_MENU,        // "Keyboard Menu"
    ACT_KB_UP,          // "Keyboard Up"
    ACT_KB_DOWN,        // "Keyboard Down"
    ACT_KB_LEFT,        // "Keyboard Left"
    ACT_KB_RIGHT,       // "Keyboard Right"
    ACT_KB_LSHIFT,      // "Keyboard LShift"
    ACT_KB_RSHIFT,      // "Keyboard RShift"
    ACT_KB_LCTRL,       // "Keyboard LCtrl"
    ACT_KB_RCTRL,       // "Keyboard RCtrl"

    ACT_COUNT
} mapped_action_t;

// 19 Mappable Target Slots in a Profile
typedef enum : uint8_t {
    SLOT_FLIPPER_L_1 = 0,
    SLOT_FLIPPER_L_2,
    SLOT_FLIPPER_R_1,
    SLOT_FLIPPER_R_2,
    SLOT_SMALL_L_1,
    SLOT_SMALL_L_2,
    SLOT_SMALL_R_1,
    SLOT_SMALL_R_2,
    SLOT_FRONT_L_1,
    SLOT_FRONT_R_1,
    SLOT_FRONT_R_2,
    SLOT_NUDGE_UP,
    SLOT_NUDGE_DOWN,
    SLOT_NUDGE_LEFT,
    SLOT_NUDGE_RIGHT,
    SLOT_GYRO_UP,
    SLOT_GYRO_DOWN,
    SLOT_GYRO_LEFT,
    SLOT_GYRO_RIGHT,
    SLOT_COUNT
} profile_slot_id_t;

typedef struct __attribute__((packed)) {
    char     name[40];          // Detailed profile name (max 36 chars displayed)
    char     bt_name[28];       // BT broadcast device name (max 24 chars)
    uint16_t vid;               // e.g. 0x045E
    uint16_t pid;               // e.g. 0x0B13
    uint8_t  ps_mode;           // 0 or 1 ("PS" indicator)
    uint8_t  xinput_mode;       // 0 or 1 ("x-input" indicator)
    uint8_t  usb_speed_mode;    // 0 = White (NC/Off), 1 = Green (Low/Full Speed), 2 = Blue (High Speed)
    uint8_t  bt_enabled;        // 0 or 1 ("BT" indicator)
    uint16_t shift_hold_ms;     // 200..980 ms in 20ms steps (default 600)
    uint8_t  nudge_deadzone;    // 0..86 px on slider (default 25 -> x=387)
    uint8_t  nudge_gain_x;      // 0..86 px on slider (default 16 -> x=44)
    uint8_t  nudge_gain_y;      // 0..86 px on slider (default 59 -> x=421)
    uint8_t  gyro_tilt_deg;     // 5..45 degrees (default 20)
    uint8_t  ble_slot;          // 0..3: Associated / last active BLE slot for this profile (dynamic variable)
    uint8_t  plunger_action;    // mapped_action_t for Touch Plunger (default: ACT_JOY_RY_NEG)
    uint8_t  slots[SLOT_COUNT]; // mapped_action_t for each of the 19 slots
} controller_profile_t;

// Standard 8-byte HID Keyboard Report (Report ID 2)
typedef struct __attribute__((packed)) {
    uint8_t modifiers; // Bit0=LCtrl, Bit1=LShift, Bit2=LAlt, Bit3=LGUI, Bit4=RCtrl, Bit5=RShift, Bit6=RAlt, Bit7=RGUI
    uint8_t reserved;  // 0x00
    uint8_t keys[6];   // Up to 6 simultaneous HID Usage IDs
} hid_keyboard_report_t;

class ProfileMapper {
public:
    static esp_err_t init(void);
    static esp_err_t save_all(void);

    // Profile Management
    static bool                  is_profile_locked(uint8_t idx);
    static uint8_t               get_profile_count(void);
    static uint8_t               get_active_index(void);
    static uint8_t               get_editing_index(void);
    static void                  set_editing_index(uint8_t idx);
    static void                  step_editing_index(int delta);
    static controller_profile_t& get_editing_profile(void);
    static const controller_profile_t& get_active_profile(void);
    static controller_profile_t& get_profile_at(uint8_t idx);
    static void                  set_profile_count(uint8_t count);
    static void                  set_active_index(uint8_t idx);
    static uint8_t               get_active_profile_ble_slot(void);
    static void                  set_active_profile_ble_slot(uint8_t slot);

    // Top Bar & Modal Actions: NEW, SELECT, SAVE, DELETE, RESTORE
    static void                  action_new_profile(void);
    static void                  action_select_profile(void);
    static esp_err_t             action_save_profile(void);
    static void                  delete_profile(uint8_t idx);
    static void                  restore_default_profile(uint8_t idx);

    // Action Helpers
    static const char*           get_action_label(mapped_action_t act);
    static const char*           get_action_short_cell(mapped_action_t act);
    static map_shape_t           get_action_shape(mapped_action_t act);
    static uint8_t               get_hid_keycode(mapped_action_t act, uint8_t *out_mod = nullptr);

    // Runtime Shift Mode & Sensor Feed
    static bool                  is_shift_mode_active(void);
    static float                 get_live_pitch_deg(void);
    static float                 get_live_roll_deg(void);
    static void                  feed_imu_sample(int16_t raw_ax, int16_t raw_ay, int16_t raw_az,
                                                 float lp_ax, float lp_ay,
                                                 float pitch_rad, float roll_rad);
    static bool                  consume_strike(int &out_x, int &out_y);
    static void                  get_live_nudge_levels(float &out_dz_norm, float &out_gx_norm, float &out_gy_norm);
    static bool                  is_nudge_slot_flashing(profile_slot_id_t slot, int64_t now_us);

    // Main Loop Single-Pass Report Evaluator (collects all physical, shift, nudge, and gyro inputs into 1 report)
    static void                  evaluate_loop(const physical_pin_state_t &phys_keys,
                                               int64_t now_us,
                                               ble_gamepad_report_t &out_ble_gp,
                                               usb_gamepad_report_t &out_usb_gp,
                                               xinput_gamepad_report_t &out_xinput,
                                               hid_keyboard_report_t &out_kb,
                                               bool &out_gp_active,
                                               bool &out_kb_active);
};

#ifdef __cplusplus
}
#endif
