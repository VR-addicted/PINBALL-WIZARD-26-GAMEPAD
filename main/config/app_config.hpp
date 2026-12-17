#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CONFIG_MAGIC         0x5042575A // 'PBWZ'
#define CONFIG_VERSION_CURR  0x0102     // v1.2 (Deep Sleep addition)
#define CONFIG_REBUILD_TOKEN 0x20261021 // Build / Schema Validation Token
#define CONFIG_FILE_PATH     "/littlefs/app_config.bin"
#define PBWZ_CONFIG_BUILD_EPOCH 110     // Increment to force factory base template deployment

// Selectable Gamepad Profiles
typedef enum {
    PROFILE_STD_HID = 0,
    PROFILE_XINPUT  = 1,
    PROFILE_COUNT   = 2
} gamepad_profile_t;

// Selectable USB Modes
typedef enum {
    USB_MODE_HIGHSPEED_CDC = 0,
    USB_MODE_FULLSPEED_CDC = 1,
    USB_MODE_HID_GAMEPAD   = 2,
    USB_MODE_XINPUT        = 3,
    USB_MODE_COUNT         = 4
} usb_mode_t;

// Selectable VID/PID Presets
typedef enum {
    VID_PID_DEFAULT_PINBALL = 0, // 0x303A:0x8001 (Espressif Custom Gamepad / PBWZ USB STD)
    VID_PID_XBOX_360        = 1, // 0x045E:0x028E (Microsoft Xbox 360 Controller)
    VID_PID_PBWZ_USB_HS     = 2, // 0x303A:0x8002 (PBWZ USB High-Speed Gamepad)
    VID_PID_SONY_DS4        = 3, // 0x054C:0x05C4 (Sony DualShock 4)
    VID_PID_COUNT           = 4
} vid_pid_preset_t;

// Selectable LED Segments (8 Physical Segments)
typedef enum {
    SEG_SIDE_L    = 0, // [4]  Side L (Deko R, Btn X, Flipper L, Deko L) -> idx 0..3
    SEG_FRONT_L   = 1, // [1]  Front L (Btn B)                          -> idx 4
    SEG_TOP_L     = 2, // [10] Top Flipper Bat L (Outer..Inner)         -> idx 5..14
    SEG_UNDER_L   = 3, // [1]  Underbody Light L                        -> idx 15
    SEG_SIDE_R    = 4, // [4]  Side R (Deko R, Btn Y, Flipper R, Deko L) -> idx 16..19
    SEG_FRONT_R   = 5, // [1]  Front R (Btn A)                          -> idx 20
    SEG_TOP_R     = 6, // [10] Top Flipper Bat R (Outer..Inner)         -> idx 21..30
    SEG_UNDER_R   = 7, // [1]  Underbody Light R                        -> idx 31
    SEG_COUNT     = 8
} led_segment_id_t;

typedef struct __attribute__((packed)) {
    uint8_t start_idx; // 0..49
    uint8_t count;     // 1..50
    uint8_t reversed;  // 0 = normal, 1 = inverted
    uint8_t brightness;// 0..255
} led_segment_t;

// LED Effects & Themes
typedef enum {
    LED_PRESS_FLASH     = 0,
    LED_PRESS_SHOCKWAVE = 1,
    LED_PRESS_PULSE     = 2,
    LED_PRESS_SOLID     = 3,
    LED_PRESS_COUNT     = 4
} led_press_effect_t;

typedef enum {
    LED_RELEASE_DECAY   = 0,
    LED_RELEASE_ECHO    = 1,
    LED_RELEASE_OFF     = 2,
    LED_RELEASE_COUNT   = 3
} led_release_effect_t;

typedef enum {
    LED_THEME_AMBER_GOLD = 0,
    LED_THEME_ACID_GREEN = 1,
    LED_THEME_CYBER_CYAN = 2,
    LED_THEME_CYLON_KITT = 3,
    LED_THEME_RAINBOW    = 4,
    LED_THEME_COUNT      = 5
} led_theme_t;

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint32_t rebuild_token;

    // Refresh rates (user-configurable to identify bottlenecks)
    uint8_t  touch_hz;               // 10..60 Hz (default: 30)
    uint8_t  display_hz;             // 25..60 Hz (default: 60)

    // Connectivity & Profiles
    uint8_t  active_ble_slot;        // 0..3 = Slots 1..4 (Banks 1..4)
    uint8_t  gamepad_profile;        // gamepad_profile_t
    uint8_t  usb_mode;               // usb_mode_t
    uint8_t  vid_pid_preset;         // vid_pid_preset_t
    char     ble_device_name[16];    // BLE device / broadcast name (default: "PBWZ26", max 15 chars)

    // HMI & Display Settings
    uint8_t  display_brightness_pct; // 20..100% (default: 80)
    uint16_t display_idle_timeout_s; // 0 = OFF, 15, 30, 60, 120s (default: 60)
    uint8_t  deep_sleep_timeout_m;   // 5..120 min (default: 30 min)
    uint16_t menu0_timeout_s;        // 5..60s (default: 20)
    uint8_t  user_std_menu;          // default target menu from menu 0 (default: 1)

    // Debugging & Key Routing
    uint8_t  debounce_ms;            // 5..20 ms (default: 5 ms eager debounce)
    bool     debug_overlay_enabled;  // default: false
    uint8_t  debug_uart_level;       // 0..10 (default: 3)
    uint8_t  debug_overlay_level;    // 0..10 (default: 1)
    bool     remap_btn_y_to_x;       // Remap GPIO 51 to Button X
    uint8_t  audio_volume_pct;       // 0..100% (default: 70)
    bool     speaker_enabled;        // default: true

    // Dynamic LED Subsystem Configuration
    led_segment_t led_segments[SEG_COUNT];
    uint8_t  led_press_effect;       // led_press_effect_t
    uint8_t  led_release_effect;     // led_release_effect_t
    uint8_t  led_theme;              // led_theme_t
    uint16_t led_idle_timeout_s;     // 5..120s (default: 20)
} app_config_t;

extern app_config_t g_cfg;

esp_err_t app_config_init(void);
esp_err_t app_config_save(void);
void      app_config_schedule_save(uint32_t delay_ms);
void      app_config_flush_save(void);
void      app_config_update(void);
void      app_config_apply_logging_level(void);
void      app_config_reset_defaults(void);
esp_err_t app_config_factory_reset(void);

const char *app_config_get_profile_name(gamepad_profile_t p);
const char *app_config_get_usb_mode_name(usb_mode_t m);
const char *app_config_get_vid_pid_name(vid_pid_preset_t v);
const char *app_config_get_segment_name(led_segment_id_t seg);
const char *app_config_get_press_effect_name(led_press_effect_t eff);
const char *app_config_get_release_effect_name(led_release_effect_t eff);
const char *app_config_get_theme_name(led_theme_t thm);

#ifdef __cplusplus
}
#endif
