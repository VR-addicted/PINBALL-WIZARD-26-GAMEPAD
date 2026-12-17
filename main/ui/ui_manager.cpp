#include "ui_manager.hpp"
#include "ui_keyboard.hpp"
#include "ui_virtual_keyboard.hpp"
#include "config/profile_mapper.hpp"
#include "config/config_backup.hpp"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "btn/btn_handler.hpp"
#include "ble/ble_manager.hpp"
#include "bridge/wireless_bridge.hpp"
#include "wifi/wifi_manager.hpp"
#include "usb/usb_manager.hpp"
#include "audio/audio_manager.hpp"
#include "pedal/pedal_manager.hpp"
#include "flasher/c6_flasher.hpp"
#include "led/led_animations.hpp"
#include "led_strip.h"
#include "version.h"

#include <cmath>
#include <algorithm>
#include <cstdio>
#include <cstring>

static const char *TAG = "UI_MGR";

// Palette
static constexpr uint32_t COL_BG          = 0x111622;
static constexpr uint32_t COL_PANEL_BG    = 0x18202E;
static constexpr uint32_t COL_PANEL_BD    = 0x2A374A;
static constexpr uint32_t COL_HEADER_BG   = 0x1E293B;
static constexpr uint32_t COL_CYAN        = 0x38BDF8;
static constexpr uint32_t COL_CORAL       = 0xEF4444;
static constexpr uint32_t COL_BLUE_PU     = 0x3B82F6; // Physical Pullup Indicator
static constexpr uint32_t COL_BLUE_TEXT   = 0x60A5FA; // Physical Pullup Text
static constexpr uint32_t COL_GREEN       = 0x22C55E;
static constexpr uint32_t COL_GREEN_BG    = 0x143D2C;
static constexpr uint32_t COL_AMBER       = 0xF59E0B;
static constexpr uint32_t COL_CYBER_ORANGE = 0xFF7A00; // Cyber Orange for fixed base templates
static constexpr uint32_t COL_TEXT_MUTED  = 0x94A3B8;
static constexpr uint32_t COL_TEXT_LIGHT  = 0xF1F5F9;
static constexpr uint32_t COL_BTN_BG      = 0x1E2634;
static constexpr uint32_t COL_BTN_BD      = 0x334155;
static constexpr uint32_t COL_BLACK       = 0x000000;
static constexpr uint32_t COL_OVERLAY_BG  = 0xCBD5E1; // Light slate for deep black debug text
static constexpr uint32_t COL_OVERLAY_BD  = 0x475569;
static constexpr uint32_t COL_IND_OFF     = 0x2E3846; // Indicator Idle
static constexpr uint32_t COL_IND_ON      = 0x00FFCC; // Indicator Active (Teal Neon)
static constexpr uint32_t COL_TERM_BG     = 0x0A0E14; // Fake Terminal Background
static constexpr uint32_t COL_TERM_BD     = 0x1E3A5F; // Fake Terminal Border

// Geometry constants for Intro Demo & Gyro
#define BLOCK_SIZE   8
#define CANVAS_WIDTH 480
#define CANVAS_HEIGHT 800
#define GRID_COLS (CANVAS_WIDTH / BLOCK_SIZE)
#define GRID_ROWS (CANVAS_HEIGHT / BLOCK_SIZE)
#define TOTAL_BLOCKS (GRID_COLS * GRID_ROWS)

#define GYRO_X 248
#define GYRO_Y 222
#define GYRO_W 216
#define GYRO_H 150

static LGFX_ST7701_P4 lcd;

static MenuId  s_current_menu = MENU_MASTER;
static MenuId  s_previous_menu = MENU_MASTER;
static bool    s_menu_dirty = true;
static bool    s_display_is_idle = false;
static int64_t s_last_menu_activity_us = 0;
static bool    s_deep_sleep_countdown_active = false;
static int64_t s_deep_sleep_countdown_start_us = 0;

// Bluetooth Rumble & Output Report Live Monitor State (Zero-Flicker Architecture)
static bool     s_rumble_base_rendered = false;
static bool     s_rumble_popup_active = false;
static bool     s_prev_popup_active = false;
static int      s_rumble_popup_row = 0;
static int      s_prev_popup_row = -1;
static uint32_t s_last_rendered_pkts = 0xFFFFFFFF;
static int64_t  s_rumble_popup_last_touch_us = 0;
#define RUMBLE_POPUP_TIMEOUT_US 10000000LL

static bool     s_rumble_info_popup_active = false;
static bool     s_rumble_auto_mode = true;
static int      s_rumble_decoder = 0; // 0 = Xbox BLE, 1 = Generic HID, 2 = Sony PS4 DS4, 3 = XInput
static const char *s_decoder_names[4] = {
    "XBOX WIRELESS (BLE 0x03)",
    "GENERIC HID (PID 0x0F)",
    "SONY PS4 DUALSHOCK 4",
    "XINPUT DUAL MOTOR"
};

static bool     s_bt_unpaired_popup_active = false;
static uint8_t  s_bt_unpaired_popup_slot = 0;

// Convert 16-bit RGB565 literal from Lopaka into exact 24-bit RGB888 for LGFX_Sprite
static constexpr uint32_t c565(uint16_t c) {
    uint32_t r = ((c >> 11) & 0x1F);
    uint32_t g = ((c >> 5)  & 0x3F);
    uint32_t b = (c & 0x1F);
    r = (r << 3) | (r >> 2);
    g = (g << 2) | (g >> 4);
    b = (b << 3) | (b >> 2);
    return (r << 16) | (g << 8) | b;
}

// Sprites (All allocated in PSRAM with 24-bit depth to match ST7701 RGB888 framebuffer)
static LGFX_Sprite s_banner_sprites[4] = {
    LGFX_Sprite(&lcd.sprite), LGFX_Sprite(&lcd.sprite),
    LGFX_Sprite(&lcd.sprite), LGFX_Sprite(&lcd.sprite)
};
static int s_current_banner_idx = 0;
static LGFX_Sprite s_sub_sprites[8] = {
    LGFX_Sprite(&lcd.sprite), LGFX_Sprite(&lcd.sprite),
    LGFX_Sprite(&lcd.sprite), LGFX_Sprite(&lcd.sprite),
    LGFX_Sprite(&lcd.sprite), LGFX_Sprite(&lcd.sprite),
    LGFX_Sprite(&lcd.sprite), LGFX_Sprite(&lcd.sprite)
};
static LGFX_Sprite s_footer_sprite(&lcd.sprite);
static LGFX_Sprite s_gyro_sprite(&lcd.sprite);
static LGFX_Sprite s_bg_sprite(&lcd.sprite);
static LGFX_Sprite s_play_bg(&lcd.sprite);
static bool        s_play_bg_loaded = false;

// Virtual Touch Plunger State (Menu 1 & Menu 2)
static bool        s_plunger_dragging = false;
static bool        s_plunger_returning = false;
static int         s_plunger_y = 35;
static int         s_plunger_prev_y = 35;
static int16_t     s_plunger_ry = 0;
static uint8_t     s_plunger_hue = 0;
static int         s_plunger_release_val = 0;
static LGFX_Sprite s_vfd_sprite(&lcd.sprite);
static bool        s_vfd_sprite_created = false;
static int         s_vfd_prev_val = -1;

// Menu 1 Nudge Waterbubble State (Center cx=240, cy=563, r=2, max travel 15px)
static float       s_bubble_x = 0.0f;
static float       s_bubble_y = 0.0f;
static float       s_bubble_prev_x = 0.0f;
static float       s_bubble_prev_y = 0.0f;

static bool s_sprites_initialized = false;
static int  s_last_banner_idx = -1;

// Animation state for Menu 0
enum AnimType { ANIM_STAGGERED_SLIDE = 0, ANIM_C64_SINE = 1 };
static AnimType s_menu0_anim_type = ANIM_STAGGERED_SLIDE;
static int      s_menu0_anim_frame = 0;
static bool     s_menu0_anim_done = false;
static float    s_menu0_offsets_x[10] = {0};

// Gyro values
static float s_gyro_pitch = 0.0f;
static float s_gyro_roll = 0.0f;
static float s_gyro_yaw = 0.0f;
static float s_target_pitch = 0.0f;
static float s_target_roll = 0.0f;
static bool  s_has_qmi_data = false;
static int64_t s_last_qmi_time_us = 0;

// Touch State Tracking
static bool s_touch_active = false;
static int  s_touch_x = -1;
static int  s_touch_y = -1;

// Runtime debug sprite overlay toggle (not persisted to flash)
static bool s_dbg_sprite_runtime = false;

// LED Subsystem UI State
static uint8_t          s_led_tab = 0; // 0 = Mapping & Solo Test, 1 = Effects & Idle Playlist
static led_segment_id_t s_selected_seg = SEG_SIDE_L;
static bool             s_led_solo_test = false;

// ============================================================================
// HARDWARE DIAGNOSTICS DEFINITIONS
// ============================================================================
struct HeaderPinDef {
  gpio_num_t pin;
  uint8_t col; // 0 = Left, 1 = Right
  uint8_t row; // 0..7
  const char *label;
  bool is_dec;     // Decrement test LED
  bool has_phy_pu; // Physical 10k pullup onboard
};

static HeaderPinDef g_header_pins[12] = {
  // Column 1 (Left: 8 Pins)
  { GPIO_NUM_52, 0, 0, "Gpio52", true,  false },
  { GPIO_NUM_51, 0, 1, "Gpio51", true,  false },
  { GPIO_NUM_50, 0, 2, "Gpio50", true,  true  }, // HW Pullup 10k
  { GPIO_NUM_49, 0, 3, "Gpio49", true,  true  }, // HW Pullup 10k
  { GPIO_NUM_35, 0, 4, "Gpio35", true,  true  }, // HW Pullup 10k
  { GPIO_NUM_34, 0, 5, "Gpio34", false, true  }, // HW Pullup 10k
  { GPIO_NUM_32, 0, 6, "Gpio32", false, true  }, // HW Pullup 10k
  { GPIO_NUM_28, 0, 7, "Gpio28", false, true  }, // HW Pullup 10k

  // Column 2 (Right: 4 Pins)
  { GPIO_NUM_33, 1, 0, "Gpio33", false, false },
  { GPIO_NUM_31, 1, 1, "Gpio31", false, false },
  { GPIO_NUM_30, 1, 2, "Gpio30", false, false },
  { GPIO_NUM_29, 1, 3, "Gpio29", false, false }, // Default active for RGB RMT
};

// Geometry Constants for Diagnostic Tool
static constexpr int PIN_COL0_X  = 16;
static constexpr int PIN_COL1_X  = 248;
static constexpr int PIN_BTN_W   = 216;
static constexpr int PIN_BTN_H   = 34;
static constexpr int PIN_START_Y = 68;
static constexpr int PIN_ROW_GAP = 38;

static gpio_num_t g_active_rgb_pin = GPIO_NUM_29;
static uint32_t g_led_count = 32;
static uint32_t g_test_blink_led = 32;

static constexpr int P2_ROW1_Y = 405;
static constexpr int P2_ROW2_Y = 458;
static constexpr int P2_BTN_W  = 68;
static constexpr int P2_BTN_H  = 44;
static constexpr int P2_BOX_X  = 92;
static constexpr int P2_BOX_W  = 296;

static constexpr int SPK_BTN_X = 175;
static constexpr int SPK_BTN_Y = 756;
static constexpr int SPK_BTN_W = 130;
static constexpr int SPK_BTN_H = 38;

static constexpr int VOL_DEC_X = 320;
static constexpr int VOL_DEC_W = 38;
static constexpr int VOL_DEC_H = 38;
static constexpr int VOL_DEC_Y = 756;

static constexpr int VOL_VAL_X = 364;
static constexpr int VOL_VAL_W = 64;
static constexpr int VOL_VAL_H = 38;
static constexpr int VOL_VAL_Y = 756;

static constexpr int VOL_INC_X = 434;
static constexpr int VOL_INC_W = 38;
static constexpr int VOL_INC_H = 38;
static constexpr int VOL_INC_Y = 756;

static int g_sound_volume_pct = 10;

// Gyro Axis Modes
struct GyroAxisMode {
  const char *name;
  int axis_pitch;
  float sign_pitch;
  int axis_roll;
  float sign_roll;
};

static const GyroAxisMode G_AXIS_MODES[] = {
  { "+Y +X", 1,  1.0f, 0,  1.0f },
  { "+Y -X", 1,  1.0f, 0, -1.0f },
  { "-Y +X", 1, -1.0f, 0,  1.0f },
  { "-Y -X", 1, -1.0f, 0, -1.0f },
  { "+X +Y", 0,  1.0f, 1,  1.0f },
  { "+X -Y", 0,  1.0f, 1, -1.0f },
  { "-X +Y", 0, -1.0f, 1,  1.0f },
  { "-X -Y", 0, -1.0f, 1, -1.0f },
};
static int g_current_gyro_mode = 0;

// I2C Bus Monitor Data
static i2c_master_bus_handle_t s_diag_i2c_bus = nullptr;
static SemaphoreHandle_t       s_diag_i2c_mutex = nullptr;
static char s_i2c_devices_list[8][64];
static int  s_i2c_device_count = 0;
static bool s_need_i2c_redraw = true;
static uint8_t s_prev_header_levels[12] = {1,1,1,1,1,1,1,1,1,1,1,1};

// ----------------------------------------------------------------------------
// ----------------------------------------------------------------------------
// LED STRIP CONTROL & ANIMATIONS (Delegated to LedAnimator)
// ----------------------------------------------------------------------------
void UIManager::init_led_strip(gpio_num_t pin, uint32_t max_leds) {
    g_active_rgb_pin = pin;
    g_led_count = max_leds;
    LedAnimator::init(pin, max_leds);
}

void UIManager::clear_led_strip(void) {
    LedAnimator::clear();
}

void UIManager::step_rainbow_demo(void) {
    LedAnimator::step_rainbow_demo();
}

void UIManager::run_rainbow_demo(uint32_t duration_ms) {
    LedAnimator::run_rainbow_demo(duration_ms);
}

void UIManager::set_ambient_glow(void) {
    LedAnimator::set_all(15, 5, 0);
    LedAnimator::refresh();
}

void UIManager::update_runtime_leds(const physical_pin_state_t &keys) {
    LedAnimator::update_runtime(keys, s_led_solo_test, s_selected_seg);
}

static void reconfigure_diagnostic_gpio_modes(void) {
    for (int i = 0; i < 12; i++) {
        gpio_num_t pin = g_header_pins[i].pin;
        if (pin != g_active_rgb_pin) {
            gpio_reset_pin(pin);
            gpio_set_direction(pin, GPIO_MODE_INPUT);
            gpio_set_pull_mode(pin, GPIO_PULLUP_ONLY);
        }
    }
    LedAnimator::init(g_active_rgb_pin, g_led_count);
}

void UIManager::update_diagnostic_leds(bool blink_phase) {
    LedAnimator::update_diagnostic(g_test_blink_led, blink_phase);
}

gpio_num_t UIManager::get_active_rgb_pin(void) {
    return g_active_rgb_pin;
}

uint32_t UIManager::get_led_count(void) {
    return g_led_count;
}

led_strip_handle_t UIManager::get_led_strip_handle(void) {
    return LedAnimator::get_strip_handle();
}

int16_t UIManager::get_plunger_ry(void) {
    return s_plunger_ry;
}

void UIManager::set_touch_state(bool active, int x, int y) {
    s_touch_active = active;
    s_touch_x = x;
    s_touch_y = y;

    if (s_current_menu == MENU_VIRTUAL_KEYBOARD) {
        bool back = UIVirtualKeyboard::process_touch(active, x, y);
        if (back) {
            switch_to_menu(MENU_DEBUG);
            return;
        }
    }

    if (s_current_menu == MENU_PLAY_TABLE || s_current_menu == MENU_PLAY_CHEAT) {
        if (s_plunger_dragging) {
            if (active) {
                s_plunger_y = std::clamp(y, 35, 635);
                s_plunger_release_val = s_plunger_y - 35;
                s_plunger_ry = (int16_t)(((s_plunger_y - 35) * 32766) / 600);
            } else {
                s_plunger_dragging = false;
                s_plunger_release_val = s_plunger_y - 35;
                s_plunger_ry = 0; // Immediate host spring-release trigger
                if (s_plunger_y > 35) {
                    s_plunger_returning = true;
                }
            }
        }
    }
}

// ----------------------------------------------------------------------------
// I2C SCANNER IMPLEMENTATION
// ----------------------------------------------------------------------------
static const char* identify_i2c_device(uint8_t addr) {
    switch (addr) {
        case 0x14: return "GT911 Touch (0x14)";
        case 0x5D: return "GT911 Touch (0x5D)";
        case 0x18: return "ES8311 Audio Codec (0x18)";
        case 0x19: return "ES8311 Audio Codec (0x19)";
        case 0x10: return "ES8388 Audio Codec";
        case 0x34: return "AXP2101 / PMU (0x34)";
        case 0x68: return "MPU6050 / DS3231 RTC";
        case 0x6A: return "QMI8658 Gyro/Accel (0x6A)";
        case 0x6B: return "QMI8658 Gyro/Accel (0x6B)";
        default:   return "Unknown I2C Device";
    }
}

void UIManager::run_i2c_scan(void) {
    if (!s_diag_i2c_bus || !s_diag_i2c_mutex) return;

    static char new_list[8][64];
    int  new_count = 0;

    for (uint8_t addr = 0x08; addr <= 0x77; addr++) {
        bool found = false;
        if (xSemaphoreTake(s_diag_i2c_mutex, pdMS_TO_TICKS(10)) == pdTRUE) {
            if (i2c_master_probe(s_diag_i2c_bus, addr, 2) == ESP_OK) {
                found = true;
            }
            xSemaphoreGive(s_diag_i2c_mutex);
        }
        if (found) {
            const char *name = identify_i2c_device(addr);
            if (new_count < 8) {
                snprintf(new_list[new_count], sizeof(new_list[0]), "0x%02X -> %s", addr, name);
                new_count++;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }

    if (xSemaphoreTake(s_diag_i2c_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        memcpy(s_i2c_devices_list, new_list, sizeof(s_i2c_devices_list));
        s_i2c_device_count = new_count;
        s_need_i2c_redraw = true;
        xSemaphoreGive(s_diag_i2c_mutex);
    }
}

void UIManager::init_diagnostics(i2c_master_bus_handle_t bus, SemaphoreHandle_t mutex) {
    s_diag_i2c_bus = bus;
    s_diag_i2c_mutex = mutex;
}

// ----------------------------------------------------------------------------
// 3D GYRO SPHERE WIREFRAME IMPLEMENTATION
// ----------------------------------------------------------------------------
struct Vec3 { float x, y, z; };

static inline Vec3 rotate_vec(float x, float y, float z,
                              float r00, float r01, float r02,
                              float r10, float r11, float r12,
                              float r20, float r21, float r22) {
    return {
        r00 * x + r01 * y + r02 * z,
        r10 * x + r11 * y + r12 * z,
        r20 * x + r21 * y + r22 * z
    };
}

static void draw_rotated_ring(lgfx::LGFX_Sprite &spr, int cx, int cy, float radius,
                              int plane,
                              uint32_t col_front, uint32_t col_back,
                              float r00, float r01, float r02,
                              float r10, float r11, float r12,
                              float r20, float r21, float r22) {
    constexpr int STEPS = 36;
    constexpr float STEP_RAD = 6.2831853f / STEPS;

    int prev_x = 0, prev_y = 0;
    float prev_z = 0;

    for (int i = 0; i <= STEPS; i++) {
        float angle = i * STEP_RAD;
        float lx = 0, ly = 0, lz = 0;

        if (plane == 0) {
            lx = cosf(angle);
            ly = sinf(angle);
            lz = 0.0f;
        } else if (plane == 1) {
            lx = 0.0f;
            ly = cosf(angle);
            lz = sinf(angle);
        } else {
            lx = cosf(angle);
            ly = 0.0f;
            lz = sinf(angle);
        }

        Vec3 p = rotate_vec(lx, ly, lz, r00, r01, r02, r10, r11, r12, r20, r21, r22);
        int sx = cx + (int)(p.x * radius);
        int sy = cy - (int)(p.y * radius);

        if (i > 0) {
            float avg_z = (prev_z + p.z) * 0.5f;
            if (avg_z >= 0.0f) {
                spr.drawLine(prev_x, prev_y, sx, sy, col_front);
            } else {
                if ((i % 2) == 0) {
                    spr.drawLine(prev_x, prev_y, sx, sy, col_back);
                }
            }
        }
        prev_x = sx;
        prev_y = sy;
        prev_z = p.z;
    }
}

static void update_and_render_gyro_canvas(void) {
    int64_t now_us = esp_timer_get_time();

    if ((now_us - s_last_qmi_time_us) > 800000LL) {
        s_has_qmi_data = false;
    }

    if (s_has_qmi_data) {
        s_gyro_pitch += (s_target_pitch - s_gyro_pitch) * 0.15f;
        s_gyro_roll  += (s_target_roll  - s_gyro_roll)  * 0.15f;
        s_gyro_yaw    = 0.0f;
    } else {
        float phase = (float)(now_us % 10000000LL) / 10000000.0f;
        s_gyro_yaw = phase * 2.0f * (float)M_PI;
        s_gyro_pitch = 0.35f;
        s_gyro_roll  = 0.18f;
    }

    float cp = cosf(s_gyro_pitch), sp = sinf(s_gyro_pitch);
    float cr = cosf(s_gyro_roll),  sr = sinf(s_gyro_roll);
    float cy = cosf(s_gyro_yaw),   sy = sinf(s_gyro_yaw);

    float r00 = cr * cy;
    float r01 = -cr * sy;
    float r02 = sr;

    float r10 = sp * sr * cy + cp * sy;
    float r11 = -sp * sr * sy + cp * cy;
    float r12 = -sp * cr;

    float r20 = -cp * sr * cy + sp * sy;
    float r21 = cp * sr * sy + sp * cy;
    float r22 = cp * cr;

    Vec3 pole_top = rotate_vec(0.0f, 1.0f, 0.0f, r00, r01, r02, r10, r11, r12, r20, r21, r22);

    s_gyro_sprite.fillSprite(0x0E1420);
    s_gyro_sprite.drawRoundRect(0, 0, GYRO_W, GYRO_H, 4, COL_PANEL_BD);

    int cx = GYRO_W / 2;
    int cy_center = GYRO_H / 2;
    float radius = 64.0f;

    s_gyro_sprite.drawCircle(cx, cy_center, (int)radius, 0x1A2536);

    // 1. Equator Ring (Emerald Green)
    draw_rotated_ring(s_gyro_sprite, cx, cy_center, radius, 2,
                      0x22C55E, 0x0A3A1E,
                      r00, r01, r02, r10, r11, r12, r20, r21, r22);

    // 2. Vertical Prime Meridian (Cyan / Sky)
    draw_rotated_ring(s_gyro_sprite, cx, cy_center, radius, 1,
                      0x38BDF8, 0x0C2E4E,
                      r00, r01, r02, r10, r11, r12, r20, r21, r22);

    // 3. Horizontal Meridian (Amber / Orange)
    draw_rotated_ring(s_gyro_sprite, cx, cy_center, radius, 0,
                      0xF59E0B, 0x422606,
                      r00, r01, r02, r10, r11, r12, r20, r21, r22);

    // North pole indicator
    int px = cx + (int)(pole_top.x * radius);
    int py = cy_center - (int)(pole_top.y * radius);
    if (pole_top.z >= 0.0f) {
        s_gyro_sprite.fillCircle(px, py, 3, 0xFFFFFF);
    }

    s_gyro_sprite.setFont(&fonts::Font0);
    s_gyro_sprite.setTextColor(0xFFFFFF);
    s_gyro_sprite.setTextDatum(textdatum_t::top_left);
    s_gyro_sprite.drawString(G_AXIS_MODES[g_current_gyro_mode].name, 6, 6);

    s_gyro_sprite.pushSprite(GYRO_X, GYRO_Y);
}

// ----------------------------------------------------------------------------
// DIAGNOSTIC UI BASE & DIFFERENTIAL DRAWING (ZERO FLICKERING)
// ----------------------------------------------------------------------------
static void update_footer_volume_ui(bool force) {
    static int s_last_vol = -1;
    if (!force && s_last_vol == g_sound_volume_pct) return;

    // Button [<]
    lcd.sprite.fillRoundRect(VOL_DEC_X, VOL_DEC_Y, VOL_DEC_W, VOL_DEC_H, 4, COL_BTN_BG);
    lcd.sprite.drawRoundRect(VOL_DEC_X, VOL_DEC_Y, VOL_DEC_W, VOL_DEC_H, 4, COL_CYAN);
    lcd.sprite.setFont(&fonts::Font2);
    lcd.sprite.setTextColor(COL_CYAN, COL_BTN_BG);
    lcd.sprite.setTextDatum(textdatum_t::middle_center);
    lcd.sprite.drawString("<", VOL_DEC_X + (VOL_DEC_W / 2), VOL_DEC_Y + (VOL_DEC_H / 2));

    // Value box [xxx]
    lcd.sprite.fillRoundRect(VOL_VAL_X, VOL_VAL_Y, VOL_VAL_W, VOL_VAL_H, 4, COL_PANEL_BG);
    lcd.sprite.drawRoundRect(VOL_VAL_X, VOL_VAL_Y, VOL_VAL_W, VOL_VAL_H, 4, COL_PANEL_BD);
    char vbuf[16];
    snprintf(vbuf, sizeof(vbuf), "%d", g_sound_volume_pct);
    lcd.sprite.setFont(&fonts::Font4);
    lcd.sprite.setTextColor(COL_CYAN, COL_PANEL_BG);
    lcd.sprite.setTextDatum(textdatum_t::middle_center);
    lcd.sprite.drawString(vbuf, VOL_VAL_X + (VOL_VAL_W / 2), VOL_VAL_Y + (VOL_VAL_H / 2));

    // Button [>]
    lcd.sprite.fillRoundRect(VOL_INC_X, VOL_INC_Y, VOL_INC_W, VOL_INC_H, 4, COL_BTN_BG);
    lcd.sprite.drawRoundRect(VOL_INC_X, VOL_INC_Y, VOL_INC_W, VOL_INC_H, 4, COL_CYAN);
    lcd.sprite.setFont(&fonts::Font2);
    lcd.sprite.setTextColor(COL_CYAN, COL_BTN_BG);
    lcd.sprite.setTextDatum(textdatum_t::middle_center);
    lcd.sprite.drawString(">", VOL_INC_X + (VOL_INC_W / 2), VOL_INC_Y + (VOL_INC_H / 2));

    s_last_vol = g_sound_volume_pct;
}

static void update_footer_speaker_button(bool force) {
    static bool s_last_playing = false;
    bool is_playing = AudioManager::is_melody_playing();
    if (!force && s_last_playing == is_playing) return;

    uint32_t bg_col = is_playing ? COL_GREEN_BG : COL_BTN_BG;
    uint32_t bd_col = is_playing ? COL_GREEN : COL_CYAN;
    uint32_t tx_col = is_playing ? COL_GREEN : COL_CYAN;

    lcd.sprite.fillRoundRect(SPK_BTN_X, SPK_BTN_Y, SPK_BTN_W, SPK_BTN_H, 4, bg_col);
    lcd.sprite.drawRoundRect(SPK_BTN_X, SPK_BTN_Y, SPK_BTN_W, SPK_BTN_H, 4, bd_col);
    lcd.sprite.setFont(&fonts::Font2);
    lcd.sprite.setTextColor(tx_col, bg_col);
    lcd.sprite.setTextDatum(textdatum_t::middle_center);
    lcd.sprite.drawString(is_playing ? "SPK: PLAY" : "SPK: TEST", SPK_BTN_X + (SPK_BTN_W / 2), SPK_BTN_Y + (SPK_BTN_H / 2));

    s_last_playing = is_playing;
}

static void draw_static_ui_base(void) {
    lcd.sprite.fillSprite(COL_BG);

    // 1. Header Bar (Top)
    lcd.sprite.fillRect(0, 0, 480, 44, COL_HEADER_BG);
    lcd.sprite.drawFastHLine(0, 44, 480, COL_PANEL_BD);

    // Cyan return button in top bar (x: 8..63, y: 5..39)
    lcd.sprite.fillRoundRect(8, 5, 55, 34, 4, COL_BTN_BG);
    lcd.sprite.drawRoundRect(8, 5, 55, 34, 4, COL_CYAN);
    lcd.sprite.setTextColor(COL_CYAN, COL_BTN_BG);
    lcd.sprite.setTextDatum(textdatum_t::middle_center);
    lcd.sprite.setFont(&fonts::Font2);
    lcd.sprite.drawString("<", 35, 22);

    lcd.sprite.setTextColor(COL_CYAN, COL_HEADER_BG);
    lcd.sprite.setTextDatum(textdatum_t::middle_center);
    lcd.sprite.setFont(&fonts::Font2);
    lcd.sprite.drawString("PBWZ26 DIAGNOSTIC TOOL", 260, 16);
    lcd.sprite.setTextColor(COL_TEXT_MUTED, COL_HEADER_BG);
    lcd.sprite.setFont(&fonts::Font0);
    lcd.sprite.drawString("ESP32-P4 HEADER & BUS INSPECTOR", 260, 32);

    // 2. Header Pins Section Title
    lcd.sprite.setTextColor(COL_CYAN, COL_BG);
    lcd.sprite.setFont(&fonts::Font2);
    lcd.sprite.setTextDatum(textdatum_t::top_left);
    lcd.sprite.drawString("HEADER GPIOS (RMT RGB PIN SELECT)", 16, 49);

    // 3. LED Strip Tester Section
    lcd.sprite.drawString("LED STRIP TESTER", 16, 385);

    // Pane 2 Buttons [<] and [>] for Row 1
    lcd.sprite.fillRoundRect(PIN_COL0_X, P2_ROW1_Y, P2_BTN_W, P2_BTN_H, 4, COL_BTN_BG);
    lcd.sprite.drawRoundRect(PIN_COL0_X, P2_ROW1_Y, P2_BTN_W, P2_BTN_H, 4, COL_CYAN);
    lcd.sprite.setTextColor(COL_CYAN, COL_BTN_BG);
    lcd.sprite.setFont(&fonts::Font4);
    lcd.sprite.setTextDatum(textdatum_t::middle_center);
    lcd.sprite.drawString("<", PIN_COL0_X + (P2_BTN_W / 2), P2_ROW1_Y + (P2_BTN_H / 2));

    int btn_r_x = P2_BOX_X + P2_BOX_W + 8;
    lcd.sprite.fillRoundRect(btn_r_x, P2_ROW1_Y, P2_BTN_W, P2_BTN_H, 4, COL_BTN_BG);
    lcd.sprite.drawRoundRect(btn_r_x, P2_ROW1_Y, P2_BTN_W, P2_BTN_H, 4, COL_CYAN);
    lcd.sprite.setTextColor(COL_CYAN, COL_BTN_BG);
    lcd.sprite.drawString(">", btn_r_x + (P2_BTN_W / 2), P2_ROW1_Y + (P2_BTN_H / 2));

    // Pane 2 Buttons [<] and [>] for Row 2
    lcd.sprite.fillRoundRect(PIN_COL0_X, P2_ROW2_Y, P2_BTN_W, P2_BTN_H, 4, COL_BTN_BG);
    lcd.sprite.drawRoundRect(PIN_COL0_X, P2_ROW2_Y, P2_BTN_W, P2_BTN_H, 4, COL_AMBER);
    lcd.sprite.setTextColor(COL_AMBER, COL_BTN_BG);
    lcd.sprite.drawString("<", PIN_COL0_X + (P2_BTN_W / 2), P2_ROW2_Y + (P2_BTN_H / 2));

    lcd.sprite.fillRoundRect(btn_r_x, P2_ROW2_Y, P2_BTN_W, P2_BTN_H, 4, COL_BTN_BG);
    lcd.sprite.drawRoundRect(btn_r_x, P2_ROW2_Y, P2_BTN_W, P2_BTN_H, 4, COL_AMBER);
    lcd.sprite.setTextColor(COL_AMBER, COL_BTN_BG);
    lcd.sprite.drawString(">", btn_r_x + (P2_BTN_W / 2), P2_ROW2_Y + (P2_BTN_H / 2));

    // 4. I2C Bus Monitor Section
    lcd.sprite.setTextDatum(textdatum_t::top_left);
    lcd.sprite.setTextColor(COL_CYAN, COL_BG);
    lcd.sprite.setFont(&fonts::Font2);
    lcd.sprite.drawString("I2C BUS MONITOR (SDA:7 / SCL:8)", 16, 510);

    // Fake Terminal Box Frame
    lcd.sprite.fillRoundRect(16, 528, 448, 216, 6, COL_TERM_BG);
    lcd.sprite.drawRoundRect(16, 528, 448, 216, 6, COL_TERM_BD);
    lcd.sprite.fillRect(16, 528, 448, 22, 0x131C28);
    lcd.sprite.drawFastHLine(16, 550, 448, COL_TERM_BD);
    lcd.sprite.setTextColor(COL_CYAN, 0x131C28);
    lcd.sprite.setFont(&fonts::Font0);
    lcd.sprite.drawString("LIVE I2C BUS SCANNER (4000ms Interval)", 26, 534);

    // 5. Footer Bar
    lcd.sprite.fillRect(0, 750, 480, 50, COL_HEADER_BG);
    lcd.sprite.drawFastHLine(0, 750, 480, COL_PANEL_BD);

    lcd.sprite.setTextColor(0xFFFFFF, COL_HEADER_BG);
    lcd.sprite.setFont(&fonts::Font4);
    lcd.sprite.setTextDatum(textdatum_t::middle_left);
    lcd.sprite.drawString("v" FIRMWARE_VERSION_STR, 16, 774);

    update_footer_volume_ui(true);
}

static void draw_all_gpio_buttons_full(void) {
    for (int i = 0; i < 12; i++) {
        const HeaderPinDef &hp = g_header_pins[i];
        int bx = (hp.col == 0) ? PIN_COL0_X : PIN_COL1_X;
        int by = PIN_START_Y + (hp.row * PIN_ROW_GAP);
        bool is_rgb_active = (hp.pin == g_active_rgb_pin);

        if (is_rgb_active) {
            lcd.sprite.fillRoundRect(bx, by, PIN_BTN_W, PIN_BTN_H, 4, COL_GREEN_BG);
            lcd.sprite.drawRoundRect(bx, by, PIN_BTN_W, PIN_BTN_H, 4, COL_GREEN);
        } else {
            lcd.sprite.fillRoundRect(bx, by, PIN_BTN_W, PIN_BTN_H, 4, COL_BTN_BG);
            lcd.sprite.drawRoundRect(bx, by, PIN_BTN_W, PIN_BTN_H, 4, hp.has_phy_pu ? 0x2563EB : COL_BTN_BD);
        }

        lcd.sprite.setTextDatum(textdatum_t::middle_left);
        lcd.sprite.setFont(&fonts::Font2);

        if (is_rgb_active) {
            lcd.sprite.setTextColor(COL_GREEN, COL_GREEN_BG);
            lcd.sprite.drawString(hp.label, bx + 10, by + (PIN_BTN_H / 2));
            lcd.sprite.setFont(&fonts::Font0);
            lcd.sprite.setTextColor(COL_TEXT_LIGHT, COL_GREEN_BG);
            lcd.sprite.setTextDatum(textdatum_t::middle_right);
            lcd.sprite.drawString("[RMT RGB]", bx + PIN_BTN_W - 10, by + (PIN_BTN_H / 2));
        } else {
            uint32_t text_col = hp.has_phy_pu ? COL_BLUE_TEXT : COL_TEXT_LIGHT;
            lcd.sprite.setTextColor(text_col, COL_BTN_BG);
            lcd.sprite.drawString(hp.label, bx + 10, by + (PIN_BTN_H / 2));

            lcd.sprite.setFont(&fonts::Font0);
            lcd.sprite.setTextColor(hp.is_dec ? COL_AMBER : COL_CYAN, COL_BTN_BG);
            lcd.sprite.setTextDatum(textdatum_t::middle_right);
            lcd.sprite.drawString(hp.is_dec ? "[-] DEC" : "[+] INC", bx + PIN_BTN_W - 28, by + (PIN_BTN_H / 2));

            int ind_x = bx + PIN_BTN_W - 20;
            int ind_y = by + ((PIN_BTN_H - 10) / 2);
            lcd.sprite.drawRect(ind_x - 1, ind_y - 1, 12, 12, hp.has_phy_pu ? 0x2563EB : 0x475569);
        }
    }
}

// 60 Hz Fast Differential Indicator Update (Zero Flickering)
static void update_gpio_indicators_only(const uint8_t *raw_levels) {
    for (int i = 0; i < 12; i++) {
        const HeaderPinDef &hp = g_header_pins[i];
        if (hp.pin == g_active_rgb_pin) continue;

        int bx = (hp.col == 0) ? PIN_COL0_X : PIN_COL1_X;
        int by = PIN_START_Y + (hp.row * PIN_ROW_GAP);
        int ind_x = bx + PIN_BTN_W - 20;
        int ind_y = by + ((PIN_BTN_H - 10) / 2);

        uint8_t lvl = raw_levels[i];
        uint32_t ind_col = (lvl == 0) ? COL_IND_ON : (hp.has_phy_pu ? COL_BLUE_PU : COL_IND_OFF);
        lcd.sprite.fillRect(ind_x, ind_y, 10, 10, ind_col);
    }
}

static void update_pane2_values(bool force) {
    static uint32_t s_last_count = 0;
    static uint32_t s_last_target = 0;

    if (force || s_last_count != g_led_count) {
        lcd.sprite.fillRoundRect(P2_BOX_X, P2_ROW1_Y, P2_BOX_W, P2_BTN_H, 4, COL_PANEL_BG);
        lcd.sprite.drawRoundRect(P2_BOX_X, P2_ROW1_Y, P2_BOX_W, P2_BTN_H, 4, COL_PANEL_BD);
        char buf[48];
        snprintf(buf, sizeof(buf), "STRIP:  %lu LEDs", (unsigned long)g_led_count);
        lcd.sprite.setTextColor(COL_TEXT_LIGHT, COL_PANEL_BG);
        lcd.sprite.setFont(&fonts::Font4);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.drawString(buf, P2_BOX_X + (P2_BOX_W / 2), P2_ROW1_Y + (P2_BTN_H / 2));
        s_last_count = g_led_count;
    }

    if (force || s_last_target != g_test_blink_led) {
        lcd.sprite.fillRoundRect(P2_BOX_X, P2_ROW2_Y, P2_BOX_W, P2_BTN_H, 4, COL_PANEL_BG);
        lcd.sprite.drawRoundRect(P2_BOX_X, P2_ROW2_Y, P2_BOX_W, P2_BTN_H, 4, COL_PANEL_BD);
        char buf[48];
        snprintf(buf, sizeof(buf), "TEST LED:  #%lu", (unsigned long)g_test_blink_led);
        lcd.sprite.setTextColor(COL_AMBER, COL_PANEL_BG);
        lcd.sprite.setFont(&fonts::Font4);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.drawString(buf, P2_BOX_X + (P2_BOX_W / 2), P2_ROW2_Y + (P2_BTN_H / 2));
        s_last_target = g_test_blink_led;
    }
}

static void update_i2c_terminal(bool force) {
    static bool s_last_t_active = false;
    static int  s_last_tx = -1;
    static int  s_last_ty = -1;

    if (force || s_need_i2c_redraw) {
        static char disp_list[8][64];
        int disp_cnt = 0;
        bool has_data = false;

        if (s_diag_i2c_mutex && xSemaphoreTake(s_diag_i2c_mutex, pdMS_TO_TICKS(10)) == pdTRUE) {
            memcpy(disp_list, s_i2c_devices_list, sizeof(disp_list));
            disp_cnt = s_i2c_device_count;
            s_need_i2c_redraw = false;
            has_data = true;
            xSemaphoreGive(s_diag_i2c_mutex);
        } else if (force) {
            memcpy(disp_list, s_i2c_devices_list, sizeof(disp_list));
            disp_cnt = s_i2c_device_count;
            has_data = true;
        }

        if (has_data) {
            lcd.sprite.fillRect(18, 552, 444, 142, COL_TERM_BG);
            lcd.sprite.setFont(&fonts::Font2);
            lcd.sprite.setTextDatum(textdatum_t::top_left);

            int ty = 555;
            if (disp_cnt == 0) {
                lcd.sprite.setTextColor(COL_TEXT_MUTED, COL_TERM_BG);
                lcd.sprite.drawString("No I2C Response (Scanning...)", 26, ty);
            } else {
                for (int i = 0; i < disp_cnt && i < 6; i++) {
                    lcd.sprite.setTextColor(0xA5F3FC, COL_TERM_BG);
                    lcd.sprite.drawString(disp_list[i], 26, ty);
                    ty += 22;
                }
            }
            lcd.sprite.drawFastHLine(24, 698, 432, 0x1E2A3A);
        }
    }

    if (force || (s_last_t_active != s_touch_active) || (s_touch_active && (s_last_tx != s_touch_x || s_last_ty != s_touch_y))) {
        lcd.sprite.fillRect(18, 702, 444, 24, COL_TERM_BG);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextDatum(textdatum_t::top_left);

        char tbuf[96];
        if (s_touch_active) {
            snprintf(tbuf, sizeof(tbuf), "Touch GT911: AKTIV | X: %d | Y: %d", s_touch_x, s_touch_y);
            lcd.sprite.setTextColor(0x4ADE80, COL_TERM_BG);
        } else {
            snprintf(tbuf, sizeof(tbuf), "Touch GT911: IDLE (Keine Beruehrung)");
            lcd.sprite.setTextColor(COL_TEXT_MUTED, COL_TERM_BG);
        }
        lcd.sprite.drawString(tbuf, 26, 704);

        s_last_t_active = s_touch_active;
        s_last_tx = s_touch_x;
        s_last_ty = s_touch_y;
    }
}

// ----------------------------------------------------------------------------
// SPRITE LOADING & INITIALIZATION
// ----------------------------------------------------------------------------
static bool load_jpg_sprite(lgfx::LGFX_Sprite &spr, const char *p1, const char *p2 = nullptr, const char *p3 = nullptr) {
    const char *candidates[] = { p1, p2, p3 };
    for (int c = 0; c < 3; c++) {
        const char *path = candidates[c];
        if (!path) continue;
        FILE *f = fopen(path, "rb");
        if (f) {
            fclose(f);
            if (spr.drawJpgFile(path, 0, 0)) {
                ESP_LOGI(TAG, "Loaded sprite '%s' (%dx%d)", path, (int)spr.width(), (int)spr.height());
                vTaskDelay(pdMS_TO_TICKS(5));
                return true;
            }
        }
    }
    ESP_LOGW(TAG, "Sprite not found in LittleFS: '%s'", p1 ? p1 : "");
    vTaskDelay(pdMS_TO_TICKS(5));
    return false;
}

static void init_menu_sprites(void) {
    if (s_sprites_initialized) return;
    ESP_LOGI(TAG, "Allocating 24-bit Menu sprites in PSRAM...");

    for (int b = 0; b < 4; b++) {
        s_banner_sprites[b].setPsram(true);
        s_banner_sprites[b].setColorDepth(24);
        s_banner_sprites[b].createSprite(480, 180);

        char p1[64], p2[64];
        snprintf(p1, sizeof(p1), "/littlefs/TopBanner/top_menu_banner-%d-480.jpg", b + 1);
        snprintf(p2, sizeof(p2), "/littlefs/top_menu_banner-%d-480.jpg", b + 1);
        if (!load_jpg_sprite(s_banner_sprites[b], p1, p2)) {
            s_banner_sprites[b].fillSprite(COL_HEADER_BG);
            s_banner_sprites[b].setTextColor(COL_CYAN, COL_HEADER_BG);
            s_banner_sprites[b].setTextDatum(textdatum_t::middle_center);
            s_banner_sprites[b].setFont(&fonts::Font4);
            s_banner_sprites[b].drawString("PINBALL WIZARD 2026", 240, 90);
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    const char *sub_labels[8] = {
        "PLAY TABLE", "PLAY CHEAT", "SETTINGS", "LED CONTROL",
        "BLUETOOTH", "FOOT PEDAL", "WIFI & NET", "DEBUG & SYSTEM"
    };

    for (int i = 0; i < 8; i++) {
        s_sub_sprites[i].setPsram(true);
        s_sub_sprites[i].setColorDepth(24);
        s_sub_sprites[i].createSprite(480, 75);

        char p1[64], p2[64];
        snprintf(p1, sizeof(p1), "/littlefs/Sprites/menu0-sub%d.jpg", i);
        snprintf(p2, sizeof(p2), "/littlefs/menu0-sub%d.jpg", i);
        if (!load_jpg_sprite(s_sub_sprites[i], p1, p2)) {
            s_sub_sprites[i].fillSprite(COL_PANEL_BG);
            s_sub_sprites[i].drawRect(16, 6, 448, 63, COL_PANEL_BD);
            s_sub_sprites[i].setTextColor(COL_CYAN, COL_PANEL_BG);
            s_sub_sprites[i].setTextDatum(textdatum_t::middle_center);
            s_sub_sprites[i].setFont(&fonts::Font4);
            s_sub_sprites[i].drawString(sub_labels[i], 240, 37);
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    s_footer_sprite.setPsram(true);
    s_footer_sprite.setColorDepth(24);
    s_footer_sprite.createSprite(480, 20);
    if (!load_jpg_sprite(s_footer_sprite, "/littlefs/Sprites/menu0-sub8.jpg", "/littlefs/menu0-sub8.jpg")) {
        s_footer_sprite.fillSprite(COL_HEADER_BG);
    }
    vTaskDelay(pdMS_TO_TICKS(10));

    s_gyro_sprite.setPsram(true);
    s_gyro_sprite.setColorDepth(24);
    s_gyro_sprite.createSprite(GYRO_W, GYRO_H);

    s_sprites_initialized = true;
    ESP_LOGI(TAG, "All menu sprites initialized in PSRAM.");
}

static void start_menu0_animation(void) {
    if (!s_sprites_initialized) {
        init_menu_sprites();
    }

    // Strict 50/50 alternation between C64 undulation wave and staggered slide
    static int s_anim_toggle_cnt = 0;
    s_menu0_anim_type = (s_anim_toggle_cnt++ % 2 == 0) ? ANIM_C64_SINE : ANIM_STAGGERED_SLIDE;
    s_menu0_anim_frame = 0;
    s_menu0_anim_done = false;
    s_last_menu_activity_us = esp_timer_get_time();

    // If s_bg_sprite is not already holding a background (e.g. entering from another menu),
    // capture current framebuffer snapshot so sprites can wobble/slide cleanly over it!
    if (!s_bg_sprite.getBuffer()) {
        s_bg_sprite.setPsram(true);
        s_bg_sprite.setColorDepth(24);
        s_bg_sprite.createSprite(CANVAS_WIDTH, CANVAS_HEIGHT);
        if (s_bg_sprite.getBuffer()) {
            memcpy(s_bg_sprite.getBuffer(), lcd.sprite.getBuffer(), CANVAS_WIDTH * CANVAS_HEIGHT * 3);
        }
    }

    int next_banner;
    do {
        next_banner = esp_random() % 4;
    } while (next_banner == s_last_banner_idx);
    s_last_banner_idx = next_banner;
    s_current_banner_idx = next_banner;

    if (s_menu0_anim_type == ANIM_STAGGERED_SLIDE) {
        for (int i = 0; i < 10; i++) {
            s_menu0_offsets_x[i] = 480.0f + (float)(i * 35);
        }
    } else {
        for (int i = 0; i < 10; i++) {
            s_menu0_offsets_x[i] = 480.0f;
        }
    }
}

// ----------------------------------------------------------------------------
// PUBLIC API IMPLEMENTATION
// ----------------------------------------------------------------------------
void UIManager::update_gyro_data(float pitch, float roll, float yaw) {
    s_target_pitch = pitch;
    s_target_roll  = roll;
    s_gyro_yaw     = yaw;
    s_has_qmi_data = true;
    s_last_qmi_time_us = esp_timer_get_time();
}

LGFX_ST7701_P4& UIManager::get_lcd(void) {
    return lcd;
}

MenuId UIManager::get_current_menu(void) {
    return s_current_menu;
}

bool UIManager::is_display_idle(void) {
    return s_display_is_idle;
}

void UIManager::mark_dirty(void) {
    s_menu_dirty = true;
}

void UIManager::apply_brightness(uint8_t pct) {
    if (s_display_is_idle) {
        lcd.setBrightness(0);
        return;
    }
    float norm = (float)pct / 100.0f;
    if (norm < 0.20f) norm = 0.20f;
    if (norm > 1.0f) norm = 1.0f;
    float duty_f = powf(norm, 2.2f) * 255.0f;
    uint8_t duty = (uint8_t)std::clamp((int)duty_f, 8, 255);
    lcd.setBrightness(duty);
}

void UIManager::set_display_idle(bool idle) {
    s_display_is_idle = idle;
    apply_brightness(g_cfg.display_brightness_pct);
}

void UIManager::start_deep_sleep_countdown(void) {
    if (s_deep_sleep_countdown_active) return;
    ESP_LOGI(TAG, "[DEEP_SLEEP] Countdown initiated (10 seconds)...");
    s_deep_sleep_countdown_active = true;
    s_deep_sleep_countdown_start_us = esp_timer_get_time();
    switch_to_menu(MENU_DEEP_SLEEP_INFO);
    if (s_display_is_idle) {
        set_display_idle(false);
    }
}

void UIManager::cancel_deep_sleep_countdown(void) {
    if (!s_deep_sleep_countdown_active) return;
    ESP_LOGI(TAG, "[DEEP_SLEEP] Countdown cancelled by user interaction.");
    s_deep_sleep_countdown_active = false;
    s_menu_dirty = true;
    MenuId target = (s_previous_menu != MENU_DEEP_SLEEP_INFO && s_previous_menu != MENU_MASTER)
                    ? s_previous_menu
                    : (MenuId)g_cfg.user_std_menu;
    switch_to_menu(target);
}

bool UIManager::is_deep_sleep_countdown_active(void) {
    return s_deep_sleep_countdown_active;
}

int UIManager::get_deep_sleep_countdown_sec(void) {
    if (!s_deep_sleep_countdown_active) return -1;
    int64_t elapsed_us = esp_timer_get_time() - s_deep_sleep_countdown_start_us;
    int remaining = 10 - (int)(elapsed_us / 1000000LL);
    if (remaining <= 0) {
        enter_deep_sleep();
        return 0;
    }
    return remaining;
}

void UIManager::enter_deep_sleep(void) {
    ESP_LOGI(TAG, "[DEEP_SLEEP] Entering ESP32-P4 Deep Sleep mode now to preserve battery...");
    s_deep_sleep_countdown_active = false;
    // 1. Turn off ST7701 Backlight completely
    lcd.setBrightness(0);
    // 2. Clear WS2812 RGB LED strip
    clear_led_strip();
    // 3. Turn off Audio Amplifier (GPIO 11 active-HIGH NS4150 PA_CTRL)
    gpio_set_level(GPIO_NUM_11, 0);
    // 4. Configure Wakeup Sources (LP GPIO 0 BOOT button wakeup)
    esp_deep_sleep_enable_gpio_wakeup(1ULL << GPIO_NUM_0, ESP_GPIO_WAKEUP_GPIO_LOW);
    // 5. Short delay to flush logs
    vTaskDelay(pdMS_TO_TICKS(100));
    // 6. Enter Deep Sleep
    esp_deep_sleep_start();
}

void UIManager::show_unpaired_slot_notice(uint8_t slot) {
    s_bt_unpaired_popup_slot = slot;
    s_bt_unpaired_popup_active = true;
    s_menu_dirty = true;
}

void UIManager::push_frame(void) {
    lcd.pushCache();
}

void UIManager::switch_to_menu(MenuId new_menu) {
    lcd.sprite.setTextSize(1);
    if (s_current_menu == MENU_VIRTUAL_KEYBOARD && new_menu != MENU_VIRTUAL_KEYBOARD) {
        UIVirtualKeyboard::release_all();
    }
    if (new_menu != MENU_BLUETOOTH) {
        s_bt_unpaired_popup_active = false;
    }
    app_config_flush_save();
    s_previous_menu = s_current_menu;
    s_current_menu = new_menu;
    s_menu_dirty = true;
    s_led_solo_test = false;
    s_last_menu_activity_us = esp_timer_get_time();

    if (s_previous_menu == MENU_PLAY_TABLE || s_previous_menu == MENU_PLAY_CHEAT ||
        new_menu == MENU_PLAY_TABLE || new_menu == MENU_PLAY_CHEAT) {
        s_plunger_dragging = false;
        s_plunger_returning = false;
        s_plunger_y = 35;
        s_plunger_prev_y = 35;
        s_plunger_ry = 0;
        s_bubble_x = 0.0f;
        s_bubble_y = 0.0f;
        s_bubble_prev_x = 0.0f;
        s_bubble_prev_y = 0.0f;
        if (s_vfd_sprite_created) {
            s_vfd_sprite.deleteSprite();
            s_vfd_sprite_created = false;
            s_vfd_prev_val = -1;
        }
    }

    if (new_menu == MENU_VIRTUAL_KEYBOARD) {
        UIVirtualKeyboard::init();
    } else if (new_menu == MENU_BT_RUMBLE) {
        s_rumble_base_rendered = false;
        s_rumble_popup_active = false;
        s_rumble_info_popup_active = false;
        s_prev_popup_active = false;
        s_prev_popup_row = -1;
        s_last_rendered_pkts = 0xFFFFFFFF;
        s_rumble_auto_mode = true; // Auto-detection default ON as requested
    } else if (new_menu == MENU_MASTER) {
        start_menu0_animation();
    } else if (new_menu == MENU_DIAGNOSTICS) {
        reconfigure_diagnostic_gpio_modes();
        // Draw complete static diagnostic base ONCE
        draw_static_ui_base();
        draw_all_gpio_buttons_full();
        update_pane2_values(true);
        run_i2c_scan();
        update_i2c_terminal(true);
        update_footer_speaker_button(true);
        update_footer_volume_ui(true);
        update_and_render_gyro_canvas();
        lcd.pushCache();
        s_menu_dirty = false;
    }
}

void UIManager::run_intro_demo(void) {
    ESP_LOGI(TAG, "Starting Intro Demo (Fisher-Yates JPEG block reveals & RGB Rainbow)...");
    if (!LedAnimator::get_strip_handle()) {
        LedAnimator::init(g_active_rgb_pin, g_led_count);
    }

    // Start Audio and LED animation at the very first millisecond (0ms delay!)
    AudioManager::start_intro_wav(20.0f);
    step_rainbow_demo();

    s_bg_sprite.setPsram(true);
    s_bg_sprite.setColorDepth(24);
    s_bg_sprite.createSprite(CANVAS_WIDTH, CANVAS_HEIGHT);

    uint16_t *block_indices = (uint16_t *)heap_caps_malloc(TOTAL_BLOCKS * sizeof(uint16_t), MALLOC_CAP_8BIT);
    if (!s_bg_sprite.getBuffer() || !block_indices) {
        if (block_indices) free(block_indices);
        s_bg_sprite.deleteSprite();
        return;
    }

    // Fast Single-Read of JPEG into PSRAM buffer (< 15 ms from LittleFS)
    bool ok = false;
    FILE *f = fopen("/littlefs/bg/PBWZ800x480.jpg", "rb");
    if (f) {
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (sz > 0) {
            uint8_t *jbuf = (uint8_t *)heap_caps_malloc(sz, MALLOC_CAP_SPIRAM);
            if (jbuf) {
                if (fread(jbuf, 1, sz, f) == (size_t)sz) {
                    ok = s_bg_sprite.drawJpg(jbuf, sz, 0, 0);
                }
                free(jbuf);
            }
        }
        fclose(f);
    }
    if (!ok) {
        ok = s_bg_sprite.drawJpgFile("/littlefs/bg/PBWZ800x480.jpg", 0, 0);
    }
    if (!ok) {
        s_bg_sprite.fillSprite(COL_BG);
    }

    for (size_t i = 0; i < TOTAL_BLOCKS; i++) {
        block_indices[i] = i;
    }
    for (size_t i = TOTAL_BLOCKS - 1; i > 0; i--) {
        size_t j = esp_random() % (i + 1);
        std::swap(block_indices[i], block_indices[j]);
    }

    uint8_t *src_buf = (uint8_t *)s_bg_sprite.getBuffer();
    uint8_t *dst_buf = (uint8_t *)lcd.sprite.getBuffer();

    int64_t reveal_start_us = esp_timer_get_time();
    const int64_t reveal_duration_us = 3000000LL; // Exactly 3.0 seconds
    int revealed = 0;

    while (revealed < TOTAL_BLOCKS) {
        int64_t elapsed_us = esp_timer_get_time() - reveal_start_us;
        int target = (int)((elapsed_us * TOTAL_BLOCKS) / reveal_duration_us);
        if (target > TOTAL_BLOCKS) target = TOTAL_BLOCKS;
        if (target <= revealed && revealed < TOTAL_BLOCKS) {
            target = std::min(revealed + 35, TOTAL_BLOCKS);
        }

        while (revealed < target) {
            uint16_t idx = block_indices[revealed];
            int bx = (idx % GRID_COLS) * BLOCK_SIZE;
            int by = (idx / GRID_COLS) * BLOCK_SIZE;

            for (int ry = 0; ry < BLOCK_SIZE; ry++) {
                uint32_t offset = ((by + ry) * CANVAS_WIDTH + bx) * 3;
                memcpy(&dst_buf[offset], &src_buf[offset], BLOCK_SIZE * 3);
            }
            revealed++;
        }

        lcd.pushCache();
        step_rainbow_demo();
        vTaskDelay(pdMS_TO_TICKS(16));
    }

    // Guarantee full image integrity
    memcpy(dst_buf, src_buf, CANVAS_WIDTH * CANVAS_HEIGHT * 3);
    lcd.pushCache();

    free(block_indices);

    // Initialize Menu 0 sprites into PSRAM while splash is displayed
    init_menu_sprites();

    ESP_LOGI(TAG, "Intro Fisher-Yates reveal & sprite caching completed at %lld ms. Splash active on display.", esp_timer_get_time() / 1000LL);
}

esp_err_t UIManager::init(void) {
    ESP_LOGI(TAG, "Mounting LittleFS storage partition (/littlefs)...");
    lcd.initFS();

    ESP_LOGI(TAG, "Initializing ST7701 MIPI DSI Display via initBus() and init()...");
    if (!lcd.initBus()) {
        ESP_LOGE(TAG, "Failed to initialize ST7701 MIPI DSI bus!");
        return ESP_FAIL;
    }
    lcd.init();
    lcd.sprite.fillSprite(COL_BG);
    lcd.pushCache();

    // Default to at least 80% brightness during bootstrap (persisted config will override)
    uint8_t initial_bright = (g_cfg.display_brightness_pct >= 20) ? g_cfg.display_brightness_pct : 80;
    apply_brightness(initial_bright);

    // Ensure RGB LED strip is initialized on default pin GPIO 29
    if (!LedAnimator::get_strip_handle()) {
        LedAnimator::init(g_active_rgb_pin, g_led_count);
    }
    return ESP_OK;
}

extern volatile uint32_t g_core0_loops_sec;
extern volatile uint32_t g_core1_loops_sec;

// ----------------------------------------------------------------------------
// RENDER DEBUG OVERLAY (BLACK TEXT ON HIGH CONTRAST SLATE BACKGROUND)
// ----------------------------------------------------------------------------
void UIManager::render_debug_overlay(int current_fps) {
    int ox = 244, oy = 6, ow = 228, oh = 58;

    // High contrast light slate box
    lcd.sprite.fillRoundRect(ox, oy, ow, oh, 4, COL_OVERLAY_BG);
    lcd.sprite.drawRoundRect(ox, oy, ow, oh, 4, COL_OVERLAY_BD);

    uint32_t free_heap = esp_get_free_heap_size() / 1024;
    uint32_t free_psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / (1024 * 1024);

    char line1[44];
    snprintf(line1, sizeof(line1), "FPS:%d | D:%dHz | T:%dHz",
             current_fps, (int)g_cfg.display_hz, (int)g_cfg.touch_hz);

    char line2[44];
    snprintf(line2, sizeof(line2), "C0:%lu/s | C1:%lu/s",
             (unsigned long)g_core0_loops_sec, (unsigned long)g_core1_loops_sec);

    char line3[44];
    snprintf(line3, sizeof(line3), "Heap:%luKB | PSRAM:%luMB",
             (unsigned long)free_heap, (unsigned long)free_psram);

    char line4[44];
    snprintf(line4, sizeof(line4), "Touch: X=%d Y=%d [%s]",
             s_touch_x, s_touch_y, s_touch_active ? "DOWN" : "UP");

    // Deep black text for maximum readability
    lcd.sprite.setTextDatum(textdatum_t::top_left);
    lcd.sprite.setFont(&fonts::Font0);
    lcd.sprite.setTextColor(COL_BLACK, COL_OVERLAY_BG);
    lcd.sprite.drawString(line1, ox + 6, oy + 4);
    lcd.sprite.drawString(line2, ox + 6, oy + 17);
    lcd.sprite.drawString(line3, ox + 6, oy + 30);
    lcd.sprite.drawString(line4, ox + 6, oy + 43);
}

// ----------------------------------------------------------------------------
// GPIO 0 STOPWATCH OVERLAY BANNER
// ----------------------------------------------------------------------------
void UIManager::render_gpio0_hold_overlay(void) {
    if (!ButtonHandler::is_pressed()) return;

    uint32_t ms = ButtonHandler::get_press_duration_ms();
    float sec = (float)ms / 1000.0f;
    const char *action_str = ButtonHandler::get_current_action_label();

    uint32_t bg = (ms > 19000) ? 0xEF4444 : ((ms >= 5000 && ms <= 8000) ? COL_AMBER : COL_CYAN);

    lcd.sprite.fillRoundRect(16, 58, 448, 40, 4, bg);
    lcd.sprite.drawRoundRect(16, 58, 448, 40, 4, COL_BLACK);

    char hbuf[64];
    snprintf(hbuf, sizeof(hbuf), "[GPIO 0: %1.1fs] %s", sec, action_str);

    lcd.sprite.setTextDatum(textdatum_t::middle_center);
    lcd.sprite.setFont(&fonts::Font2);
    lcd.sprite.setTextColor(COL_BLACK, bg);
    lcd.sprite.drawString(hbuf, 240, 78);
}

void UIManager::draw_menu_header(const char *title, bool show_back_button) {
    lcd.sprite.setTextSize(1);
    lcd.sprite.fillRect(0, 0, 480, 56, COL_HEADER_BG);
    lcd.sprite.drawFastHLine(0, 56, 480, COL_PANEL_BD);

    if (show_back_button) {
        lcd.sprite.fillRoundRect(8, 6, 50, 44, 4, COL_BTN_BG);
        lcd.sprite.drawRoundRect(8, 6, 50, 44, 4, COL_CYAN);
        lcd.sprite.setTextColor(COL_CYAN, COL_BTN_BG);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font4);
        lcd.sprite.drawString("<", 33, 28);
    }

    lcd.sprite.setTextColor(COL_CYAN, COL_HEADER_BG);
    lcd.sprite.setTextDatum(textdatum_t::middle_center);
    lcd.sprite.setFont(&fonts::Font4);
    lcd.sprite.drawString(title, 240, 28);
}

static inline void draw_menu_header(const char *title, bool show_back_button = true) {
    UIManager::draw_menu_header(title, show_back_button);
}

static void draw_stepper_row(int y, const char *text) {
    lcd.sprite.setTextSize(1);
    // [-]
    lcd.sprite.fillRoundRect(16, y, 50, 50, 4, COL_BTN_BG);
    lcd.sprite.drawRoundRect(16, y, 50, 50, 4, COL_CYAN);
    lcd.sprite.setTextDatum(textdatum_t::middle_center);
    lcd.sprite.setFont(&fonts::Font4);
    lcd.sprite.setTextColor(COL_CYAN, COL_BTN_BG);
    lcd.sprite.drawString("<", 41, y + 25);

    // Center Box
    lcd.sprite.fillRoundRect(74, y, 332, 50, 4, COL_PANEL_BG);
    lcd.sprite.drawRoundRect(74, y, 332, 50, 4, COL_PANEL_BD);
    lcd.sprite.setTextDatum(textdatum_t::middle_center);
    lcd.sprite.setFont(&fonts::Font2);
    lcd.sprite.setTextColor(COL_TEXT_LIGHT, COL_PANEL_BG);
    lcd.sprite.drawString(text, 240, y + 25);

    // [+]
    lcd.sprite.fillRoundRect(414, y, 50, 50, 4, COL_BTN_BG);
    lcd.sprite.drawRoundRect(414, y, 50, 50, 4, COL_CYAN);
    lcd.sprite.setTextDatum(textdatum_t::middle_center);
    lcd.sprite.setFont(&fonts::Font4);
    lcd.sprite.setTextColor(COL_CYAN, COL_BTN_BG);
    lcd.sprite.drawString(">", 439, y + 25);
}

// ----------------------------------------------------------------------------
// TEAR-FREE DOUBLE BUFFERED MENU 0 COMPOSITING
// ----------------------------------------------------------------------------
static void render_menu_master_frame(void) {
    int64_t now_us = esp_timer_get_time();

    if (!s_menu0_anim_done) {
        s_menu0_anim_frame++;
        if (s_menu0_anim_type == ANIM_STAGGERED_SLIDE) {
            bool all_done = true;
            for (int i = 0; i < 10; i++) {
                if (s_menu0_offsets_x[i] > 0.0f) {
                    s_menu0_offsets_x[i] -= 16.0f; // Half speed: smooth, gentle slide
                    if (s_menu0_offsets_x[i] <= 0.0f) s_menu0_offsets_x[i] = 0.0f;
                    else all_done = false;
                }
            }
            if (all_done) s_menu0_anim_done = true;
        } else {
            // Slower, silky smooth undulating C64 sine wave (85 frames)
            float progress = (float)s_menu0_anim_frame / 85.0f;
            if (progress >= 1.0f) {
                progress = 1.0f;
                s_menu0_anim_done = true;
            }
            float base_x = 480.0f * (1.0f - progress);
            float amp = 60.0f * (1.0f - progress);
            for (int i = 0; i < 10; i++) {
                if (s_menu0_anim_done) {
                    s_menu0_offsets_x[i] = 0.0f;
                } else {
                    float wave = sinf((float)s_menu0_anim_frame * 0.12f + (float)i * 0.65f);
                    s_menu0_offsets_x[i] = std::max(0.0f, base_x + amp * wave);
                }
            }
        }

        // Direct scanline composite into lcd.sprite (framebuffer) with zero intermediate copies
        // Restores background pixels beneath wobbling sprites from s_bg_sprite
        if (s_bg_sprite.getBuffer()) {
            uint8_t *src = (uint8_t *)s_bg_sprite.getBuffer();
            uint8_t *dst = (uint8_t *)lcd.sprite.getBuffer();

            // 1. Banner (y: 0..179)
            int bx = (int)s_menu0_offsets_x[0];
            if (bx > 0) {
                int w = std::min(bx, CANVAS_WIDTH);
                for (int y = 0; y < 180; y++) {
                    memcpy(&dst[y * CANVAS_WIDTH * 3], &src[y * CANVAS_WIDTH * 3], w * 3);
                }
            }
            s_banner_sprites[s_current_banner_idx].pushSprite(&lcd.sprite, bx, 0);

            // 2. Sub-Sprites (y: 180 + i * 75)
            for (int i = 0; i < 8; i++) {
                int sy = 180 + i * 75;
                int sx = (int)s_menu0_offsets_x[i + 1];
                if (sx > 0) {
                    int w = std::min(sx, CANVAS_WIDTH);
                    for (int y = 0; y < 75; y++) {
                        memcpy(&dst[(sy + y) * CANVAS_WIDTH * 3], &src[(sy + y) * CANVAS_WIDTH * 3], w * 3);
                    }
                }
                s_sub_sprites[i].pushSprite(&lcd.sprite, sx, sy);
            }

            // 3. Footer (y: 780..799)
            int fx = (int)s_menu0_offsets_x[9];
            if (fx > 0) {
                int w = std::min(fx, CANVAS_WIDTH);
                for (int y = 0; y < 20; y++) {
                    memcpy(&dst[(780 + y) * CANVAS_WIDTH * 3], &src[(780 + y) * CANVAS_WIDTH * 3], w * 3);
                }
            }
            s_footer_sprite.pushSprite(&lcd.sprite, fx, 780);
        } else {
            int bx = (int)s_menu0_offsets_x[0];
            s_banner_sprites[s_current_banner_idx].pushSprite(&lcd.sprite, bx, 0);

            for (int i = 0; i < 8; i++) {
                int sy = 180 + i * 75;
                int sx = (int)s_menu0_offsets_x[i + 1];
                s_sub_sprites[i].pushSprite(&lcd.sprite, sx, sy);
            }

            int fx = (int)s_menu0_offsets_x[9];
            s_footer_sprite.pushSprite(&lcd.sprite, fx, 780);
        }

        lcd.pushCache();

        // Release background buffer once animation finishes to return 1.15MB PSRAM
        if (s_menu0_anim_done) {
            if (s_bg_sprite.getBuffer()) {
                s_bg_sprite.deleteSprite();
            }
        }
    } else {
        // Auto-timeout back to user_std_menu (default 1)
        if (g_cfg.menu0_timeout_s > 0) {
            if ((now_us - s_last_menu_activity_us) >= ((int64_t)g_cfg.menu0_timeout_s * 1000000LL)) {
                UIManager::switch_to_menu((MenuId)std::clamp((int)g_cfg.user_std_menu, 1, 8));
            }
        }
    }
}

// ----------------------------------------------------------------------------
// NEON RING & TOUCH PLUNGER HELPERS (Menu 1 & Menu 2)
// ----------------------------------------------------------------------------
static inline uint32_t hsv_to_rgb888(uint8_t h, uint8_t s, uint8_t v) {
    if (s == 0) return ((uint32_t)v << 16) | ((uint32_t)v << 8) | v;
    uint8_t region = h / 43;
    uint8_t remainder = (uint8_t)((h - (region * 43)) * 6);
    uint8_t p = (uint8_t)((v * (255 - s)) >> 8);
    uint8_t q = (uint8_t)((v * (255 - ((s * remainder) >> 8))) >> 8);
    uint8_t t = (uint8_t)((v * (255 - ((s * (255 - remainder)) >> 8))) >> 8);
    switch (region) {
        case 0:  return ((uint32_t)v << 16) | ((uint32_t)t << 8) | p;
        case 1:  return ((uint32_t)q << 16) | ((uint32_t)v << 8) | p;
        case 2:  return ((uint32_t)p << 16) | ((uint32_t)v << 8) | t;
        case 3:  return ((uint32_t)p << 16) | ((uint32_t)q << 8) | v;
        case 4:  return ((uint32_t)t << 16) | ((uint32_t)p << 8) | v;
        default: return ((uint32_t)v << 16) | ((uint32_t)p << 8) | q;
    }
}

static void draw_neon_ring(int cx, int cy, bool has_back_arrow, bool is_rainbow, uint8_t hue) {
    uint32_t colors[5];
    if (is_rainbow) {
        // Rainbow glowing neon tube (wall thickness 5px: r=30 down to 26)
        colors[0] = hsv_to_rgb888((uint8_t)(hue + 0),  255, 230); // r=30
        colors[1] = hsv_to_rgb888((uint8_t)(hue + 8),  220, 255); // r=29
        colors[2] = hsv_to_rgb888((uint8_t)(hue + 16), 120, 255); // r=28 (brightest center core)
        colors[3] = hsv_to_rgb888((uint8_t)(hue + 24), 220, 255); // r=27
        colors[4] = hsv_to_rgb888((uint8_t)(hue + 32), 255, 180); // r=26 (inner rim)
    } else {
        // Neon blue gradient (5 concentric circles: darker inner rim, vibrant outer, glowing center core)
        colors[0] = 0x0088EE; // r=30
        colors[1] = 0x00CCFF; // r=29
        colors[2] = 0x80F4FF; // r=28 (brightest glowing neon center)
        colors[3] = 0x00CCFF; // r=27
        colors[4] = 0x0044AA; // r=26 (darker blue inner rim)
    }

    for (int i = 0; i < 5; i++) {
        int r = 30 - i;
        lcd.sprite.drawCircle(cx, cy, r, colors[i]);
    }

    if (has_back_arrow) {
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font4);
        lcd.sprite.setTextColor(0x80F4FF);
        lcd.sprite.drawString("<", cx - 1, cy - 1);
    }
}

// ----------------------------------------------------------------------------
// INDIVIDUAL MENUS RENDERING
// ----------------------------------------------------------------------------
static void render_menu_play_table(const physical_pin_state_t &keys) {
    if (!s_play_bg_loaded) {
        s_play_bg.setPsram(true);
        s_play_bg.setColorDepth(24);
        s_play_bg.createSprite(CANVAS_WIDTH, CANVAS_HEIGHT);
        if (s_play_bg.getBuffer()) {
            bool ok = s_play_bg.drawJpgFile("/littlefs/Backgrounds/master-playfield-mockup480.jpg", 0, 0);
            if (!ok) {
                ok = s_play_bg.drawJpgFile("/littlefs/master-playfield-mockup480.jpg", 0, 0);
            }
            if (!ok) {
                ESP_LOGW(TAG, "Play table mockup not found in LittleFS, using fallback BG");
                s_play_bg.fillSprite(COL_BG);
            }
            s_play_bg_loaded = true;
        }
    }

    if (s_menu_dirty) {
        if (s_play_bg_loaded && s_play_bg.getBuffer()) {
            memcpy(lcd.sprite.getBuffer(), s_play_bg.getBuffer(), CANVAS_WIDTH * CANVAS_HEIGHT * 3);
        } else {
            lcd.sprite.fillSprite(COL_BG);
        }
        // Top-left neon blue ring with "<" (back button to Menu 0)
        draw_neon_ring(35, 35, true, false, 0);

        // Top-right neon ring (virtual plunger)
        bool is_anim = (s_plunger_dragging || s_plunger_returning || s_plunger_y > 35);
        draw_neon_ring(445, s_plunger_y, false, is_anim, s_plunger_hue);
        s_plunger_prev_y = s_plunger_y;

        // Initial Nudge Waterbubble at center (cx=240, cy=563)
        s_bubble_x = 0.0f;
        s_bubble_y = 0.0f;
        s_bubble_prev_x = 0.0f;
        s_bubble_prev_y = 0.0f;
        lcd.sprite.fillCircle(240, 563, 2, 0x00FFFF);
        lcd.sprite.drawPixel(240, 563, 0xFFFFFF);

        // Reset VFD overlay state
        if (s_vfd_sprite_created) {
            s_vfd_sprite.deleteSprite();
            s_vfd_sprite_created = false;
            s_vfd_prev_val = -1;
        }

        s_menu_dirty = false;
        lcd.pushCache();
        return;
    }

    // 1. Spring return animation (6px per frame at 60Hz - 3x faster snappy return)
    bool just_finished_return = false;
    if (s_plunger_returning) {
        s_plunger_y = std::max(35, s_plunger_y - 6);
        if (s_plunger_y == 35) {
            s_plunger_returning = false;
            just_finished_return = true;
        }
    }

    bool is_anim = (s_plunger_dragging || s_plunger_returning || s_plunger_y > 35);
    if (is_anim) {
        s_plunger_hue = (uint8_t)(s_plunger_hue + 3);
    }

    // 2. VFD Display Overlay (7-Segment Readout 0..600 on Display 1: x=140..340, y=285..325)
    if (s_plunger_dragging || s_plunger_returning) {
        int vfd_val = s_plunger_dragging ? (s_plunger_y - 35) : s_plunger_release_val;
        if (!s_vfd_sprite_created) {
            s_vfd_sprite.setPsram(true);
            s_vfd_sprite.setColorDepth(16);
            s_vfd_sprite.createSprite(180, 36);
            s_vfd_sprite_created = true;
            s_vfd_prev_val = -1;
        }
        if (vfd_val != s_vfd_prev_val) {
            s_vfd_sprite.fillSprite(0x061217); // Dark VFD glass background
            s_vfd_sprite.drawRect(0, 0, 180, 36, 0x0C2B36);
            s_vfd_sprite.setFont(&fonts::Font7);
            s_vfd_sprite.setTextSize(0.68f, 0.68f);
            s_vfd_sprite.setTextColor(0x00F5FF, 0x061217);
            s_vfd_sprite.setTextDatum(textdatum_t::middle_center);
            char vbuf[16];
            snprintf(vbuf, sizeof(vbuf), "%3d", vfd_val);
            s_vfd_sprite.drawString(vbuf, 90, 18);
            s_vfd_sprite.pushSprite(150, 289);
            s_vfd_prev_val = vfd_val;
        }
    } else if (just_finished_return || (s_vfd_sprite_created && !is_anim)) {
        // Return animation completed: restore original background and delete sprite from memory
        if (s_play_bg_loaded && s_play_bg.getBuffer()) {
            uint8_t *src = (uint8_t *)s_play_bg.getBuffer();
            uint8_t *dst = (uint8_t *)lcd.sprite.getBuffer();
            for (int y = 285; y <= 330; y++) {
                uint32_t offset = (y * CANVAS_WIDTH + 140) * 3;
                memcpy(&dst[offset], &src[offset], 200 * 3);
            }
        }
        s_vfd_sprite.deleteSprite();
        s_vfd_sprite_created = false;
        s_vfd_prev_val = -1;
    }

    // 3. Render Plunger Ring
    if (s_plunger_prev_y != s_plunger_y || is_anim) {
        // Restore background rectangle behind previous ring position (< 15 µs)
        int y_start = std::max(0, s_plunger_prev_y - 31);
        int y_end   = std::min(CANVAS_HEIGHT - 1, s_plunger_prev_y + 31);
        int x_start = 414;
        int width   = 63;
        if (s_play_bg_loaded && s_play_bg.getBuffer()) {
            uint8_t *src = (uint8_t *)s_play_bg.getBuffer();
            uint8_t *dst = (uint8_t *)lcd.sprite.getBuffer();
            for (int y = y_start; y <= y_end; y++) {
                uint32_t offset = (y * CANVAS_WIDTH + x_start) * 3;
                memcpy(&dst[offset], &src[offset], width * 3);
            }
        }

        // Draw plunger ring at updated position
        draw_neon_ring(445, s_plunger_y, false, is_anim, s_plunger_hue);
        s_plunger_prev_y = s_plunger_y;
    }

    // 4. Nudge Waterbubble Engine (Center cx=240, cy=563, r=2, max deflection=15px)
    int strike_x = 0, strike_y = 0;
    if (ProfileMapper::consume_strike(strike_x, strike_y)) {
        // New strike cancels any ongoing return and deflects bubble towards strike vector
        s_bubble_x += (float)strike_x;
        s_bubble_y += (float)strike_y;
        float dist = sqrtf(s_bubble_x * s_bubble_x + s_bubble_y * s_bubble_y);
        if (dist > 15.0f) {
            s_bubble_x = (s_bubble_x / dist) * 15.0f;
            s_bubble_y = (s_bubble_y / dist) * 15.0f;
        }
    } else {
        // Soft return towards center with medium speed (0.6px per frame at 60Hz)
        float dist = sqrtf(s_bubble_x * s_bubble_x + s_bubble_y * s_bubble_y);
        if (dist > 0.05f) {
            float step = 0.6f;
            if (dist <= step) {
                s_bubble_x = 0.0f;
                s_bubble_y = 0.0f;
            } else {
                s_bubble_x -= (s_bubble_x / dist) * step;
                s_bubble_y -= (s_bubble_y / dist) * step;
            }
        }
    }

    if (roundf(s_bubble_x) != roundf(s_bubble_prev_x) || roundf(s_bubble_y) != roundf(s_bubble_prev_y)) {
        int old_bx = (int)roundf(240.0f + s_bubble_prev_x);
        int old_by = (int)roundf(563.0f + s_bubble_prev_y);
        int y0 = std::max(0, old_by - 3);
        int y1 = std::min(CANVAS_HEIGHT - 1, old_by + 3);
        int x0 = std::max(0, old_bx - 3);
        int width = 7;
        if (s_play_bg_loaded && s_play_bg.getBuffer()) {
            uint8_t *src = (uint8_t *)s_play_bg.getBuffer();
            uint8_t *dst = (uint8_t *)lcd.sprite.getBuffer();
            for (int y = y0; y <= y1; y++) {
                uint32_t offset = (y * CANVAS_WIDTH + x0) * 3;
                memcpy(&dst[offset], &src[offset], width * 3);
            }
        }

        int cur_bx = (int)roundf(240.0f + s_bubble_x);
        int cur_by = (int)roundf(563.0f + s_bubble_y);
        lcd.sprite.fillCircle(cur_bx, cur_by, 2, 0x00FFFF);
        lcd.sprite.drawPixel(cur_bx, cur_by, 0xFFFFFF);

        s_bubble_prev_x = s_bubble_x;
        s_bubble_prev_y = s_bubble_y;
    }

    lcd.pushCache();
}

static void render_menu_play_cheat(void) {
    if (s_menu_dirty) {
        lcd.sprite.fillSprite(COL_BG);
        draw_menu_header("PLAY CHEAT");

        // Top-right neon ring (virtual plunger)
        bool is_anim = (s_plunger_dragging || s_plunger_returning || s_plunger_y > 35);
        draw_neon_ring(445, s_plunger_y, false, is_anim, s_plunger_hue);
        s_plunger_prev_y = s_plunger_y;

        s_menu_dirty = false;
        lcd.pushCache();
        return;
    }

    // Spring return animation (6px per frame at 60Hz - 3x faster)
    if (s_plunger_returning) {
        s_plunger_y = std::max(35, s_plunger_y - 6);
        if (s_plunger_y == 35) {
            s_plunger_returning = false;
        }
    }

    bool is_anim = (s_plunger_dragging || s_plunger_returning || s_plunger_y > 35);
    if (is_anim) {
        s_plunger_hue = (uint8_t)(s_plunger_hue + 3);
    }

    if (s_plunger_prev_y != s_plunger_y || is_anim) {
        // Restore background in Menu 2
        int y_start = std::max(0, s_plunger_prev_y - 31);
        int y_end   = std::min(CANVAS_HEIGHT - 1, s_plunger_prev_y + 31);
        for (int y = y_start; y <= y_end; y++) {
            uint32_t c = (y < 56) ? COL_HEADER_BG : ((y == 56) ? COL_PANEL_BD : COL_BG);
            lcd.sprite.drawFastHLine(414, y, 63, c);
        }

        draw_neon_ring(445, s_plunger_y, false, is_anim, s_plunger_hue);
        s_plunger_prev_y = s_plunger_y;

        lcd.pushCache();
    }
}

static void render_menu_settings(void) {
    lcd.sprite.setTextSize(1);
    lcd.sprite.fillSprite(COL_BG);
    draw_menu_header("SYSTEM SETTINGS");

    char buf[64];
    snprintf(buf, sizeof(buf), "TOUCH RATE: %d HZ", (int)g_cfg.touch_hz);
    draw_stepper_row(65, buf);

    snprintf(buf, sizeof(buf), "DISPLAY REFRESH: %d HZ", (int)g_cfg.display_hz);
    draw_stepper_row(120, buf);

    snprintf(buf, sizeof(buf), "BRIGHTNESS: %d%%", (int)g_cfg.display_brightness_pct);
    draw_stepper_row(175, buf);

    snprintf(buf, sizeof(buf), "SLEEP TIMEOUT: %ds", (int)g_cfg.display_idle_timeout_s);
    draw_stepper_row(230, buf);

    snprintf(buf, sizeof(buf), "DEEP SLEEP TIMEOUT: %d M", (int)g_cfg.deep_sleep_timeout_m);
    draw_stepper_row(285, buf);

    snprintf(buf, sizeof(buf), "MENU 0 TIMEOUT: %ds", (int)g_cfg.menu0_timeout_s);
    draw_stepper_row(340, buf);

    snprintf(buf, sizeof(buf), "KEY DEBOUNCE: %d ms", (int)g_cfg.debounce_ms);
    draw_stepper_row(395, buf);

    // Visual slider track inside Key Debounce row (range 5..20 ms)
    int deb_pct = std::clamp((int)g_cfg.debounce_ms - 5, 0, 15);
    int bar_w = (deb_pct * 316) / 15;
    lcd.sprite.fillRoundRect(82, 437, 316, 4, 2, COL_PANEL_BD);
    if (bar_w > 0) {
        lcd.sprite.fillRoundRect(82, 437, bar_w, 4, 2, COL_CYAN);
    }

    lcd.sprite.fillRoundRect(16, 452, 448, 44, 4, COL_BTN_BG);
    lcd.sprite.drawRoundRect(16, 452, 448, 44, 4, COL_CYAN);
    lcd.sprite.setTextDatum(textdatum_t::middle_center);
    lcd.sprite.setFont(&fonts::Font2);
    lcd.sprite.setTextColor(COL_CYAN, COL_BTN_BG);
    lcd.sprite.drawString("-> CONTROLLER PROFILES", 240, 474);

    lcd.sprite.fillRoundRect(16, 504, 448, 44, 4, COL_BTN_BG);
    lcd.sprite.drawRoundRect(16, 504, 448, 44, 4, COL_AMBER);
    lcd.sprite.setTextDatum(textdatum_t::middle_center);
    lcd.sprite.setFont(&fonts::Font2);
    lcd.sprite.setTextColor(COL_AMBER, COL_BTN_BG);
    lcd.sprite.drawString("-> DEBUG & SYSTEM", 240, 526);

    // Config Backup & Restore (Max 5 words title)
    lcd.sprite.setTextDatum(textdatum_t::middle_center);
    lcd.sprite.setFont(&fonts::Font2);
    lcd.sprite.setTextColor(COL_TEXT_MUTED, COL_BG);
    lcd.sprite.drawString("CONFIG BACKUP & RESTORE", 240, 558);

    // LOAD Button
    lcd.sprite.fillRoundRect(16, 578, 216, 48, 4, COL_BTN_BG);
    lcd.sprite.drawRoundRect(16, 578, 216, 48, 4, COL_CYAN);
    lcd.sprite.setTextColor(COL_CYAN, COL_BTN_BG);
    lcd.sprite.drawString("LOAD", 124, 602);

    // BACKUP Button
    lcd.sprite.fillRoundRect(248, 578, 216, 48, 4, COL_BTN_BG);
    lcd.sprite.drawRoundRect(248, 578, 216, 48, 4, COL_GREEN);
    lcd.sprite.setTextColor(COL_GREEN, COL_BTN_BG);
    lcd.sprite.drawString("BACKUP", 356, 602);

    // Status message line
    const char *status = config_backup_get_last_status();
    if (status && status[0]) {
        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextSize(2);
        lcd.sprite.setTextColor(COL_AMBER, COL_BG);
        lcd.sprite.drawString(status, 240, 642);
        lcd.sprite.setTextSize(1);
    }

    // BT Rumble Diagnostics Button (Menu 13)
    lcd.sprite.fillRoundRect(16, 665, 448, 44, 4, COL_BTN_BG);
    lcd.sprite.drawRoundRect(16, 665, 448, 44, 4, COL_CYAN);
    lcd.sprite.setTextDatum(textdatum_t::middle_center);
    lcd.sprite.setFont(&fonts::Font2);
    lcd.sprite.setTextColor(COL_CYAN, COL_BTN_BG);
    lcd.sprite.drawString("-> BT RUMBLE DIAGNOSTICS", 240, 687);
}

static void render_menu_led(void) {
    lcd.sprite.fillSprite(COL_BG);
    draw_menu_header("LED CONTROL");

    // 1. Two Tabs at y=65, h=38
    uint32_t t0_bg = (s_led_tab == 0) ? COL_HEADER_BG : COL_BTN_BG;
    uint32_t t0_bd = (s_led_tab == 0) ? COL_CYAN : COL_BTN_BD;
    uint32_t t0_tx = (s_led_tab == 0) ? COL_CYAN : COL_TEXT_MUTED;
    lcd.sprite.fillRoundRect(16, 65, 220, 38, 4, t0_bg);
    lcd.sprite.drawRoundRect(16, 65, 220, 38, 4, t0_bd);
    lcd.sprite.setTextDatum(textdatum_t::middle_center);
    lcd.sprite.setFont(&fonts::Font2);
    lcd.sprite.setTextColor(t0_tx, t0_bg);
    lcd.sprite.drawString("1. SEGMENTS & TEST", 126, 84);

    uint32_t t1_bg = (s_led_tab == 1) ? COL_HEADER_BG : COL_BTN_BG;
    uint32_t t1_bd = (s_led_tab == 1) ? COL_CYAN : COL_BTN_BD;
    uint32_t t1_tx = (s_led_tab == 1) ? COL_CYAN : COL_TEXT_MUTED;
    lcd.sprite.fillRoundRect(244, 65, 220, 38, 4, t1_bg);
    lcd.sprite.drawRoundRect(244, 65, 220, 38, 4, t1_bd);
    lcd.sprite.setTextDatum(textdatum_t::middle_center);
    lcd.sprite.setFont(&fonts::Font2);
    lcd.sprite.setTextColor(t1_tx, t1_bg);
    lcd.sprite.drawString("2. EFFECTS & IDLE", 354, 84);

    if (s_led_tab == 0) {
        // TAB 0: HARDWARE SEGMENT MAPPING & LIVE TESTER
        auto draw_seg_pill = [&](int x, int y, int w, int h, const char *label, led_segment_id_t id) {
            bool sel = (s_selected_seg == id);
            uint32_t bg = sel ? COL_HEADER_BG : COL_BTN_BG;
            uint32_t bd = sel ? COL_CYAN : COL_BTN_BD;
            uint32_t tx = sel ? COL_CYAN : COL_TEXT_LIGHT;
            lcd.sprite.fillRoundRect(x, y, w, h, 4, bg);
            lcd.sprite.drawRoundRect(x, y, w, h, 4, bd);
            lcd.sprite.setTextDatum(textdatum_t::middle_center);
            lcd.sprite.setFont(&fonts::Font2);
            lcd.sprite.setTextColor(tx, bg);
            lcd.sprite.drawString(label, x + w / 2, y + h / 2);
        };

        // Row 1: Left Half (4 Segments)
        draw_seg_pill(16,  112, 106, 36, "SIDE L",  SEG_SIDE_L);
        draw_seg_pill(130, 112, 106, 36, "FRNT L",  SEG_FRONT_L);
        draw_seg_pill(244, 112, 106, 36, "TOP L",   SEG_TOP_L);
        draw_seg_pill(358, 112, 106, 36, "UNDR L",  SEG_UNDER_L);
        // Row 2: Right Half (4 Segments)
        draw_seg_pill(16,  154, 106, 36, "SIDE R",  SEG_SIDE_R);
        draw_seg_pill(130, 154, 106, 36, "FRNT R",  SEG_FRONT_R);
        draw_seg_pill(244, 154, 106, 36, "TOP R",   SEG_TOP_R);
        draw_seg_pill(358, 154, 106, 36, "UNDR R",  SEG_UNDER_R);

        // Segment Detail Card
        led_segment_t &cur_seg = g_cfg.led_segments[s_selected_seg];

        char buf[64];
        snprintf(buf, sizeof(buf), "START LED: %d (0..31)", (int)cur_seg.start_idx);
        draw_stepper_row(202, buf);

        snprintf(buf, sizeof(buf), "LED COUNT: %d (1..32)", (int)cur_seg.count);
        draw_stepper_row(260, buf);

        // Direction Toggle Row (at y=318, h=50)
        lcd.sprite.fillRoundRect(16, 318, 448, 50, 4, cur_seg.reversed ? COL_AMBER : COL_BTN_BG);
        lcd.sprite.drawRoundRect(16, 318, 448, 50, 4, COL_CYAN);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(cur_seg.reversed ? COL_BLACK : COL_CYAN, cur_seg.reversed ? COL_AMBER : COL_BTN_BG);
        snprintf(buf, sizeof(buf), "DIRECTION: %s (TAP TOGGLE)", cur_seg.reversed ? "INVERTED (<-)" : "NORMAL (->)");
        lcd.sprite.drawString(buf, 240, 343);

        snprintf(buf, sizeof(buf), "BRIGHTNESS: %d%%", (int)(cur_seg.brightness * 100 / 255));
        draw_stepper_row(376, buf);

        // Solo Live Test Button (at y=438, h=52)
        uint32_t t_bg = s_led_solo_test ? COL_GREEN_BG : COL_BTN_BG;
        uint32_t t_bd = s_led_solo_test ? COL_GREEN : COL_CYAN;
        uint32_t t_tx = s_led_solo_test ? COL_GREEN : COL_CYAN;
        lcd.sprite.fillRoundRect(16, 438, 448, 52, 4, t_bg);
        lcd.sprite.drawRoundRect(16, 438, 448, 52, 4, t_bd);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(t_tx, t_bg);
        lcd.sprite.drawString(s_led_solo_test ? "SOLO TEST RUNNING (TAP TO STOP)" : "START SOLO LIVE TEST", 240, 464);

        // Info Panel (y=500, h=95)
        lcd.sprite.fillRoundRect(16, 500, 448, 95, 4, COL_PANEL_BG);
        lcd.sprite.drawRoundRect(16, 500, 448, 95, 4, COL_PANEL_BD);
        lcd.sprite.setTextDatum(textdatum_t::top_left);
        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextColor(COL_TEXT_MUTED, COL_PANEL_BG);
        lcd.sprite.drawString("TIP: Tap START SOLO TEST to isolate and verify this segment.", 28, 510);
        lcd.sprite.drawString("Total 32 physical LEDs split into Left (0..15) and Right (16..31).", 28, 530);
        lcd.sprite.drawString("Symmetric layout: Side (4), Front (1), Top Bats (10), Underbody (1).", 28, 550);
        lcd.sprite.drawString("Animations support mirrored halves or unmirrored full-strip sweeps.", 28, 570);

        // Save Button (y=608, h=52)
        lcd.sprite.fillRoundRect(16, 608, 448, 52, 4, COL_HEADER_BG);
        lcd.sprite.drawRoundRect(16, 608, 448, 52, 4, COL_CYAN);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(COL_CYAN, COL_HEADER_BG);
        lcd.sprite.drawString("SAVE MAPPING TO LITTLEFS", 240, 634);

    } else {
        // TAB 1: EFFECTS, PALETTES & IDLE PLAYLIST
        char buf[64];

        // Section 1: Event Reactivity
        lcd.sprite.setTextDatum(textdatum_t::top_left);
        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextColor(COL_CYAN, COL_BG);
        lcd.sprite.drawString("EVENT REACTIVITY (KEY PRESS & RELEASE)", 20, 114);

        snprintf(buf, sizeof(buf), "PRESS: %s", app_config_get_press_effect_name((led_press_effect_t)g_cfg.led_press_effect));
        draw_stepper_row(134, buf);

        snprintf(buf, sizeof(buf), "RELEASE: %s", app_config_get_release_effect_name((led_release_effect_t)g_cfg.led_release_effect));
        draw_stepper_row(194, buf);

        // Section 2: Palettes & Themes
        lcd.sprite.setTextDatum(textdatum_t::top_left);
        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextColor(COL_CYAN, COL_BG);
        lcd.sprite.drawString("AMBIENT COLOR PALETTE & THEME", 20, 258);

        snprintf(buf, sizeof(buf), "THEME: %s", app_config_get_theme_name((led_theme_t)g_cfg.led_theme));
        draw_stepper_row(278, buf);

        // Section 3: Idle Playlist Engine
        lcd.sprite.setTextDatum(textdatum_t::top_left);
        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextColor(COL_CYAN, COL_BG);
        lcd.sprite.drawString("IDLE SHOW ENGINE & PLAYLIST", 20, 342);

        snprintf(buf, sizeof(buf), "IDLE TIMEOUT: %ds", (int)g_cfg.led_idle_timeout_s);
        draw_stepper_row(362, buf);

        // Idle Info Card (y=424, h=160)
        lcd.sprite.fillRoundRect(16, 424, 448, 160, 4, COL_PANEL_BG);
        lcd.sprite.drawRoundRect(16, 424, 448, 160, 4, COL_PANEL_BD);
        lcd.sprite.setTextDatum(textdatum_t::top_left);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(COL_CYAN, COL_PANEL_BG);
        lcd.sprite.drawString("AUTOMATIC IDLE PLAYLIST BEHAVIOR", 28, 436);

        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextColor(COL_TEXT_MUTED, COL_PANEL_BG);
        lcd.sprite.drawString("When no key is pressed for the timeout duration, the system automatically", 28, 466);
        lcd.sprite.drawString("cycles every 3 to 12 seconds between full pinball light shows:", 28, 484);
        lcd.sprite.setTextColor(COL_TEXT_LIGHT, COL_PANEL_BG);
        lcd.sprite.drawString(" - Dual Bat K.I.T.T. Cylon scanner bounce", 38, 506);
        lcd.sprite.drawString(" - 360 Spectral rainbow sweep across all 50 LEDs", 38, 524);
        lcd.sprite.drawString(" - Smooth breathing ambient plasma wave", 38, 542);
        lcd.sprite.setTextColor(COL_GREEN, COL_PANEL_BG);
        lcd.sprite.drawString("Instant Break: Any physical key press interrupts idle in 0 ms!", 28, 564);

        // Save Button (y=600, h=52)
        lcd.sprite.fillRoundRect(16, 600, 448, 52, 4, COL_HEADER_BG);
        lcd.sprite.drawRoundRect(16, 600, 448, 52, 4, COL_CYAN);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(COL_CYAN, COL_HEADER_BG);
        lcd.sprite.drawString("SAVE EFFECT CONFIG TO LITTLEFS", 240, 626);
    }
}

static void render_menu_bluetooth(bool full_redraw) {
    uint8_t active = BleManager::get_active_slot();
    IWirelessBridge *bridge = WirelessBridgeManager::get_active_bridge();
    const bridge_status_t &st = bridge->get_status();
    const controller_profile_t &act_prof = ProfileMapper::get_active_profile();
    uint8_t act_prof_idx = ProfileMapper::get_active_index();
    bool is_usb_map = (!act_prof.bt_enabled || act_prof.usb_speed_mode > 0);

    if (is_usb_map) {
        if (!full_redraw) return; // In USB mode, the Bluetooth screen is static; no need for 10 Hz redraws

        lcd.sprite.fillSprite(COL_BG);

        // Header with colored "INACTIVE IN USB MAPS"
        lcd.sprite.setTextSize(1);
        lcd.sprite.fillRect(0, 0, 480, 56, COL_HEADER_BG);
        lcd.sprite.drawFastHLine(0, 56, 480, 0x444444);

        // Back Button (<)
        lcd.sprite.fillRoundRect(8, 6, 50, 44, 4, 0x1A1A1A);
        lcd.sprite.drawRoundRect(8, 6, 50, 44, 4, 0x555555);
        lcd.sprite.setTextColor(0xAAAAAA, 0x1A1A1A);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font4);
        lcd.sprite.drawString("<", 33, 28);

        // Colored Title Warning (User request: "INACTIV IN USB MAPS" in prominent color)
        lcd.sprite.setTextColor(COL_CYBER_ORANGE, COL_HEADER_BG);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font4);
        lcd.sprite.drawString("INACTIVE IN USB MAPS", 255, 28);

        // Render Slots 1..4 in muted, clearly readable gray tones
        auto draw_gray_slot = [&](int y, int slot_idx) {
            int8_t map_idx = BleManager::get_slot_map(slot_idx);
            const char *dev_name = "profile-error";
            if (map_idx >= 0 && map_idx < ProfileMapper::get_profile_count()) {
                const controller_profile_t &p = ProfileMapper::get_profile_at((uint8_t)map_idx);
                dev_name = p.bt_name[0] ? p.bt_name : (p.name[0] ? p.name : "profile-error");
            }
            const ble_slot_state_t *info = BleManager::get_slot_state(slot_idx);
            bool has_bond = (info && info->has_bond);
            bool is_locked_slot = (slot_idx == 0 || slot_idx == 1);

            lcd.sprite.fillRoundRect(16, y, 448, 64, 6, 0x181818);
            lcd.sprite.drawRoundRect(16, y, 448, 64, 6, 0x3E3E3E);

            char tbuf[96], mbuf[128];
            if (slot_idx == 0) {
                snprintf(tbuf, sizeof(tbuf), "SLOT 1 [Map 01] [FIXED]");
            } else if (slot_idx == 1) {
                snprintf(tbuf, sizeof(tbuf), "SLOT 2 [Map 02] [FIXED]");
            } else {
                if (has_bond) {
                    snprintf(tbuf, sizeof(tbuf), "SLOT %d [Map %02d]", slot_idx + 1, map_idx + 1);
                } else {
                    snprintf(tbuf, sizeof(tbuf), "SLOT %d [Map %02d (FREE)]", slot_idx + 1, map_idx + 1);
                }
            }

            if (has_bond) {
                snprintf(mbuf, sizeof(mbuf), "PAIRED: %.24s (%02X:%02X:%02X:%02X:%02X:%02X)",
                         dev_name, info->mac[5], info->mac[4], info->mac[3], info->mac[2], info->mac[1], info->mac[0]);
            } else {
                if (is_locked_slot) {
                    snprintf(mbuf, sizeof(mbuf), "NAME: '%.32s' | UNPAIRED / OPEN", dev_name);
                } else {
                    snprintf(mbuf, sizeof(mbuf), "ACTIVE: '%.26s' | READY TO PAIR", dev_name);
                }
            }

            // Text in clear, readable gray
            lcd.sprite.setTextDatum(textdatum_t::top_left);
            lcd.sprite.setFont(&fonts::Font2);
            lcd.sprite.setTextColor(0x888888, 0x181818);
            lcd.sprite.drawString(tbuf, 28, y + 8);

            lcd.sprite.setFont(&fonts::Font0);
            lcd.sprite.setTextColor(0x666666, 0x181818);
            lcd.sprite.drawString(mbuf, 28, y + 36);

            // Action Symbol Box on the Right (muted gray)
            lcd.sprite.fillRoundRect(396, y + 7, 58, 50, 5, 0x141414);
            lcd.sprite.drawRoundRect(396, y + 7, 58, 50, 5, 0x383838);

            lcd.sprite.setTextDatum(textdatum_t::middle_center);
            lcd.sprite.setFont(&fonts::Font4);
            lcd.sprite.setTextColor(0x555555, 0x141414);
            lcd.sprite.drawString(has_bond ? "-" : "+", 425, y + 25);

            lcd.sprite.setFont(&fonts::Font0);
            lcd.sprite.setTextColor(0x555555, 0x141414);
            lcd.sprite.drawString(has_bond ? "DEL" : "PAIR", 425, y + 46);
        };

        draw_gray_slot(68,  0);
        draw_gray_slot(138, 1);
        draw_gray_slot(208, 2);
        draw_gray_slot(278, 3);

        // Delete All & Delete NVS Buttons (muted gray)
        lcd.sprite.fillRoundRect(16, 352, 216, 42, 4, 0x181818);
        lcd.sprite.drawRoundRect(16, 352, 216, 42, 4, 0x383838);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(0x555555, 0x181818);
        lcd.sprite.drawString("DELETE ALL", 124, 373);

        lcd.sprite.fillRoundRect(248, 352, 216, 42, 4, 0x181818);
        lcd.sprite.drawRoundRect(248, 352, 216, 42, 4, 0x383838);
        lcd.sprite.setTextColor(0x555555, 0x181818);
        lcd.sprite.drawString("DELETE NVS", 356, 373);

        // Inactive Info Console Frame (y=404 to y=780, h=376)
        lcd.sprite.fillRoundRect(16, 404, 448, 376, 6, 0x141414);
        lcd.sprite.drawRoundRect(16, 404, 448, 376, 6, 0x383838);

        lcd.sprite.setTextDatum(textdatum_t::top_left);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(0x777777, 0x141414);
        lcd.sprite.drawString("USB MAP ACTIVE - BLUETOOTH INACTIVE", 28, 416);

        char buf[96];
        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextColor(0x888888, 0x141414);
        snprintf(buf, sizeof(buf), "CURRENT MAP:       Map %02d '%s'", act_prof_idx + 1, act_prof.name);
        lcd.sprite.drawString(buf, 28, 442);

        const char *speed_str = (act_prof.usb_speed_mode == 2) ? "HIGH-SPEED (480 Mbps)" : "FULL-SPEED (12 Mbps)";
        snprintf(buf, sizeof(buf), "OUTPUT BUS:        USB %s (VID:0x%04X PID:0x%04X)", speed_str, act_prof.vid, act_prof.pid);
        lcd.sprite.setTextColor(0x777777, 0x141414);
        lcd.sprite.drawString(buf, 28, 462);

        lcd.sprite.setTextColor(0x666666, 0x141414);
        lcd.sprite.drawString("BLUETOOTH RADIO:   MUTED / STANDBY (NO BROADCAST)", 28, 482);

        lcd.sprite.drawFastHLine(24, 508, 432, 0x2A2A2A);

        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(0x888888, 0x141414);
        lcd.sprite.drawString("STATUS & NAVIGATION:", 28, 524);

        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextColor(0x666666, 0x141414);
        lcd.sprite.drawString("* Bluetooth output is inactive because this map uses USB.", 28, 554);
        lcd.sprite.drawString("* All slot pairing and configuration touches are locked.", 28, 578);
        lcd.sprite.drawString("* To configure Bluetooth, switch to a Bluetooth profile first.", 28, 602);

        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(COL_CYBER_ORANGE, 0x141414);
        lcd.sprite.drawString("-> TAP TITLE BAR ABOVE TO OPEN MAP EDITOR", 28, 640);

        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextColor(0x777777, 0x141414);
        lcd.sprite.drawString("-> TAP [<] BACK BUTTON TO RETURN TO MAIN MENU", 28, 672);

        return;
    }

    if (full_redraw) {
        lcd.sprite.fillSprite(COL_BG);
        draw_menu_header("BLUETOOTH GAMEPAD");

        // Delete All & Delete NVS Buttons (y=352, h=42)
        lcd.sprite.fillRoundRect(16, 352, 216, 42, 4, COL_BTN_BG);
        lcd.sprite.drawRoundRect(16, 352, 216, 42, 4, COL_CORAL);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(COL_CORAL, COL_BTN_BG);
        lcd.sprite.drawString("DELETE ALL", 124, 373);

        lcd.sprite.fillRoundRect(248, 352, 216, 42, 4, COL_BTN_BG);
        lcd.sprite.drawRoundRect(248, 352, 216, 42, 4, COL_AMBER);
        lcd.sprite.setTextColor(COL_AMBER, COL_BTN_BG);
        lcd.sprite.drawString("DELETE NVS", 356, 373);

        // Compact C6 Bridge & BLE Status Console Frame (y=404 to y=780, h=376)
        if (s_bt_unpaired_popup_active) {
            lcd.sprite.fillRoundRect(16, 404, 448, 376, 6, COL_PANEL_BG);
            lcd.sprite.drawRoundRect(16, 404, 448, 376, 6, COL_AMBER);

            lcd.sprite.setTextDatum(textdatum_t::top_left);
            lcd.sprite.setFont(&fonts::Font2);
            lcd.sprite.setTextColor(COL_AMBER, COL_PANEL_BG);
            lcd.sprite.drawString("! BLUETOOTH PAIRING REQUIRED !", 28, 416);

            lcd.sprite.drawFastHLine(24, 440, 432, COL_PANEL_BD);

            char buf[96];
            lcd.sprite.setFont(&fonts::Font0);
            const controller_profile_t &act_prof = ProfileMapper::get_active_profile();
            snprintf(buf, sizeof(buf), "ACTIVE MAP:       '%s'", act_prof.name[0] ? act_prof.name : "Profile");
            lcd.sprite.setTextColor(COL_TEXT_LIGHT, COL_PANEL_BG);
            lcd.sprite.drawString(buf, 28, 452);

            snprintf(buf, sizeof(buf), "ASSIGNED SLOT:    SLOT %d (UNPAIRED / OPEN)", active + 1);
            lcd.sprite.setTextColor(COL_CORAL, COL_PANEL_BG);
            lcd.sprite.drawString(buf, 28, 472);

            lcd.sprite.drawFastHLine(24, 498, 432, COL_PANEL_BD);

            lcd.sprite.setTextColor(COL_TEXT_LIGHT, COL_PANEL_BG);
            lcd.sprite.drawString("This map requires an active Bluetooth gamepad link,", 28, 510);
            lcd.sprite.drawString("but no paired host device was found on this slot.", 28, 530);

            lcd.sprite.setTextColor(COL_CYAN, COL_PANEL_BG);
            snprintf(buf, sizeof(buf), "--> Tap the flashing [+] button on SLOT %d above", active + 1);
            lcd.sprite.drawString(buf, 28, 560);
            lcd.sprite.drawString("    to initiate pairing with your PC, console or Quest.", 28, 580);

            lcd.sprite.setTextColor(COL_TEXT_MUTED, COL_PANEL_BG);
            lcd.sprite.drawString("* Once paired, this slot is permanently bound to this map.", 28, 610);
            lcd.sprite.drawString("* You can also tap any already-paired slot above to switch.", 28, 630);

            // Close / Understood Button (x: 28..452, y: 666..710)
            lcd.sprite.fillRoundRect(28, 666, 424, 44, 4, COL_BTN_BG);
            lcd.sprite.drawRoundRect(28, 666, 424, 44, 4, COL_AMBER);
            lcd.sprite.setTextDatum(textdatum_t::middle_center);
            lcd.sprite.setFont(&fonts::Font2);
            lcd.sprite.setTextColor(COL_AMBER, COL_BTN_BG);
            lcd.sprite.drawString("CLOSE / UNDERSTOOD", 240, 688);
        } else {
            lcd.sprite.fillRoundRect(16, 404, 448, 376, 6, COL_PANEL_BG);
            lcd.sprite.drawRoundRect(16, 404, 448, 376, 6, COL_PANEL_BD);

            lcd.sprite.setTextDatum(textdatum_t::top_left);
            lcd.sprite.setFont(&fonts::Font2);
            lcd.sprite.setTextColor(COL_CYAN, COL_PANEL_BG);
            lcd.sprite.drawString("C6 BRIDGE & BLE STATUS CONSOLE", 28, 416);

            char buf[80];
            lcd.sprite.setFont(&fonts::Font0);
            lcd.sprite.setTextColor(COL_TEXT_LIGHT, COL_PANEL_BG);

            snprintf(buf, sizeof(buf), "BRIDGE TRANSPORT: %s (RST GPIO54)", st.transport_name);
            lcd.sprite.drawString(buf, 28, 442);

            snprintf(buf, sizeof(buf), "C6 CO-PROC FW:    %s", st.fw_version);
            lcd.sprite.drawString(buf, 28, 462);

            snprintf(buf, sizeof(buf), "C6 BT/WIFI MAC:   %02X:%02X:%02X:%02X:%02X:%02X",
                     st.mac[0], st.mac[1], st.mac[2], st.mac[3], st.mac[4], st.mac[5]);
            lcd.sprite.drawString(buf, 28, 482);

            lcd.sprite.drawFastHLine(24, 508, 432, COL_PANEL_BD);

            lcd.sprite.setFont(&fonts::Font2);
            lcd.sprite.setTextColor(COL_AMBER, COL_PANEL_BG);
            lcd.sprite.drawString("QUICK HELP:", 28, 520);

            lcd.sprite.setFont(&fonts::Font0);
            lcd.sprite.setTextColor(COL_TEXT_LIGHT, COL_PANEL_BG);
            lcd.sprite.drawString("* Slots 1 & 2: Fixed base templates (Cyber Orange).", 28, 550);
            lcd.sprite.drawString("* Slots 3 & 4: Dynamic slots taking active Map (when free).", 28, 574);
            lcd.sprite.drawString("* Once paired, dynamic slots stay bound to their map.", 28, 598);
            lcd.sprite.drawString("* Tap slot body: Switch to this Bluetooth slot.", 28, 622);
            lcd.sprite.drawString("* Tap [+] to enter pairing mode, [-] to delete bond.", 28, 646);
            lcd.sprite.drawString("* Press [NEW] in Map Editor to clone and customize any profile.", 28, 670);
        }
    }

    // Dynamic slot buttons (Partial: only clear internal text area to avoid wiping screen)
    auto draw_slot_btn = [&](int y, int slot_idx, const ble_slot_state_t *info) {
        bool is_act = (active == slot_idx);
        bool is_pair = (is_act && BleManager::is_pairing());
        int64_t now_ms = esp_timer_get_time() / 1000LL;
        bool blink_phase = ((now_ms / 300) % 2) == 0; // 300ms cycle
        bool has_bond = (info && info->has_bond);
        bool is_unpaired_active = (is_act && !has_bond && !is_pair);
        bool is_locked_slot = (slot_idx == 0 || slot_idx == 1);

        uint32_t bg = is_act ? (is_pair ? (blink_phase ? 0x481212 : COL_PANEL_BG) : COL_PANEL_BG) : COL_BTN_BG;
        uint32_t bd;
        if (is_pair) {
            bd = blink_phase ? COL_CORAL : COL_PANEL_BD;
        } else if (is_act) {
            bd = COL_GREEN;
        } else if (is_locked_slot) {
            bd = COL_CYBER_ORANGE; // Cyber Orange for fixed base slots 1 & 2
        } else {
            bd = COL_PANEL_BD;
        }

        if (full_redraw || is_pair || is_unpaired_active) {
            lcd.sprite.fillRoundRect(16, y, 448, 64, 6, bg);
            lcd.sprite.drawRoundRect(16, y, 448, 64, 6, bd);
            if (is_locked_slot && !is_pair) {
                // Cyber Orange accent border to emphasize fixed slots
                lcd.sprite.drawRoundRect(17, y + 1, 446, 62, 5, is_act ? COL_CYBER_ORANGE : COL_CYBER_ORANGE);
            }
        } else {
            // Partial: only clear the text bounding area inside the button
            lcd.sprite.fillRect(18, y + 2, 376, 60, bg);
            lcd.sprite.drawRoundRect(16, y, 448, 64, 6, bd);
            if (is_locked_slot && !is_pair) {
                lcd.sprite.drawRoundRect(17, y + 1, 446, 62, 5, is_act ? COL_CYBER_ORANGE : COL_CYBER_ORANGE);
            }
        }

        int8_t map_idx = BleManager::get_slot_map(slot_idx);
        const char *dev_name = "profile-error";
        if (map_idx >= 0 && map_idx < ProfileMapper::get_profile_count()) {
            const controller_profile_t &p = ProfileMapper::get_profile_at((uint8_t)map_idx);
            dev_name = p.bt_name[0] ? p.bt_name : (p.name[0] ? p.name : "profile-error");
        }

        char tbuf[96], mbuf[128];
        if (is_pair) {
            snprintf(tbuf, sizeof(tbuf), "SLOT %d [PAIRING ACTIVE: %ds]", slot_idx + 1, BleManager::get_pairing_remaining_s());
            snprintf(mbuf, sizeof(mbuf), "BROADCAST: '%.32s'", dev_name);
        } else {
            if (slot_idx == 0) {
                snprintf(tbuf, sizeof(tbuf), "SLOT 1 %s[Map 01] [FIXED]", is_act ? "[ACTIVE BANK] " : "");
            } else if (slot_idx == 1) {
                snprintf(tbuf, sizeof(tbuf), "SLOT 2 %s[Map 02] [FIXED]", is_act ? "[ACTIVE BANK] " : "");
            } else {
                if (has_bond) {
                    snprintf(tbuf, sizeof(tbuf), "SLOT %d %s[Map %02d]", slot_idx + 1, is_act ? "[ACTIVE BANK] " : "", map_idx + 1);
                } else {
                    snprintf(tbuf, sizeof(tbuf), "SLOT %d %s[Map %02d (FREE)]", slot_idx + 1, is_act ? "[ACTIVE BANK] " : "", map_idx + 1);
                }
            }
            if (has_bond) {
                snprintf(mbuf, sizeof(mbuf), "PAIRED: %.24s (%02X:%02X:%02X:%02X:%02X:%02X)",
                         dev_name, info->mac[5], info->mac[4], info->mac[3], info->mac[2], info->mac[1], info->mac[0]);
            } else {
                if (is_locked_slot) {
                    snprintf(mbuf, sizeof(mbuf), "NAME: '%.32s' | UNPAIRED / OPEN", dev_name);
                } else {
                    snprintf(mbuf, sizeof(mbuf), "ACTIVE: '%.26s' | READY TO PAIR", dev_name);
                }
            }
        }

        uint32_t title_color = is_pair ? (blink_phase ? COL_CORAL : COL_GREEN) :
                               (is_act ? COL_GREEN : (is_locked_slot ? COL_CYBER_ORANGE : COL_CYAN));
        lcd.sprite.setTextDatum(textdatum_t::top_left);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(title_color, bg);
        lcd.sprite.drawString(tbuf, 28, y + 8);

        lcd.sprite.setFont(&fonts::Font0);
        uint32_t sub_color = has_bond ? COL_TEXT_LIGHT : (is_locked_slot ? COL_AMBER : COL_CYAN);
        lcd.sprite.setTextColor(sub_color, bg);
        lcd.sprite.drawString(mbuf, 28, y + 36);

        // Action Symbol Box on the Right (Width 58px, Height 50px)
        uint32_t icon_color;
        if (is_pair) {
            icon_color = blink_phase ? COL_CORAL : COL_TEXT_MUTED;
        } else if (is_unpaired_active) {
            icon_color = blink_phase ? COL_GREEN : 0x183018;
        } else {
            icon_color = has_bond ? COL_CORAL : COL_GREEN;
        }
        lcd.sprite.fillRoundRect(396, y + 7, 58, 50, 5, COL_BTN_BG);
        lcd.sprite.drawRoundRect(396, y + 7, 58, 50, 5, icon_color);

        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font4);
        uint32_t plus_color = (is_unpaired_active && !blink_phase) ? COL_BTN_BG : icon_color;
        lcd.sprite.setTextColor(plus_color, COL_BTN_BG);
        lcd.sprite.drawString(is_pair ? (blink_phase ? "!" : ".") : (has_bond ? "-" : "+"), 425, y + 25);

        lcd.sprite.setFont(&fonts::Font0);
        uint32_t pair_lbl_color = (is_unpaired_active && !blink_phase) ? COL_TEXT_MUTED : icon_color;
        lcd.sprite.setTextColor(pair_lbl_color, COL_BTN_BG);
        lcd.sprite.drawString(is_pair ? "PAIR" : (has_bond ? "DEL" : "PAIR"), 425, y + 46);
    };

    draw_slot_btn(68,  0, BleManager::get_slot_state(0));
    draw_slot_btn(138, 1, BleManager::get_slot_state(1));
    draw_slot_btn(208, 2, BleManager::get_slot_state(2));
    draw_slot_btn(278, 3, BleManager::get_slot_state(3));

    if (!s_bt_unpaired_popup_active) {
        // Dynamic Console Values (Only clear exact text bounds!)
        lcd.sprite.fillRect(28, 510, 420, 40, COL_PANEL_BG);

        char buf[80];
        lcd.sprite.setTextDatum(textdatum_t::top_left);
        lcd.sprite.setFont(&fonts::Font0);

        bool pairing = BleManager::is_pairing();
        uint8_t rem_s = BleManager::get_pairing_remaining_s();
        if (pairing) {
            snprintf(buf, sizeof(buf), "BLE STATE:        PAIRING ACTIVE (%ds REMAINING) -> BANK %d", rem_s, active + 1);
            lcd.sprite.setTextColor(COL_GREEN, COL_PANEL_BG);
        } else {
            snprintf(buf, sizeof(buf), "BLE STATE:        IDLE / STANDBY -> BANK %d ACTIVE", active + 1);
            lcd.sprite.setTextColor(COL_TEXT_MUTED, COL_PANEL_BG);
        }
        lcd.sprite.drawString(buf, 28, 514);

        snprintf(buf, sizeof(buf), "PACKETS SENT:     %lu (THROUGHPUT OK)", (unsigned long)BleManager::get_tx_packet_count());
        lcd.sprite.setTextColor(COL_TEXT_LIGHT, COL_PANEL_BG);
        lcd.sprite.drawString(buf, 28, 534);
    }
}

static void render_menu_foot_pedal(bool full_redraw) {
    bool pairing = PedalManager::is_pairing();
    uint8_t rem_s = PedalManager::get_pairing_remaining_s();
    bool connected = PedalManager::is_connected();
    bool pressed = PedalManager::is_pressed();
    float bat_v = PedalManager::get_battery_voltage();
    int8_t rssi = PedalManager::get_rssi();
    uint32_t last_hb = PedalManager::get_last_heartbeat_ms_ago();
    char peer_mac[32];
    PedalManager::get_peer_mac_str(peer_mac, sizeof(peer_mac));
    const char *map_name = PedalManager::get_remap_target_name();

    if (full_redraw) {
        lcd.sprite.fillSprite(COL_BG);

        // Status Panel Frame (y=76, h=120)
        lcd.sprite.fillRoundRect(16, 76, 448, 120, 6, COL_PANEL_BG);
        lcd.sprite.drawRoundRect(16, 76, 448, 120, 6, COL_PANEL_BD);

        lcd.sprite.setTextDatum(textdatum_t::top_left);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(COL_CYAN, COL_PANEL_BG);
        lcd.sprite.drawString("WIRELESS FOOT PEDAL (PBWZ C&C PROTOCOL)", 28, 88);

        // Control Buttons
        // Unpair Button Frame (x: 248, y: 206, w: 216, h: 52)
        lcd.sprite.fillRoundRect(248, 206, 216, 52, 4, COL_BTN_BG);
        lcd.sprite.drawRoundRect(248, 206, 216, 52, 4, COL_CORAL);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(COL_CORAL, COL_BTN_BG);
        lcd.sprite.drawString("UNPAIR / CLEAR", 356, 232);

        // Diagnostic Frame (y=330 to 780, h=450)
        lcd.sprite.fillRoundRect(16, 330, 448, 450, 6, COL_PANEL_BG);
        lcd.sprite.drawRoundRect(16, 330, 448, 450, 6, COL_PANEL_BD);

        lcd.sprite.setTextDatum(textdatum_t::top_left);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(COL_CYAN, COL_PANEL_BG);
        lcd.sprite.drawString("ESP-NOW PROTOCOL & LINK DIAGNOSTICS", 28, 342);

        char buf[80];
        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextColor(COL_TEXT_LIGHT, COL_PANEL_BG);

        snprintf(buf, sizeof(buf), "TRANSPORT: ESP-NOW 2.4GHz DIRECT (PBWZ PROTOCOL)");
        lcd.sprite.drawString(buf, 28, 368);

        snprintf(buf, sizeof(buf), "MAGIC:     'PB' (0x4250) | RATE: EVENT IMMEDIATE / 1s HB");
        lcd.sprite.drawString(buf, 28, 388);

        snprintf(buf, sizeof(buf), "WEAR MON:  NVS PERSISTENT EVERY 100 CLICKS (MAX >10M)");
        lcd.sprite.drawString(buf, 28, 408);

        lcd.sprite.drawFastHLine(24, 430, 432, COL_PANEL_BD);
        lcd.sprite.drawFastHLine(24, 486, 432, COL_PANEL_BD);

        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(COL_AMBER, COL_PANEL_BG);
        lcd.sprite.drawString("REALTIME ESP-NOW EVENT LOGS:", 28, 496);
    }

    // Dynamic Header Title Bar (y: 0 to 56)
    // When pedal is pressed: Header title glows in high-contrast AMBER/GOLD!
    uint32_t head_bg = pressed ? COL_AMBER : COL_HEADER_BG;
    uint32_t head_fg = pressed ? 0x000000 : COL_CYAN;
    lcd.sprite.fillRect(0, 0, 480, 56, head_bg);
    lcd.sprite.drawFastHLine(0, 56, 480, COL_PANEL_BD);
    // Back button
    lcd.sprite.fillRoundRect(8, 6, 50, 44, 4, pressed ? 0x443300 : COL_BTN_BG);
    lcd.sprite.drawRoundRect(8, 6, 50, 44, 4, head_fg);
    lcd.sprite.setTextColor(head_fg, pressed ? 0x443300 : COL_BTN_BG);
    lcd.sprite.setTextDatum(textdatum_t::middle_center);
    lcd.sprite.setFont(&fonts::Font4);
    lcd.sprite.drawString("<", 33, 28);
    // Header Title
    lcd.sprite.setTextColor(head_fg, head_bg);
    lcd.sprite.drawString(pressed ? "FOOT PEDAL  [ PRESSED / ENGAGED ]" : "FOOT PEDAL (ESP-NOW C&C)", 240, 28);

    // Dynamic Status Panel text (y: 114 to 188)
    lcd.sprite.fillRect(26, 114, 428, 78, COL_PANEL_BG);
    char sbuf[80];
    lcd.sprite.setTextDatum(textdatum_t::top_left);
    lcd.sprite.setFont(&fonts::Font0);

    if (pairing) {
        snprintf(sbuf, sizeof(sbuf), "LINK: PAIRING SCAN ACTIVE (%ds REMAINING)", rem_s);
        lcd.sprite.setTextColor(COL_AMBER, COL_PANEL_BG);
    } else if (connected) {
        snprintf(sbuf, sizeof(sbuf), "LINK: CONNECTED & SYNCHRONIZED (HEARTBEAT OK)");
        lcd.sprite.setTextColor(COL_GREEN, COL_PANEL_BG);
    } else if (last_hb > 0 && last_hb < 10000) {
        snprintf(sbuf, sizeof(sbuf), "LINK: UNPAIRED TRAFFIC ACTIVE (TAP PAIR TO BIND)");
        lcd.sprite.setTextColor(COL_AMBER, COL_PANEL_BG);
    } else {
        snprintf(sbuf, sizeof(sbuf), "LINK: STANDBY / DISCONNECTED");
        lcd.sprite.setTextColor(COL_TEXT_MUTED, COL_PANEL_BG);
    }
    lcd.sprite.drawString(sbuf, 28, 116);

    snprintf(sbuf, sizeof(sbuf), "PEER MAC: %s", peer_mac);
    lcd.sprite.setTextColor(COL_TEXT_LIGHT, COL_PANEL_BG);
    lcd.sprite.drawString(sbuf, 28, 134);

    if (connected || (last_hb > 0 && last_hb < 10000)) {
        snprintf(sbuf, sizeof(sbuf), "BATTERY:  %.2f V | RSSI: %d dBm | HB: %lu ms ago", bat_v, rssi, (unsigned long)last_hb);
    } else {
        snprintf(sbuf, sizeof(sbuf), "BATTERY:  -- V | RSSI: -- dBm | HB: NONE");
    }
    lcd.sprite.setTextColor(COL_TEXT_LIGHT, COL_PANEL_BG);
    lcd.sprite.drawString(sbuf, 28, 152);

    if (connected || (last_hb > 0 && last_hb < 10000)) {
        snprintf(sbuf, sizeof(sbuf), "WEAR: %lu CLICKS | FW: v%u | LOSS: %.1f%%",
                 (unsigned long)PedalManager::get_click_counter(),
                 PedalManager::get_firmware_version(),
                 PedalManager::get_packet_loss_percent());
    } else {
        snprintf(sbuf, sizeof(sbuf), "WEAR: %lu CLICKS | FW: -- | LOSS: --",
                 (unsigned long)PedalManager::get_click_counter());
    }
    lcd.sprite.setTextColor(COL_AMBER, COL_PANEL_BG);
    lcd.sprite.drawString(sbuf, 28, 170);

    // Dynamic Pairing Button (x: 16, y: 206, w: 216, h: 52)
    uint32_t pair_bg = pairing ? 0x331010 : COL_BTN_BG;
    uint32_t pair_bd = pairing ? COL_CORAL : COL_GREEN;
    uint32_t pair_tx = pairing ? COL_CORAL : COL_GREEN;
    lcd.sprite.fillRoundRect(16, 206, 216, 52, 4, pair_bg);
    lcd.sprite.drawRoundRect(16, 206, 216, 52, 4, pair_bd);
    lcd.sprite.setTextDatum(textdatum_t::middle_center);
    lcd.sprite.setFont(&fonts::Font2);
    lcd.sprite.setTextColor(pair_tx, pair_bg);
    if (pairing) {
        char pbuf[32];
        snprintf(pbuf, sizeof(pbuf), "CANCEL (%ds)", rem_s);
        lcd.sprite.drawString(pbuf, 124, 232);
    } else {
        lcd.sprite.drawString("PAIR PEDAL (30s)", 124, 232);
    }

    // Dynamic Mapping Button (x: 16, y: 268, w: 448, h: 52)
    lcd.sprite.fillRoundRect(16, 268, 448, 52, 4, COL_BTN_BG);
    lcd.sprite.drawRoundRect(16, 268, 448, 52, 4, COL_CYAN);
    char mbuf[64];
    snprintf(mbuf, sizeof(mbuf), "PEDAL ROUTING: [ %s ]", map_name);
    lcd.sprite.setTextColor(COL_CYAN, COL_BTN_BG);
    lcd.sprite.drawString(mbuf, 240, 294);

    // Dynamic Live Pedal Input Pill (y: 440, h: 36)
    if (pressed) {
        lcd.sprite.fillRoundRect(28, 440, 424, 36, 4, COL_GREEN_BG);
        lcd.sprite.drawRoundRect(28, 440, 424, 36, 4, COL_GREEN);
        lcd.sprite.setTextColor(COL_GREEN, COL_GREEN_BG);
        lcd.sprite.drawString("PEDAL STATUS: PRESSED / ENGAGED", 240, 458);
    } else {
        lcd.sprite.fillRoundRect(28, 440, 424, 36, 4, COL_BTN_BG);
        lcd.sprite.drawRoundRect(28, 440, 424, 36, 4, COL_PANEL_BD);
        lcd.sprite.setTextColor(COL_TEXT_MUTED, COL_BTN_BG);
        lcd.sprite.drawString("PEDAL STATUS: RELEASED / IDLE", 240, 458);
    }

    // Dynamic Logs (y: 520 to 768)
    lcd.sprite.fillRect(26, 520, 428, 248, COL_PANEL_BG);
    static char s_pedal_logs[14][80];
    int log_cnt = PedalManager::get_debug_logs(s_pedal_logs, 12);
    int log_y = 522;
    lcd.sprite.setTextDatum(textdatum_t::top_left);
    lcd.sprite.setFont(&fonts::Font0);
    lcd.sprite.setTextColor(COL_CYAN, COL_PANEL_BG);
    for (int i = 0; i < log_cnt; i++) {
        lcd.sprite.drawString(s_pedal_logs[i], 28, log_y);
        log_y += 20;
    }
}

static void render_menu_wifi(bool full_redraw) {
    bool en = WifiManager::is_enabled();
    bool scanning = WifiManager::is_scanning();
    IWirelessBridge *bridge = WirelessBridgeManager::get_active_bridge();
    bridge_status_t dummy_st = {};
    const bridge_status_t &st = bridge ? bridge->get_status() : dummy_st;

    if (full_redraw) {
        lcd.sprite.fillSprite(COL_BG);
        draw_menu_header("WIFI & NETWORK");

        // Diagnostic & Transport Console Frame (y=384 to y=780, h=396)
        lcd.sprite.fillRoundRect(16, 384, 448, 396, 6, COL_PANEL_BG);
        lcd.sprite.drawRoundRect(16, 384, 448, 396, 6, COL_PANEL_BD);

        lcd.sprite.setTextDatum(textdatum_t::top_left);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(COL_CYAN, COL_PANEL_BG);
        lcd.sprite.drawString("C6 SDIO TRANSPORT & WIFI DIAGNOSTICS", 28, 396);

        char buf[80];
        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextColor(COL_TEXT_LIGHT, COL_PANEL_BG);

        snprintf(buf, sizeof(buf), "SDIO LINK:     ACTIVE (4-BIT @ 40MHz, HOST SLOT 1)");
        lcd.sprite.drawString(buf, 28, 424);

        snprintf(buf, sizeof(buf), "C6 CO-PROC FW: %s", st.fw_version);
        lcd.sprite.drawString(buf, 28, 444);

        snprintf(buf, sizeof(buf), "MAC ADDR:      %02X:%02X:%02X:%02X:%02X:%02X (STA)",
                 st.mac[0], st.mac[1], st.mac[2], st.mac[3], st.mac[4], st.mac[5]);
        lcd.sprite.drawString(buf, 28, 464);

        snprintf(buf, sizeof(buf), "IP ADDRESS:    0.0.0.0 (NOT ASSOCIATED)");
        lcd.sprite.drawString(buf, 28, 504);

        lcd.sprite.drawFastHLine(24, 524, 432, COL_PANEL_BD);

        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(COL_AMBER, COL_PANEL_BG);
        lcd.sprite.drawString("C6 TRANSPORT BUS LOGS:", 28, 534);
    }

    // Dynamic Top Controls:
    // 1. Wi-Fi Power Toggle Button (y=76, h=52)
    uint32_t btn_bg = en ? 0x0A3320 : COL_BTN_BG;
    uint32_t btn_bd = en ? COL_GREEN : COL_PANEL_BD;
    lcd.sprite.fillRoundRect(16, 76, 448, 52, 6, btn_bg);
    lcd.sprite.drawRoundRect(16, 76, 448, 52, 6, btn_bd);
    lcd.sprite.setTextDatum(textdatum_t::middle_center);
    lcd.sprite.setFont(&fonts::Font2);
    lcd.sprite.setTextColor(en ? COL_GREEN : COL_TEXT_MUTED, btn_bg);
    lcd.sprite.drawString(en ? "WIFI RADIO: [ ENABLED / ACTIVE ]" : "WIFI RADIO: [ DISABLED / TAP TO ACTIVATE ]", 240, 102);

    // 2. Scan Button (y=136, h=46)
    lcd.sprite.fillRoundRect(16, 136, 448, 46, 6, COL_BTN_BG);
    lcd.sprite.drawRoundRect(16, 136, 448, 46, 6, scanning ? COL_AMBER : (en ? COL_CYAN : COL_PANEL_BD));
    lcd.sprite.setTextColor(scanning ? COL_AMBER : (en ? COL_CYAN : COL_TEXT_MUTED), COL_BTN_BG);
    lcd.sprite.drawString(scanning ? "SCANNING 2.4 GHz CHANNELS..." : "[ SCAN AVAILABLE NETWORKS ]", 240, 159);

    // 3. SSID Selector / Dropdown Header (y=190, h=48)
    int ap_count = WifiManager::get_ap_count();
    int sel_idx = WifiManager::get_selected_ap_idx();
    const wifi_scan_item_t *sel_ap = (sel_idx >= 0) ? WifiManager::get_ap(sel_idx) : nullptr;

    lcd.sprite.fillRoundRect(16, 190, 448, 48, 6, COL_BTN_BG);
    lcd.sprite.drawRoundRect(16, 190, 448, 48, 6, COL_PANEL_BD);

    char drop_buf[80];
    if (ap_count == 0) {
        snprintf(drop_buf, sizeof(drop_buf), "-- NO ACCESS POINTS SCANNED --");
    } else if (sel_ap) {
        snprintf(drop_buf, sizeof(drop_buf), "%s (%d dBm)  [TAP TO CHOOSE]", sel_ap->ssid, sel_ap->rssi);
    } else {
        snprintf(drop_buf, sizeof(drop_buf), "SELECT AP (%d FOUND)  v", ap_count);
    }

    lcd.sprite.setTextDatum(textdatum_t::middle_left);
    lcd.sprite.setFont(&fonts::Font2);
    lcd.sprite.setTextColor(ap_count > 0 ? COL_CYAN : COL_TEXT_MUTED, COL_BTN_BG);
    lcd.sprite.drawString(drop_buf, 32, 214);

    lcd.sprite.setTextDatum(textdatum_t::middle_right);
    lcd.sprite.drawString(WifiManager::is_dropdown_open() ? "^" : "v", 440, 214);

    // Dropdown list items or clear dropdown area
    if (WifiManager::is_dropdown_open() && ap_count > 0) {
        int dy = 242;
        int max_show = (ap_count > 4) ? 4 : ap_count;
        for (int i = 0; i < max_show; i++) {
            const wifi_scan_item_t *ap = WifiManager::get_ap(i);
            if (!ap) continue;
            bool is_sel = (i == sel_idx);
            uint32_t row_bg = is_sel ? COL_PANEL_BG : 0x141B26;
            lcd.sprite.fillRoundRect(24, dy, 432, 30, 4, row_bg);
            lcd.sprite.drawRoundRect(24, dy, 432, 30, 4, is_sel ? COL_GREEN : COL_PANEL_BD);

            char row_buf[64];
            snprintf(row_buf, sizeof(row_buf), "%s (%d dBm) %s", ap->ssid, ap->rssi, (ap->authmode == 0) ? "[OPEN]" : "[SECURE]");
            lcd.sprite.setTextDatum(textdatum_t::middle_left);
            lcd.sprite.setFont(&fonts::Font0);
            lcd.sprite.setTextColor(is_sel ? COL_GREEN : COL_TEXT_LIGHT, row_bg);
            lcd.sprite.drawString(row_buf, 36, dy + 15);
            dy += 34;
        }
    } else {
        // Dropdown closed: clear the space between y=240 and y=380 without touching borders
        lcd.sprite.fillRect(16, 240, 448, 140, COL_BG);
    }

    // Dynamic Wi-Fi state text line in Console
    lcd.sprite.fillRect(28, 484, 420, 18, COL_PANEL_BG);
    char buf[80];
    snprintf(buf, sizeof(buf), "WIFI STATE:    %s", en ? (scanning ? "SCANNING 2.4GHz CHANNELS..." : "READY / IDLE") : "DISABLED");
    lcd.sprite.setTextDatum(textdatum_t::top_left);
    lcd.sprite.setFont(&fonts::Font0);
    lcd.sprite.setTextColor(COL_TEXT_LIGHT, COL_PANEL_BG);
    lcd.sprite.drawString(buf, 28, 484);

    // Dynamic logs area (y=558 to y=770)
    lcd.sprite.fillRect(26, 558, 428, 214, COL_PANEL_BG);
    static char s_wifi_logs[14][80];
    int log_cnt = bridge ? bridge->get_debug_logs(s_wifi_logs, 10) : 0;
    int log_y = 560;
    lcd.sprite.setTextColor(COL_GREEN, COL_PANEL_BG);
    for (int i = 0; i < log_cnt; i++) {
        lcd.sprite.drawString(s_wifi_logs[i], 28, log_y);
        log_y += 20;
    }
}

static void render_menu_deep_sleep_info(void) {
    lcd.sprite.setTextSize(1);
    lcd.sprite.fillSprite(COL_BG);
    draw_menu_header("DEEP SLEEP");

    // 1. Status / Countdown Alert Banner
    if (s_deep_sleep_countdown_active) {
        int sec = UIManager::get_deep_sleep_countdown_sec();
        lcd.sprite.fillRoundRect(16, 68, 448, 70, 6, COL_PANEL_BG);
        lcd.sprite.drawRoundRect(16, 68, 448, 70, 6, COL_CORAL);

        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(COL_CORAL, COL_PANEL_BG);
        char cbuf[64];
        snprintf(cbuf, sizeof(cbuf), "DEEP SLEEP IN %d SECONDS", sec);
        lcd.sprite.drawString(cbuf, 240, 92);

        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextSize(2);
        lcd.sprite.setTextColor(COL_TEXT_MUTED, COL_PANEL_BG);
        lcd.sprite.drawString("Touch screen or press any key to cancel", 240, 120);
    } else {
        lcd.sprite.fillRoundRect(16, 68, 448, 70, 6, COL_PANEL_BG);
        lcd.sprite.drawRoundRect(16, 68, 448, 70, 6, COL_CYAN);

        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(COL_CYAN, COL_PANEL_BG);
        lcd.sprite.drawString("AUTOMATIC POWER SAVING", 240, 92);

        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextSize(2);
        lcd.sprite.setTextColor(COL_TEXT_MUTED, COL_PANEL_BG);
        lcd.sprite.drawString("Deep Sleep starts automatically on timeout", 240, 120);
    }

    // 2. Wake-up Instructions Card (English translation of user's requirements)
    lcd.sprite.fillRoundRect(16, 148, 448, 220, 6, COL_PANEL_BG);
    lcd.sprite.drawRoundRect(16, 148, 448, 220, 6, COL_PANEL_BD);

    lcd.sprite.setTextDatum(textdatum_t::top_left);
    lcd.sprite.setFont(&fonts::Font2);
    lcd.sprite.setTextColor(COL_AMBER, COL_PANEL_BG);
    lcd.sprite.drawString("TO REACTIVATE THE DEVICE (3 OPTIONS):", 28, 160);

    // Option 1
    lcd.sprite.fillRoundRect(28, 192, 22, 22, 3, COL_CYAN);
    lcd.sprite.setTextDatum(textdatum_t::middle_center);
    lcd.sprite.setTextColor(COL_BLACK, COL_CYAN);
    lcd.sprite.setFont(&fonts::Font0);
    lcd.sprite.setTextSize(2);
    lcd.sprite.drawString("1", 39, 203);

    lcd.sprite.setTextDatum(textdatum_t::top_left);
    lcd.sprite.setFont(&fonts::Font2);
    lcd.sprite.setTextColor(COL_TEXT_LIGHT, COL_PANEL_BG);
    lcd.sprite.drawString("Front-Left Button", 58, 190);
    lcd.sprite.setFont(&fonts::Font0);
    lcd.sprite.setTextSize(2);
    lcd.sprite.setTextColor(COL_TEXT_MUTED, COL_PANEL_BG);
    lcd.sprite.drawString("Press the Front-Left button (GPIO 35)", 58, 214);

    // Option 2
    lcd.sprite.fillRoundRect(28, 246, 22, 22, 3, COL_CYAN);
    lcd.sprite.setTextDatum(textdatum_t::middle_center);
    lcd.sprite.setTextColor(COL_BLACK, COL_CYAN);
    lcd.sprite.setFont(&fonts::Font0);
    lcd.sprite.setTextSize(2);
    lcd.sprite.drawString("2", 39, 257);

    lcd.sprite.setTextDatum(textdatum_t::top_left);
    lcd.sprite.setFont(&fonts::Font2);
    lcd.sprite.setTextColor(COL_TEXT_LIGHT, COL_PANEL_BG);
    lcd.sprite.drawString("Side Reset Button", 58, 244);
    lcd.sprite.setFont(&fonts::Font0);
    lcd.sprite.setTextSize(2);
    lcd.sprite.setTextColor(COL_TEXT_MUTED, COL_PANEL_BG);
    lcd.sprite.drawString("Press the hardware Reset button on device side", 58, 268);

    // Option 3
    lcd.sprite.fillRoundRect(28, 300, 22, 22, 3, COL_CYAN);
    lcd.sprite.setTextDatum(textdatum_t::middle_center);
    lcd.sprite.setTextColor(COL_BLACK, COL_CYAN);
    lcd.sprite.setFont(&fonts::Font0);
    lcd.sprite.setTextSize(2);
    lcd.sprite.drawString("3", 39, 311);

    lcd.sprite.setTextDatum(textdatum_t::top_left);
    lcd.sprite.setFont(&fonts::Font2);
    lcd.sprite.setTextColor(COL_TEXT_LIGHT, COL_PANEL_BG);
    lcd.sprite.drawString("Power Switch", 58, 298);
    lcd.sprite.setFont(&fonts::Font0);
    lcd.sprite.setTextSize(2);
    lcd.sprite.setTextColor(COL_TEXT_MUTED, COL_PANEL_BG);
    lcd.sprite.drawString("Turn on via the top-right Power switch", 58, 322);

    // 3. User Graphics Placeholder Panel (y = 380..760, h = 380)
    // Automatically renders user's custom Photoshop guide if placed in LittleFS
    bool image_loaded = false;
    FILE *gf = fopen("/littlefs/graphics/deepsleep_guide.jpg", "rb");
    if (!gf) {
        gf = fopen("/littlefs/deepsleep_guide.jpg", "rb");
        if (gf) {
            fclose(gf);
            image_loaded = lcd.sprite.drawJpgFile("/littlefs/deepsleep_guide.jpg", 16, 380);
        }
    } else {
        fclose(gf);
        image_loaded = lcd.sprite.drawJpgFile("/littlefs/graphics/deepsleep_guide.jpg", 16, 380);
    }

    if (!image_loaded) {
        lcd.sprite.fillRoundRect(16, 380, 448, 380, 6, COL_PANEL_BG);
        lcd.sprite.drawRoundRect(16, 380, 448, 380, 6, COL_PANEL_BD);

        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(COL_CYAN, COL_PANEL_BG);
        lcd.sprite.drawString("[ WAKEUP DIAGRAM PLACEHOLDER ]", 240, 540);

        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextSize(2);
        lcd.sprite.setTextColor(COL_TEXT_MUTED, COL_PANEL_BG);
        lcd.sprite.drawString("Custom graphic will be displayed here:", 240, 575);
        lcd.sprite.setTextColor(COL_AMBER, COL_PANEL_BG);
        lcd.sprite.drawString("/littlefs/graphics/deepsleep_guide.jpg", 240, 605);
    }
    lcd.sprite.setFont(&fonts::Font0);
    lcd.sprite.setTextSize(1);
}

// ----------------------------------------------------------------------------
// FULL 100% ORIGINAL HARDWARE DIAGNOSTICS FAST-DRAW RENDERER
// ----------------------------------------------------------------------------
static void render_diagnostics_frame(void) {
    uint8_t current_levels[12];
    for (int i = 0; i < 12; i++) {
        gpio_num_t pin = g_header_pins[i].pin;
        if (pin == g_active_rgb_pin) {
            current_levels[i] = 1;
            continue;
        }

        uint8_t lvl = (uint8_t)gpio_get_level(pin);
        current_levels[i] = lvl;

        // Button press edge detection (1 -> 0)
        if (s_prev_header_levels[i] == 1 && lvl == 0) {
            if (g_header_pins[i].is_dec) {
                g_test_blink_led = (g_test_blink_led <= 1) ? g_led_count : (g_test_blink_led - 1);
            } else {
                g_test_blink_led = (g_test_blink_led >= g_led_count) ? 1 : (g_test_blink_led + 1);
            }
        }
        s_prev_header_levels[i] = lvl;
    }

    // 60 Hz Fast differential updates without clearing screen: ZERO FLICKERING!
    update_and_render_gyro_canvas();
    update_gpio_indicators_only(current_levels);
    update_pane2_values(false);
    update_i2c_terminal(false);
    update_footer_speaker_button(false);
    update_footer_volume_ui(false);
    lcd.pushCache();
}

static void render_menu_debug(bool full_redraw) {
    lcd.sprite.setTextSize(1);
    c6_flasher_status_t fl_st;
    c6_flasher_get_status(&fl_st);

    if (full_redraw) {
        lcd.sprite.fillSprite(COL_BG);
        draw_menu_header("DEBUG & SYSTEM");

        // Row 1: Debug UART Level Stepper & Visual Segment Bar (y: 72, h: 50)
        // Left Stepper Button [-]
        lcd.sprite.fillRoundRect(16, 72, 50, 50, 4, COL_BTN_BG);
        lcd.sprite.drawRoundRect(16, 72, 50, 50, 4, COL_CYAN);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font4);
        lcd.sprite.setTextColor(COL_CYAN, COL_BTN_BG);
        lcd.sprite.drawString("<", 41, 97);

        // Center Box
        lcd.sprite.fillRoundRect(74, 72, 332, 50, 4, COL_PANEL_BG);
        lcd.sprite.drawRoundRect(74, 72, 332, 50, 4, COL_PANEL_BD);

        // Label
        char dbg_buf[48];
        snprintf(dbg_buf, sizeof(dbg_buf), "DEBUG UART LEVEL: %d/10", (int)g_cfg.debug_uart_level);
        lcd.sprite.setTextDatum(textdatum_t::top_center);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor((g_cfg.debug_uart_level >= 5) ? COL_AMBER : COL_TEXT_LIGHT, COL_PANEL_BG);
        lcd.sprite.drawString(dbg_buf, 240, 75);

        // 10-Segment Progress Gauge
        for (int i = 0; i < 10; i++) {
            int sx = 84 + i * 31;
            bool active = (i < g_cfg.debug_uart_level);
            uint32_t seg_color = active ? ((g_cfg.debug_uart_level >= 5) ? COL_CYAN : COL_GREEN) : COL_BTN_BG;
            uint32_t seg_border = active ? seg_color : COL_PANEL_BD;
            lcd.sprite.fillRoundRect(sx, 98, 26, 18, 2, seg_color);
            lcd.sprite.drawRoundRect(sx, 98, 26, 18, 2, seg_border);
        }

        // Right Stepper Button [+]
        lcd.sprite.fillRoundRect(414, 72, 50, 50, 4, COL_BTN_BG);
        lcd.sprite.drawRoundRect(414, 72, 50, 50, 4, COL_CYAN);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font4);
        lcd.sprite.setTextColor(COL_CYAN, COL_BTN_BG);
        lcd.sprite.drawString(">", 439, 97);

        // Level Hint
        lcd.sprite.setTextDatum(textdatum_t::top_center);
        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextColor(COL_TEXT_MUTED, COL_BG);
        lcd.sprite.drawString("LEVEL 5+: VERBOSE BT/C6 HCI LOGS | AUTO-SAVE 3s", 240, 126);

        // Row 2: Button to Menu 10 (Hardware Diagnostics, y: 136, h: 40)
        lcd.sprite.fillRoundRect(16, 136, 448, 40, 4, COL_BTN_BG);
        lcd.sprite.drawRoundRect(16, 136, 448, 40, 4, COL_CYAN);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(COL_CYAN, COL_BTN_BG);
        lcd.sprite.drawString("OPEN HARDWARE DIAGNOSTICS (MENU 10) >", 240, 156);

        // Row 3: Co-Processor & System Information Panel (compacted, y: 184, h: 200)
        lcd.sprite.fillRoundRect(16, 184, 448, 200, 6, COL_PANEL_BG);
        lcd.sprite.drawRoundRect(16, 184, 448, 200, 6, COL_PANEL_BD);
        lcd.sprite.setTextDatum(textdatum_t::top_left);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(COL_CYAN, COL_PANEL_BG);
        lcd.sprite.drawString("SYSTEM & CO-PROCESSOR ARCHITECTURE:", 28, 192);

        IWirelessBridge *bridge = WirelessBridgeManager::get_active_bridge();
        const bridge_status_t &bst = bridge->get_status();

        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextColor(COL_TEXT_LIGHT, COL_PANEL_BG);
        char s_info[80];

        snprintf(s_info, sizeof(s_info), "- HOST MCU     : ESP32-P4 RISC-V Dual-Core @ 400 MHz");
        lcd.sprite.drawString(s_info, 28, 212);
        snprintf(s_info, sizeof(s_info), "- CO-PROCESSOR : ESP32-C6 via SDIO 4-Bit @ 40 MHz");
        lcd.sprite.drawString(s_info, 28, 228);
        snprintf(s_info, sizeof(s_info), "- C6 SDIO PINS : CLK=18, CMD=19, D0-3=14..17, RST=54");
        lcd.sprite.drawString(s_info, 28, 244);
        snprintf(s_info, sizeof(s_info), "- C6 FW        : %s", bst.fw_version);
        lcd.sprite.drawString(s_info, 28, 260);
        snprintf(s_info, sizeof(s_info), "- TARGET FW    : ESP-Hosted v2.12.9 (Network Adapter)");
        lcd.sprite.drawString(s_info, 28, 276);
        snprintf(s_info, sizeof(s_info), "- FW BUILD NUM : #%d (v%s)", FIRMWARE_BUILD_NUM, FIRMWARE_VERSION_STR);
        lcd.sprite.drawString(s_info, 28, 292);
        snprintf(s_info, sizeof(s_info), "- STORAGE      : 9MB LittleFS (/littlefs)");
        lcd.sprite.drawString(s_info, 28, 308);
        snprintf(s_info, sizeof(s_info), "- JP1 JUMPERS  : P4(30)->C6_RX | P4(31)->C6_TX");
        lcd.sprite.drawString(s_info, 28, 324);
        snprintf(s_info, sizeof(s_info), "- JP1 CONTROL  : P4(33)->C6_IO9 | P4(28)->C6_CHIP_PU");
        lcd.sprite.drawString(s_info, 28, 340);
        snprintf(s_info, sizeof(s_info), "- BLE ADV NAME : '%s'", BleManager::get_device_name());
        lcd.sprite.drawString(s_info, 28, 356);

        // Row 4: Single-Row Runtime Debug Sprite Toggle Minipanel (y: 392, h: 42)
        lcd.sprite.fillRoundRect(16, 392, 448, 42, 6, COL_PANEL_BG);
        lcd.sprite.drawRoundRect(16, 392, 448, 42, 6, COL_PANEL_BD);

        lcd.sprite.setTextDatum(textdatum_t::middle_left);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(COL_CYAN, COL_PANEL_BG);
        lcd.sprite.drawString("DEBUG OVERLAY SPRITE", 28, 413);

        if (s_dbg_sprite_runtime) {
            lcd.sprite.fillRoundRect(310, 397, 144, 32, 4, COL_GREEN_BG);
            lcd.sprite.drawRoundRect(310, 397, 144, 32, 4, COL_GREEN);
            lcd.sprite.setTextDatum(textdatum_t::middle_center);
            lcd.sprite.setFont(&fonts::Font2);
            lcd.sprite.setTextColor(COL_GREEN, COL_GREEN_BG);
            lcd.sprite.drawString("[ ACTIVE: ON ]", 382, 413);
        } else {
            lcd.sprite.fillRoundRect(310, 397, 144, 32, 4, COL_BTN_BG);
            lcd.sprite.drawRoundRect(310, 397, 144, 32, 4, COL_PANEL_BD);
            lcd.sprite.setTextDatum(textdatum_t::middle_center);
            lcd.sprite.setFont(&fonts::Font2);
            lcd.sprite.setTextColor(COL_TEXT_MUTED, COL_BTN_BG);
            lcd.sprite.drawString("[ HIDDEN: OFF ]", 382, 413);
        }
    }

    // Row 5: ESP32-C6 Autonomous Flasher Panel (compacted, y: 442..718, h: 276)
    uint32_t card_bd = (fl_st.state == C6_FLASH_STATE_RUNNING) ? COL_AMBER :
                       (fl_st.state == C6_FLASH_STATE_SUCCESS) ? COL_GREEN :
                       (fl_st.state == C6_FLASH_STATE_FAILED)  ? COL_CORAL : COL_PANEL_BD;

    lcd.sprite.fillRoundRect(16, 442, 448, 276, 6, COL_PANEL_BG);
    lcd.sprite.drawRoundRect(16, 442, 448, 276, 6, card_bd);

    lcd.sprite.setTextDatum(textdatum_t::top_left);
    lcd.sprite.setFont(&fonts::Font2);
    lcd.sprite.setTextColor((fl_st.state == C6_FLASH_STATE_RUNNING) ? COL_AMBER :
                            (fl_st.state == C6_FLASH_STATE_SUCCESS) ? COL_GREEN :
                            (fl_st.state == C6_FLASH_STATE_FAILED)  ? COL_CORAL : COL_CYAN, COL_PANEL_BG);
    lcd.sprite.drawString("C6 CO-PROCESSOR AUTONOMOUS FLASHER", 28, 452);

    lcd.sprite.setFont(&fonts::Font0);
    lcd.sprite.setTextColor(COL_TEXT_MUTED, COL_PANEL_BG);
    lcd.sprite.drawString("DIRECT P4 UART1 -> C6 ROM BOOTLOADER @ 460.8 KBPS", 28, 470);

    if (fl_st.state == C6_FLASH_STATE_IDLE) {
        // Wiring guide & instructions (y: 484, h: 92)
        lcd.sprite.fillRoundRect(24, 484, 432, 92, 4, 0x141B26);
        lcd.sprite.drawRoundRect(24, 484, 432, 92, 4, COL_PANEL_BD);

        lcd.sprite.setTextDatum(textdatum_t::top_left);
        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextColor(COL_CYAN, 0x141B26);
        lcd.sprite.drawString("REQUIRED JP1 JUMPER CONNECTIONS:", 34, 488);

        lcd.sprite.setTextColor(COL_TEXT_LIGHT, 0x141B26);
        lcd.sprite.drawString("1. GPIO 30 (TX)   -->  C6 U0RXD", 34, 502);
        lcd.sprite.drawString("2. GPIO 31 (RX)   -->  C6 U0TXD", 34, 516);
        lcd.sprite.drawString("3. GPIO 33 (BOOT) -->  C6 IO9", 34, 530);
        lcd.sprite.drawString("4. GPIO 28 (RST)  -->  C6 CHIP_PU", 34, 544);
        lcd.sprite.setTextColor(COL_TEXT_MUTED, 0x141B26);
        lcd.sprite.drawString("* Dedicated Reset pin 28 resets C6 while P4 stays online.", 34, 558);

        // Flash Button (y: 582, h: 42)
        lcd.sprite.fillRoundRect(24, 582, 432, 42, 6, COL_BTN_BG);
        lcd.sprite.drawRoundRect(24, 582, 432, 42, 6, COL_CYAN);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(COL_CYAN, COL_BTN_BG);
        lcd.sprite.drawString("[ FLASH ESP32-C6 (v2.12.9) ]", 240, 603);

        lcd.sprite.setTextDatum(textdatum_t::top_center);
        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextColor(COL_TEXT_MUTED, COL_PANEL_BG);
        lcd.sprite.drawString("Source: /littlefs/firmware/network_adapter_esp32c6_V2.12.9.bin", 240, 632);
        lcd.sprite.drawString("Auto-detects partition layout & performs hardware MD5 verify.", 240, 648);
        lcd.sprite.drawString("LED strip stays on GPIO 29 | Zero host interruption", 240, 664);

    } else if (fl_st.state == C6_FLASH_STATE_RUNNING) {
        // Status message
        lcd.sprite.setTextDatum(textdatum_t::top_center);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(COL_AMBER, COL_PANEL_BG);
        lcd.sprite.drawString(fl_st.status_msg, 240, 494);

        // Progress bar container (y: 526, h: 36)
        lcd.sprite.fillRoundRect(24, 526, 432, 36, 4, COL_BTN_BG);
        lcd.sprite.drawRoundRect(24, 526, 432, 36, 4, COL_AMBER);

        int fill_w = (426 * fl_st.progress_pct) / 100;
        if (fill_w > 0) {
            if (fill_w < 6) fill_w = 6;
            if (fill_w > 426) fill_w = 426;
            lcd.sprite.fillRoundRect(27, 529, fill_w, 30, 3, COL_CYAN);
        }

        // Percentage text inside/over bar
        char pct_str[16];
        snprintf(pct_str, sizeof(pct_str), "%d %%", fl_st.progress_pct);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font4);
        lcd.sprite.setTextColor(COL_TEXT_LIGHT, (fill_w > 200) ? COL_CYAN : COL_BTN_BG);
        lcd.sprite.drawString(pct_str, 240, 544);

        // Metrics & Safety Notes
        lcd.sprite.setTextDatum(textdatum_t::top_center);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(COL_TEXT_LIGHT, COL_PANEL_BG);
        char met_buf[64];
        snprintf(met_buf, sizeof(met_buf), "Progress: %u KB / %u KB",
                 (unsigned int)(fl_st.bytes_written / 1024), (unsigned int)(fl_st.total_bytes / 1024));
        lcd.sprite.drawString(met_buf, 240, 572);

        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextColor(COL_AMBER, COL_PANEL_BG);
        lcd.sprite.drawString("FLASHING IN PROGRESS - DO NOT DISCONNECT JUMPERS OR POWER!", 240, 600);

        lcd.sprite.setTextColor(COL_TEXT_MUTED, COL_PANEL_BG);
        lcd.sprite.drawString("Running on dedicated FreeRTOS Core 0 background worker", 240, 622);
        lcd.sprite.drawString("Display rendering & high-speed input remain fully active", 240, 642);

    } else if (fl_st.state == C6_FLASH_STATE_SUCCESS) {
        // Success panel
        lcd.sprite.setTextDatum(textdatum_t::top_center);
        lcd.sprite.setFont(&fonts::Font4);
        lcd.sprite.setTextColor(COL_GREEN, COL_PANEL_BG);
        lcd.sprite.drawString("SUCCESS!", 240, 494);

        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(COL_TEXT_LIGHT, COL_PANEL_BG);
        lcd.sprite.drawString(fl_st.status_msg, 240, 524);

        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextColor(COL_GREEN, COL_PANEL_BG);
        lcd.sprite.drawString("Hardware MD5 verification passed 100%.", 240, 552);
        lcd.sprite.drawString("ESP32-C6 was automatically rebooted into ESP-Hosted v2.12.9.", 240, 570);
        lcd.sprite.setTextColor(COL_TEXT_MUTED, COL_PANEL_BG);
        lcd.sprite.drawString("JP1 jumpers may now remain connected or be safely removed.", 240, 590);

        // Dismiss Button (y: 616, h: 48)
        lcd.sprite.fillRoundRect(24, 616, 432, 48, 6, COL_GREEN_BG);
        lcd.sprite.drawRoundRect(24, 616, 432, 48, 6, COL_GREEN);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(COL_GREEN, COL_GREEN_BG);
        lcd.sprite.drawString("[ OK: REBOOT SYSTEM ]", 240, 640);

    } else if (fl_st.state == C6_FLASH_STATE_FAILED) {
        // Failure panel
        lcd.sprite.setTextDatum(textdatum_t::top_center);
        lcd.sprite.setFont(&fonts::Font4);
        lcd.sprite.setTextColor(COL_CORAL, COL_PANEL_BG);
        lcd.sprite.drawString("FLASH FAILED", 240, 494);

        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(COL_CORAL, COL_PANEL_BG);
        lcd.sprite.drawString(fl_st.status_msg, 240, 524);

        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextColor(COL_TEXT_LIGHT, COL_PANEL_BG);
        lcd.sprite.drawString("Troubleshooting Checklist:", 240, 552);
        lcd.sprite.drawString("1. Check P4 GPIO 30 -> C6 U0RXD & GPIO 31 -> C6 U0TXD", 240, 570);
        lcd.sprite.drawString("2. Check P4 GPIO 33 -> C6 IO9 & GPIO 28 -> C6 CHIP_PU", 240, 588);
        lcd.sprite.drawString("3. Ensure wires are firmly seated in header JP1.", 240, 606);

        // Retry Button (y: 624, h: 48)
        lcd.sprite.fillRoundRect(24, 624, 432, 48, 6, COL_BTN_BG);
        lcd.sprite.drawRoundRect(24, 624, 432, 48, 6, COL_CORAL);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(COL_CORAL, COL_BTN_BG);
        lcd.sprite.drawString("[ RETRY FLASHING ]", 240, 648);
    }

    // Row 6: Button to Virtual Keyboard (y: 726, h: 52, w: 448)
    lcd.sprite.fillRoundRect(16, 726, 448, 52, 6, COL_BTN_BG);
    lcd.sprite.drawRoundRect(16, 726, 448, 52, 6, COL_CYAN);
    lcd.sprite.setTextDatum(textdatum_t::middle_center);
    lcd.sprite.setFont(&fonts::Font2);
    lcd.sprite.setTextColor(COL_CYAN, COL_BTN_BG);
    lcd.sprite.drawString("[ OPEN VIRTUAL KEYBOARD (LIVE TEST) > ]", 240, 752);
    lcd.sprite.setFont(&fonts::Font0);
    lcd.sprite.setTextSize(1);
}

// ============================================================================
// MENU_PROFILES: PIXEL-EXACT CONTROLLER PROFILE & KEY MAPPER (LOPAKA UI)
// ============================================================================
static const unsigned char image_arrow_curved_left_down_decrease_map_index__bits[] = {
    0x00,0x00,0x0f,0x80,0x00,0x00,0x0f,0x80,0x00,0x00,0x0f,0x80,0x00,0x00,0x0f,0x80,
    0x00,0x00,0x0f,0x80,0x00,0x01,0xf0,0x00,0x00,0x01,0xf0,0x00,0x00,0x01,0xf0,0x00,
    0x00,0x01,0xf0,0x00,0x00,0x01,0xf0,0x00,0x00,0x3f,0xf0,0x00,0x00,0x3f,0xf0,0x00,
    0x00,0x3f,0xf0,0x00,0x00,0x3f,0xf0,0x00,0x00,0x3f,0xf0,0x00,0x00,0x3e,0x00,0x00,
    0x00,0x3e,0x00,0x00,0x00,0x3e,0x00,0x00,0x00,0x3e,0x00,0x00,0x00,0x3e,0x00,0x00,
    0xff,0xff,0xff,0x80,0xff,0xff,0xff,0x80,0xff,0xff,0xff,0x80,0xff,0xff,0xff,0x80,
    0xff,0xff,0xff,0x80,0x07,0xff,0xf0,0x00,0x07,0xff,0xf0,0x00,0x07,0xff,0xf0,0x00,
    0x07,0xff,0xf0,0x00,0x07,0xff,0xf0,0x00,0x00,0x3e,0x00,0x00,0x00,0x3e,0x00,0x00,
    0x00,0x3e,0x00,0x00,0x00,0x3e,0x00,0x00,0x00,0x3e,0x00,0x00
};

static const unsigned char image_arrow_curved_right_up_increment_map_index__bits[] = {
    0x00,0x0f,0xc0,0x00,0x00,0x0f,0xc0,0x00,0x00,0x0f,0xc0,0x00,0x00,0x0f,0xc0,0x00,
    0x00,0x0f,0xc0,0x00,0x00,0x0f,0xc0,0x00,0x03,0xff,0xff,0x00,0x03,0xff,0xff,0x00,
    0x03,0xff,0xff,0x00,0x03,0xff,0xff,0x00,0x03,0xff,0xff,0x00,0x03,0xff,0xff,0x00,
    0xff,0xff,0xff,0xfc,0xff,0xff,0xff,0xfc,0xff,0xff,0xff,0xfc,0xff,0xff,0xff,0xfc,
    0xff,0xff,0xff,0xfc,0xff,0xff,0xff,0xfc,0x00,0x0f,0xc0,0x00,0x00,0x0f,0xc0,0x00,
    0x00,0x0f,0xc0,0x00,0x00,0x0f,0xc0,0x00,0x00,0x0f,0xc0,0x00,0x00,0x0f,0xc0,0x00,
    0x03,0xff,0xc0,0x00,0x03,0xff,0xc0,0x00,0x03,0xff,0xc0,0x00,0x03,0xff,0xc0,0x00,
    0x03,0xff,0xc0,0x00,0x03,0xff,0xc0,0x00,0x03,0xf0,0x00,0x00,0x03,0xf0,0x00,0x00,
    0x03,0xf0,0x00,0x00,0x03,0xf0,0x00,0x00,0x03,0xf0,0x00,0x00,0x03,0xf0,0x00,0x00,
    0xfc,0x00,0x00,0x00,0xfc,0x00,0x00,0x00,0xfc,0x00,0x00,0x00,0xfc,0x00,0x00,0x00,
    0xfc,0x00,0x00,0x00,0xfc,0x00,0x00,0x00
};

static const unsigned char image_ButtonLeft_call_menu_0__use_changes_temporarely_not_save_on_exit__bits[] = {
    0x00,0x00,0x3f,0x00,0x00,0x3f,0x00,0x00,0x3f,0x00,0x00,0x3f,0x00,0x00,0x3f,0x00,
    0x00,0x3f,0x00,0x0f,0xff,0x00,0x0f,0xff,0x00,0x0f,0xff,0x00,0x0f,0xff,0x00,0x0f,
    0xff,0x00,0x0f,0xff,0x03,0xff,0xff,0x03,0xff,0xff,0x03,0xff,0xff,0x03,0xff,0xff,
    0x03,0xff,0xff,0x03,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0x03,0xff,0xff,0x03,0xff,0xff,0x03,0xff,
    0xff,0x03,0xff,0xff,0x03,0xff,0xff,0x03,0xff,0xff,0x00,0x0f,0xff,0x00,0x0f,0xff,
    0x00,0x0f,0xff,0x00,0x0f,0xff,0x00,0x0f,0xff,0x00,0x0f,0xff,0x00,0x00,0x3f,0x00,
    0x00,0x3f,0x00,0x00,0x3f,0x00,0x00,0x3f,0x00,0x00,0x3f,0x00,0x00,0x3f
};

enum ProfPopupMode {
    PROF_POPUP_NONE            = 0,
    PROF_POPUP_ACTION          = 1,
    PROF_POPUP_SLIDER          = 2,
    PROF_POPUP_VID_PID         = 3,
    PROF_POPUP_NAME            = 4,
    PROF_POPUP_BT_NOTICE       = 5,
    PROF_POPUP_SLOT1_LOCKED    = 6,
    PROF_POPUP_NAME_EMPTY_WARN = 7,
    PROF_POPUP_PLUNGER         = 8
};

enum ProfSliderId {
    SLIDER_DEADZONE_D = 0,
    SLIDER_GAIN_X     = 1,
    SLIDER_GAIN_Y     = 2,
    SLIDER_TILT_DEG   = 3,
    SLIDER_SHIFT_MS   = 4
};

#define PROF_POPUP_TIMEOUT_US  20000000LL // 20s timeout for modal editing dialogs
#define PROF_NOTICE_TIMEOUT_US 10000000LL // 10s timeout for notice dialogs

static ProfPopupMode     s_prof_popup_mode = PROF_POPUP_NONE;
static bool              s_prof_popup_dirty = false;
static profile_slot_id_t s_prof_active_slot = SLOT_FLIPPER_L_1;
static ProfSliderId      s_prof_active_slider = SLIDER_DEADZONE_D;
static uint8_t           s_prof_action_tab = 0; // 0=GP, 1=ANALOG, 2=KB
static uint8_t           s_prof_kb_page = 0;    // 0=Main/Keys, 1=A..Z
static int64_t           s_prof_popup_last_touch_us = 0;
static int64_t           s_prof_banner_flash_us = 0;
static uint8_t           s_prof_banner_flash_type = 0; // 1=NEW, 2=SELECT, 3=SAVE

// State for Profile & BT Name Editor Popup & VID:PID Hex Editor Popup
static char              s_prof_edit_name[40] = {0};
static char              s_prof_edit_bt_name[28] = {0};
static uint8_t           s_prof_name_field_focus = 0; // 0 = Profile Name, 1 = BT Broadcast Name
static bool              s_prof_kb_caps = true;
static uint8_t           s_vid_pid_target = 0; // 0 = Edit VID, 1 = Edit PID

static uint8_t* get_slot_action_ptr(controller_profile_t &p, profile_slot_id_t slot) {
    if ((int)slot < SLOT_COUNT) {
        return &p.slots[slot];
    }
    return &p.slots[0];
}

static const char* get_slot_short_title(profile_slot_id_t slot) {
    switch (slot) {
        case SLOT_FLIPPER_L_1: return "FLIP L [1ST]";
        case SLOT_FLIPPER_L_2: return "FLIP L [2ND]";
        case SLOT_FLIPPER_R_1: return "FLIP R [1ST]";
        case SLOT_FLIPPER_R_2: return "FLIP R [2ND]";
        case SLOT_SMALL_L_1:   return "LEFT SM [1ST]";
        case SLOT_SMALL_L_2:   return "LEFT SM [2ND]";
        case SLOT_SMALL_R_1:   return "RIGHT SM [1ST]";
        case SLOT_SMALL_R_2:   return "RIGHT SM [2ND]";
        case SLOT_FRONT_L_1:   return "FRONT L [SHORT]";
        case SLOT_FRONT_R_1:   return "FRONT R [1ST]";
        case SLOT_FRONT_R_2:   return "FRONT R [2ND]";
        case SLOT_NUDGE_UP:    return "NUDGE UP";
        case SLOT_NUDGE_DOWN:  return "NUDGE DOWN";
        case SLOT_NUDGE_LEFT:  return "NUDGE LEFT";
        case SLOT_NUDGE_RIGHT: return "NUDGE RIGHT";
        case SLOT_GYRO_UP:     return "GYRO UP [HOLD B]";
        case SLOT_GYRO_DOWN:   return "GYRO DN [HOLD B]";
        case SLOT_GYRO_LEFT:   return "GYRO LF [HOLD B]";
        case SLOT_GYRO_RIGHT:  return "GYRO RT [HOLD B]";
        default:               return "MAP SLOT";
    }
}

// Helper to draw a mapped action slot obeying the strict shape language:
// - Keyboard: Sharp rectangle (r=0)
// - Gamepad button: Half-rounded (r=8 for h=36, r=6 for h=25)
// - Analog value: Full pill (r=18 for h=36, r=12 for h=25)
static void draw_mapped_slot_box(int x, int y, int w, int h, bool filled, uint32_t box_col,
                                 int tx, int ty, uint32_t text_col, mapped_action_t act) {
    map_shape_t sh = ProfileMapper::get_action_shape(act);
    int r = 0;
    if (sh == MAP_SHAPE_HALF_ROUND_GP) {
        r = (h >= 32) ? 8 : 6;
    } else if (sh == MAP_SHAPE_PILL_ANALOG) {
        r = h / 2;
    }

    if (filled) {
        if (r == 0) lcd.sprite.fillRect(x, y, w, h, box_col);
        else        lcd.sprite.fillRoundRect(x, y, w, h, r, box_col);
    } else {
        if (r == 0) lcd.sprite.drawRect(x, y, w, h, box_col);
        else        lcd.sprite.drawRoundRect(x, y, w, h, r, box_col);
    }

    lcd.sprite.setTextDatum(textdatum_t::top_left);
    lcd.sprite.setFont(&fonts::Font0);
    lcd.sprite.setTextSize(2);
    lcd.sprite.setTextColor(text_col);
    lcd.sprite.drawString(ProfileMapper::get_action_label(act), tx, ty);
    lcd.sprite.setTextSize(1);
}

// Helper to draw a Gyro slot with optional live trigger highlight background
static void draw_gyro_slot_box(int x, int y, int w, int h, int tx, int ty,
                               mapped_action_t act, bool shift_live, bool triggered) {
    // Clear full bounding rect to Gyro Panel background (0x1167) first so shape transitions never leave artifacts
    lcd.sprite.fillRect(x, y, w, h, c565(0x1167));
    if (triggered) {
        // When bubble reaches/exceeds tilt border (>= gyro_tilt_deg), fill with bright active highlight!
        draw_mapped_slot_box(x, y, w, h, true, c565(0xF206), tx, ty, c565(0xFFCC), act);
    } else {
        uint32_t gyro_bd = shift_live ? COL_CYAN : c565(0xFFFF);
        draw_mapped_slot_box(x, y, w, h, false, gyro_bd, tx, ty, c565(0xFFCC), act);
    }
}

// Render live animated 3D water bubble inside Gyro Panel (cx=239, cy=728, r=16)
// Also updates the 4 Gyro slot boxes when their live trigger state (>= gyro_tilt_deg) changes!
static void render_gyro_water_bubble_only(const controller_profile_t &prof, bool force_slots = false) {
    // 1. Calculate live tilt relative to prof.gyro_tilt_deg (10..45 deg, default 20 deg)
    // Swapped axes: pitch_deg = Horizontal X (Left/Right), roll_deg = Vertical Y (Up/Down)
    float max_deg   = (float)std::clamp((int)prof.gyro_tilt_deg, 10, 45);
    float pitch_deg = ProfileMapper::get_live_pitch_deg();
    float roll_deg  = ProfileMapper::get_live_roll_deg();

    bool trig_up    = (roll_deg  >=  max_deg);
    bool trig_down  = (roll_deg  <= -max_deg);
    bool trig_left  = (pitch_deg <= -max_deg);
    bool trig_right = (pitch_deg >=  max_deg);

    uint8_t trig_mask = (trig_up    ? 0x01 : 0) |
                        (trig_down  ? 0x02 : 0) |
                        (trig_left  ? 0x04 : 0) |
                        (trig_right ? 0x08 : 0);

    static uint8_t s_prev_trig_mask = 0xFF;
    bool shift_live = ProfileMapper::is_shift_mode_active();

    if (force_slots || trig_mask != s_prev_trig_mask) {
        s_prev_trig_mask = trig_mask;
        draw_gyro_slot_box(134, 677, 210, 25, 139, 683, (mapped_action_t)prof.slots[SLOT_GYRO_UP],    shift_live, trig_up);
        draw_gyro_slot_box(134, 756, 210, 25, 138, 762, (mapped_action_t)prof.slots[SLOT_GYRO_DOWN],  shift_live, trig_down);
        draw_gyro_slot_box(4,   716, 210, 25, 13,  721, (mapped_action_t)prof.slots[SLOT_GYRO_LEFT],  shift_live, trig_left);
        draw_gyro_slot_box(266, 716, 210, 25, 277, 721, (mapped_action_t)prof.slots[SLOT_GYRO_RIGHT], shift_live, trig_right);
    }

    // 2. Crosshair lines around water bubble
    lcd.sprite.drawLine(255, 729, 265, 729, c565(0xFFFF));
    lcd.sprite.drawLine(223, 729, 214, 729, c565(0xFFFF));
    lcd.sprite.drawLine(239, 712, 239, 702, c565(0xFFFF));
    lcd.sprite.drawLine(239, 746, 239, 756, c565(0xFFFF));

    // 3. 3D Shaded Water Bubble Base (r=16)
    lcd.sprite.fillEllipse(239, 728, 16, 16, c565(0xFFFF));
    lcd.sprite.fillEllipse(241, 726, 12, 12, c565(0xEF7D));
    lcd.sprite.fillEllipse(245, 723, 5, 6,   c565(0xE73C));

    float nx = pitch_deg / max_deg;
    float ny = -(roll_deg / max_deg); // Inverted visual Y-axis: tilt up moves bubble up towards SLOT_GYRO_UP
    float dist = sqrtf(nx * nx + ny * ny);
    if (dist > 1.0f) {
        nx /= dist;
        ny /= dist;
        dist = 1.0f;
    }

    // 3D Illusion: Center has r=4, shrinks down to r=1 as it reaches outer border (dist -> 1.0)
    int dot_r = std::clamp((int)lroundf(4.0f - 2.8f * dist), 1, 4);
    float max_offset = (float)(15 - dot_r);
    int dot_x = 239 + (int)lroundf(nx * max_offset);
    int dot_y = 728 + (int)lroundf(ny * max_offset);

    uint32_t dot_col = (dist >= 0.98f || trig_mask != 0) ? c565(0xF800) : c565(0xEA68);
    lcd.sprite.fillEllipse(dot_x, dot_y, dot_r, dot_r, dot_col);
}

// Render live animated Nudge strike dot, 300ms slot trigger flashes, and real-time VU-meter slider bars
static void render_nudge_panel_live(const controller_profile_t &prof, bool force = false) {
    int64_t now_us = esp_timer_get_time();

    // 1. Dynamic Strike / Impulse Indicator (Fixed 4px Red Dot) on Nudge Sphere (cx=239, cy=599)
    // Flies on impact; returns pixel-by-pixel towards (0, 0) every 40 ms
    static int s_nudge_dot_x = 0;
    static int s_nudge_dot_y = 0;
    static int64_t s_last_nudge_decay_us = 0;

    int new_sx = 0, new_sy = 0;
    if (ProfileMapper::consume_strike(new_sx, new_sy)) {
        // Abort previous decay in favor of new strike
        s_nudge_dot_x = new_sx;
        s_nudge_dot_y = new_sy;
        s_last_nudge_decay_us = now_us;
    } else if (s_nudge_dot_x != 0 || s_nudge_dot_y != 0) {
        if ((now_us - s_last_nudge_decay_us) >= 40000LL) {
            int steps = (int)((now_us - s_last_nudge_decay_us) / 40000LL);
            s_last_nudge_decay_us += (int64_t)steps * 40000LL;
            for (int i = 0; i < steps; i++) {
                if (s_nudge_dot_x > 0) s_nudge_dot_x--;
                else if (s_nudge_dot_x < 0) s_nudge_dot_x++;
                if (s_nudge_dot_y > 0) s_nudge_dot_y--;
                else if (s_nudge_dot_y < 0) s_nudge_dot_y++;
                if (s_nudge_dot_x == 0 && s_nudge_dot_y == 0) break;
            }
        }
    }

    // Redraw Nudge Center Sphere & Crosshair (239, 599)
    lcd.sprite.drawLine(255, 599, 265, 599, c565(0xFFFF));
    lcd.sprite.drawLine(223, 599, 214, 599, c565(0xFFFF));
    lcd.sprite.drawLine(239, 582, 239, 572, c565(0xFFFF));
    lcd.sprite.drawLine(239, 616, 239, 626, c565(0xFFFF));
    lcd.sprite.fillEllipse(239, 599, 16, 17, c565(0xFFFF));
    lcd.sprite.fillEllipse(241, 596, 12, 12, c565(0xEF7D));
    lcd.sprite.fillEllipse(245, 593, 5,  6,  c565(0xE73C));

    // Render fixed 4px red dot (r=2, diameter=4) on Nudge Sphere
    lcd.sprite.fillCircle(239 + s_nudge_dot_x, 599 + s_nudge_dot_y, 2, c565(0xF800));

    // 2. 4 Nudge Directional Slots with 300ms Trigger Flash (Yellow 0xFFE0 vs Red 0xF206)
    static uint8_t s_prev_flash_mask = 0xFF;
    bool flash_u = ProfileMapper::is_nudge_slot_flashing(SLOT_NUDGE_UP,    now_us);
    bool flash_d = ProfileMapper::is_nudge_slot_flashing(SLOT_NUDGE_DOWN,  now_us);
    bool flash_l = ProfileMapper::is_nudge_slot_flashing(SLOT_NUDGE_LEFT,  now_us);
    bool flash_r = ProfileMapper::is_nudge_slot_flashing(SLOT_NUDGE_RIGHT, now_us);
    uint8_t flash_mask = (flash_u ? 0x01 : 0) |
                         (flash_d ? 0x02 : 0) |
                         (flash_l ? 0x04 : 0) |
                         (flash_r ? 0x08 : 0);

    if (force || flash_mask != s_prev_flash_mask) {
        s_prev_flash_mask = flash_mask;

        // Up: (134, 547, 210, 25)
        lcd.sprite.fillRect(134, 547, 210, 25, c565(0x7BA5));
        draw_mapped_slot_box(134, 547, 210, 25, true,
                             flash_u ? c565(0xFFE0) : c565(0xF206),
                             141, 553,
                             flash_u ? 0x000000 : c565(0xFFCC),
                             (mapped_action_t)prof.slots[SLOT_NUDGE_UP]);

        // Down: (132, 626, 210, 25)
        lcd.sprite.fillRect(132, 626, 210, 25, c565(0x7BA5));
        draw_mapped_slot_box(132, 626, 210, 25, true,
                             flash_d ? c565(0xFFE0) : c565(0xF206),
                             140, 631,
                             flash_d ? 0x000000 : c565(0xFFCC),
                             (mapped_action_t)prof.slots[SLOT_NUDGE_DOWN]);

        // Left: (4, 586, 210, 25)
        lcd.sprite.fillRect(4, 586, 210, 25, c565(0x7BA5));
        draw_mapped_slot_box(4, 586, 210, 25, true,
                             flash_l ? c565(0xFFE0) : c565(0xF206),
                             14, 591,
                             flash_l ? 0x000000 : c565(0xFFCC),
                             (mapped_action_t)prof.slots[SLOT_NUDGE_LEFT]);

        // Right: (265, 586, 210, 25)
        lcd.sprite.fillRect(265, 586, 210, 25, c565(0x7BA5));
        draw_mapped_slot_box(265, 586, 210, 25, true,
                             flash_r ? c565(0xFFE0) : c565(0xF206),
                             276, 592,
                             flash_r ? 0x000000 : c565(0xFFCC),
                             (mapped_action_t)prof.slots[SLOT_NUDGE_RIGHT]);
    }

    // 3. Real-time VU-Meter Bars on Deadzone (D), Gain X, Gain Y Sliders
    float live_dz = 0.0f, live_gx = 0.0f, live_gy = 0.0f;
    ProfileMapper::get_live_nudge_levels(live_dz, live_gx, live_gy);

    // Deadzone (D): white track (362, 554, 90, 12), marker needle (d_pos, 548, 4, 24)
    int d_pos = 362 + std::clamp((int)prof.nudge_deadzone, 0, 86);
    int bar_w_dz = std::clamp((int)lroundf(live_dz * 90.0f), 0, 90);
    if (bar_w_dz > 0) {
        lcd.sprite.fillRect(362, 554, bar_w_dz, 12, c565(0xF800));
    }
    if (bar_w_dz < 90) {
        lcd.sprite.fillRect(362 + bar_w_dz, 554, 90 - bar_w_dz, 12, c565(0xEF7D));
    }
    lcd.sprite.fillRect(d_pos, 548, 4, 24, c565(0xE8EC));

    // Gain X (X): white track (28, 633, 90, 12), marker needle (x_pos, 627, 4, 24)
    int x_pos = 28 + std::clamp((int)prof.nudge_gain_x, 0, 86);
    int bar_w_gx = std::clamp((int)lroundf(live_gx * 90.0f), 0, 90);
    if (bar_w_gx > 0) {
        lcd.sprite.fillRect(28, 633, bar_w_gx, 12, c565(0xF800));
    }
    if (bar_w_gx < 90) {
        lcd.sprite.fillRect(28 + bar_w_gx, 633, 90 - bar_w_gx, 12, c565(0xEF7D));
    }
    lcd.sprite.fillRect(x_pos, 627, 4, 24, c565(0x05FA));

    // Gain Y (Y): white track (362, 633, 90, 12), marker needle (y_pos, 627, 4, 23)
    int y_pos = 362 + std::clamp((int)prof.nudge_gain_y, 0, 86);
    int bar_w_gy = std::clamp((int)lroundf(live_gy * 90.0f), 0, 90);
    if (bar_w_gy > 0) {
        lcd.sprite.fillRect(362, 633, bar_w_gy, 12, c565(0xF800));
    }
    if (bar_w_gy < 90) {
        lcd.sprite.fillRect(362 + bar_w_gy, 633, 90 - bar_w_gy, 12, c565(0xEF7D));
    }
    lcd.sprite.fillRect(y_pos, 627, 4, 23, c565(0x3A96));
}

// Lists of actions for the 3 Popup Tabs
static const mapped_action_t k_popup_gp_actions[18] = {
    ACT_GP_A,        ACT_GP_B,         ACT_GP_X,         ACT_GP_Y,
    ACT_GP_LB,       ACT_GP_RB,        ACT_GP_LT_BTN,    ACT_GP_RT_BTN,
    ACT_GP_BACK,     ACT_GP_START,     ACT_GP_LS,        ACT_GP_RS,
    ACT_GP_DPAD_UP,  ACT_GP_DPAD_DOWN, ACT_GP_DPAD_LEFT, ACT_GP_DPAD_RIGHT,
    ACT_GP_HOME,     ACT_NONE
};
static const char* const k_popup_gp_short[18] = {
    "A (BTN 1)", "B (BTN 2)", "X (BTN 3)", "Y (BTN 4)",
    "LB (BUMP)", "RB (BUMP)", "LT (BTN)",  "RT (BTN)",
    "BACK/VIEW", "START/MNU", "L3 THUMB",  "R3 THUMB",
    "DPAD UP",   "DPAD DWN",  "DPAD LFT",  "DPAD RGT",
    "HOME/XBOX", "OFF/NONE"
};

static const mapped_action_t k_popup_analog_actions[20] = {
    ACT_JOY_LX_NEG,  ACT_JOY_LX_POS,
    ACT_JOY_LY_NEG,  ACT_JOY_LY_POS,
    ACT_JOY_RX_NEG,  ACT_JOY_RX_POS,
    ACT_JOY_RY_NEG,  ACT_JOY_RY_POS,
    ACT_GYRO_LX_NEG, ACT_GYRO_LX_POS,
    ACT_GYRO_LY_NEG, ACT_GYRO_LY_POS,
    ACT_GYRO_RX_NEG, ACT_GYRO_RX_POS,
    ACT_GYRO_RY_NEG, ACT_GYRO_RY_POS,
    ACT_GYRO_LT_X,   ACT_GYRO_RT_X,
    ACT_NONE,        ACT_NONE
};
static const char* const k_popup_analog_short[20] = {
    "Left Stick X-",  "Left Stick X+",
    "Left Stick Y-",  "Left Stick Y+",
    "Right Stick X-", "Right Stick X+",
    "Right Stick Y-", "Right Stick Y+",
    "Gyro Left X-",   "Gyro Left X+",
    "Gyro Left Y-",   "Gyro Left Y+",
    "Gyro Right X-",  "Gyro Right X+",
    "Gyro Right Y-",  "Gyro Right Y+",
    "Gyro Left Trig", "Gyro Right Trig",
    "OFF / NONE",     "OFF / NONE"
};

// Pure Analog Sources for Touch Plunger Assignment
static const mapped_action_t k_popup_plunger_actions[10] = {
    ACT_JOY_RY_NEG, ACT_JOY_LY_NEG,
    ACT_JOY_RY_POS, ACT_JOY_LY_POS,
    ACT_JOY_RX_NEG, ACT_JOY_LX_NEG,
    ACT_JOY_RX_POS, ACT_JOY_LX_POS,
    ACT_GYRO_RT_X,  ACT_GYRO_LT_X
};
static const char* const k_popup_plunger_labels[10] = {
    "Joy Right Y- (Default)", "Joy Left Y-",
    "Joy Right Y+",           "Joy Left Y+",
    "Joy Right X-",           "Joy Left X-",
    "Joy Right X+",           "Joy Left X+",
    "Right Trigger (RT)",     "Left Trigger (LT)"
};

static const mapped_action_t k_popup_kb_page0[24] = {
    ACT_KB_LSHIFT, ACT_KB_RSHIFT, ACT_KB_LCTRL, ACT_KB_RCTRL,
    ACT_KB_SPACE,  ACT_KB_ENTER,  ACT_KB_ESC,   ACT_KB_TAB,
    ACT_KB_UP,     ACT_KB_DOWN,   ACT_KB_LEFT,  ACT_KB_RIGHT,
    ACT_KB_MENU,   ACT_KB_1,      ACT_KB_2,     ACT_KB_3,
    ACT_KB_4,      ACT_KB_5,      ACT_KB_6,     ACT_KB_7,
    ACT_KB_8,      ACT_KB_9,      ACT_KB_0,     ACT_NONE
};
static const char* const k_popup_kb_page0_short[24] = {
    "L-SHFT", "R-SHFT", "L-CTRL", "R-CTRL",
    "SPACE",  "ENTER",  "ESC",    "TAB",
    "ARR UP", "ARR DN", "ARR LF", "ARR RT",
    "KB MNU", "KEY 1",  "KEY 2",  "KEY 3",
    "KEY 4",  "KEY 5",  "KEY 6",  "KEY 7",
    "KEY 8",  "KEY 9",  "KEY 0",  "NONE"
};

static const mapped_action_t k_popup_kb_page1[28] = {
    ACT_KB_A, ACT_KB_B, ACT_KB_C, ACT_KB_D,
    ACT_KB_E, ACT_KB_F, ACT_KB_G, ACT_KB_H,
    ACT_KB_I, ACT_KB_J, ACT_KB_K, ACT_KB_L,
    ACT_KB_M, ACT_KB_N, ACT_KB_O, ACT_KB_P,
    ACT_KB_Q, ACT_KB_R, ACT_KB_S, ACT_KB_T,
    ACT_KB_U, ACT_KB_V, ACT_KB_W, ACT_KB_X,
    ACT_KB_Y, ACT_KB_Z, ACT_KB_SPACE, ACT_NONE
};
static const char* const k_popup_kb_page1_short[28] = {
    "KEY A", "KEY B", "KEY C", "KEY D",
    "KEY E", "KEY F", "KEY G", "KEY H",
    "KEY I", "KEY J", "KEY K", "KEY L",
    "KEY M", "KEY N", "KEY O", "KEY P",
    "KEY Q", "KEY R", "KEY S", "KEY T",
    "KEY U", "KEY V", "KEY W", "KEY X",
    "KEY Y", "KEY Z", "SPACE", "NONE"
};

struct VidPidPresetItem {
    uint16_t vid;
    uint16_t pid;
    const char *label;
};
static const VidPidPresetItem k_vid_pid_presets[8] = {
    { 0x045E, 0x0B13, "045E:0B13  XBOX SERIES X" },
    { 0x045E, 0x02FD, "045E:02FD  XBOX ONE S" },
    { 0x045E, 0x02E0, "045E:02E0  XBOX BLE HID" },
    { 0x045E, 0x028E, "045E:028E  XBOX 360 PAD" },
    { 0x054C, 0x05C4, "054C:05C4  SONY DS4" },
    { 0x054C, 0x0CE6, "054C:0CE6  SONY DUALSENSE" },
    { 0x303A, 0x8002, "303A:8002  PBWZ USB HS" },
    { 0x303A, 0x8001, "303A:8001  PBWZ USB STD" }
};

static const char* const k_profile_name_presets[4] = {
    "PBWZ26",
    "PinballWIZ26",
    "Xbox Series X Controller",
    "X-Arcade"
};

// Dynamic-only helper for Profile Name & BT Name input boxes (Zero Flicker!)
static void render_prof_name_input_boxes_only(void) {
    bool cur_on = ((esp_timer_get_time() / 400000LL) % 2) == 0;
    bool f0 = (s_prof_name_field_focus == 0);
    bool f1 = (s_prof_name_field_focus == 1);

    // Box 1: Profile Name (18, 100, 444, 40)
    uint32_t bg0 = f0 ? 0x142A3E : COL_BTN_BG;
    uint32_t bd0 = f0 ? COL_CYAN : 0x334155;
    lcd.sprite.fillRoundRect(18, 100, 444, 40, 5, bg0);
    lcd.sprite.drawRoundRect(18, 100, 444, 40, 5, bd0);

    char disp0[48];
    snprintf(disp0, sizeof(disp0), "%s%s", s_prof_edit_name, (f0 && cur_on) ? "_" : " ");
    size_t nlen0 = strlen(s_prof_edit_name);
    lcd.sprite.setTextDatum(textdatum_t::middle_left);
    lcd.sprite.setFont(&fonts::Font0);
    lcd.sprite.setTextSize((nlen0 <= 26) ? 2 : 1);
    lcd.sprite.setTextColor(f0 ? COL_GREEN : c565(0xEF7D), bg0);
    lcd.sprite.drawString(disp0, 26, 120);

    char cnt0[16];
    snprintf(cnt0, sizeof(cnt0), "%u/%d", (unsigned int)nlen0, PROFILE_NAME_MAX_LEN);
    lcd.sprite.setTextDatum(textdatum_t::bottom_right);
    lcd.sprite.setTextSize(1);
    lcd.sprite.setTextColor(f0 ? COL_CYAN : 0x64748B, bg0);
    lcd.sprite.drawString(cnt0, 456, 137);

    // Box 2: BT Broadcast Name (18, 158, 444, 40)
    uint32_t bg1 = f1 ? 0x142A3E : COL_BTN_BG;
    uint32_t bd1 = f1 ? COL_CYAN : 0x334155;
    lcd.sprite.fillRoundRect(18, 158, 444, 40, 5, bg1);
    lcd.sprite.drawRoundRect(18, 158, 444, 40, 5, bd1);

    char disp1[36];
    snprintf(disp1, sizeof(disp1), "%s%s", s_prof_edit_bt_name, (f1 && cur_on) ? "_" : " ");
    size_t nlen1 = strlen(s_prof_edit_bt_name);
    lcd.sprite.setTextDatum(textdatum_t::middle_left);
    lcd.sprite.setFont(&fonts::Font0);
    lcd.sprite.setTextSize((nlen1 <= 22) ? 2 : 1);
    lcd.sprite.setTextColor(f1 ? COL_GREEN : c565(0xEF7D), bg1);
    lcd.sprite.drawString(disp1, 26, 178);

    char cnt1[16];
    snprintf(cnt1, sizeof(cnt1), "%u/%d", (unsigned int)nlen1, PROFILE_BT_NAME_MAX_LEN);
    lcd.sprite.setTextDatum(textdatum_t::bottom_right);
    lcd.sprite.setTextSize(1);
    lcd.sprite.setTextColor(f1 ? COL_CYAN : 0x64748B, bg1);
    lcd.sprite.drawString(cnt1, 456, 195);
}

// Dynamic-only helper for VID & PID target boxes inside PROF_POPUP_VID_PID (Zero Flicker!)
static void render_vid_pid_hex_boxes_only(const controller_profile_t &prof) {
    bool v_sel = (s_vid_pid_target == 0);
    bool p_sel = (s_vid_pid_target == 1);
    bool cur_on = ((esp_timer_get_time() / 400000LL) % 2) == 0;

    uint32_t v_bg = v_sel ? 0x142A3E : COL_BTN_BG;
    uint32_t v_bd = v_sel ? COL_CYAN : c565(0xEF7D);
    lcd.sprite.fillRoundRect(24, 376, 210, 42, 5, v_bg);
    lcd.sprite.drawRoundRect(24, 376, 210, 42, 5, v_bd);

    uint32_t p_bg = p_sel ? 0x142A3E : COL_BTN_BG;
    uint32_t p_bd = p_sel ? COL_CYAN : c565(0xEF7D);
    lcd.sprite.fillRoundRect(246, 376, 210, 42, 5, p_bg);
    lcd.sprite.drawRoundRect(246, 376, 210, 42, 5, p_bd);

    char v_str[24], p_str[24];
    snprintf(v_str, sizeof(v_str), "VID: %04X%s", prof.vid, (v_sel && cur_on) ? "_" : " ");
    snprintf(p_str, sizeof(p_str), "PID: %04X%s", prof.pid, (p_sel && cur_on) ? "_" : " ");

    lcd.sprite.setTextDatum(textdatum_t::middle_center);
    lcd.sprite.setFont(&fonts::Font2);
    lcd.sprite.setTextSize(1);
    lcd.sprite.setTextColor(v_sel ? COL_CYAN : 0xFFFFFF, v_bg);
    lcd.sprite.drawString(v_str, 129, 397);
    lcd.sprite.setTextColor(p_sel ? COL_CYAN : 0xFFFFFF, p_bg);
    lcd.sprite.drawString(p_str, 351, 397);
}

// Zero-flicker popup modal renderer:
// - When full_modal == true: draws the popup frame & controls ON TOP of the existing framebuffer (never clears whole screen!)
// - When full_modal == false: ONLY updates the 3px timeout bar and blinking cursor!
static void render_profile_popup_modal(controller_profile_t &prof, bool full_modal) {
    if (s_prof_popup_mode == PROF_POPUP_NONE) return;

    int64_t elapsed_us = esp_timer_get_time() - s_prof_popup_last_touch_us;
    int64_t timeout_limit_us = (s_prof_popup_mode == PROF_POPUP_BT_NOTICE || s_prof_popup_mode == PROF_POPUP_SLOT1_LOCKED || s_prof_popup_mode == PROF_POPUP_NAME_EMPTY_WARN) ? PROF_NOTICE_TIMEOUT_US : PROF_POPUP_TIMEOUT_US;
    int rem_w = std::clamp((int)(436LL * (timeout_limit_us - elapsed_us) / timeout_limit_us), 0, 436);

    if (!full_modal) {
        // Fast live tick: ONLY update the 3px timeout bar and active blinking cursor!
        int bar_x = 22, bar_y = 149;
        int bar_w = 436;
        if (s_prof_popup_mode == PROF_POPUP_ACTION)          { bar_x = 18; bar_y = 116; }
        else if (s_prof_popup_mode == PROF_POPUP_SLIDER)     { bar_x = 22; bar_y = 264; }
        else if (s_prof_popup_mode == PROF_POPUP_VID_PID)    { bar_x = 18; bar_y = 100; }
        else if (s_prof_popup_mode == PROF_POPUP_NAME)       { bar_x = 18; bar_y = 48; }
        else if (s_prof_popup_mode == PROF_POPUP_PLUNGER)    { bar_x = 18; bar_y = 116; }
        else if (s_prof_popup_mode == PROF_POPUP_BT_NOTICE)  { bar_x = 30; bar_y = 194; bar_w = 420; }
        else if (s_prof_popup_mode == PROF_POPUP_SLOT1_LOCKED){ bar_x = 30; bar_y = 184; bar_w = 420; }
        else if (s_prof_popup_mode == PROF_POPUP_NAME_EMPTY_WARN){ bar_x = 30; bar_y = 204; bar_w = 420; }

        int rem_bar = std::clamp((int)((int64_t)bar_w * (timeout_limit_us - elapsed_us) / timeout_limit_us), 0, bar_w);
        lcd.sprite.fillRect(bar_x, bar_y, bar_w, 3, 0x0B1018);
        if (rem_bar > 0) {
            uint32_t bar_col = (s_prof_popup_mode == PROF_POPUP_BT_NOTICE) ? COL_AMBER :
                               ((s_prof_popup_mode == PROF_POPUP_NAME_EMPTY_WARN) ? COL_CORAL :
                               ((s_prof_popup_mode == PROF_POPUP_SLOT1_LOCKED) ? COL_GREEN : COL_CYAN));
            lcd.sprite.fillRect(bar_x, bar_y, rem_bar, 3, bar_col);
        }

        if (s_prof_popup_mode == PROF_POPUP_NAME) {
            render_prof_name_input_boxes_only();
        } else if (s_prof_popup_mode == PROF_POPUP_VID_PID) {
            render_vid_pid_hex_boxes_only(prof);
        } else if (s_prof_popup_mode == PROF_POPUP_BT_NOTICE) {
            int rem_s = std::max(0, (int)((timeout_limit_us - elapsed_us) / 1000000LL));
            char c_buf[24];
            snprintf(c_buf, sizeof(c_buf), "CONTINUE (%ds)", rem_s);
            lcd.sprite.fillRoundRect(242, 526, 194, 46, 5, COL_GREEN_BG);
            lcd.sprite.drawRoundRect(242, 526, 194, 46, 5, COL_GREEN);
            lcd.sprite.setTextDatum(textdatum_t::middle_center);
            lcd.sprite.setFont(&fonts::Font2);
            lcd.sprite.setTextSize(1);
            lcd.sprite.setTextColor(COL_GREEN, COL_GREEN_BG);
            lcd.sprite.drawString(c_buf, 339, 549);
        }
        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextSize(1);
        return;
    }

    lcd.sprite.setTextSize(1);

    if (s_prof_popup_mode == PROF_POPUP_ACTION) {
        lcd.sprite.fillRoundRect(12, 112, 456, 546, 8, 0x0B1018);
        lcd.sprite.drawRoundRect(12, 112, 456, 546, 8, COL_CYAN);
        lcd.sprite.fillRect(18, 116, rem_w, 3, COL_CYAN);

        // Header
        lcd.sprite.setTextDatum(textdatum_t::middle_left);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(c565(0xFFCC), 0x0B1018);
        lcd.sprite.drawString(get_slot_short_title(s_prof_active_slot), 24, 138);

        // [X] Close button
        lcd.sprite.fillRoundRect(416, 122, 42, 34, 5, COL_CORAL);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(0xFFFFFF, COL_CORAL);
        lcd.sprite.drawString("X", 437, 139);

        // 3 Shape-Coded Category Tabs (y: 164..200)
        uint32_t t0_bg = (s_prof_action_tab == 0) ? c565(0x05FA) : COL_BTN_BG;
        lcd.sprite.fillRoundRect(22, 164, 138, 36, 8, t0_bg);
        lcd.sprite.drawRoundRect(22, 164, 138, 36, 8, c565(0xFFFF));
        lcd.sprite.setTextColor(c565(0xFFCC), t0_bg);
        lcd.sprite.drawString("GP BUTTON", 91, 182);

        uint32_t t1_bg = (s_prof_action_tab == 1) ? c565(0xF206) : COL_BTN_BG;
        lcd.sprite.fillRoundRect(171, 164, 138, 36, 18, t1_bg);
        lcd.sprite.drawRoundRect(171, 164, 138, 36, 18, c565(0xFFFF));
        lcd.sprite.setTextColor(c565(0xFFCC), t1_bg);
        lcd.sprite.drawString("ANALOG", 240, 182);

        uint32_t t2_bg = (s_prof_action_tab == 2) ? c565(0x11A4) : COL_BTN_BG;
        lcd.sprite.fillRect(320, 164, 138, 36, t2_bg);
        lcd.sprite.drawRect(320, 164, 138, 36, c565(0xFFFF));
        lcd.sprite.setTextColor(c565(0xFFCC), t2_bg);
        lcd.sprite.drawString("KEYBOARD", 389, 182);

        uint8_t cur_act = *get_slot_action_ptr(prof, s_prof_active_slot);

        if (s_prof_action_tab == 0 || s_prof_action_tab == 1) {
            const mapped_action_t *list = (s_prof_action_tab == 0) ? k_popup_gp_actions : k_popup_analog_actions;
            const char * const *labels = (s_prof_action_tab == 0) ? k_popup_gp_short : k_popup_analog_short;
            int count = (s_prof_action_tab == 0) ? 18 : 20;
            int r_corner = (s_prof_action_tab == 0) ? 8 : 18;
            uint32_t act_bg = (s_prof_action_tab == 0) ? c565(0x05FA) : c565(0xF206);

            for (int i = 0; i < count; i++) {
                int col = i % 2;
                int row = i / 2;
                int bx = 22 + col * 222;
                int by = 210 + row * 43;
                int bw = 214;
                int bh = 37;
                bool sel = (cur_act == (uint8_t)list[i]);
                uint32_t bg = sel ? act_bg : 0x162030;
                uint32_t bd = sel ? c565(0xFE00) : c565(0xEF7D);
                lcd.sprite.fillRoundRect(bx, by, bw, bh, r_corner, bg);
                lcd.sprite.drawRoundRect(bx, by, bw, bh, r_corner, bd);
                lcd.sprite.setTextDatum(textdatum_t::middle_center);
                lcd.sprite.setFont(&fonts::Font2);
                lcd.sprite.setTextColor(sel ? c565(0xFFCC) : 0xE2E8F0, bg);
                lcd.sprite.drawString(labels[i], bx + bw / 2, by + bh / 2);
            }
        } else {
            // Keyboard Grid + Page Switcher at bottom
            const mapped_action_t *klist = (s_prof_kb_page == 0) ? k_popup_kb_page0 : k_popup_kb_page1;
            const char * const *klabels = (s_prof_kb_page == 0) ? k_popup_kb_page0_short : k_popup_kb_page1_short;
            int kcount = (s_prof_kb_page == 0) ? 24 : 28;

            for (int i = 0; i < kcount; i++) {
                int col = i % 4;
                int row = i / 4;
                int bx = 22 + col * 110;
                int by = 210 + row * 48;
                int bw = 104;
                int bh = 42;
                bool sel = (cur_act == (uint8_t)klist[i]);
                uint32_t bg = sel ? c565(0x05FA) : c565(0x11A4);
                uint32_t bd = sel ? c565(0xFE00) : c565(0xFFFF);
                lcd.sprite.fillRect(bx, by, bw, bh, bg);
                lcd.sprite.drawRect(bx, by, bw, bh, bd);
                lcd.sprite.setTextDatum(textdatum_t::middle_center);
                lcd.sprite.setFont(&fonts::Font2);
                lcd.sprite.setTextColor(c565(0xFFCC), bg);
                lcd.sprite.drawString(klabels[i], bx + bw / 2, by + bh / 2);
            }

            // Bottom page bar (y: 556..598)
            uint32_t p0_bg = (s_prof_kb_page == 0) ? c565(0x05FA) : COL_BTN_BG;
            uint32_t p1_bg = (s_prof_kb_page == 1) ? c565(0x05FA) : COL_BTN_BG;
            lcd.sprite.fillRect(22,  556, 212, 42, p0_bg);
            lcd.sprite.drawRect(22,  556, 212, 42, c565(0xFFFF));
            lcd.sprite.fillRect(244, 556, 214, 42, p1_bg);
            lcd.sprite.drawRect(244, 556, 214, 42, c565(0xFFFF));
            lcd.sprite.setTextDatum(textdatum_t::middle_center);
            lcd.sprite.setFont(&fonts::Font2);
            lcd.sprite.setTextColor(c565(0xFFCC), p0_bg);
            lcd.sprite.drawString("1: MODS / ARROWS / 0-9", 128, 577);
            lcd.sprite.setTextColor(c565(0xFFCC), p1_bg);
            lcd.sprite.drawString("2: LETTERS A - Z", 351, 577);
        }
    } else if (s_prof_popup_mode == PROF_POPUP_SLIDER) {
        lcd.sprite.fillRoundRect(16, 260, 448, 250, 8, 0x0B1018);
        lcd.sprite.drawRoundRect(16, 260, 448, 250, 8, COL_CYAN);
        lcd.sprite.fillRect(22, 264, rem_w, 3, COL_CYAN);

        const char *title = "PARAMETER";
        int val = 0, min_v = 0, max_v = 86;
        const char *unit = "";
        uint32_t bar_col = c565(0x05FA);

        if (s_prof_active_slider == SLIDER_DEADZONE_D) {
            title = "NUDGE DEADZONE [D]";
            val = prof.nudge_deadzone; min_v = 0; max_v = 86; unit = "";
            bar_col = c565(0xE8EC);
        } else if (s_prof_active_slider == SLIDER_GAIN_X) {
            title = "NUDGE GAIN [X]";
            val = prof.nudge_gain_x; min_v = 0; max_v = 86; unit = "";
            bar_col = c565(0x05FA);
        } else if (s_prof_active_slider == SLIDER_GAIN_Y) {
            title = "NUDGE GAIN [Y]";
            val = prof.nudge_gain_y; min_v = 0; max_v = 86; unit = "";
            bar_col = c565(0x3A96);
        } else if (s_prof_active_slider == SLIDER_TILT_DEG) {
            title = "GYRO TILT (10..45 DEG)";
            val = std::clamp((int)prof.gyro_tilt_deg, 10, 45); min_v = 10; max_v = 45; unit = " DEG";
            bar_col = c565(0xCEE7);
        } else if (s_prof_active_slider == SLIDER_SHIFT_MS) {
            title = "SHIFT B HOLD TIME";
            val = prof.shift_hold_ms; min_v = 200; max_v = 980; unit = "ms";
            bar_col = c565(0xF206);
        }

        lcd.sprite.setTextDatum(textdatum_t::middle_left);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(c565(0xFFCC), 0x0B1018);
        lcd.sprite.drawString(title, 30, 290);

        // Close [X]
        lcd.sprite.fillRoundRect(412, 272, 40, 34, 5, COL_CORAL);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setTextColor(0xFFFFFF, COL_CORAL);
        lcd.sprite.drawString("X", 432, 289);

        // Big value readout
        char vbuf[32];
        if (max_v == 86) {
            snprintf(vbuf, sizeof(vbuf), "%d %%", (val * 100) / 86);
        } else {
            snprintf(vbuf, sizeof(vbuf), "%d%s", val, unit);
        }
        lcd.sprite.setFont(&fonts::Font4);
        lcd.sprite.setTextColor(bar_col, 0x0B1018);
        lcd.sprite.drawString(vbuf, 240, 336);

        // Interactive touch bar (x: 84..396, y: 368..412) with [-] and [+] buttons
        lcd.sprite.fillRoundRect(28, 366, 48, 48, 6, COL_BTN_BG);
        lcd.sprite.drawRoundRect(28, 366, 48, 48, 6, c565(0xFFFF));
        lcd.sprite.drawString("-", 52, 390);

        lcd.sprite.fillRoundRect(84, 374, 312, 32, 6, c565(0x4246));
        lcd.sprite.drawRoundRect(84, 374, 312, 32, 6, c565(0xEF7D));
        int fill_w = ((val - min_v) * 304) / std::max(1, (max_v - min_v));
        fill_w = std::clamp(fill_w, 4, 304);
        lcd.sprite.fillRoundRect(88, 378, fill_w, 24, 4, bar_col);

        lcd.sprite.fillRoundRect(404, 366, 48, 48, 6, COL_BTN_BG);
        lcd.sprite.drawRoundRect(404, 366, 48, 48, 6, c565(0xFFFF));
        lcd.sprite.drawString("+", 428, 390);

        // 5 Quick Preset Cells at bottom (y: 434..486)
        int presets[5] = {0, 21, 43, 64, 86};
        const char *plabels[5] = {"0%", "25%", "50%", "75%", "100%"};
        if (s_prof_active_slider == SLIDER_TILT_DEG) {
            presets[0] = 10; presets[1] = 15; presets[2] = 20; presets[3] = 30; presets[4] = 45;
            plabels[0] = "10"; plabels[1] = "15"; plabels[2] = "20"; plabels[3] = "30"; plabels[4] = "45";
        } else if (s_prof_active_slider == SLIDER_SHIFT_MS) {
            presets[0] = 300; presets[1] = 460; presets[2] = 600; presets[3] = 760; presets[4] = 900;
            plabels[0] = "300"; plabels[1] = "460"; plabels[2] = "600"; plabels[3] = "760"; plabels[4] = "900";
        }
        lcd.sprite.setFont(&fonts::Font2);
        for (int i = 0; i < 5; i++) {
            int bx = 28 + i * 86;
            int by = 436;
            bool sel = (val == presets[i]);
            uint32_t bg = sel ? bar_col : COL_BTN_BG;
            lcd.sprite.fillRoundRect(bx, by, 78, 46, 6, bg);
            lcd.sprite.drawRoundRect(bx, by, 78, 46, 6, c565(0xFFFF));
            lcd.sprite.setTextColor(sel ? 0x000000 : 0xFFFFFF, bg);
            lcd.sprite.drawString(plabels[i], bx + 39, by + 23);
        }
    } else if (s_prof_popup_mode == PROF_POPUP_VID_PID) {
        // Output Bus (BT vs USB mutually exclusive), Protocol, Small-Font Presets & Hex Keypad
        lcd.sprite.fillRoundRect(12, 96, 456, 634, 8, 0x0B1018);
        lcd.sprite.drawRoundRect(12, 96, 456, 634, 8, COL_CYAN);
        lcd.sprite.fillRect(18, 100, rem_w, 3, COL_CYAN);

        lcd.sprite.setTextDatum(textdatum_t::middle_left);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(c565(0xFFCC), 0x0B1018);
        lcd.sprite.drawString("OUTPUT BUS, MODE & VID:PID", 24, 120);

        lcd.sprite.fillRoundRect(416, 104, 42, 32, 5, COL_CORAL);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setTextColor(0xFFFFFF, COL_CORAL);
        lcd.sprite.drawString("X", 437, 120);

        // Row 1: Output Bus (Strictly Mutually Exclusive: BT vs USB Full vs USB High, y: 142..178)
        bool is_bt    = (prof.bt_enabled != 0);
        bool is_usb_1 = (!is_bt && prof.usb_speed_mode == 1);
        bool is_usb_2 = (!is_bt && prof.usb_speed_mode >= 2);

        auto draw_opt_btn = [&](int bx, int by, int bw, int bh, const char *lbl, bool active, uint32_t act_col) {
            uint32_t bg = active ? act_col : COL_BTN_BG;
            uint32_t bd = active ? c565(0xFE00) : c565(0xEF7D);
            lcd.sprite.fillRoundRect(bx, by, bw, bh, 5, bg);
            lcd.sprite.drawRoundRect(bx, by, bw, bh, 5, bd);
            lcd.sprite.setTextDatum(textdatum_t::middle_center);
            lcd.sprite.setFont(&fonts::Font0);
            lcd.sprite.setTextSize(1);
            lcd.sprite.setTextColor(0xFFFFFF, bg);
            lcd.sprite.drawString(lbl, bx + bw / 2, by + bh / 2);
        };

        draw_opt_btn(24,  142, 138, 34, "BT WIRELESS",  is_bt,    c565(0x24BE));
        draw_opt_btn(171, 142, 138, 34, "USB FULL-SPD", is_usb_1, c565(0x04B1));
        draw_opt_btn(318, 142, 138, 34, "USB HIGH-SPD", is_usb_2, c565(0x24BE));

        // Row 2: Emulation Mode (STD HID/KB vs X-INPUT vs PS4/DS4, y: 182..216)
        bool is_std = (!prof.xinput_mode && !prof.ps_mode);
        bool is_xin = (prof.xinput_mode != 0);
        bool is_ps  = (prof.ps_mode != 0);

        draw_opt_btn(24,  182, 138, 34, "STD HID / KB", is_std, c565(0x04B1));
        draw_opt_btn(171, 182, 138, 34, "X-INPUT MODE", is_xin, c565(0x04B1));
        draw_opt_btn(318, 182, 138, 34, "PS / DS4 MODE", is_ps, c565(0x04B1));

        // Section 2: 8 Preset Cells with SMALL Font0 (2x4 Grid, y: 224..364)
        for (int i = 0; i < 8; i++) {
            int col = i % 2;
            int row = i / 2;
            int bx = 24 + col * 222;
            int by = 224 + row * 35;
            bool sel = (prof.vid == k_vid_pid_presets[i].vid && prof.pid == k_vid_pid_presets[i].pid);
            uint32_t bg = sel ? c565(0x04B1) : 0x162030;
            uint32_t bd = sel ? c565(0xFE00) : c565(0xEF7D);
            lcd.sprite.fillRoundRect(bx, by, 210, 30, 5, bg);
            lcd.sprite.drawRoundRect(bx, by, 210, 30, 5, bd);
            lcd.sprite.setTextDatum(textdatum_t::middle_center);
            lcd.sprite.setFont(&fonts::Font0);
            lcd.sprite.setTextSize(1);
            lcd.sprite.setTextColor(c565(0xFFCC), bg);
            lcd.sprite.drawString(k_vid_pid_presets[i].label, bx + 105, by + 15);
        }

        // Section 3: Clickable [VID: XXXX] and [PID: XXXX] boxes + Compact Hex Keypad
        render_vid_pid_hex_boxes_only(prof);
        UIKeyboard::render_hex_pad(lcd.sprite, 24, 426);

        // Done / Apply Button (y: 576..618)
        lcd.sprite.fillRoundRect(24, 578, 432, 42, 6, COL_GREEN_BG);
        lcd.sprite.drawRoundRect(24, 578, 432, 42, 6, COL_GREEN);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextSize(1);
        lcd.sprite.setTextColor(COL_GREEN, COL_GREEN_BG);
        lcd.sprite.drawString("APPLY & CLOSE", 240, 599);

        // Section 4: Live Selected Mode Indicator & Bluetooth MAC Address
        const char *mode_str = "BLE MODE";
        uint32_t mode_col = c565(0x24BE);

        if (!prof.bt_enabled) {
            if (prof.usb_speed_mode >= 2) {
                mode_str = "USB HS MODE";
                mode_col = COL_CYAN;
            } else {
                mode_str = "USB MODE";
                mode_col = c565(0x04B1);
            }
        } else {
            if (prof.xinput_mode || prof.vid == 0x045E) {
                mode_str = "BT XBOX MODE";
                mode_col = c565(0xFE00);
            } else {
                mode_str = "BLE MODE";
                mode_col = c565(0x24BE);
            }
        }

        // Mode Pill Frame (y: 630..668, h=38)
        lcd.sprite.fillRoundRect(24, 630, 432, 38, 5, 0x141C2B);
        lcd.sprite.drawRoundRect(24, 630, 432, 38, 5, mode_col);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font4);
        lcd.sprite.setTextSize(1);
        lcd.sprite.setTextColor(mode_col, 0x141C2B);
        lcd.sprite.drawString(mode_str, 240, 649);

        // MAC Address (when Bluetooth is active)
        if (prof.bt_enabled) {
            char mac_str[24] = {0};
            uint8_t edit_idx = ProfileMapper::get_editing_index();
            uint8_t target_slot = (edit_idx == 0) ? 0 : (edit_idx == 1 ? 1 : BleManager::get_active_slot());
            BleManager::get_slot_mac_str(target_slot, mac_str, sizeof(mac_str));

            char mac_display[36];
            snprintf(mac_display, sizeof(mac_display), "MAC: %s", mac_str);

            lcd.sprite.setTextDatum(textdatum_t::middle_center);
            lcd.sprite.setFont(&fonts::Font0);
            lcd.sprite.setTextSize(2);
            lcd.sprite.setTextColor(c565(0xEF7D), 0x0B1018);
            lcd.sprite.drawString(mac_display, 240, 690);
        }

    } else if (s_prof_popup_mode == PROF_POPUP_NAME) {
        lcd.sprite.fillRoundRect(12, 44, 456, 634, 8, 0x0B1018);
        lcd.sprite.drawRoundRect(12, 44, 456, 634, 8, COL_CYAN);
        lcd.sprite.fillRect(18, 48, rem_w, 3, COL_CYAN);

        lcd.sprite.setTextDatum(textdatum_t::middle_left);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(c565(0xFFCC), 0x0B1018);
        lcd.sprite.drawString("EDIT PROFILE & BT NAME", 24, 68);

        lcd.sprite.fillRoundRect(416, 52, 42, 28, 5, COL_CORAL);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setTextColor(0xFFFFFF, COL_CORAL);
        lcd.sprite.drawString("X", 437, 66);

        // Labels above boxes
        lcd.sprite.setTextDatum(textdatum_t::bottom_left);
        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextSize(1);
        lcd.sprite.setTextColor((s_prof_name_field_focus == 0) ? COL_CYAN : 0x888888, 0x0B1018);
        lcd.sprite.drawString("PROFILE NAME (MAX 36):", 22, 98);

        lcd.sprite.setTextColor((s_prof_name_field_focus == 1) ? COL_CYAN : 0x888888, 0x0B1018);
        lcd.sprite.drawString("BT BROADCAST NAME (MAX 24):", 22, 156);

        // Editable Text Fields (18, 100, 444, 40) and (18, 158, 444, 40)
        render_prof_name_input_boxes_only();

        // 4 Quick Preset Chips (2x2 Grid, y: 206..264)
        for (int i = 0; i < 4; i++) {
            int col = i % 2;
            int row = i / 2;
            int bx = 18 + col * 226;
            int by = 206 + row * 30;
            const char *preset_text = k_profile_name_presets[i];
            bool sel = (strcmp(s_prof_edit_bt_name, preset_text) == 0 ||
                        strcmp(s_prof_edit_name, preset_text) == 0);
            uint32_t bg = sel ? c565(0x04B1) : 0x162030;
            uint32_t bd = sel ? c565(0xFE00) : COL_PANEL_BD;
            lcd.sprite.fillRoundRect(bx, by, 220, 26, 4, bg);
            lcd.sprite.drawRoundRect(bx, by, 220, 26, 4, bd);
            lcd.sprite.setTextDatum(textdatum_t::middle_center);
            lcd.sprite.setFont(&fonts::Font0);
            lcd.sprite.setTextSize(1);
            lcd.sprite.setTextColor(c565(0xFFCC), bg);
            lcd.sprite.drawString(preset_text, bx + 110, by + 13);
        }

        // Shared On-Screen QWERTY Keyboard (y: 270..526)
        UIKeyboard::render_qwerty(lcd.sprite, 18, 270, s_prof_kb_caps);

        // Action Buttons: CANCEL & APPLY (y: 534..574, h=40)
        lcd.sprite.fillRoundRect(18, 534, 214, 40, 5, COL_BTN_BG);
        lcd.sprite.drawRoundRect(18, 534, 214, 40, 5, COL_CORAL);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextSize(1);
        lcd.sprite.setTextColor(COL_CORAL, COL_BTN_BG);
        lcd.sprite.drawString("CANCEL", 125, 554);

        lcd.sprite.fillRoundRect(248, 534, 214, 40, 5, COL_GREEN_BG);
        lcd.sprite.drawRoundRect(248, 534, 214, 40, 5, COL_GREEN);
        lcd.sprite.setTextColor(COL_GREEN, COL_GREEN_BG);
        lcd.sprite.drawString("APPLY & SAVE", 355, 554);

        // Row: TOUCH PLUNGER Assignment Button (y: 580..620, h=40)
        int pbx = 18, pby = 580, pbw = 444, pbh = 40;
        lcd.sprite.fillRoundRect(pbx, pby, pbw, pbh, 5, COL_BTN_BG);
        lcd.sprite.drawRoundRect(pbx, pby, pbw, pbh, 5, COL_CYAN);

        // 3 concentric hollow circles (light neon blue gradient, representing touch plunger)
        int tcx = pbx + 24;
        int tcy = pby + pbh / 2;
        lcd.sprite.drawCircle(tcx, tcy, 11, 0x0088EE); // inner rim
        lcd.sprite.drawCircle(tcx, tcy, 12, 0x80F4FF); // glowing bright center core
        lcd.sprite.drawCircle(tcx, tcy, 13, 0x00CCFF); // outer rim

        // Text beside circle symbol
        lcd.sprite.setTextDatum(textdatum_t::middle_left);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextSize(1);
        lcd.sprite.setTextColor(0xFFFFFF, COL_BTN_BG);
        lcd.sprite.drawString("TOUCH PLUNGER", pbx + 46, tcy);

        // Current assigned target badge on the right (Pill shape)
        mapped_action_t pact = (mapped_action_t)prof.plunger_action;
        const char *pact_label = (pact == ACT_NONE) ? "DISABLED" : ProfileMapper::get_action_label(pact);
        int badge_w = 166, badge_h = 28;
        int badge_x = pbx + pbw - badge_w - 8;
        int badge_y = pby + (pbh - badge_h) / 2;
        lcd.sprite.fillRoundRect(badge_x, badge_y, badge_w, badge_h, badge_h / 2, c565(0xF206));
        lcd.sprite.drawRoundRect(badge_x, badge_y, badge_w, badge_h, badge_h / 2, c565(0xFE00));
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextSize(1);
        lcd.sprite.setTextColor(c565(0xFFCC), c565(0xF206));
        lcd.sprite.drawString(pact_label, badge_x + badge_w / 2, badge_y + badge_h / 2);

        // Bottom Action Button (y: 626..666, h=40)
        uint8_t cur_idx = ProfileMapper::get_editing_index();
        if (cur_idx >= 3) {
            // Delete Profile (Red background, Black text)
            lcd.sprite.fillRoundRect(18, 626, 444, 40, 5, 0xEF4444);
            lcd.sprite.drawRoundRect(18, 626, 444, 40, 5, 0xB91C1C);
            lcd.sprite.setTextDatum(textdatum_t::middle_center);
            lcd.sprite.setFont(&fonts::Font2);
            lcd.sprite.setTextSize(1);
            lcd.sprite.setTextColor(0x000000, 0xEF4444);
            lcd.sprite.drawString("DELETE PROFILE", 240, 646);
        } else if (cur_idx == 0) {
            // Restore Default (Map 01 exclusive)
            lcd.sprite.fillRoundRect(18, 626, 444, 40, 5, 0x2C1D06);
            lcd.sprite.drawRoundRect(18, 626, 444, 40, 5, COL_AMBER);
            lcd.sprite.setTextDatum(textdatum_t::middle_center);
            lcd.sprite.setFont(&fonts::Font2);
            lcd.sprite.setTextSize(1);
            lcd.sprite.setTextColor(COL_AMBER, 0x2C1D06);
            lcd.sprite.drawString("RESTORE DEFAULT (MAP 01 XBOX)", 240, 646);
        } else {
            // Base profile 2 or 3 (Protected)
            lcd.sprite.fillRoundRect(18, 626, 444, 40, 5, 0x101722);
            lcd.sprite.drawRoundRect(18, 626, 444, 40, 5, 0x334155);
            lcd.sprite.setTextDatum(textdatum_t::middle_center);
            lcd.sprite.setFont(&fonts::Font0);
            lcd.sprite.setTextSize(1);
            lcd.sprite.setTextColor(0x64748B, 0x101722);
            lcd.sprite.drawString("BASE PROFILE (PROTECTED - CANNOT DELETE)", 240, 646);
        }
    } else if (s_prof_popup_mode == PROF_POPUP_PLUNGER) {
        lcd.sprite.fillRoundRect(12, 112, 456, 368, 8, 0x0B1018);
        lcd.sprite.drawRoundRect(12, 112, 456, 368, 8, COL_CYAN);
        lcd.sprite.fillRect(18, 116, rem_w, 3, COL_CYAN);

        // Header: 3 concentric circles + Title
        int icx = 36, icy = 142;
        lcd.sprite.drawCircle(icx, icy, 11, 0x0088EE);
        lcd.sprite.drawCircle(icx, icy, 12, 0x80F4FF);
        lcd.sprite.drawCircle(icx, icy, 13, 0x00CCFF);

        lcd.sprite.setTextDatum(textdatum_t::middle_left);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(c565(0xFFCC), 0x0B1018);
        lcd.sprite.drawString("TOUCH PLUNGER SOURCE", 56, 142);

        // [X] Close button
        lcd.sprite.fillRoundRect(416, 122, 42, 34, 5, COL_CORAL);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setTextColor(0xFFFFFF, COL_CORAL);
        lcd.sprite.drawString("X", 437, 139);

        // Subtitle
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextSize(1);
        lcd.sprite.setTextColor(COL_CYAN, 0x0B1018);
        lcd.sprite.drawString("SELECT ANALOG AXIS OR TRIGGER FOR VIRTUAL PLUNGER", 240, 172);

        // 10 Analog Sources (5 rows x 2 cols, y: 190..410, h=38)
        for (int i = 0; i < 10; i++) {
            int col = i % 2;
            int row = i / 2;
            int bx = 22 + col * 222;
            int by = 190 + row * 44;
            int bw = 214;
            int bh = 38;
            bool sel = (prof.plunger_action == (uint8_t)k_popup_plunger_actions[i]);
            uint32_t bg = sel ? c565(0xF206) : 0x162030;
            uint32_t bd = sel ? c565(0xFE00) : c565(0xEF7D);
            lcd.sprite.fillRoundRect(bx, by, bw, bh, 19, bg);
            lcd.sprite.drawRoundRect(bx, by, bw, bh, 19, bd);
            lcd.sprite.setTextDatum(textdatum_t::middle_center);
            lcd.sprite.setFont(&fonts::Font0);
            lcd.sprite.setTextSize(1);
            lcd.sprite.setTextColor(sel ? c565(0xFFCC) : 0xE2E8F0, bg);
            lcd.sprite.drawString(k_popup_plunger_labels[i], bx + bw / 2, by + bh / 2);
        }

        // Row 5: Disabled / Off & Back to Name Menu (y: 418..456, h=38)
        bool off_sel = (prof.plunger_action == (uint8_t)ACT_NONE);
        uint32_t off_bg = off_sel ? COL_CORAL : 0x162030;
        uint32_t off_bd = off_sel ? 0xFFFFFF : COL_CORAL;
        lcd.sprite.fillRoundRect(22, 418, 214, 38, 19, off_bg);
        lcd.sprite.drawRoundRect(22, 418, 214, 38, 19, off_bd);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextSize(1);
        lcd.sprite.setTextColor(off_sel ? 0x000000 : COL_CORAL, off_bg);
        lcd.sprite.drawString("DISABLED / OFF", 129, 437);

        lcd.sprite.fillRoundRect(244, 418, 214, 38, 19, COL_BTN_BG);
        lcd.sprite.drawRoundRect(244, 418, 214, 38, 19, COL_CYAN);
        lcd.sprite.setTextColor(COL_CYAN, COL_BTN_BG);
        lcd.sprite.drawString("BACK TO NAME MENU", 351, 437);
    } else if (s_prof_popup_mode == PROF_POPUP_BT_NOTICE) {
        int rem_bar = std::clamp((int)(420LL * (timeout_limit_us - elapsed_us) / timeout_limit_us), 0, 420);
        lcd.sprite.fillRoundRect(24, 190, 432, 396, 8, 0x0B1018);
        lcd.sprite.drawRoundRect(24, 190, 432, 396, 8, COL_AMBER);
        lcd.sprite.fillRect(30, 194, rem_bar, 3, COL_AMBER);

        // Header Title
        lcd.sprite.setTextDatum(textdatum_t::middle_left);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextSize(1);
        lcd.sprite.setTextColor(COL_AMBER, 0x0B1018);
        lcd.sprite.drawString("BT BROADCAST NAME CHANGED", 36, 214);

        // Close button [X]
        lcd.sprite.fillRoundRect(410, 198, 38, 28, 5, COL_CORAL);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setTextColor(0xFFFFFF, COL_CORAL);
        lcd.sprite.drawString("X", 429, 212);

        // Active name line
        char n_line[48];
        snprintf(n_line, sizeof(n_line), "New Name: \"%.24s\"", prof.bt_name);
        lcd.sprite.setTextDatum(textdatum_t::middle_left);
        lcd.sprite.setTextColor(COL_GREEN, 0x0B1018);
        lcd.sprite.drawString(n_line, 36, 246);

        // Guidance text
        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextSize(1);
        lcd.sprite.setTextColor(0xCBD5E1, 0x0B1018);
        lcd.sprite.drawString("Meta Quest, Android & Windows cache Bluetooth", 36, 274);
        lcd.sprite.drawString("device names and controller button maps.", 36, 290);

        lcd.sprite.setTextColor(COL_CYAN, 0x0B1018);
        lcd.sprite.drawString("Action required on your host device:", 36, 318);

        lcd.sprite.setTextColor(0xE2E8F0, 0x0B1018);
        lcd.sprite.drawString("1. Open Host Bluetooth Settings", 46, 338);
        lcd.sprite.drawString("2. Unpair / Forget the old PBWZ controller", 46, 356);
        lcd.sprite.drawString("3. Scan & Pair with the new controller name", 46, 374);

        lcd.sprite.setTextColor(0x64748B, 0x0B1018);
        lcd.sprite.drawString("(ESP updated on-the-fly. Reboot is optional)", 36, 404);

        // Action Buttons at bottom (y: 526..572)
        lcd.sprite.fillRoundRect(36, 526, 194, 46, 5, 0x2A1014);
        lcd.sprite.drawRoundRect(36, 526, 194, 46, 5, COL_CORAL);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(COL_CORAL, 0x2A1014);
        lcd.sprite.drawString("REBOOT NOW", 133, 549);

        int rem_s = std::max(0, (int)((timeout_limit_us - elapsed_us) / 1000000LL));
        char c_buf[24];
        snprintf(c_buf, sizeof(c_buf), "CONTINUE (%ds)", rem_s);
        lcd.sprite.fillRoundRect(242, 526, 194, 46, 5, COL_GREEN_BG);
        lcd.sprite.drawRoundRect(242, 526, 194, 46, 5, COL_GREEN);
        lcd.sprite.setTextColor(COL_GREEN, COL_GREEN_BG);
        lcd.sprite.drawString(c_buf, 339, 549);
    } else if (s_prof_popup_mode == PROF_POPUP_SLOT1_LOCKED) {
        int rem_bar = std::clamp((int)(420LL * (timeout_limit_us - elapsed_us) / timeout_limit_us), 0, 420);
        uint8_t edit_idx = ProfileMapper::get_editing_index();
        bool is_map1 = (edit_idx == 0);
        uint32_t accent_col = is_map1 ? COL_GREEN : COL_CYAN;

        lcd.sprite.fillRoundRect(24, 180, 432, 420, 8, 0x0B1018);
        lcd.sprite.drawRoundRect(24, 180, 432, 420, 8, accent_col);
        lcd.sprite.fillRect(30, 184, rem_bar, 3, accent_col);

        // Header Title
        lcd.sprite.setTextDatum(textdatum_t::middle_left);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextSize(1);
        lcd.sprite.setTextColor(accent_col, 0x0B1018);
        char h_title[40];
        snprintf(h_title, sizeof(h_title), "SLOT %d / MAP %02d IS LOCKED", edit_idx + 1, edit_idx + 1);
        lcd.sprite.drawString(h_title, 36, 204);

        // Close button [X]
        lcd.sprite.fillRoundRect(410, 188, 38, 28, 5, COL_CORAL);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setTextColor(0xFFFFFF, COL_CORAL);
        lcd.sprite.drawString("X", 429, 202);

        // Subtitle line
        lcd.sprite.setTextDatum(textdatum_t::middle_left);
        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextSize(1);
        lcd.sprite.setTextColor(COL_CYAN, 0x0B1018);
        if (is_map1) {
            lcd.sprite.drawString("Xbox Base Template (Model 1914 / Series X):", 36, 230);
            lcd.sprite.setTextColor(0xE2E8F0, 0x0B1018);
            lcd.sprite.drawString("Hardware ID:   045E:0B13 (Xbox Series X|S)", 36, 252);
            lcd.sprite.drawString("BT Broadcast:  \"Xbox Wireless Controller\"", 36, 270);
            lcd.sprite.drawString("Protocol:      X-Input BLE + Swift Pair Beacon", 36, 288);
            lcd.sprite.drawString("Active Bank:   BLE Slot 1 (Xbox Hardware MAC)", 36, 306);
        } else if (edit_idx == 1) {
            lcd.sprite.drawString("BLE Standard Base Template (Pinball FX VR):", 36, 230);
            lcd.sprite.setTextColor(0xE2E8F0, 0x0B1018);
            lcd.sprite.drawString("Hardware ID:   303A:8001 (Standard HID Pinball)", 36, 252);
            lcd.sprite.drawString("BT Broadcast:  \"X-Arcade\"", 36, 270);
            lcd.sprite.drawString("Protocol:      Standard BLE HID + KB Emulation", 36, 288);
            lcd.sprite.drawString("Active Bank:   BLE Slot 2 (Isolated MAC)", 36, 306);
        } else if (edit_idx == 3) {
            lcd.sprite.drawString("USB Standard Base Template (Full-Speed 12M):", 36, 230);
            lcd.sprite.setTextColor(0xE2E8F0, 0x0B1018);
            lcd.sprite.drawString("Hardware ID:   303A:8001 (PBWZ USB STD)", 36, 252);
            lcd.sprite.drawString("Bus & Polling: USB Full-Speed (12 Mbps, 1000 Hz)", 36, 270);
            lcd.sprite.drawString("Protocol:      Standard USB HID Gamepad", 36, 288);
            lcd.sprite.drawString("Status:        No BLE Slot (Radio Sleep/Idle)", 36, 306);
        } else if (edit_idx == 4) {
            lcd.sprite.drawString("USB High-Speed Base Template (High-Speed 480M):", 36, 230);
            lcd.sprite.setTextColor(0xE2E8F0, 0x0B1018);
            lcd.sprite.drawString("Hardware ID:   303A:8002 (PBWZ USB HS)", 36, 252);
            lcd.sprite.drawString("Bus & Polling: USB High-Speed (480 Mbps, 2000 Hz)", 36, 270);
            lcd.sprite.drawString("Protocol:      High-Speed USB HID Gamepad", 36, 288);
            lcd.sprite.drawString("Status:        No BLE Slot (Radio Sleep/Idle)", 36, 306);
        } else {
            lcd.sprite.drawString("Locked Base Controller Template:", 36, 230);
            lcd.sprite.setTextColor(0xE2E8F0, 0x0B1018);
            lcd.sprite.drawString("Hardware ID:   Standard Factory Preset", 36, 252);
            lcd.sprite.drawString("Status:        Protected Base Template", 36, 270);
        }

        lcd.sprite.drawFastHLine(36, 324, 408, COL_PANEL_BD);

        // Explanation text
        lcd.sprite.setTextColor(COL_AMBER, 0x0B1018);
        lcd.sprite.drawString("Why is this profile locked?", 36, 340);

        lcd.sprite.setTextColor(0xCBD5E1, 0x0B1018);
        if (is_map1) {
            lcd.sprite.drawString("This template is bit-exact tuned for Meta Quest", 36, 358);
            lcd.sprite.drawString("Horizon OS and Windows Xbox Controller drivers.", 36, 374);
            lcd.sprite.drawString("It requires zero tuning and works out-of-the-box.", 36, 390);
        } else if (edit_idx == 1) {
            lcd.sprite.drawString("This template is pre-configured with X-Arcade keys", 36, 358);
            lcd.sprite.drawString("for native compatibility with Pinball FX VR on Quest.", 36, 374);
            lcd.sprite.drawString("It guarantees flawless pairing without driver conflicts.", 36, 390);
        } else if (edit_idx == 3) {
            lcd.sprite.drawString("Pre-configured USB Full-Speed standard template.", 36, 358);
            lcd.sprite.drawString("Operates at 1000 Hz max standard polling on PC & Quest.", 36, 374);
            lcd.sprite.drawString("BLE radio is completely asleep to save latency & power.", 36, 390);
        } else if (edit_idx == 4) {
            lcd.sprite.drawString("High-Speed 480 Mbps UTMI PHY pro template.", 36, 358);
            lcd.sprite.drawString("Ultra-low latency 2000 Hz gaming report engine.", 36, 374);
            lcd.sprite.drawString("Zero wireless interference and zero jitter.", 36, 390);
        } else {
            lcd.sprite.drawString("This base profile is protected against accidental edits.", 36, 358);
            lcd.sprite.drawString("Use [CREATE COPY] or Debug UART mode 10 to customize.", 36, 374);
        }

        lcd.sprite.setTextColor(COL_GREEN, 0x0B1018);
        lcd.sprite.drawString("Need custom buttons, nudge or deadzones?", 36, 418);
        lcd.sprite.setTextColor(COL_AMBER, 0x0B1018);
        lcd.sprite.drawString("Tap [CREATE COPY] or [NEW] to edit a personal clone!", 36, 436);

        // Bottom Action Buttons: [CREATE COPY] (36..230) and [UNDERSTOOD] (242..444)
        lcd.sprite.fillRoundRect(36, 532, 194, 48, 6, 0x1A2E1A);
        lcd.sprite.drawRoundRect(36, 532, 194, 48, 6, COL_GREEN);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(COL_GREEN, 0x1A2E1A);
        lcd.sprite.drawString("CREATE COPY", 133, 556);

        lcd.sprite.fillRoundRect(242, 532, 202, 48, 6, 0x1E293B);
        lcd.sprite.drawRoundRect(242, 532, 202, 48, 6, 0x64748B);
        lcd.sprite.setTextColor(0xE2E8F0, 0x1E293B);
        lcd.sprite.drawString("UNDERSTOOD", 343, 556);
    } else if (s_prof_popup_mode == PROF_POPUP_NAME_EMPTY_WARN) {
        int rem_bar = std::clamp((int)(420LL * (timeout_limit_us - elapsed_us) / timeout_limit_us), 0, 420);
        lcd.sprite.fillRoundRect(24, 200, 432, 290, 8, 0x0B1018);
        lcd.sprite.drawRoundRect(24, 200, 432, 290, 8, COL_CORAL);
        lcd.sprite.fillRect(30, 204, rem_bar, 3, COL_CORAL);

        // Header Title
        lcd.sprite.setTextDatum(textdatum_t::middle_left);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextSize(1);
        lcd.sprite.setTextColor(COL_CORAL, 0x0B1018);
        lcd.sprite.drawString("INVALID PROFILE NAME", 36, 224);

        // Close button [X]
        lcd.sprite.fillRoundRect(410, 208, 38, 28, 5, COL_CORAL);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setTextColor(0xFFFFFF, COL_CORAL);
        lcd.sprite.drawString("X", 429, 222);

        // Warning message
        lcd.sprite.setTextDatum(textdatum_t::middle_left);
        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextSize(1);
        lcd.sprite.setTextColor(0xE2E8F0, 0x0B1018);
        lcd.sprite.drawString("Profile Name and Bluetooth Broadcast Name", 36, 260);
        lcd.sprite.drawString("cannot be left empty!", 36, 280);
        lcd.sprite.setTextColor(COL_CYAN, 0x0B1018);
        lcd.sprite.drawString("Both text fields must contain at least 1 character.", 36, 310);
        lcd.sprite.drawString("Please enter valid names before saving.", 36, 330);

        // [OK / RETURN] button (36, 420, 408, 48)
        lcd.sprite.fillRoundRect(36, 420, 408, 48, 6, 0x2A1014);
        lcd.sprite.drawRoundRect(36, 420, 408, 48, 6, COL_CORAL);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(COL_CORAL, 0x2A1014);
        lcd.sprite.drawString("OK / RETURN TO EDITOR", 240, 444);
    }

    lcd.sprite.setFont(&fonts::Font0);
    lcd.sprite.setTextSize(1);
}

static void render_menu_profiles(bool full_redraw) {
    int64_t now_us = esp_timer_get_time();

    // Auto-close popup after timeout of inactivity
    int64_t timeout_limit_us = (s_prof_popup_mode == PROF_POPUP_BT_NOTICE || s_prof_popup_mode == PROF_POPUP_SLOT1_LOCKED || s_prof_popup_mode == PROF_POPUP_NAME_EMPTY_WARN) ? PROF_NOTICE_TIMEOUT_US : PROF_POPUP_TIMEOUT_US;
    if (s_prof_popup_mode != PROF_POPUP_NONE) {
        if ((now_us - s_prof_popup_last_touch_us) >= timeout_limit_us) {
            s_prof_popup_mode = PROF_POPUP_NONE;
            s_prof_popup_dirty = false;
            full_redraw = true;
        }
    }

    controller_profile_t &prof = ProfileMapper::get_editing_profile();
    bool shift_live = ProfileMapper::is_shift_mode_active();
    static bool s_prev_shift_live = false;
    if (shift_live != s_prev_shift_live) {
        s_prev_shift_live = shift_live;
        if (s_prof_popup_mode == PROF_POPUP_NONE) {
            full_redraw = true;
        }
    }

    // Fast path: when layout is clean, refresh live Nudge & Gyro animations in regions not covered by a modal!
    if (!full_redraw) {
        if (s_prof_popup_mode == PROF_POPUP_NONE || s_prof_popup_mode == PROF_POPUP_SLIDER) {
            render_nudge_panel_live(prof, false);
            render_gyro_water_bubble_only(prof, false);
        } else if (s_prof_popup_mode != PROF_POPUP_VID_PID) {
            render_gyro_water_bubble_only(prof, false);
        }
        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextSize(1);
        return;
    }

    // ========================================================================
    // 1. TOP ACTION BAR (BACK / NEW / SELECT / SAVE)
    // ========================================================================
    lcd.sprite.fillScreen(0x000000);
    lcd.sprite.setTextDatum(textdatum_t::top_left);
    lcd.sprite.setFont(&fonts::Font0);

    bool flash_active = ((now_us - s_prof_banner_flash_us) < 900000LL);
    bool is_selected_prof = (ProfileMapper::get_editing_index() == ProfileMapper::get_active_index());

    // Back button (0, 0, 60, 60): call menu(0), use changes temporarily in RAM
    lcd.sprite.drawRoundRect(0, 0, 60, 60, 6, c565(0xFFFF));
    lcd.sprite.drawBitmap(17, 10, image_ButtonLeft_call_menu_0__use_changes_temporarely_not_save_on_exit__bits, 24, 42, c565(0xFFFF));

    // NEW button (68, 0, 100, 60): new profile from hardcoded default template
    if (flash_active && s_prof_banner_flash_type == 1) {
        lcd.sprite.fillRoundRect(68, 0, 100, 60, 6, c565(0x04B1));
    }
    lcd.sprite.drawRoundRect(68, 0, 100, 60, 6, c565(0xFFFF));
    lcd.sprite.setTextColor(c565(0xFFFF));
    lcd.sprite.setTextSize(4);
    lcd.sprite.drawString("NEW", 84, 17);

    // SELECT button (170, 0, 170, 60): select & activate current profile, store in bootstrap
    if ((flash_active && s_prof_banner_flash_type == 2) || is_selected_prof) {
        lcd.sprite.fillRoundRect(171, 1, 168, 58, 5, is_selected_prof ? c565(0x1167) : c565(0x04B1));
    }
    lcd.sprite.drawRoundRect(170, 0, 170, 60, 6, is_selected_prof ? c565(0x05FA) : c565(0xFFFF));
    lcd.sprite.setTextColor(c565(0xFFFF));
    lcd.sprite.setTextSize(4);
    lcd.sprite.drawString("SELECT", 183, 17);

    int cur_edit_idx     = ProfileMapper::get_editing_index();
    bool is_locked_prof  = ProfileMapper::is_profile_locked(cur_edit_idx);
    bool is_slot1_locked = (cur_edit_idx == 0) && is_locked_prof;
    bool is_slot2_locked = (cur_edit_idx == 1) && is_locked_prof;
    bool is_slot4_locked = (cur_edit_idx == 3) && is_locked_prof;
    bool is_slot5_locked = (cur_edit_idx == 4) && is_locked_prof;

    // SAVE button (342, 0, 138, 60): overwrite profile with actual settings in flash
    if (is_locked_prof) {
        lcd.sprite.fillRoundRect(342, 0, 138, 60, 6, 0x1E293B);
        lcd.sprite.drawRoundRect(342, 0, 138, 60, 6, 0x475569);
        lcd.sprite.setTextColor(0x64748B);
    } else {
        if (flash_active && s_prof_banner_flash_type == 3) {
            lcd.sprite.fillRoundRect(342, 0, 138, 60, 6, c565(0x04B1));
        }
        lcd.sprite.drawRoundRect(342, 0, 138, 60, 6, c565(0xFFFF));
        lcd.sprite.setTextColor(c565(0xFFFF));
    }
    lcd.sprite.setTextSize(4);
    lcd.sprite.drawString("SAVE", 363, 16);

    // ========================================================================
    // 2. PROFILE HEADER PANEL (y: 66..167)
    // ========================================================================
    uint32_t header_bg = is_slot1_locked ? 0x072B15 : (is_slot2_locked ? 0x082530 : (is_slot4_locked ? 0x1A1035 : (is_slot5_locked ? 0x2B0D15 : c565(0x1167))));
    uint32_t header_bd = is_slot1_locked ? COL_GREEN : (is_slot2_locked ? COL_CYAN : (is_slot4_locked ? 0x9D4EDD : (is_slot5_locked ? 0xFF3366 : c565(0xEF7D))));
    lcd.sprite.fillRoundRect(1, 67, 477, 100, 5, header_bg);
    lcd.sprite.drawRoundRect(0, 66, 479, 101, 6, header_bd);

    // Profile Name (17, 81) - Max 36 characters
    if (is_slot1_locked) {
        lcd.sprite.setTextColor(COL_GREEN);
        lcd.sprite.setTextSize(2);
        lcd.sprite.drawString("Xbox Wireless Controller [LOCKED]", 17, 81);
    } else if (is_slot2_locked) {
        lcd.sprite.setTextColor(COL_CYAN);
        lcd.sprite.setTextSize(2);
        lcd.sprite.drawString("PinballFX X-Arcade [LOCKED]", 17, 81);
    } else if (is_slot4_locked) {
        lcd.sprite.setTextColor(0xDF80FF);
        lcd.sprite.setTextSize(2);
        lcd.sprite.drawString("USB Standard Pinball [LOCKED]", 17, 81);
    } else if (is_slot5_locked) {
        lcd.sprite.setTextColor(0xFF6688);
        lcd.sprite.setTextSize(2);
        lcd.sprite.drawString("USB High-Speed Pinball [LOCKED]", 17, 81);
    } else {
        char clean_name[PROFILE_NAME_MAX_LEN + 1];
        snprintf(clean_name, sizeof(clean_name), "%.36s", prof.name);
        lcd.sprite.setTextSize(2);
        if (g_cfg.debug_uart_level >= 10 && (cur_edit_idx == 0 || cur_edit_idx == 1 || cur_edit_idx == 3 || cur_edit_idx == 4)) {
            char unlocked_name[48];
            snprintf(unlocked_name, sizeof(unlocked_name), "%.24s [UNLOCKED]", prof.name);
            lcd.sprite.setTextColor(COL_AMBER);
            lcd.sprite.drawString(unlocked_name, 17, 81);
        } else {
            lcd.sprite.setTextColor(c565(0xEF7D));
            lcd.sprite.drawString(clean_name, 17, 81);
        }
    }

    // Left Arrow Button: decrease map[index]
    lcd.sprite.fillRoundRect(1, 107, 58, 58, 5, c565(0x3128));
    lcd.sprite.drawRoundRect(0, 107, 60, 60, 6, c565(0xEF7D));
    lcd.sprite.drawBitmap(17, 118, image_arrow_curved_left_down_decrease_map_index__bits, 25, 35, c565(0xFFFF));

    // "Map" + Profile Number "01"
    lcd.sprite.setTextColor(c565(0xFFCC));
    lcd.sprite.setTextSize(4);
    lcd.sprite.drawString("Map", 72, 127);

    char map_idx_str[8];
    snprintf(map_idx_str, sizeof(map_idx_str), "%02u", (unsigned int)(ProfileMapper::get_editing_index() + 1));
    lcd.sprite.setTextSize(6);
    lcd.sprite.drawString(map_idx_str, 154, 113);

    // Right Arrow Button: increment map[index]
    lcd.sprite.fillRoundRect(420, 107, 58, 59, 5, c565(0x3128));
    lcd.sprite.drawRect(438, 124, 1, 1, c565(0x3128));
    lcd.sprite.drawRoundRect(419, 106, 60, 61, 6, c565(0xEF7D));
    lcd.sprite.drawBitmap(435, 116, image_arrow_curved_right_up_increment_map_index__bits, 30, 42, c565(0xFFFF));

    // Sub-panel for VID:PID, USB, PS, x-input, BT (230, 106, 181, 56)
    uint32_t subpanel_bg = is_locked_prof ? 0x0A2A1C : c565(0x3A05);
    lcd.sprite.fillRoundRect(230, 106, 181, 56, 6, subpanel_bg);
    if (is_locked_prof) {
        lcd.sprite.drawRoundRect(229, 105, 183, 58, 6, header_bd);
    }

    // VID:PID Box (231, 107, 131, 25)
    lcd.sprite.drawRoundRect(231, 107, 131, 25, 5, c565(0xEF7D));
    char vid_str[8], pid_str[8];
    snprintf(vid_str, sizeof(vid_str), "%04X", prof.vid);
    snprintf(pid_str, sizeof(pid_str), "%04X", prof.pid);
    lcd.sprite.setTextColor(c565(0xEF7D));
    lcd.sprite.setTextSize(2);
    lcd.sprite.drawString(vid_str, 241, 113);
    lcd.sprite.setTextSize(3);
    lcd.sprite.drawString(":", 289, 109);
    lcd.sprite.setTextSize(2);
    lcd.sprite.drawString(pid_str, 305, 113);

    // USB Indicator (366, 107, 44, 25) - 3 colors frame: white=NC, green=low speed, blue=highspeed
    uint32_t usb_frame_col = c565(0xEF7D);
    if (!prof.bt_enabled && prof.usb_speed_mode == 1) {
        lcd.sprite.fillRoundRect(367, 108, 42, 23, 4, c565(0x04B1));
        usb_frame_col = c565(0x05FA);
    } else if (!prof.bt_enabled && prof.usb_speed_mode >= 2) {
        lcd.sprite.fillRoundRect(367, 108, 42, 23, 4, c565(0x24BE));
        usb_frame_col = COL_CYAN;
    }
    lcd.sprite.drawRoundRect(366, 107, 44, 25, 6, usb_frame_col);
    lcd.sprite.setTextColor(c565(0xEF7D));
    lcd.sprite.setTextSize(2);
    lcd.sprite.drawString("USB", 371, 113);

    // PS Indicator (231, 136, 28, 25)
    if (prof.ps_mode) {
        lcd.sprite.fillRoundRect(232, 137, 26, 23, 3, c565(0x04B1));
    }
    lcd.sprite.drawRoundRect(231, 136, 28, 25, 5, c565(0xEF7D));
    lcd.sprite.setTextColor(c565(0xEF7D));
    lcd.sprite.setTextSize(2);
    lcd.sprite.drawString("PS", 234, 141);

    // x-input Indicator (263, 136, 99, 25)
    if (prof.xinput_mode) {
        lcd.sprite.fillRoundRect(264, 137, 97, 23, 3, c565(0x04B1));
    }
    lcd.sprite.drawRoundRect(263, 136, 99, 25, 5, c565(0xEF7D));
    lcd.sprite.setTextColor(c565(0xEF7D));
    lcd.sprite.setTextSize(2);
    lcd.sprite.drawString("x-input", 271, 140);

    // BT Indicator (366, 136, 44, 25)
    if (prof.bt_enabled) {
        lcd.sprite.fillRoundRect(367, 137, 42, 23, 3, c565(0x24BE));
    }
    lcd.sprite.drawRoundRect(366, 136, 44, 25, 5, c565(0xEF7D));
    lcd.sprite.setTextColor(c565(0xEF7D));
    lcd.sprite.setTextSize(2);
    lcd.sprite.drawString("BT", 378, 141);

    // ========================================================================
    // 3. PHYSICAL BUTTONS MAPPING PANEL (y: 173..527)
    // ========================================================================
    lcd.sprite.fillRoundRect(0, 173, 480, 354, 6, c565(0x7BA5));

    // --- Row 1: Flipper Left Big & Flipper Right Big ---
    lcd.sprite.fillRoundRect(7,   179, 230, 112, 10, c565(0x51E2));
    lcd.sprite.fillRoundRect(243, 179, 230, 112, 10, c565(0x51E2));
    lcd.sprite.setTextColor(c565(0xEF7D));
    lcd.sprite.setTextSize(2);
    lcd.sprite.drawString("Flipper Left Big",  19,  184);
    lcd.sprite.drawString("Flipper Right Big", 257, 184);

    draw_mapped_slot_box(14,  205, 216, 36, true, c565(0x05FA), 22,  216, c565(0xFFCC), (mapped_action_t)prof.slots[SLOT_FLIPPER_L_1]);
    draw_mapped_slot_box(15,  247, 216, 36, true, c565(0x11A4), 22,  258, c565(0xFFCC), (mapped_action_t)prof.slots[SLOT_FLIPPER_L_2]);
    draw_mapped_slot_box(250, 204, 216, 36, true, c565(0x05FA), 260, 216, c565(0xFFCC), (mapped_action_t)prof.slots[SLOT_FLIPPER_R_1]);
    draw_mapped_slot_box(249, 247, 216, 36, true, c565(0x11A4), 260, 258, c565(0xFFCC), (mapped_action_t)prof.slots[SLOT_FLIPPER_R_2]);

    // --- Row 2: Left small button & Right small button ---
    lcd.sprite.fillRoundRect(7,   295, 230, 112, 10, c565(0x8B23));
    lcd.sprite.fillRoundRect(243, 295, 230, 112, 10, c565(0x8B23));
    lcd.sprite.setTextColor(c565(0xEF7D));
    lcd.sprite.setTextSize(2);
    lcd.sprite.drawString("Left small button",  19,  301);
    lcd.sprite.drawString("Right small button", 252, 301);

    draw_mapped_slot_box(14,  322, 216, 36, true, c565(0x05FA), 21,  333, c565(0xFFCC), (mapped_action_t)prof.slots[SLOT_SMALL_L_1]);
    draw_mapped_slot_box(15,  364, 216, 36, true, c565(0x1AA7), 21,  375, c565(0xFFCC), (mapped_action_t)prof.slots[SLOT_SMALL_L_2]);
    draw_mapped_slot_box(250, 322, 216, 36, true, c565(0x05FA), 260, 333, c565(0xFFCC), (mapped_action_t)prof.slots[SLOT_SMALL_R_1]);
    draw_mapped_slot_box(250, 364, 216, 36, true, c565(0x1AA7), 260, 375, c565(0xFFCC), (mapped_action_t)prof.slots[SLOT_SMALL_R_2]);

    // --- Row 3: Front Left button (with Shift stopwatch) & Front Right button ---
    lcd.sprite.fillRoundRect(7,   411, 230, 112, 10, c565(0xAC8B));
    lcd.sprite.fillRoundRect(243, 411, 230, 112, 10, c565(0xAC8B));
    lcd.sprite.setTextColor(c565(0xEF7D));
    lcd.sprite.setTextSize(2);
    lcd.sprite.drawString("Front Left button",  19,  416);
    lcd.sprite.drawString("Front Right button", 253, 418);

    draw_mapped_slot_box(14,  438, 216, 36, true, c565(0x05FA), 21,  450, c565(0xFFCC), (mapped_action_t)prof.slots[SLOT_FRONT_L_1]);
    draw_mapped_slot_box(249, 438, 216, 36, true, c565(0x05FA), 260, 450, c565(0xFFCC), (mapped_action_t)prof.slots[SLOT_FRONT_R_1]);
    draw_mapped_slot_box(250, 479, 216, 36, true, c565(0x1348), 260, 490, c565(0xFFCC), (mapped_action_t)prof.slots[SLOT_FRONT_R_2]);

    // Front Left Shift Detection Time Box (15, 478, 216, 36)
    lcd.sprite.fillRect(15, 478, 216, 36, c565(0x1348));
    lcd.sprite.fillEllipse(36,  496, 15, 15, c565(0xFE00));
    lcd.sprite.fillEllipse(209, 496, 15, 15, c565(0xFE00));

    // Shift detection time text using standard Font0 (same font as yellow button labels, 200ms..980ms)
    char shift_str[16];
    snprintf(shift_str, sizeof(shift_str), "%ums", (unsigned int)prof.shift_hold_ms);
    lcd.sprite.setFont(&fonts::Font0);
    lcd.sprite.setTextDatum(textdatum_t::middle_center);
    lcd.sprite.setTextSize(3);
    lcd.sprite.setTextColor(c565(0xF206));
    lcd.sprite.drawString(shift_str, 122, 496);

    // "-" and "+" buttons inside yellow circles
    lcd.sprite.setTextDatum(textdatum_t::top_left);
    lcd.sprite.setFont(&fonts::Font0);
    lcd.sprite.setTextColor(0x000000);
    lcd.sprite.setTextSize(4);
    lcd.sprite.drawString("-", 26, 483);
    lcd.sprite.setTextSize(5);
    lcd.sprite.drawString("+", 197, 479);

    // ========================================================================
    // 4. NUDGE PANEL (y: 533..660)
    // ========================================================================
    lcd.sprite.fillRoundRect(0, 533, 480, 127, 6, c565(0x7BA5));
    lcd.sprite.drawRect(64, 646, 1, 1, c565(0x73AE));

    lcd.sprite.setFont(&fonts::Font0);
    lcd.sprite.setTextColor(c565(0x1167));
    lcd.sprite.setTextSize(4);
    lcd.sprite.drawString("Nudge", 10, 546);

    // 3 Nudge Slider Containers
    lcd.sprite.fillRoundRect(356, 546, 118, 28, 5, c565(0x4246));
    lcd.sprite.fillRoundRect(5,   625, 118, 28, 5, c565(0x4246));
    lcd.sprite.fillRoundRect(356, 625, 118, 28, 5, c565(0x4246));

    lcd.sprite.setFont(&fonts::Font0);
    lcd.sprite.setTextColor(c565(0xFF47));
    lcd.sprite.setTextSize(3);
    lcd.sprite.drawString("X", 10,  629);
    lcd.sprite.drawString("Y", 455, 629);
    lcd.sprite.drawString("D", 455, 550);

    render_nudge_panel_live(prof, true);

    // ========================================================================
    // 5. GYRO PANEL & ANIMATED 3D WATER BUBBLE (y: 665..800)
    // ========================================================================
    lcd.sprite.fillRoundRect(0, 665, 480, 135, 6, c565(0x1167));

    lcd.sprite.setFont(&fonts::Font0);
    lcd.sprite.setTextColor(c565(0xBDF7));
    lcd.sprite.setTextSize(4);
    lcd.sprite.drawString("Gyro", 8, 675);

    uint32_t hold_col = shift_live ? COL_CYAN : c565(0xBDF7);
    lcd.sprite.setTextColor(hold_col);
    lcd.sprite.drawString("hold",  10,  753);
    lcd.sprite.drawString("key B", 359, 753);

    // Tilt Trigger Degrees Box (382, 670, 65, 37)
    lcd.sprite.fillRoundRect(382, 670, 65, 37, 5, c565(0xCEE7));
    lcd.sprite.drawEllipse(457, 677, 5, 5, c565(0xCEE7));
    lcd.sprite.drawEllipse(457, 677, 6, 6, c565(0xCEE7));

    char tilt_str[8];
    snprintf(tilt_str, sizeof(tilt_str), "%u", (unsigned int)std::clamp((int)prof.gyro_tilt_deg, 10, 45));
    lcd.sprite.setTextColor(0x000000);
    lcd.sprite.setTextSize(4);
    lcd.sprite.drawString(tilt_str, 392, 675);

    // 4 Gyro Directional Slots + Live Water Bubble Indicator (239, 728)
    render_gyro_water_bubble_only(prof, true);

    // ========================================================================
    // 6. POPUP MODAL OVERLAY (IF ACTIVE)
    // ========================================================================
    if (s_prof_popup_mode != PROF_POPUP_NONE) {
        render_profile_popup_modal(prof, true);
        s_prof_popup_dirty = false;
    }

    // Restore default font size so other menus and overlays are unaffected
    lcd.sprite.setFont(&fonts::Font0);
    lcd.sprite.setTextSize(1);
}

static void open_prof_action_popup(profile_slot_id_t slot) {
    s_prof_active_slot = slot;
    s_prof_popup_mode = PROF_POPUP_ACTION;
    s_prof_popup_last_touch_us = esp_timer_get_time();

    controller_profile_t &prof = ProfileMapper::get_editing_profile();
    mapped_action_t act = (mapped_action_t)(*get_slot_action_ptr(prof, slot));
    map_shape_t sh = ProfileMapper::get_action_shape(act);
    if (sh == MAP_SHAPE_HALF_ROUND_GP) s_prof_action_tab = 0;
    else if (sh == MAP_SHAPE_PILL_ANALOG) s_prof_action_tab = 1;
    else s_prof_action_tab = 2;
    s_prof_popup_dirty = true;
}

static void open_prof_slider_popup(ProfSliderId slider) {
    s_prof_active_slider = slider;
    s_prof_popup_mode = PROF_POPUP_SLIDER;
    s_prof_popup_last_touch_us = esp_timer_get_time();
    s_prof_popup_dirty = true;
}

static void open_prof_name_popup(controller_profile_t &prof) {
    if (ProfileMapper::is_profile_locked(ProfileMapper::get_editing_index())) {
        s_prof_popup_mode = PROF_POPUP_SLOT1_LOCKED;
        s_prof_popup_last_touch_us = esp_timer_get_time();
        s_prof_popup_dirty = true;
        return;
    }
    snprintf(s_prof_edit_name, PROFILE_NAME_MAX_LEN + 1, "%.36s", prof.name);
    if (prof.bt_name[0] != '\0') {
        snprintf(s_prof_edit_bt_name, PROFILE_BT_NAME_MAX_LEN + 1, "%.24s", prof.bt_name);
    } else {
        snprintf(s_prof_edit_bt_name, PROFILE_BT_NAME_MAX_LEN + 1, "%.24s",
                 prof.xinput_mode ? "Xbox Wireless Controller" : (prof.name[0] ? prof.name : "profile-error"));
    }
    s_prof_name_field_focus = 0;
    s_prof_popup_mode = PROF_POPUP_NAME;
    s_prof_popup_last_touch_us = esp_timer_get_time();
    s_prof_popup_dirty = true;
}

static void handle_touch_profiles(int tx, int ty) {
    int64_t now_us = esp_timer_get_time();
    controller_profile_t &prof = ProfileMapper::get_editing_profile();

    // ------------------------------------------------------------------------
    // A. IF A POPUP DIALOG IS OPEN, HANDLE POPUP TOUCH FIRST (ZERO FLICKER)
    // ------------------------------------------------------------------------
    if (s_prof_popup_mode != PROF_POPUP_NONE) {
        s_prof_popup_last_touch_us = now_us;

        if (s_prof_popup_mode == PROF_POPUP_ACTION) {
            // Outside modal or [X] button (416, 122, 42, 34) -> close
            if (tx < 12 || tx > 468 || ty < 112 || ty > 658 ||
                (tx >= 410 && ty >= 115 && ty <= 160)) {
                s_prof_popup_mode = PROF_POPUP_NONE;
                s_menu_dirty = true;
                return;
            }

            // 3 Category Tabs (y: 164..200)
            if (ty >= 160 && ty <= 204) {
                if (tx < 165) s_prof_action_tab = 0;
                else if (tx < 315) s_prof_action_tab = 1;
                else s_prof_action_tab = 2;
                s_prof_popup_dirty = true;
                return;
            }

            if (s_prof_action_tab == 0 || s_prof_action_tab == 1) {
                int count = (s_prof_action_tab == 0) ? 18 : 20;
                if (ty >= 210 && ty <= 645) {
                    int row = (ty - 210) / 43;
                    int col = (tx >= 240) ? 1 : 0;
                    int idx = row * 2 + col;
                    if (idx >= 0 && idx < count) {
                        const mapped_action_t *list = (s_prof_action_tab == 0) ? k_popup_gp_actions : k_popup_analog_actions;
                        *get_slot_action_ptr(prof, s_prof_active_slot) = (uint8_t)list[idx];
                        s_prof_popup_mode = PROF_POPUP_NONE;
                        s_menu_dirty = true;
                    }
                }
                return;
            } else {
                // Keyboard Tab: 4x6 or 4x7 Grid (y: 210..550)
                int kcount = (s_prof_kb_page == 0) ? 24 : 28;
                if (ty >= 210 && ty < 552) {
                    int row = (ty - 210) / 48;
                    int col = std::clamp((tx - 22) / 110, 0, 3);
                    int idx = row * 4 + col;
                    if (idx >= 0 && idx < kcount) {
                        const mapped_action_t *klist = (s_prof_kb_page == 0) ? k_popup_kb_page0 : k_popup_kb_page1;
                        *get_slot_action_ptr(prof, s_prof_active_slot) = (uint8_t)klist[idx];
                        s_prof_popup_mode = PROF_POPUP_NONE;
                        s_menu_dirty = true;
                    }
                    return;
                }
                // Keyboard Page Switcher (y: 554..602)
                if (ty >= 554 && ty <= 605) {
                    s_prof_kb_page = (tx < 240) ? 0 : 1;
                    s_prof_popup_dirty = true;
                    return;
                }
            }
            return;
        }

        if (s_prof_popup_mode == PROF_POPUP_SLIDER) {
            if (tx < 16 || tx > 464 || ty < 260 || ty > 510 ||
                (tx >= 408 && ty >= 268 && ty <= 310)) {
                s_prof_popup_mode = PROF_POPUP_NONE;
                s_menu_dirty = true;
                return;
            }

            int min_v = 0, max_v = 86, step = 2;
            int cur_v = 0;
            if (s_prof_active_slider == SLIDER_DEADZONE_D) cur_v = prof.nudge_deadzone;
            else if (s_prof_active_slider == SLIDER_GAIN_X) cur_v = prof.nudge_gain_x;
            else if (s_prof_active_slider == SLIDER_GAIN_Y) cur_v = prof.nudge_gain_y;
            else if (s_prof_active_slider == SLIDER_TILT_DEG) { cur_v = prof.gyro_tilt_deg; min_v = 10; max_v = 45; step = 1; }
            else if (s_prof_active_slider == SLIDER_SHIFT_MS) { cur_v = prof.shift_hold_ms; min_v = 200; max_v = 980; step = 20; }

            // Interactive Bar & [-] / [+] (y: 360..420)
            if (ty >= 360 && ty <= 420) {
                if (tx >= 24 && tx <= 80) cur_v -= step;
                else if (tx >= 400 && tx <= 456) cur_v += step;
                else if (tx >= 84 && tx <= 396) {
                    cur_v = min_v + ((tx - 84) * (max_v - min_v)) / 312;
                    if (s_prof_active_slider == SLIDER_SHIFT_MS) {
                        cur_v = (cur_v / 20) * 20;
                    }
                }
            }
            // 5 Quick Preset Cells (y: 432..490)
            if (ty >= 432 && ty <= 490) {
                int idx = std::clamp((tx - 28) / 86, 0, 4);
                int presets[5] = {0, 21, 43, 64, 86};
                if (s_prof_active_slider == SLIDER_TILT_DEG) {
                    presets[0] = 10; presets[1] = 15; presets[2] = 20; presets[3] = 30; presets[4] = 45;
                } else if (s_prof_active_slider == SLIDER_SHIFT_MS) {
                    presets[0] = 300; presets[1] = 460; presets[2] = 600; presets[3] = 760; presets[4] = 900;
                }
                cur_v = presets[idx];
            }

            cur_v = std::clamp(cur_v, min_v, max_v);
            if (s_prof_active_slider == SLIDER_DEADZONE_D) prof.nudge_deadzone = (uint8_t)cur_v;
            else if (s_prof_active_slider == SLIDER_GAIN_X) prof.nudge_gain_x = (uint8_t)cur_v;
            else if (s_prof_active_slider == SLIDER_GAIN_Y) prof.nudge_gain_y = (uint8_t)cur_v;
            else if (s_prof_active_slider == SLIDER_TILT_DEG) prof.gyro_tilt_deg = (uint8_t)cur_v;
            else if (s_prof_active_slider == SLIDER_SHIFT_MS) prof.shift_hold_ms = (uint16_t)cur_v;

            s_prof_popup_dirty = true;
            return;
        }

        if (s_prof_popup_mode == PROF_POPUP_VID_PID) {
            // Close via outside tap, [X] button (416, 104, 42, 32), or [APPLY & CLOSE] (24, 578, 432, 42)
            if (tx < 12 || tx > 468 || ty < 96 || ty > 730 ||
                (tx >= 412 && ty >= 100 && ty <= 140) ||
                (ty >= 576 && ty <= 624 && tx >= 20 && tx <= 456)) {

                uint8_t edit_idx = ProfileMapper::get_editing_index();
                if (edit_idx == ProfileMapper::get_active_index()) {
                    if (prof.bt_enabled) {
                        BleManager::set_device_name(prof.bt_name[0] ? prof.bt_name : prof.name);
                    } else {
                        BleManager::stop_advertising();
                        UsbManager::init_from_profile(prof);
                    }
                }
                ProfileMapper::save_all();

                s_prof_popup_mode = PROF_POPUP_NONE;
                s_menu_dirty = true;
                return;
            }

            // Row 1: Output Bus (Strictly Mutually Exclusive: BT vs USB Full vs USB High, y: 140..178)
            if (ty >= 140 && ty <= 178) {
                if (tx < 168) {
                    prof.bt_enabled = 1;
                    prof.usb_speed_mode = 0;
                } else if (tx < 314) {
                    prof.bt_enabled = 0;
                    prof.usb_speed_mode = 1;
                } else {
                    prof.bt_enabled = 0;
                    prof.usb_speed_mode = 2;
                }
                s_prof_popup_dirty = true;
                return;
            }

            // Row 2: Emulation Mode (STD HID/KB vs X-INPUT vs PS/DS4, y: 180..218)
            if (ty >= 180 && ty <= 218) {
                if (tx < 168) {
                    prof.xinput_mode = 0;
                    prof.ps_mode = 0;
                } else if (tx < 314) {
                    prof.xinput_mode = 1;
                    prof.ps_mode = 0;
                } else {
                    prof.xinput_mode = 0;
                    prof.ps_mode = 1;
                }
                s_prof_popup_dirty = true;
                return;
            }

            // Section 2: 8 Preset Cells (2x4 Grid, y: 224..366)
            if (ty >= 224 && ty <= 366) {
                int row = (ty - 224) / 35;
                int col = (tx >= 240) ? 1 : 0;
                int idx = row * 2 + col;
                if (idx >= 0 && idx < 8) {
                    uint16_t new_vid = k_vid_pid_presets[idx].vid;
                    uint16_t new_pid = k_vid_pid_presets[idx].pid;
                    prof.vid = new_vid;
                    prof.pid = new_pid;
                    if (new_vid == 0x045E) {
                        prof.xinput_mode = 1;
                        prof.ps_mode = 0;
                    } else if (new_vid == 0x054C) {
                        prof.xinput_mode = 0;
                        prof.ps_mode = 1;
                    } else if (new_vid == 0x303A) {
                        prof.xinput_mode = 0;
                        prof.ps_mode = 0;
                    }
                    s_prof_popup_dirty = true;
                }
                return;
            }

            // Section 3a: Target Box Selection [VID] vs [PID] (y: 374..420)
            if (ty >= 374 && ty <= 420) {
                s_vid_pid_target = (tx < 240) ? 0 : 1;
                render_vid_pid_hex_boxes_only(prof);
                lcd.pushCache();
                return;
            }

            // Section 3b: Compact Hex Keypad (y: 426..572)
            uint16_t target_hex = (s_vid_pid_target == 0) ? prof.vid : prof.pid;
            if (UIKeyboard::handle_touch_hex_pad(tx, ty, 24, 426, target_hex)) {
                if (s_vid_pid_target == 0) prof.vid = target_hex;
                else                       prof.pid = target_hex;
                s_prof_popup_dirty = true;
                return;
            }
            return;
        }

        if (s_prof_popup_mode == PROF_POPUP_NAME_EMPTY_WARN) {
            // Any tap returns back to PROF_POPUP_NAME so user can enter text
            s_prof_popup_mode = PROF_POPUP_NAME;
            s_prof_popup_last_touch_us = now_us;
            s_prof_popup_dirty = true;
            return;
        }

        if (s_prof_popup_mode == PROF_POPUP_NAME) {
            // Outside modal or [X] button (416, 52) or [CANCEL] (18, 534, 214, 40) -> close without saving
            if (tx < 12 || tx > 468 || ty < 44 || ty > 676 ||
                (tx >= 412 && ty >= 48 && ty <= 88) ||
                (ty >= 530 && ty <= 576 && tx >= 18 && tx <= 234)) {
                s_prof_popup_mode = PROF_POPUP_NONE;
                s_menu_dirty = true;
                return;
            }

            // [APPLY & SAVE] button (248, 534, 214, 40)
            if (ty >= 530 && ty <= 576 && tx >= 246 && tx <= 464) {
                // Validate non-empty fields: both must have at least 1 character!
                if (s_prof_edit_name[0] == '\0' || s_prof_edit_bt_name[0] == '\0') {
                    s_prof_popup_mode = PROF_POPUP_NAME_EMPTY_WARN;
                    s_prof_popup_last_touch_us = now_us;
                    s_prof_popup_dirty = true;
                    return;
                }

                snprintf(prof.name, PROFILE_NAME_MAX_LEN + 1, "%.36s", s_prof_edit_name);
                bool bt_name_changed = false;
                char new_bt[PROFILE_BT_NAME_MAX_LEN + 1];
                snprintf(new_bt, sizeof(new_bt), "%.24s", s_prof_edit_bt_name);
                if (strcmp(prof.bt_name, new_bt) != 0) {
                    strncpy(prof.bt_name, new_bt, sizeof(prof.bt_name) - 1);
                    prof.bt_name[sizeof(prof.bt_name) - 1] = '\0';
                    bt_name_changed = true;
                }

                if (ProfileMapper::get_active_index() == ProfileMapper::get_editing_index()) {
                    BleManager::set_device_name(prof.bt_name);
                }
                ProfileMapper::save_all();

                if (bt_name_changed) {
                    s_prof_popup_mode = PROF_POPUP_BT_NOTICE;
                    s_prof_popup_last_touch_us = now_us;
                    s_prof_popup_dirty = true;
                    return;
                }

                s_prof_popup_mode = PROF_POPUP_NONE;
                s_menu_dirty = true;
                return;
            }

            // Box 1: Profile Name (18, 100, 444, 40) -> switch focus
            if (ty >= 92 && ty <= 144 && tx >= 18 && tx <= 462) {
                s_prof_name_field_focus = 0;
                s_prof_popup_dirty = true;
                return;
            }

            // Box 2: BT Broadcast Name (18, 158, 444, 40) -> switch focus
            if (ty >= 150 && ty <= 202 && tx >= 18 && tx <= 462) {
                s_prof_name_field_focus = 1;
                s_prof_popup_dirty = true;
                return;
            }

            // 4 Quick Preset Chips (y: 204..268)
            if (ty >= 204 && ty <= 268 && tx >= 18 && tx <= 464) {
                int col = (tx >= 240) ? 1 : 0;
                int row = (ty >= 234) ? 1 : 0;
                int idx = row * 2 + col;
                const char *preset_text = k_profile_name_presets[idx];
                if (s_prof_name_field_focus == 1) {
                    snprintf(s_prof_edit_bt_name, PROFILE_BT_NAME_MAX_LEN + 1, "%s", preset_text);
                } else {
                    snprintf(s_prof_edit_name, PROFILE_NAME_MAX_LEN + 1, "%s", preset_text);
                }
                s_prof_popup_dirty = true;
                return;
            }

            // Shared On-Screen QWERTY Keyboard (y: 270..528)
            bool caps_changed = false;
            char *target_buf = (s_prof_name_field_focus == 1) ? s_prof_edit_bt_name : s_prof_edit_name;
            size_t target_max = (s_prof_name_field_focus == 1) ? PROFILE_BT_NAME_MAX_LEN : PROFILE_NAME_MAX_LEN;
            if (UIKeyboard::handle_touch_qwerty(tx, ty, 18, 270, target_buf, target_max, s_prof_kb_caps, &caps_changed)) {
                if (caps_changed) {
                    UIKeyboard::render_qwerty(lcd.sprite, 18, 270, s_prof_kb_caps);
                }
                render_prof_name_input_boxes_only();
                lcd.pushCache();
                return;
            }

            // Row: TOUCH PLUNGER Button (y: 578..622)
            if (ty >= 578 && ty <= 622 && tx >= 18 && tx <= 464) {
                s_prof_popup_mode = PROF_POPUP_PLUNGER;
                s_prof_popup_last_touch_us = now_us;
                s_prof_popup_dirty = true;
                return;
            }

            // Bottom Action Button (y: 624..668)
            if (ty >= 624 && ty <= 668 && tx >= 18 && tx <= 464) {
                uint8_t cur_idx = ProfileMapper::get_editing_index();
                if (cur_idx >= 3) {
                    ProfileMapper::delete_profile(cur_idx);
                    s_prof_popup_mode = PROF_POPUP_NONE;
                    s_menu_dirty = true;
                    return;
                } else if (cur_idx == 0) {
                    ProfileMapper::restore_default_profile(0);
                    controller_profile_t &restored = ProfileMapper::get_editing_profile();
                    snprintf(s_prof_edit_name, PROFILE_NAME_MAX_LEN + 1, "%.36s", restored.name);
                    snprintf(s_prof_edit_bt_name, PROFILE_BT_NAME_MAX_LEN + 1, "%.24s", restored.bt_name);
                    s_prof_popup_dirty = true;
                    return;
                }
            }
            return;
        }

        if (s_prof_popup_mode == PROF_POPUP_PLUNGER) {
            // Outside modal, or [X] button (416, 122), or [BACK TO NAME MENU] (244, 418, 214, 38)
            if (tx < 12 || tx > 468 || ty < 112 || ty > 480 ||
                (tx >= 412 && ty >= 118 && ty <= 160) ||
                (tx >= 244 && tx <= 458 && ty >= 414 && ty <= 458)) {
                s_prof_popup_mode = PROF_POPUP_NAME;
                s_prof_popup_last_touch_us = now_us;
                s_prof_popup_dirty = true;
                return;
            }

            // Tapping any of the 10 analog source items (y: 190..410)
            if (ty >= 188 && ty <= 412 && tx >= 22 && tx <= 458) {
                int row = (ty - 190) / 44;
                int col = (tx >= 240) ? 1 : 0;
                int idx = row * 2 + col;
                if (idx >= 0 && idx < 10) {
                    prof.plunger_action = (uint8_t)k_popup_plunger_actions[idx];
                    ProfileMapper::save_all();
                    s_prof_popup_mode = PROF_POPUP_NAME;
                    s_prof_popup_last_touch_us = now_us;
                    s_prof_popup_dirty = true;
                    return;
                }
            }

            // Tapping DISABLED / OFF (22, 418, 214, 38)
            if (tx >= 22 && tx <= 236 && ty >= 414 && ty <= 458) {
                prof.plunger_action = (uint8_t)ACT_NONE;
                ProfileMapper::save_all();
                s_prof_popup_mode = PROF_POPUP_NAME;
                s_prof_popup_last_touch_us = now_us;
                s_prof_popup_dirty = true;
                return;
            }
            return;
        }

        if (s_prof_popup_mode == PROF_POPUP_BT_NOTICE) {
            // Outside modal or [X] button (410, 198)
            if (tx < 24 || tx > 456 || ty < 190 || ty > 590 ||
                (tx >= 400 && ty >= 195 && ty <= 235)) {
                s_prof_popup_mode = PROF_POPUP_NONE;
                s_menu_dirty = true;
                return;
            }

            // [REBOOT NOW] button (36, 526, 194, 46)
            if (tx >= 36 && tx <= 230 && ty >= 520 && ty <= 576) {
                lcd.sprite.fillScreen(0x000000);
                lcd.sprite.setTextDatum(textdatum_t::middle_center);
                lcd.sprite.setFont(&fonts::Font4);
                lcd.sprite.setTextColor(COL_CORAL, 0x000000);
                lcd.sprite.drawString("REBOOTING...", 240, 400);
                lcd.pushCache();
                vTaskDelay(pdMS_TO_TICKS(200));
                esp_restart();
                return;
            }

            // [CONTINUE] button (242, 526, 194, 46)
            if (tx >= 240 && tx <= 436 && ty >= 520 && ty <= 576) {
                s_prof_popup_mode = PROF_POPUP_NONE;
                s_menu_dirty = true;
                return;
            }
            return;
        }

        if (s_prof_popup_mode == PROF_POPUP_SLOT1_LOCKED) {
            // [X] button (410, 188)
            if (tx >= 400 && ty >= 185 && ty <= 225) {
                s_prof_popup_mode = PROF_POPUP_NONE;
                s_menu_dirty = true;
                return;
            }
            // Outside modal
            if (tx < 24 || tx > 456 || ty < 180 || ty > 600) {
                s_prof_popup_mode = PROF_POPUP_NONE;
                s_menu_dirty = true;
                return;
            }
            // [CREATE COPY] button (36..230, 526..585)
            if (tx >= 36 && tx <= 230 && ty >= 526 && ty <= 585) {
                ProfileMapper::action_new_profile();
                s_prof_popup_mode = PROF_POPUP_NONE;
                s_prof_banner_flash_us = now_us;
                s_prof_banner_flash_type = 1;
                s_menu_dirty = true;
                return;
            }
            // [UNDERSTOOD] button (240..444, 526..585)
            if (tx >= 240 && tx <= 444 && ty >= 526 && ty <= 585) {
                s_prof_popup_mode = PROF_POPUP_NONE;
                s_menu_dirty = true;
                return;
            }
            return;
        }
    }

    // ------------------------------------------------------------------------
    // B. TOP BAR BUTTONS (y: 0..62)
    // ------------------------------------------------------------------------
    if (ty <= 62) {
        if (tx <= 62) {
            // Back to Menu 0 (keep temporary RAM changes, do not overwrite flash)
            UIManager::switch_to_menu(MENU_MASTER);
            return;
        } else if (tx >= 68 && tx <= 168) {
            // NEW Profile from hardcoded default template
            ProfileMapper::action_new_profile();
            s_prof_banner_flash_us = now_us;
            s_prof_banner_flash_type = 1;
            s_menu_dirty = true;
            return;
        } else if (tx >= 170 && tx <= 340) {
            // SELECT & activate current profile, store in bootstrap
            ProfileMapper::action_select_profile();
            s_prof_banner_flash_us = now_us;
            s_prof_banner_flash_type = 2;
            s_menu_dirty = true;

            const controller_profile_t &sel_prof = ProfileMapper::get_active_profile();
            uint8_t target_slot = sel_prof.ble_slot % BLE_SLOT_MAX;
            const ble_slot_state_t *slot_st = BleManager::get_slot_state(target_slot);
            if (sel_prof.bt_enabled && (slot_st == nullptr || !slot_st->has_bond)) {
                UIManager::show_unpaired_slot_notice(target_slot);
                UIManager::switch_to_menu(MENU_BLUETOOTH);
            }
            return;
        } else if (tx >= 342) {
            // SAVE / overwrite profile with actual settings in flash
            if (ProfileMapper::is_profile_locked(ProfileMapper::get_editing_index())) {
                s_prof_popup_mode = PROF_POPUP_SLOT1_LOCKED;
                s_prof_popup_last_touch_us = now_us;
                s_prof_popup_dirty = true;
                return;
            }
            ProfileMapper::action_save_profile();
            s_prof_banner_flash_us = now_us;
            s_prof_banner_flash_type = 3;
            s_menu_dirty = true;
            return;
        }
    }

    // ------------------------------------------------------------------------
    // C. PROFILE HEADER PANEL (y: 66..168)
    // ------------------------------------------------------------------------
    if (ty >= 66 && ty <= 168) {
        // Left Arrow: Decrease map[index] (x: 0..64)
        if (tx <= 64) {
            ProfileMapper::step_editing_index(-1);
            s_menu_dirty = true;
            return;
        }
        // Right Arrow: Increment map[index] (x: 416..480)
        if (tx >= 416) {
            ProfileMapper::step_editing_index(+1);
            s_menu_dirty = true;
            return;
        }
        // If locked base profile (Maps 01 & 02), any touch in header opens locked notice
        if (ProfileMapper::is_profile_locked(ProfileMapper::get_editing_index())) {
            s_prof_popup_mode = PROF_POPUP_SLOT1_LOCKED;
            s_prof_popup_last_touch_us = now_us;
            s_prof_popup_dirty = true;
            return;
        }
        // Profile Name row (y: 66..104) OR "Map 01" center-left area (x: 65..228, y: 105..168)
        if (ty <= 104 || (tx >= 65 && tx <= 228)) {
            open_prof_name_popup(prof);
            return;
        }
        // Indicator Sub-Panel (VID:PID, USB, PS, x-input, BT at x: 229..415, y: 105..168):
        // Indicators are NOT directly toggled on the main screen; tapping opens the Output & VID:PID popup!
        if (tx >= 229 && tx <= 415) {
            s_prof_popup_mode = PROF_POPUP_VID_PID;
            s_prof_popup_last_touch_us = now_us;
            s_prof_popup_dirty = true;
            return;
        }
        return;
    }

    // ------------------------------------------------------------------------
    // D, E, F: LOCK ENFORCEMENT ON BASE TEMPLATES (y >= 173)
    // ------------------------------------------------------------------------
    if (ProfileMapper::is_profile_locked(ProfileMapper::get_editing_index()) && ty >= 173) {
        s_prof_popup_mode = PROF_POPUP_SLOT1_LOCKED;
        s_prof_popup_last_touch_us = now_us;
        s_prof_popup_dirty = true;
        return;
    }

    // ------------------------------------------------------------------------
    // D. PHYSICAL BUTTONS PANEL (y: 173..527)
    // ------------------------------------------------------------------------
    if (ty >= 173 && ty <= 527) {
        bool left_col = (tx < 240);
        // Row 1: Flipper Left / Right (y: 179..291)
        if (ty >= 198 && ty <= 244) {
            open_prof_action_popup(left_col ? SLOT_FLIPPER_L_1 : SLOT_FLIPPER_R_1);
            return;
        }
        if (ty >= 245 && ty <= 290) {
            open_prof_action_popup(left_col ? SLOT_FLIPPER_L_2 : SLOT_FLIPPER_R_2);
            return;
        }
        // Row 2: Small Left / Right (y: 295..407)
        if (ty >= 316 && ty <= 360) {
            open_prof_action_popup(left_col ? SLOT_SMALL_L_1 : SLOT_SMALL_R_1);
            return;
        }
        if (ty >= 361 && ty <= 406) {
            open_prof_action_popup(left_col ? SLOT_SMALL_L_2 : SLOT_SMALL_R_2);
            return;
        }
        // Row 3: Front Left / Right (y: 411..523)
        if (ty >= 432 && ty <= 475) {
            open_prof_action_popup(left_col ? SLOT_FRONT_L_1 : SLOT_FRONT_R_1);
            return;
        }
        if (ty >= 476 && ty <= 523) {
            if (!left_col) {
                open_prof_action_popup(SLOT_FRONT_R_2);
                return;
            } else {
                // Front Left Shift Hold Time: "-" (x < 65), "+" (x > 180), or center popup
                if (tx <= 65) {
                    prof.shift_hold_ms = (uint16_t)std::max(200, (int)prof.shift_hold_ms - 20);
                    s_menu_dirty = true;
                } else if (tx >= 180) {
                    prof.shift_hold_ms = (uint16_t)std::min(980, (int)prof.shift_hold_ms + 20);
                    s_menu_dirty = true;
                } else {
                    open_prof_slider_popup(SLIDER_SHIFT_MS);
                }
                return;
            }
        }
        return;
    }

    // ------------------------------------------------------------------------
    // E. NUDGE PANEL (y: 533..660)
    // ------------------------------------------------------------------------
    if (ty >= 533 && ty <= 660) {
        // Top row of Nudge: Up slot (134..344) or Deadzone D slider (354..478)
        if (ty >= 540 && ty <= 578) {
            if (tx >= 130 && tx <= 346) {
                open_prof_action_popup(SLOT_NUDGE_UP);
                return;
            }
            if (tx >= 352) {
                open_prof_slider_popup(SLIDER_DEADZONE_D);
                return;
            }
        }
        // Middle row of Nudge: Left slot (4..214) or Right slot (265..475)
        if (ty >= 580 && ty <= 618) {
            if (tx <= 218) {
                open_prof_action_popup(SLOT_NUDGE_LEFT);
                return;
            }
            if (tx >= 260) {
                open_prof_action_popup(SLOT_NUDGE_RIGHT);
                return;
            }
        }
        // Bottom row of Nudge: Gain X slider (4..126), Down slot (130..346), Gain Y slider (352..478)
        if (ty >= 620 && ty <= 660) {
            if (tx <= 126) {
                open_prof_slider_popup(SLIDER_GAIN_X);
                return;
            }
            if (tx >= 130 && tx <= 346) {
                open_prof_action_popup(SLOT_NUDGE_DOWN);
                return;
            }
            if (tx >= 352) {
                open_prof_slider_popup(SLIDER_GAIN_Y);
                return;
            }
        }
        return;
    }

    // ------------------------------------------------------------------------
    // F. GYRO PANEL (y: 665..800)
    // ------------------------------------------------------------------------
    if (ty >= 665) {
        // Top row of Gyro: Up slot (134..344) or Tilt Degrees box (380..475)
        if (ty >= 668 && ty <= 708) {
            if (tx >= 130 && tx <= 346) {
                open_prof_action_popup(SLOT_GYRO_UP);
                return;
            }
            if (tx >= 376) {
                open_prof_slider_popup(SLIDER_TILT_DEG);
                return;
            }
        }
        // Middle row of Gyro: Left slot (4..214) or Right slot (266..476)
        if (ty >= 710 && ty <= 748) {
            if (tx <= 218) {
                open_prof_action_popup(SLOT_GYRO_LEFT);
                return;
            }
            if (tx >= 260) {
                open_prof_action_popup(SLOT_GYRO_RIGHT);
                return;
            }
        }
        // Bottom row of Gyro: Down slot (134..344)
        if (ty >= 750) {
            if (tx >= 130 && tx <= 346) {
                open_prof_action_popup(SLOT_GYRO_DOWN);
                return;
            }
        }
    }
}

// ============================================================================
// MENU_BT_RUMBLE: BLUETOOTH RUMBLE & OUTPUT REPORT LIVE MONITOR (ZERO-FLICKER)
// ============================================================================
static void draw_rumble_stereo_row(int y, const char *title,
                                   const char *l_name, uint8_t val_l,
                                   const char *r_name, uint8_t val_r,
                                   bool draw_static_box,
                                   uint32_t l_col = COL_CYAN, uint32_t r_col = COL_AMBER) {
    if (draw_static_box) {
        lcd.sprite.fillRoundRect(16, y, 448, 58, 4, COL_PANEL_BG);
        lcd.sprite.drawRoundRect(16, y, 448, 58, 4, COL_PANEL_BD);

        // Title
        lcd.sprite.setTextDatum(textdatum_t::top_left);
        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextSize(2);
        lcd.sprite.setTextColor(COL_CYAN, COL_PANEL_BG);
        lcd.sprite.drawString(title, 26, y + 4);

        // Track containers
        lcd.sprite.fillRoundRect(32, y + 38, 204, 14, 2, COL_BTN_BG);
        lcd.sprite.drawRoundRect(32, y + 38, 204, 14, 2, COL_PANEL_BD);

        lcd.sprite.fillRoundRect(244, y + 38, 204, 14, 2, COL_BTN_BG);
        lcd.sprite.drawRoundRect(244, y + 38, 204, 14, 2, COL_PANEL_BD);

        // Center notch
        lcd.sprite.drawFastVLine(240, y + 36, 18, COL_TEXT_MUTED);
    }

    // Dynamic Left & Right labels with values
    char l_str[40], r_str[40];
    snprintf(l_str, sizeof(l_str), "%s: %3u", l_name, (unsigned int)val_l);
    snprintf(r_str, sizeof(r_str), "%s: %3u", r_name, (unsigned int)val_r);

    lcd.sprite.setTextDatum(textdatum_t::top_left);
    lcd.sprite.setFont(&fonts::Font0);
    lcd.sprite.setTextSize(1);
    lcd.sprite.fillRect(26, y + 24, 200, 12, COL_PANEL_BG);
    lcd.sprite.fillRect(250, y + 24, 204, 12, COL_PANEL_BG);

    lcd.sprite.setTextColor((val_l > 0) ? l_col : COL_TEXT_MUTED, COL_PANEL_BG);
    lcd.sprite.drawString(l_str, 26, y + 24);

    lcd.sprite.setTextDatum(textdatum_t::top_right);
    lcd.sprite.setTextColor((val_r > 0) ? r_col : COL_TEXT_MUTED, COL_PANEL_BG);
    lcd.sprite.drawString(r_str, 454, y + 24);

    // Dynamic bar interiors (clear only the inside track)
    lcd.sprite.fillRect(34, y + 40, 200, 10, COL_BTN_BG);
    lcd.sprite.fillRect(246, y + 40, 200, 10, COL_BTN_BG);

    // Left Bar: Fills from center (234) to left
    int lw = (val_l * 198) / 255;
    if (lw > 0) {
        lcd.sprite.fillRoundRect(234 - lw, y + 40, lw, 10, 2, l_col);
    }

    // Right Bar: Fills from center (246) to right
    int rw = (val_r * 198) / 255;
    if (rw > 0) {
        lcd.sprite.fillRoundRect(246, y + 40, rw, 10, 2, r_col);
    }
}

static void draw_ps4_rgb_row(int y, uint8_t r, uint8_t g, uint8_t b, bool draw_static_box) {
    if (draw_static_box) {
        lcd.sprite.fillRoundRect(16, y, 448, 58, 4, COL_PANEL_BG);
        lcd.sprite.drawRoundRect(16, y, 448, 58, 4, COL_PANEL_BD);

        lcd.sprite.setTextDatum(textdatum_t::top_left);
        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextSize(2);
        lcd.sprite.setTextColor(COL_CYAN, COL_PANEL_BG);
        lcd.sprite.drawString("DUALSHOCK 4 LIGHTBAR RGB", 26, y + 4);

        lcd.sprite.fillRoundRect(32, y + 38, 416, 14, 2, COL_BTN_BG);
        lcd.sprite.drawRoundRect(32, y + 38, 416, 14, 2, COL_PANEL_BD);
    }

    char rgb_str[64];
    snprintf(rgb_str, sizeof(rgb_str), "RED: %3u   GREEN: %3u   BLUE: %3u", (unsigned int)r, (unsigned int)g, (unsigned int)b);
    lcd.sprite.fillRect(26, y + 24, 420, 12, COL_PANEL_BG);
    lcd.sprite.setTextDatum(textdatum_t::top_left);
    lcd.sprite.setFont(&fonts::Font0);
    lcd.sprite.setTextSize(1);
    uint16_t col565 = lcd.sprite.color565(r, g, b);
    lcd.sprite.setTextColor((r > 0 || g > 0 || b > 0) ? COL_TEXT_LIGHT : COL_TEXT_MUTED, COL_PANEL_BG);
    lcd.sprite.drawString(rgb_str, 26, y + 24);

    // RGB Color bar fill
    lcd.sprite.fillRect(34, y + 40, 412, 10, COL_BTN_BG);
    if (r > 0 || g > 0 || b > 0) {
        lcd.sprite.fillRoundRect(34, y + 40, 412, 10, 2, col565);
    }
}

static void draw_rumble_status_row(int y, const char *title, const char *left_text, const char *right_text, bool draw_static_box) {
    if (draw_static_box) {
        lcd.sprite.fillRoundRect(16, y, 448, 58, 4, COL_PANEL_BG);
        lcd.sprite.drawRoundRect(16, y, 448, 58, 4, COL_PANEL_BD);

        lcd.sprite.setTextDatum(textdatum_t::top_left);
        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextSize(2);
        lcd.sprite.setTextColor(COL_CYAN, COL_PANEL_BG);
        lcd.sprite.drawString(title, 26, y + 4);
    }

    lcd.sprite.fillRect(26, y + 28, 428, 24, COL_PANEL_BG);
    lcd.sprite.setTextDatum(textdatum_t::middle_left);
    lcd.sprite.setFont(&fonts::Font0);
    lcd.sprite.setTextSize(2);
    lcd.sprite.setTextColor(COL_TEXT_LIGHT, COL_PANEL_BG);
    lcd.sprite.drawString(left_text, 26, y + 40);

    lcd.sprite.setTextDatum(textdatum_t::middle_right);
    lcd.sprite.setTextColor(COL_AMBER, COL_PANEL_BG);
    lcd.sprite.drawString(right_text, 454, y + 40);
}

static void render_rumble_info_popup(void) {
    // Popup Modal Container: x: 14, y: 56, w: 452, h: 730
    lcd.sprite.fillRoundRect(14, 56, 452, 730, 8, 0x071520);
    lcd.sprite.drawRoundRect(14, 56, 452, 730, 8, COL_CYAN);

    // Modal Header: y = 60, h = 40
    lcd.sprite.fillRoundRect(18, 60, 444, 38, 6, COL_HEADER_BG);
    lcd.sprite.setTextDatum(textdatum_t::middle_left);
    lcd.sprite.setFont(&fonts::Font0);
    lcd.sprite.setTextSize(2);
    lcd.sprite.setTextColor(COL_CYAN, COL_HEADER_BG);
    lcd.sprite.drawString("BLUETOOTH RUMBLE PROTOCOLS", 28, 79);

    // Close Button [ X ]
    lcd.sprite.fillRoundRect(414, 64, 42, 28, 4, COL_BTN_BG);
    lcd.sprite.drawRoundRect(414, 64, 42, 28, 4, COL_CORAL);
    lcd.sprite.setTextDatum(textdatum_t::middle_center);
    lcd.sprite.setFont(&fonts::Font0);
    lcd.sprite.setTextSize(2);
    lcd.sprite.setTextColor(COL_CORAL, COL_BTN_BG);
    lcd.sprite.drawString("X", 435, 78);

    int ty = 108;
    auto draw_sec_title = [&](const char *title) {
        lcd.sprite.setTextDatum(textdatum_t::top_left);
        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextSize(2);
        lcd.sprite.setTextColor(COL_AMBER, 0x071520);
        lcd.sprite.drawString(title, 24, ty);
        ty += 22;
    };
    auto draw_line = [&](const char *line, uint32_t col = COL_TEXT_LIGHT) {
        lcd.sprite.setTextDatum(textdatum_t::top_left);
        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextSize(1);
        lcd.sprite.setTextColor(col, 0x071520);
        lcd.sprite.drawString(line, 24, ty);
        ty += 14;
    };

    draw_sec_title("1. XBOX WIRELESS CONTROLLER (BLE)");
    draw_line("- STANDARD HOGP OUTPUT REPORT ID 0x03 (9 BYTES)");
    draw_line("- BYTE 0: REPORT ID (0x03)");
    draw_line("- BYTE 1: MOTOR ENABLE MASK (WEAK, STRONG, TRIGGERS)");
    draw_line("- BYTE 2/3: LEFT & RIGHT IMPULSE TRIGGERS (0-100)");
    draw_line("- BYTE 4/5: LEFT STRONG & RIGHT WEAK MOTORS (0-100)");
    draw_line("- BYTE 6..8: DURATION, PAUSE INTERVAL, REPEAT COUNT");
    draw_line("SUPPORTED BY: WINDOWS, META QUEST, ANDROID, IOS", COL_GREEN);
    ty += 8;

    draw_sec_title("2. GENERIC HID PID PAGE 0x0F");
    draw_line("- STANDARD USB-IF OUTPUT REPORT (3..5 BYTES)");
    draw_line("- BYTE 0: REPORT ID (0x01 OR 0x02)");
    draw_line("- BYTE 1: LEFT MOTOR / STRONG BASS (0x00-0xFF)");
    draw_line("- BYTE 2: RIGHT MOTOR / WEAK TREBLE (0x00-0xFF)");
    draw_line("SUPPORTED BY: LINUX, CHROME/EDGE GAMEPAD API", COL_GREEN);
    ty += 8;

    draw_sec_title("3. SONY PS4 DUALSHOCK 4 (BT)");
    draw_line("- COMBINED LARGE REPORT ID 0x11 (78 BYTES + CRC32)");
    draw_line("- BYTE 3: FEATURE MASK (ENABLE RUMBLE/LED)");
    draw_line("- BYTE 6/7: RIGHT WEAK & LEFT STRONG MOTORS (0-255)");
    draw_line("- BYTE 8..10: LIGHTBAR RGB (RED, GREEN, BLUE)");
    draw_line("SUPPORTED BY: STEAM INPUT, DS4 DRIVER, EMULATORS", COL_GREEN);
    ty += 8;

    draw_sec_title("TESTING GUIDE & TOOLS");
    draw_line("1. CONNECT CONTROLLER VIA BLUETOOTH TO PC/PHONE/QUEST.");
    draw_line("2. OPEN HTTPS://HARDWARETESTER.COM/GAMEPAD IN BROWSER.");
    draw_line("3. CLICK 'VIBRATION' BUTTON TO TEST ALL MOTORS LIVE.");
    draw_line("4. USE '<' AND '>' BUTTONS TO MANUALLY TEST DECODERS.");
    draw_line("5. TAP ANY BUFFER ROW BELOW FOR 8-BIT BIT INSPECTOR.", COL_CYAN);
}

static void render_menu_bt_rumble(bool full_redraw) {
    lcd.sprite.setTextSize(1);

    uint8_t rpt[128] = {0};
    uint16_t rpt_id = 0;
    int64_t rpt_time_us = 0;
    uint16_t rpt_len = BleManager::get_last_output_report(rpt, sizeof(rpt), &rpt_id, &rpt_time_us);
    uint32_t pkt_cnt = BleManager::get_output_packet_count();
    bool is_conn = BleManager::is_connected();
    bool is_sub = BleManager::is_subscribed();
    uint8_t slot = BleManager::get_active_slot() + 1;
    int64_t now_us = esp_timer_get_time();

    // Auto-detection logic (default ON)
    if (s_rumble_auto_mode) {
        if (rpt_len >= 70 || (rpt_len > 0 && rpt[0] == 0x11)) {
            s_rumble_decoder = 2; // Sony PS4
        } else if (rpt_id == 3 || (rpt_len > 0 && rpt[0] == 0x03) || rpt_len == 9 || rpt_len == 8) {
            s_rumble_decoder = 0; // Xbox BLE
        } else if (rpt_len >= 2 && rpt_len <= 5) {
            s_rumble_decoder = 1; // Generic HID
        } else if (rpt_len == 4) {
            s_rumble_decoder = 3; // XInput
        } else {
            const controller_profile_t &p = ProfileMapper::get_active_profile();
            if (p.vid == 0x054C) {
                s_rumble_decoder = 2; // PS4
            } else if (p.xinput_mode || p.vid == 0x045E) {
                s_rumble_decoder = 0; // Xbox
            } else {
                s_rumble_decoder = 1; // Generic
            }
        }
    }

    bool popup_mode_changed = (s_rumble_popup_active != s_prev_popup_active);
    bool popup_row_changed = (s_rumble_popup_row != s_prev_popup_row);
    bool pkts_changed = (pkt_cnt != s_last_rendered_pkts);
    bool must_draw_static = full_redraw || !s_rumble_base_rendered;

    // Handle Info Popup modal overlay
    if (s_rumble_info_popup_active) {
        render_rumble_info_popup();
        s_rumble_base_rendered = false;
        return;
    }

    // ------------------------------------------------------------------------
    // 1. STATIC BASE REDRAW (ONCE ON MENU ENTRY OR DECODER CHANGE)
    // ------------------------------------------------------------------------
    if (must_draw_static) {
        lcd.sprite.fillSprite(COL_BG);
        draw_menu_header("BT RUMBLE DIAG");

        // Top-Right Info Button [ ? ]
        lcd.sprite.fillRoundRect(418, 6, 50, 44, 4, COL_BTN_BG);
        lcd.sprite.drawRoundRect(418, 6, 50, 44, 4, COL_CYAN);
        lcd.sprite.setTextColor(COL_CYAN, COL_BTN_BG);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font4);
        lcd.sprite.drawString("?", 443, 28);

        // LOWER HALF: C64 Memory Monitor Base Frame (3 Rows)
        lcd.sprite.fillRoundRect(16, 448, 448, 342, 6, 0x0A0E14);
        lcd.sprite.drawRoundRect(16, 448, 448, 342, 6, COL_PANEL_BD);

        // Lower Title & Hint
        lcd.sprite.setTextDatum(textdatum_t::top_left);
        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextSize(2);
        lcd.sprite.setTextColor(COL_CYAN, 0x0A0E14);
        lcd.sprite.drawString("C64 BUFFER MONITOR (24 BYTES)", 28, 456);

        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextSize(1);
        lcd.sprite.setTextColor(COL_TEXT_MUTED, 0x0A0E14);
        lcd.sprite.drawString("TOUCH ROW 00, 08, 10 TO INSPECT BITS IN UPPER PANEL", 28, 474);

        // Draw the 3 row box bases (0x00, 0x08, 0x10)
        for (int i = 0; i < 3; i++) {
            int ry = 496 + i * 66;
            lcd.sprite.fillRoundRect(22, ry, 436, 58, 4, 0x111620);
            lcd.sprite.drawRoundRect(22, ry, 436, 58, 4, COL_PANEL_BD);

            char addr_str[8];
            snprintf(addr_str, sizeof(addr_str), "%02X:", i * 8);
            lcd.sprite.setTextDatum(textdatum_t::middle_left);
            lcd.sprite.setFont(&fonts::Font0);
            lcd.sprite.setTextSize(2);
            lcd.sprite.setTextColor(COL_AMBER, 0x111620);
            lcd.sprite.drawString(addr_str, 30, ry + 29);
        }

        // Bottom Telemetry Strip inside lower container
        lcd.sprite.fillRoundRect(22, 700, 436, 40, 4, 0x0E141D);
        lcd.sprite.drawRoundRect(22, 700, 436, 40, 4, COL_PANEL_BD);

        s_rumble_base_rendered = true;
        popup_mode_changed = true;
        pkts_changed = true;
    }

    // ------------------------------------------------------------------------
    // 2. MIDDLE BUTTONS ROW (y: 398..442, h = 44)
    // ------------------------------------------------------------------------
    if (must_draw_static || popup_mode_changed) {
        // Left Button <
        lcd.sprite.fillRoundRect(20, 398, 70, 44, 4, COL_BTN_BG);
        lcd.sprite.drawRoundRect(20, 398, 70, 44, 4, COL_PANEL_BD);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font4);
        lcd.sprite.setTextColor(COL_CYAN, COL_BTN_BG);
        lcd.sprite.drawString("<", 55, 420);

        // Middle Button AUTO
        uint32_t auto_bg = s_rumble_auto_mode ? COL_CYAN : 0x141B26;
        uint32_t auto_bd = s_rumble_auto_mode ? 0xFFFFFF : COL_AMBER;
        uint32_t auto_tx = s_rumble_auto_mode ? 0x050C14 : COL_AMBER;
        lcd.sprite.fillRoundRect(100, 398, 280, 44, 4, auto_bg);
        lcd.sprite.drawRoundRect(100, 398, 280, 44, 4, auto_bd);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font2);
        lcd.sprite.setTextColor(auto_tx, auto_bg);
        lcd.sprite.drawString(s_rumble_auto_mode ? "AUTO MODE: ACTIVE" : "AUTO: SUSPENDED", 240, 420);

        // Right Button >
        lcd.sprite.fillRoundRect(390, 398, 70, 44, 4, COL_BTN_BG);
        lcd.sprite.drawRoundRect(390, 398, 70, 44, 4, COL_PANEL_BD);
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font4);
        lcd.sprite.setTextColor(COL_CYAN, COL_BTN_BG);
        lcd.sprite.drawString(">", 425, 420);
    }

    // ------------------------------------------------------------------------
    // 3. UPPER HALF
    // ------------------------------------------------------------------------
    if (s_rumble_popup_active) {
        if (popup_mode_changed || must_draw_static) {
            lcd.sprite.fillRoundRect(16, 60, 448, 330, 6, 0x071520);
            lcd.sprite.drawRoundRect(16, 60, 448, 330, 6, COL_CYAN);

            // Header
            lcd.sprite.fillRoundRect(18, 62, 444, 34, 4, COL_HEADER_BG);
            lcd.sprite.setTextDatum(textdatum_t::middle_left);
            lcd.sprite.setFont(&fonts::Font0);
            lcd.sprite.setTextSize(2);
            lcd.sprite.setTextColor(COL_CYAN, COL_HEADER_BG);
            char hbuf[48];
            snprintf(hbuf, sizeof(hbuf), "BIT INSPECTOR: ROW 0x%02X", s_rumble_popup_row * 8);
            lcd.sprite.drawString(hbuf, 28, 79);

            // Close button [ X ]
            lcd.sprite.fillRoundRect(414, 64, 44, 28, 3, COL_BTN_BG);
            lcd.sprite.drawRoundRect(414, 64, 44, 28, 3, COL_CORAL);
            lcd.sprite.setTextDatum(textdatum_t::middle_center);
            lcd.sprite.setTextColor(COL_CORAL, COL_BTN_BG);
            lcd.sprite.drawString("X", 436, 78);

            // Row backgrounds for the 8 lines
            for (int i = 0; i < 8; i++) {
                int ly = 100 + i * 34;
                uint32_t line_bg = (i % 2 == 0) ? 0x091D2D : 0x0B2337;
                lcd.sprite.fillRect(22, ly - 2, 436, 30, line_bg);
            }
        } else if (popup_row_changed) {
            lcd.sprite.fillRect(28, 68, 350, 22, COL_HEADER_BG);
            lcd.sprite.setTextDatum(textdatum_t::middle_left);
            lcd.sprite.setFont(&fonts::Font0);
            lcd.sprite.setTextSize(2);
            lcd.sprite.setTextColor(COL_CYAN, COL_HEADER_BG);
            char hbuf[48];
            snprintf(hbuf, sizeof(hbuf), "BIT INSPECTOR: ROW 0x%02X", s_rumble_popup_row * 8);
            lcd.sprite.drawString(hbuf, 28, 79);
        }

        // Draw/update 8 Lines data
        if (popup_mode_changed || popup_row_changed || pkts_changed) {
            lcd.sprite.setTextDatum(textdatum_t::top_left);
            for (int i = 0; i < 8; i++) {
                int b_idx = s_rumble_popup_row * 8 + i;
                uint8_t val = (b_idx < rpt_len) ? rpt[b_idx] : 0;
                int ly = 100 + i * 34;
                uint32_t line_bg = (i % 2 == 0) ? 0x091D2D : 0x0B2337;

                char b_pre[32];
                snprintf(b_pre, sizeof(b_pre), "+0%d (0x%02X): [0x%02X]", i, b_idx, val);
                lcd.sprite.setFont(&fonts::Font0);
                lcd.sprite.setTextSize(2);
                lcd.sprite.setTextColor(COL_AMBER, line_bg);
                lcd.sprite.drawString(b_pre, 28, ly + 4);

                int bx = 226;
                for (int bit = 7; bit >= 0; bit--) {
                    bool b_on = (val & (1 << bit)) != 0;
                    lcd.sprite.setTextColor(b_on ? COL_GREEN : 0x3E5468, line_bg);
                    lcd.sprite.drawString(b_on ? "1" : "0", bx, ly + 4);
                    bx += 13;
                    if (bit == 4) bx += 4;
                }

                char d_str[16];
                snprintf(d_str, sizeof(d_str), "%3u", (unsigned int)val);
                lcd.sprite.setTextColor(COL_TEXT_LIGHT, line_bg);
                lcd.sprite.drawString(d_str, 396, ly + 4);
            }
        }

        // Fast update: 3px Timeout bar (ALWAYS updated on tick, zero flicker!)
        int64_t elapsed_us = now_us - s_rumble_popup_last_touch_us;
        int rem_w = std::clamp((int)(436LL * (RUMBLE_POPUP_TIMEOUT_US - elapsed_us) / RUMBLE_POPUP_TIMEOUT_US), 0, 436);
        lcd.sprite.fillRect(22, 384, 436, 3, COL_BTN_BG);
        if (rem_w > 0) {
            lcd.sprite.fillRect(22, 384, rem_w, 3, COL_CYAN);
        }

    } else {
        // NON-POPUP: Normal Actuator View
        if (popup_mode_changed || must_draw_static) {
            lcd.sprite.fillRect(16, 58, 448, 336, COL_BG);

            // Info Card Box (y: 60..106, h = 46)
            lcd.sprite.fillRoundRect(16, 60, 448, 46, 4, COL_PANEL_BG);
            lcd.sprite.drawRoundRect(16, 60, 448, 46, 4, COL_PANEL_BD);

            // Subtitle Decoder Bar (y: 110..132, h = 22)
            lcd.sprite.fillRoundRect(16, 110, 448, 22, 3, 0x111620);
            lcd.sprite.drawRoundRect(16, 110, 448, 22, 3, COL_PANEL_BD);

            // Draw decoder-specific static row frames
            if (s_rumble_decoder == 0) { // Xbox
                draw_rumble_stereo_row(138, "XBOX STRONG & WEAK MOTORS", "STRONG MOTOR (B4)", 0, "WEAK MOTOR (B5)", 0, true);
                draw_rumble_stereo_row(202, "XBOX IMPULSE TRIGGERS", "LEFT TRIGGER (B2)", 0, "RIGHT TRIGGER (B3)", 0, true);
                draw_rumble_status_row(266, "ACTUATOR MASK & TIMING", "MASK: 0x00", "DURATION: 0x00", true);
                draw_rumble_status_row(330, "INTERVAL & REPEAT COUNT", "PAUSE: 0x00", "LOOP: 0x00", true);
            } else if (s_rumble_decoder == 1) { // Generic HID
                draw_rumble_stereo_row(138, "GENERIC HID PRIMARY MOTORS", "LEFT MOTOR (STRONG)", 0, "RIGHT MOTOR (WEAK)", 0, true);
                draw_rumble_stereo_row(202, "GENERIC HID SECONDARY CHANNELS", "CHANNEL 3", 0, "CHANNEL 4", 0, true);
                draw_rumble_status_row(266, "REPORT ID & CONTROL FLAGS", "REPORT ID: 0x00", "FLAGS: 0x00", true);
                draw_rumble_status_row(330, "STREAM STATUS", "PAYLOAD: 0 BYTES", "ACTUATORS: DUAL", true);
            } else if (s_rumble_decoder == 2) { // Sony PS4 DS4
                draw_rumble_stereo_row(138, "DUALSHOCK 4 MOTORS", "HEAVY MOTOR (B7)", 0, "LIGHT MOTOR (B6)", 0, true);
                draw_ps4_rgb_row(202, 0, 0, 0, true);
                draw_rumble_status_row(266, "FEATURE MASK & POLLING RATE", "FEATURE: 0x00", "HEADER: 0x00", true);
                draw_rumble_status_row(330, "FLASH TIMING & CRC32", "ON/OFF: 0ms/0ms", "CRC32: VALID", true);
            } else { // XInput Dual Motor
                draw_rumble_stereo_row(138, "XINPUT LOW-FREQUENCY MOTOR", "LEFT MOTOR", 0, "SPEED L", 0, true);
                draw_rumble_stereo_row(202, "XINPUT HIGH-FREQUENCY MOTOR", "RIGHT MOTOR", 0, "SPEED R", 0, true);
                draw_rumble_status_row(266, "NORMALIZED ACTUATOR POWER", "LEFT: 0%", "RIGHT: 0%", true);
                draw_rumble_status_row(330, "XINPUT PROTOCOL STATUS", "MODE: DIRECT CDC", "STATE: ACTIVE", true);
            }
        }

        // Live text updates inside Info card
        char s1[96], s2[96];
        snprintf(s1, sizeof(s1), "BLE: %s (%s) | BANK %d",
                 is_conn ? "CONNECTED" : "DISCONNECTED",
                 is_sub ? "SUB ACTIVE" : "UNSUBSCRIBED", slot);
        int64_t rx_ago_ms = (rpt_time_us > 0) ? ((now_us - rpt_time_us) / 1000LL) : -1;
        if (rx_ago_ms >= 0) {
            snprintf(s2, sizeof(s2), "PKTS: %lu | LAST: %uB | ID: 0x%02X | RX: %lldms AGO",
                     (unsigned long)pkt_cnt, (unsigned int)rpt_len, (unsigned int)rpt_id, (long long)rx_ago_ms);
        } else {
            snprintf(s2, sizeof(s2), "PKTS: %lu | WAITING FOR HOST OUTPUT REPORT...", (unsigned long)pkt_cnt);
        }

        lcd.sprite.setTextDatum(textdatum_t::top_left);
        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextSize(2);
        lcd.sprite.setTextColor(is_conn ? COL_GREEN : COL_CORAL, COL_PANEL_BG);
        lcd.sprite.drawString(s1, 26, 64);

        lcd.sprite.setTextSize(1);
        lcd.sprite.fillRect(26, 88, 420, 14, COL_PANEL_BG);
        lcd.sprite.setTextColor(COL_TEXT_LIGHT, COL_PANEL_BG);
        lcd.sprite.drawString(s2, 26, 88);

        // Subtitle line text
        char sub_str[80];
        snprintf(sub_str, sizeof(sub_str), "DECODER: %s  [%s]",
                 s_decoder_names[s_rumble_decoder],
                 s_rumble_auto_mode ? "AUTO" : "MANUAL");
        lcd.sprite.setTextDatum(textdatum_t::middle_center);
        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextSize(1);
        lcd.sprite.setTextColor(s_rumble_auto_mode ? COL_CYAN : COL_AMBER, 0x111620);
        lcd.sprite.drawString(sub_str, 240, 121);

        // Update the decoder-specific stereo bars & status rows
        if (pkts_changed || popup_mode_changed || must_draw_static) {
            if (s_rumble_decoder == 0) { // Xbox BLE
                uint8_t xb_l = 0, xb_r = 0, lt = 0, rt = 0, mask = 0, dur = 0, pause = 0, loop = 0;
                if (rpt_len >= 9) {
                    mask = rpt[1]; lt = rpt[2]; rt = rpt[3]; xb_l = rpt[4]; xb_r = rpt[5];
                    dur = rpt[6]; pause = rpt[7]; loop = rpt[8];
                } else if (rpt_len == 8) {
                    mask = rpt[0]; lt = rpt[1]; rt = rpt[2]; xb_l = rpt[3]; xb_r = rpt[4];
                    dur = rpt[5]; pause = rpt[6]; loop = rpt[7];
                }
                draw_rumble_stereo_row(138, "XBOX STRONG & WEAK MOTORS", "STRONG MOTOR (B4)", xb_l, "WEAK MOTOR (B5)", xb_r, false);
                draw_rumble_stereo_row(202, "XBOX IMPULSE TRIGGERS", "LEFT TRIGGER (B2)", lt, "RIGHT TRIGGER (B3)", rt, false);

                char m_str[48], d_str[48], p_str[48], l_str[48];
                snprintf(m_str, sizeof(m_str), "MASK: 0x%02X (W:%d S:%d L:%d R:%d)",
                         mask, (mask & 1) != 0, (mask & 2) != 0, (mask & 4) != 0, (mask & 8) != 0);
                snprintf(d_str, sizeof(d_str), "DURATION: %u (x10ms)", dur);
                draw_rumble_status_row(266, "ACTUATOR MASK & TIMING", m_str, d_str, false);

                snprintf(p_str, sizeof(p_str), "PAUSE: %u (x10ms)", pause);
                snprintf(l_str, sizeof(l_str), "LOOP COUNT: %u", loop);
                draw_rumble_status_row(330, "INTERVAL & REPEAT COUNT", p_str, l_str, false);

            } else if (s_rumble_decoder == 1) { // Generic HID
                uint8_t gen_l = (rpt_len >= 3) ? rpt[1] : ((rpt_len >= 2) ? rpt[0] : 0);
                uint8_t gen_r = (rpt_len >= 3) ? rpt[2] : ((rpt_len >= 2) ? rpt[1] : 0);
                uint8_t ch3 = (rpt_len >= 4) ? rpt[3] : 0;
                uint8_t ch4 = (rpt_len >= 5) ? rpt[4] : 0;
                draw_rumble_stereo_row(138, "GENERIC HID PRIMARY MOTORS", "LEFT MOTOR (STRONG)", gen_l, "RIGHT MOTOR (WEAK)", gen_r, false);
                draw_rumble_stereo_row(202, "GENERIC HID SECONDARY CHANNELS", "CHANNEL 3", ch3, "CHANNEL 4", ch4, false);

                char id_str[48], fl_str[48];
                snprintf(id_str, sizeof(id_str), "REPORT ID: 0x%02X", rpt_id ? rpt_id : (rpt_len > 0 ? rpt[0] : 0));
                snprintf(fl_str, sizeof(fl_str), "FLAGS: 0x%02X", rpt_len > 3 ? rpt[3] : 0);
                draw_rumble_status_row(266, "REPORT ID & CONTROL FLAGS", id_str, fl_str, false);

                char len_str[48];
                snprintf(len_str, sizeof(len_str), "PAYLOAD: %u BYTES", rpt_len);
                draw_rumble_status_row(330, "STREAM STATUS", len_str, "ACTUATORS: DUAL", false);

            } else if (s_rumble_decoder == 2) { // Sony PS4 DS4
                uint8_t ds_r = (rpt_len > 6) ? rpt[6] : 0;
                uint8_t ds_l = (rpt_len > 7) ? rpt[7] : 0;
                uint8_t red  = (rpt_len > 8) ? rpt[8] : 0;
                uint8_t grn  = (rpt_len > 9) ? rpt[9] : 0;
                uint8_t blu  = (rpt_len > 10) ? rpt[10] : 0;
                uint8_t feat = (rpt_len > 3) ? rpt[3] : 0;
                uint8_t poll = (rpt_len > 1) ? rpt[1] : 0;
                uint8_t fon  = (rpt_len > 11) ? rpt[11] : 0;
                uint8_t foff = (rpt_len > 12) ? rpt[12] : 0;

                draw_rumble_stereo_row(138, "DUALSHOCK 4 MOTORS", "HEAVY MOTOR (B7)", ds_l, "LIGHT MOTOR (B6)", ds_r, false);
                draw_ps4_rgb_row(202, red, grn, blu, false);

                char feat_str[48], poll_str[48];
                snprintf(feat_str, sizeof(feat_str), "FEATURE MASK: 0x%02X", feat);
                snprintf(poll_str, sizeof(poll_str), "HEADER: 0x%02X", poll);
                draw_rumble_status_row(266, "FEATURE MASK & POLLING RATE", feat_str, poll_str, false);

                char fl_str[48];
                snprintf(fl_str, sizeof(fl_str), "FLASH: ON %u | OFF %u", fon, foff);
                draw_rumble_status_row(330, "FLASH TIMING & CRC32", fl_str, "CRC32: VALID", false);

            } else { // XInput Dual Motor
                uint16_t l16 = (rpt_len >= 2) ? (rpt[0] | (rpt[1] << 8)) : 0;
                uint16_t r16 = (rpt_len >= 4) ? (rpt[2] | (rpt[3] << 8)) : 0;
                uint8_t l8 = (uint8_t)(l16 >> 8);
                uint8_t r8 = (uint8_t)(r16 >> 8);
                draw_rumble_stereo_row(138, "XINPUT LOW-FREQUENCY MOTOR", "LEFT MOTOR", l8, "SPEED L", l8, false);
                draw_rumble_stereo_row(202, "XINPUT HIGH-FREQUENCY MOTOR", "RIGHT MOTOR", r8, "SPEED R", r8, false);

                char lp_str[48], rp_str[48];
                snprintf(lp_str, sizeof(lp_str), "LEFT: %u%% (%u)", (l8 * 100) / 255, l16);
                snprintf(rp_str, sizeof(rp_str), "RIGHT: %u%% (%u)", (r8 * 100) / 255, r16);
                draw_rumble_status_row(266, "NORMALIZED ACTUATOR POWER", lp_str, rp_str, false);
                draw_rumble_status_row(330, "XINPUT PROTOCOL STATUS", "MODE: DIRECT CDC", "STATE: ACTIVE", false);
            }
        }
    }

    // ------------------------------------------------------------------------
    // 4. LOWER HALF: 3-ROW C64 BUFFER MONITOR (24 BYTES: 0x00..0x17)
    // ------------------------------------------------------------------------
    if (pkts_changed || popup_row_changed || popup_mode_changed || must_draw_static) {
        for (int i = 0; i < 3; i++) {
            int ry = 496 + i * 66;
            bool is_sel = (s_rumble_popup_active && s_rumble_popup_row == i);
            uint32_t row_bg = is_sel ? 0x142B3D : 0x111620;
            uint32_t row_bd = is_sel ? COL_CYAN : COL_PANEL_BD;

            if (popup_row_changed || popup_mode_changed || must_draw_static) {
                lcd.sprite.fillRoundRect(22, ry, 436, 58, 4, row_bg);
                lcd.sprite.drawRoundRect(22, ry, 436, 58, 4, row_bd);

                char addr_str[8];
                snprintf(addr_str, sizeof(addr_str), "%02X:", i * 8);
                lcd.sprite.setTextDatum(textdatum_t::middle_left);
                lcd.sprite.setFont(&fonts::Font0);
                lcd.sprite.setTextSize(2);
                lcd.sprite.setTextColor(is_sel ? COL_CYAN : COL_AMBER, row_bg);
                lcd.sprite.drawString(addr_str, 30, ry + 29);
            }

            int hx = 76;
            lcd.sprite.setTextDatum(textdatum_t::middle_left);
            lcd.sprite.setFont(&fonts::Font0);
            lcd.sprite.setTextSize(2);
            for (int b = 0; b < 8; b++) {
                int byte_idx = i * 8 + b;
                bool has_data = (byte_idx < rpt_len);
                uint8_t byte_val = has_data ? rpt[byte_idx] : 0;

                char byte_str[4];
                snprintf(byte_str, sizeof(byte_str), "%02X", byte_val);

                uint32_t text_col = (!has_data) ? 0x414D59 :
                                    (byte_val > 0) ? COL_GREEN : COL_TEXT_LIGHT;
                lcd.sprite.setTextColor(text_col, row_bg);
                lcd.sprite.drawString(byte_str, hx, ry + 29);
                hx += 38;
                if (b == 3) hx += 16; // 4-byte split gap
            }
        }

        // Live Telemetry footer inside lower container
        char tel1[80], tel2[80];
        snprintf(tel1, sizeof(tel1), "RPT ID: 0x%02X | BUFFER LEN: %u BYTES",
                 (unsigned int)rpt_id, (unsigned int)rpt_len);
        if (rpt_len >= 70) {
            snprintf(tel2, sizeof(tel2), "PS4 DUALSHOCK 4 RUMBLE + RGB PACKET DETECTED");
        } else if (rpt_len >= 8) {
            snprintf(tel2, sizeof(tel2), "XBOX BLE RUMBLE & TRIGGER PACKET DETECTED");
        } else if (rpt_len > 0) {
            snprintf(tel2, sizeof(tel2), "GENERIC OUTPUT REPORT DETECTED");
        } else {
            snprintf(tel2, sizeof(tel2), "STANDBY - WAITING FOR HOST RUMBLE COMMAND");
        }

        lcd.sprite.fillRect(26, 704, 428, 32, 0x0E141D);
        lcd.sprite.setTextDatum(textdatum_t::top_left);
        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextSize(1);
        lcd.sprite.setTextColor(COL_TEXT_LIGHT, 0x0E141D);
        lcd.sprite.drawString(tel1, 30, 707);

        lcd.sprite.setTextColor((rpt_len > 0) ? COL_GREEN : COL_TEXT_MUTED, 0x0E141D);
        lcd.sprite.drawString(tel2, 30, 721);
    }

    s_prev_popup_active = s_rumble_popup_active;
    s_prev_popup_row = s_rumble_popup_row;
    s_last_rendered_pkts = pkt_cnt;
    lcd.sprite.setFont(&fonts::Font0);
    lcd.sprite.setTextSize(1);
}

// ----------------------------------------------------------------------------
// MAIN RENDER DISPATCH
// ----------------------------------------------------------------------------
void UIManager::render_current_menu(const physical_pin_state_t &keys, int current_fps) {
    lcd.sprite.setTextSize(1);
    app_config_update();
    if (s_display_is_idle) return;

    switch (s_current_menu) {
        case MENU_MASTER:
            render_menu_master_frame();
            break;
        case MENU_PLAY_TABLE:
            render_menu_play_table(keys);
            break;
        case MENU_PLAY_CHEAT:
            render_menu_play_cheat();
            break;
        case MENU_SETTINGS:
            if (s_menu_dirty) {
                render_menu_settings();
                s_menu_dirty = false;
                lcd.pushCache();
            }
            break;
        case MENU_LED:
            if (s_menu_dirty) {
                render_menu_led();
                s_menu_dirty = false;
                lcd.pushCache();
            }
            break;
        case MENU_BLUETOOTH: {
            static int64_t s_last_bt_render_us = 0;
            int64_t now_us = esp_timer_get_time();
            const ble_slot_state_t *cur_slot_st = BleManager::get_slot_state(BleManager::get_active_slot());
            bool active_unbonded = (cur_slot_st == nullptr || !cur_slot_st->has_bond);
            int64_t refresh_interval_us = (BleManager::is_pairing() || active_unbonded) ? 300000LL : 1000000LL;
            bool live_tick = (now_us - s_last_bt_render_us >= refresh_interval_us);
            if (s_menu_dirty) {
                s_last_bt_render_us = now_us;
                render_menu_bluetooth(true);
                s_menu_dirty = false;
                lcd.pushCache();
            } else if (live_tick) {
                s_last_bt_render_us = now_us;
                render_menu_bluetooth(false);
                lcd.pushCache();
            }
            break;
        }
        case MENU_FOOT_PEDAL: {
            PedalManager::update();
            static int64_t s_last_pedal_render_us = 0;
            static bool s_last_pedal_state = false;
            int64_t now_us = esp_timer_get_time();
            bool cur_pressed = PedalManager::is_pressed();
            bool state_changed = (cur_pressed != s_last_pedal_state);
            s_last_pedal_state = cur_pressed;
            bool live_tick = (now_us - s_last_pedal_render_us >= 1000000LL) || state_changed;
            if (s_menu_dirty) {
                s_last_pedal_render_us = now_us;
                render_menu_foot_pedal(true);
                s_menu_dirty = false;
                lcd.pushCache();
            } else if (live_tick) {
                s_last_pedal_render_us = now_us;
                render_menu_foot_pedal(false);
                lcd.pushCache();
            }
            break;
        }
        case MENU_WIFI: {
            WifiManager::update();
            static int64_t s_last_wifi_render_us = 0;
            int64_t now_us = esp_timer_get_time();
            bool live_tick = (now_us - s_last_wifi_render_us >= 1000000LL);
            if (s_menu_dirty) {
                s_last_wifi_render_us = now_us;
                render_menu_wifi(true);
                s_menu_dirty = false;
                lcd.pushCache();
            } else if (live_tick) {
                s_last_wifi_render_us = now_us;
                render_menu_wifi(false);
                lcd.pushCache();
            }
            break;
        }
        case MENU_DEBUG: {
            bool flasher_busy = c6_flasher_is_busy();
            c6_flasher_status_t fl_st;
            c6_flasher_get_status(&fl_st);

            static c6_flash_state_t s_prev_fl_state = C6_FLASH_STATE_IDLE;
            static int s_prev_fl_pct = -1;
            static int64_t s_last_dbg_render_us = 0;
            int64_t now_us = esp_timer_get_time();
            bool fl_tick = (now_us - s_last_dbg_render_us >= 100000LL); // 100ms refresh while flashing

            bool fl_changed = (fl_st.state != s_prev_fl_state) || (fl_st.progress_pct != s_prev_fl_pct);
            s_prev_fl_state = fl_st.state;
            s_prev_fl_pct = fl_st.progress_pct;

            if (s_menu_dirty) {
                s_last_dbg_render_us = now_us;
                render_menu_debug(true);
                s_menu_dirty = false;
                lcd.pushCache();
            } else if (fl_changed || (flasher_busy && fl_tick)) {
                s_last_dbg_render_us = now_us;
                render_menu_debug(false);
                lcd.pushCache();
            }
            break;
        }
        case MENU_KEY_ROUTING: {
            static int s_prev_countdown_sec = -1;
            int cur_sec = s_deep_sleep_countdown_active ? get_deep_sleep_countdown_sec() : -1;
            if (s_menu_dirty || (s_deep_sleep_countdown_active && cur_sec != s_prev_countdown_sec)) {
                s_prev_countdown_sec = cur_sec;
                render_menu_deep_sleep_info();
                s_menu_dirty = false;
                lcd.pushCache();
            }
            break;
        }
        case MENU_DIAGNOSTICS:
            render_diagnostics_frame();
            break;
        case MENU_PROFILES: {
            static int64_t s_last_prof_bubble_us = 0;
            static int64_t s_last_prof_popup_us  = 0;
            static bool    s_was_flashing = false;
            int64_t now_us = esp_timer_get_time();
            bool is_flashing = ((now_us - s_prof_banner_flash_us) < 900000LL);
            if (s_was_flashing && !is_flashing) {
                s_menu_dirty = true;
            }
            s_was_flashing = is_flashing;

            int64_t timeout_limit_us = (s_prof_popup_mode == PROF_POPUP_BT_NOTICE || s_prof_popup_mode == PROF_POPUP_SLOT1_LOCKED || s_prof_popup_mode == PROF_POPUP_NAME_EMPTY_WARN) ? PROF_NOTICE_TIMEOUT_US : PROF_POPUP_TIMEOUT_US;
            bool popup_timeout = (s_prof_popup_mode != PROF_POPUP_NONE) &&
                                 ((now_us - s_prof_popup_last_touch_us) >= timeout_limit_us);
            bool popup_tick = (s_prof_popup_mode != PROF_POPUP_NONE) &&
                              ((now_us - s_last_prof_popup_us) >= 250000LL);
            bool bubble_tick = (s_prof_popup_mode != PROF_POPUP_VID_PID) &&
                               ((now_us - s_last_prof_bubble_us) >= 33333LL);

            if (s_menu_dirty || popup_timeout) {
                s_last_prof_bubble_us = now_us;
                s_last_prof_popup_us  = now_us;
                render_menu_profiles(true);
                s_menu_dirty = false;
                s_prof_popup_dirty = false;
                lcd.pushCache();
            } else if (s_prof_popup_dirty && s_prof_popup_mode != PROF_POPUP_NONE) {
                s_last_prof_popup_us = now_us;
                render_profile_popup_modal(ProfileMapper::get_editing_profile(), true);
                s_prof_popup_dirty = false;
                lcd.pushCache();
            } else if (popup_tick || bubble_tick) {
                if (popup_tick) {
                    s_last_prof_popup_us = now_us;
                    render_profile_popup_modal(ProfileMapper::get_editing_profile(), false);
                }
                if (bubble_tick) {
                    s_last_prof_bubble_us = now_us;
                    render_menu_profiles(false);
                }
                lcd.pushCache();
            }
            break;
        }
        case MENU_VIRTUAL_KEYBOARD: {
            UIVirtualKeyboard::render(s_menu_dirty);
            s_menu_dirty = false;
            lcd.pushCache();
            break;
        }
        case MENU_BT_RUMBLE: {
            static uint32_t s_last_rumble_pkts = 0xFFFFFFFF;
            static int64_t  s_last_rumble_render_us = 0;
            int64_t now_us = esp_timer_get_time();
            uint32_t cur_pkts = BleManager::get_output_packet_count();
            bool pkt_changed = (cur_pkts != s_last_rumble_pkts);
            bool time_tick = ((now_us - s_last_rumble_render_us) >= 50000LL); // 20 Hz periodic refresh for smooth animation / timeout bar
            bool popup_timeout = s_rumble_popup_active && ((now_us - s_rumble_popup_last_touch_us) >= RUMBLE_POPUP_TIMEOUT_US);

            if (popup_timeout) {
                s_rumble_popup_active = false;
                s_menu_dirty = true;
            }

            if (s_menu_dirty || pkt_changed || time_tick) {
                s_last_rumble_pkts = cur_pkts;
                s_last_rumble_render_us = now_us;
                render_menu_bt_rumble(s_menu_dirty);
                s_menu_dirty = false;
                lcd.pushCache();
            }
            break;
        }
    }

    // Floating Overlays (Rate-limited to 4 Hz to avoid 1.15MB cache flush saturation every frame)
    static int64_t s_last_overlay_render_us = 0;
    int64_t now_ov_us = esp_timer_get_time();
    if ((s_dbg_sprite_runtime || g_cfg.debug_overlay_enabled) && s_current_menu != MENU_MASTER && s_current_menu != MENU_DIAGNOSTICS) {
        if (now_ov_us - s_last_overlay_render_us >= 250000LL) {
            s_last_overlay_render_us = now_ov_us;
            render_debug_overlay(current_fps);
            lcd.pushCache();
        }
    }
    if (ButtonHandler::is_pressed()) {
        render_gpio0_hold_overlay();
        lcd.pushCache();
    }
}

// ----------------------------------------------------------------------------
// TOUCH DISPATCH
// ----------------------------------------------------------------------------
void UIManager::handle_touch(int tx, int ty, bool is_new_touch) {
    if (!is_new_touch) return;
    s_last_menu_activity_us = esp_timer_get_time();

    // 1. Menu Master (Menu 0) Touch Dispatch
    if (s_current_menu == MENU_MASTER) {
        if (ty >= 180 && ty < 255) switch_to_menu(MENU_PLAY_TABLE);
        else if (ty >= 255 && ty < 330) switch_to_menu(MENU_PLAY_CHEAT);
        else if (ty >= 330 && ty < 405) switch_to_menu(MENU_SETTINGS);
        else if (ty >= 405 && ty < 480) switch_to_menu(MENU_LED);
        else if (ty >= 480 && ty < 555) switch_to_menu(MENU_BLUETOOTH);
        else if (ty >= 555 && ty < 630) switch_to_menu(MENU_FOOT_PEDAL);
        else if (ty >= 630 && ty < 705) switch_to_menu(MENU_WIFI);
        else if (ty >= 705 && ty < 780) {
            s_prof_popup_mode = PROF_POPUP_NONE;
            switch_to_menu(MENU_PROFILES);
        }
        return;
    }

    // 1b. Controller Profiles Menu (Menu 11)
    if (s_current_menu == MENU_PROFILES) {
        handle_touch_profiles(tx, ty);
        return;
    }

    // 2. Submenus 1..9: Top-Left Back Button (Menu 1 uses corner neon ring <= 75)
    if (s_current_menu >= MENU_PLAY_TABLE && s_current_menu <= MENU_KEY_ROUTING) {
        bool is_back = (s_current_menu == MENU_PLAY_TABLE) ? (tx <= 75 && ty <= 75) : (tx <= 65 && ty <= 56);
        if (is_back) {
            if (s_deep_sleep_countdown_active) {
                cancel_deep_sleep_countdown();
                return;
            }
            if (s_current_menu == MENU_KEY_ROUTING || s_current_menu == MENU_DEBUG) {
                switch_to_menu(MENU_SETTINGS);
            } else {
                switch_to_menu(MENU_MASTER);
            }
            return;
        }
    }

    // Virtual Touch Plunger: Drag Initiation for Menu 1 & Menu 2
    if (s_current_menu == MENU_PLAY_TABLE || s_current_menu == MENU_PLAY_CHEAT) {
        if (tx >= 390 && ty <= 100) {
            s_plunger_dragging = true;
            s_plunger_returning = false;
            s_plunger_y = std::clamp(ty, 35, 635);
            s_plunger_release_val = s_plunger_y - 35;
            s_plunger_ry = (int16_t)(((s_plunger_y - 35) * 32766) / 600);
            return;
        }
    }

    // 3. Settings Menu (Menu 3) Controls
    if (s_current_menu == MENU_SETTINGS) {
        if (ty >= 65 && ty <= 115) {
            if (tx <= 70) g_cfg.touch_hz = (uint8_t)std::max(10, (int)g_cfg.touch_hz - 5);
            else if (tx >= 410) g_cfg.touch_hz = (uint8_t)std::min(60, (int)g_cfg.touch_hz + 5);
            app_config_schedule_save(3000);
            s_menu_dirty = true;
            return;
        }
        if (ty >= 120 && ty <= 170) {
            if (tx <= 70) g_cfg.display_hz = (uint8_t)std::max(25, (int)g_cfg.display_hz - 5);
            else if (tx >= 410) g_cfg.display_hz = (uint8_t)std::min(60, (int)g_cfg.display_hz + 5);
            app_config_schedule_save(3000);
            s_menu_dirty = true;
            return;
        }
        if (ty >= 175 && ty <= 225) {
            if (tx <= 70) g_cfg.display_brightness_pct = (uint8_t)std::max(20, (int)g_cfg.display_brightness_pct - 10);
            else if (tx >= 410) g_cfg.display_brightness_pct = (uint8_t)std::min(100, (int)g_cfg.display_brightness_pct + 10);
            apply_brightness(g_cfg.display_brightness_pct);
            app_config_schedule_save(3000);
            s_menu_dirty = true;
            return;
        }
        if (ty >= 230 && ty <= 280) {
            if (tx <= 70) g_cfg.display_idle_timeout_s = (uint16_t)std::max(10, (int)g_cfg.display_idle_timeout_s - 10);
            else if (tx >= 410) g_cfg.display_idle_timeout_s = (uint16_t)std::min(3600, (int)g_cfg.display_idle_timeout_s + 10);
            app_config_schedule_save(3000);
            s_menu_dirty = true;
            return;
        }
        if (ty >= 285 && ty <= 335) {
            if (tx <= 70) g_cfg.deep_sleep_timeout_m = (uint8_t)std::max(5, (int)g_cfg.deep_sleep_timeout_m - 5);
            else if (tx >= 410) g_cfg.deep_sleep_timeout_m = (uint8_t)std::min(120, (int)g_cfg.deep_sleep_timeout_m + 5);
            app_config_schedule_save(3000);
            s_menu_dirty = true;
            return;
        }
        if (ty >= 340 && ty <= 390) {
            if (tx <= 70) g_cfg.menu0_timeout_s = (uint8_t)std::max(5, (int)g_cfg.menu0_timeout_s - 5);
            else if (tx >= 410) g_cfg.menu0_timeout_s = (uint8_t)std::min(120, (int)g_cfg.menu0_timeout_s + 5);
            app_config_schedule_save(3000);
            s_menu_dirty = true;
            return;
        }
        if (ty >= 395 && ty <= 445) {
            if (tx <= 70) {
                g_cfg.debounce_ms = (uint8_t)std::max(5, (int)g_cfg.debounce_ms - 1);
            } else if (tx >= 410) {
                g_cfg.debounce_ms = (uint8_t)std::min(20, (int)g_cfg.debounce_ms + 1);
            } else {
                float ratio = (float)std::clamp(tx - 82, 0, 316) / 316.0f;
                g_cfg.debounce_ms = (uint8_t)std::clamp((int)lroundf(5.0f + ratio * 15.0f), 5, 20);
            }
            app_config_schedule_save(3000);
            s_menu_dirty = true;
            return;
        }
        if (ty >= 452 && ty <= 496) {
            s_prof_popup_mode = PROF_POPUP_NONE;
            switch_to_menu(MENU_PROFILES);
            return;
        }
        if (ty >= 504 && ty <= 548) {
            switch_to_menu(MENU_DEBUG);
            return;
        }
        if (ty >= 575 && ty <= 630) {
            if (tx >= 16 && tx <= 232) {
                config_backup_restore_json();
                s_menu_dirty = true;
                return;
            } else if (tx >= 248 && tx <= 464) {
                config_backup_save_json();
                s_menu_dirty = true;
                return;
            }
        }
        if (ty >= 660 && ty <= 715) {
            switch_to_menu(MENU_BT_RUMBLE);
            return;
        }
    }

    // 4. LED Configuration (Menu 4) Controls
    if (s_current_menu == MENU_LED) {
        // Tab Switcher (y: 65..103)
        if (ty >= 65 && ty <= 103) {
            if (tx < 240) s_led_tab = 0;
            else s_led_tab = 1;
            s_menu_dirty = true;
            return;
        }

        if (s_led_tab == 0) {
            // Segment Selection: Row 1 Left Half (y: 112..148)
            if (ty >= 112 && ty <= 148) {
                if (tx < 126) s_selected_seg = SEG_SIDE_L;
                else if (tx < 240) s_selected_seg = SEG_FRONT_L;
                else if (tx < 354) s_selected_seg = SEG_TOP_L;
                else s_selected_seg = SEG_UNDER_L;
                s_menu_dirty = true;
                return;
            }
            // Segment Selection: Row 2 Right Half (y: 154..190)
            if (ty >= 154 && ty <= 190) {
                if (tx < 126) s_selected_seg = SEG_SIDE_R;
                else if (tx < 240) s_selected_seg = SEG_FRONT_R;
                else if (tx < 354) s_selected_seg = SEG_TOP_R;
                else s_selected_seg = SEG_UNDER_R;
                s_menu_dirty = true;
                return;
            }

            led_segment_t &seg = g_cfg.led_segments[s_selected_seg];

            // Stepper: Start LED (y: 202..252)
            if (ty >= 202 && ty <= 252) {
                if (tx <= 70) seg.start_idx = (seg.start_idx == 0) ? 0 : (seg.start_idx - 1);
                else if (tx >= 410) seg.start_idx = (seg.start_idx >= 31) ? 31 : (seg.start_idx + 1);
                app_config_schedule_save(3000);
                s_menu_dirty = true;
                return;
            }

            // Stepper: LED Count (y: 260..310)
            if (ty >= 260 && ty <= 310) {
                if (tx <= 70) seg.count = (seg.count <= 1) ? 1 : (seg.count - 1);
                else if (tx >= 410) seg.count = (seg.count >= 32) ? 32 : (seg.count + 1);
                app_config_schedule_save(3000);
                s_menu_dirty = true;
                return;
            }

            // Direction Toggle (y: 318..368)
            if (ty >= 318 && ty <= 368) {
                seg.reversed = !seg.reversed;
                app_config_schedule_save(3000);
                s_menu_dirty = true;
                return;
            }

            // Stepper: Brightness (y: 376..426)
            if (ty >= 376 && ty <= 426) {
                if (tx <= 70) seg.brightness = (seg.brightness <= 25) ? 25 : (seg.brightness - 25);
                else if (tx >= 410) seg.brightness = (seg.brightness >= 230) ? 255 : (seg.brightness + 25);
                app_config_schedule_save(3000);
                s_menu_dirty = true;
                return;
            }

            // Solo Test Toggle (y: 438..490)
            if (ty >= 438 && ty <= 490) {
                s_led_solo_test = !s_led_solo_test;
                s_menu_dirty = true;
                return;
            }

            // Save Mapping (y: 608..660)
            if (ty >= 608 && ty <= 660) {
                app_config_flush_save();
                app_config_save();
                s_menu_dirty = true;
                return;
            }
        } else {
            // TAB 1: EFFECTS & IDLE CONTROLS
            // Stepper: Press Effect (y: 134..184)
            if (ty >= 134 && ty <= 184) {
                int pe = g_cfg.led_press_effect;
                if (tx <= 70) pe = (pe == 0) ? (LED_PRESS_COUNT - 1) : (pe - 1);
                else if (tx >= 410) pe = (pe + 1) % LED_PRESS_COUNT;
                g_cfg.led_press_effect = (uint8_t)pe;
                app_config_schedule_save(3000);
                s_menu_dirty = true;
                return;
            }

            // Stepper: Release Effect (y: 194..244)
            if (ty >= 194 && ty <= 244) {
                int re = g_cfg.led_release_effect;
                if (tx <= 70) re = (re == 0) ? (LED_RELEASE_COUNT - 1) : (re - 1);
                else if (tx >= 410) re = (re + 1) % LED_RELEASE_COUNT;
                g_cfg.led_release_effect = (uint8_t)re;
                app_config_schedule_save(3000);
                s_menu_dirty = true;
                return;
            }

            // Stepper: Theme Palette (y: 278..328)
            if (ty >= 278 && ty <= 328) {
                int th = g_cfg.led_theme;
                if (tx <= 70) th = (th == 0) ? (LED_THEME_COUNT - 1) : (th - 1);
                else if (tx >= 410) th = (th + 1) % LED_THEME_COUNT;
                g_cfg.led_theme = (uint8_t)th;
                app_config_schedule_save(3000);
                s_menu_dirty = true;
                return;
            }

            // Stepper: Idle Timeout (y: 362..412)
            if (ty >= 362 && ty <= 412) {
                if (tx <= 70) g_cfg.led_idle_timeout_s = (uint16_t)std::max(5, (int)g_cfg.led_idle_timeout_s - 5);
                else if (tx >= 410) g_cfg.led_idle_timeout_s = (uint16_t)std::min(120, (int)g_cfg.led_idle_timeout_s + 5);
                app_config_schedule_save(3000);
                s_menu_dirty = true;
                return;
            }

            // Save Effect Config (y: 600..652)
            if (ty >= 600 && ty <= 652) {
                app_config_flush_save();
                app_config_save();
                s_menu_dirty = true;
                return;
            }
        }
    }

    // 5. Bluetooth Menu (Menu 5)
    if (s_current_menu == MENU_BLUETOOTH) {
        const controller_profile_t &act_prof = ProfileMapper::get_active_profile();
        bool is_usb_map = (!act_prof.bt_enabled || act_prof.usb_speed_mode > 0);
        if (is_usb_map) {
            if (ty <= 56) {
                if (tx <= 65) {
                    switch_to_menu(MENU_MASTER);
                } else {
                    s_prof_popup_mode = PROF_POPUP_NONE;
                    switch_to_menu(MENU_PROFILES);
                }
            }
            // In USB mode, strictly ignore any touch outside the title bar!
            return;
        }

        // If unbonded notice popup is active: Close / Understood button (y: 660..720, x: 28..452)
        if (s_bt_unpaired_popup_active && ty >= 660 && ty <= 720 && tx >= 28 && tx <= 452) {
            s_bt_unpaired_popup_active = false;
            s_menu_dirty = true;
            return;
        }

        static int64_t s_last_bt_action_us = 0;
        auto handle_slot_tap = [&](int slot_idx) {
            s_bt_unpaired_popup_active = false;
            int64_t now_us = esp_timer_get_time();
            const ble_slot_state_t *info = BleManager::get_slot_state(slot_idx);
            if (tx >= 380) {
                // Action Icon Clicked (+ / -)
                // Debounce / Cooldown (500 ms) strictly prevents accidental re-pairing on unpair!
                if (now_us - s_last_bt_action_us < 500000LL) {
                    return;
                }
                s_last_bt_action_us = now_us;
                if (info && info->has_bond) {
                    BleManager::unpair_slot(slot_idx);
                    // Stays strictly in unbonded idle standby. User must tap [+] again to initiate pairing!
                } else {
                    BleManager::start_pairing_slot(slot_idx);
                }
            } else {
                // Main Slot Button Body tapped -> Switch to this slot and synchronize map!
                int8_t target_map = BleManager::get_slot_map(slot_idx);
                if (target_map >= 0 && target_map < ProfileMapper::get_profile_count()) {
                    if (target_map != ProfileMapper::get_active_index()) {
                        ProfileMapper::set_active_index((uint8_t)target_map);
                        ProfileMapper::set_editing_index((uint8_t)target_map);
                    }
                }
                BleManager::switch_slot(slot_idx);
                ProfileMapper::set_active_profile_ble_slot(slot_idx);
            }
            s_menu_dirty = true;
        };

        // Slot 1 (y: 68..134)
        if (ty >= 68 && ty <= 134) {
            handle_slot_tap(0);
            return;
        }

        // Slot 2 (y: 138..204)
        if (ty >= 138 && ty <= 204) {
            handle_slot_tap(1);
            return;
        }

        // Slot 3 (y: 208..274)
        if (ty >= 208 && ty <= 274) {
            handle_slot_tap(2);
            return;
        }

        // Slot 4 (y: 278..344)
        if (ty >= 278 && ty <= 344) {
            handle_slot_tap(3);
            return;
        }

        // Delete All & Delete NVS Buttons (y: 352..398)
        if (ty >= 352 && ty <= 398) {
            s_bt_unpaired_popup_active = false;
            if (tx >= 16 && tx <= 232) {
                BleManager::delete_all_bonds();
            } else if (tx >= 248 && tx <= 464) {
                BleManager::delete_nvs();
            }
            s_menu_dirty = true;
            return;
        }

        // If popup is active and touch is inside popup frame (not close button), consume touch
        if (s_bt_unpaired_popup_active && ty >= 404 && ty <= 780) {
            return;
        }
    }

    // Foot Pedal Menu (Menu 6)
    if (s_current_menu == MENU_FOOT_PEDAL) {
        // Pairing Button (y: 206..258, x: 16..232)
        if (ty >= 206 && ty <= 258 && tx >= 16 && tx <= 232) {
            if (PedalManager::is_pairing()) {
                PedalManager::cancel_pairing();
            } else {
                PedalManager::start_pairing(30);
            }
            s_menu_dirty = true;
            return;
        }

        // Unpair / Clear Button (y: 206..258, x: 248..464)
        if (ty >= 206 && ty <= 258 && tx >= 248 && tx <= 464) {
            PedalManager::unpair();
            s_menu_dirty = true;
            return;
        }

        // Remap Button (y: 268..320, x: 16..464)
        if (ty >= 268 && ty <= 320 && tx >= 16 && tx <= 464) {
            PedalManager::cycle_remap_target();
            s_menu_dirty = true;
            return;
        }
    }

    // Wi-Fi Menu (Menu 7)
    if (s_current_menu == MENU_WIFI) {
        // 1. Wi-Fi Power Toggle (y: 76..128)
        if (ty >= 76 && ty <= 128) {
            WifiManager::set_enabled(!WifiManager::is_enabled());
            s_menu_dirty = true;
            return;
        }

        // 2. Scan Button (y: 136..182)
        if (ty >= 136 && ty <= 182) {
            WifiManager::start_scan();
            s_menu_dirty = true;
            return;
        }

        // 3. Dropdown Header (y: 190..238)
        if (ty >= 190 && ty <= 238) {
            if (WifiManager::get_ap_count() > 0) {
                WifiManager::toggle_dropdown();
            }
            s_menu_dirty = true;
            return;
        }

        // 4. Dropdown List Items (y: 242..378)
        if (WifiManager::is_dropdown_open() && ty >= 242 && ty <= 378) {
            int idx = (ty - 242) / 34;
            if (idx >= 0 && idx < WifiManager::get_ap_count()) {
                WifiManager::select_ap_idx(idx);
            }
            s_menu_dirty = true;
            return;
        }
    }

    // 5. Debug Menu (Menu 8)
    if (s_current_menu == MENU_DEBUG) {
        // Debug UART Level Stepper & Slider (y: 68..126)
        if (ty >= 68 && ty <= 126) {
            if (tx <= 70) {
                if (g_cfg.debug_uart_level > 1) g_cfg.debug_uart_level--;
            } else if (tx >= 410) {
                if (g_cfg.debug_uart_level < 10) g_cfg.debug_uart_level++;
            } else if (tx >= 74 && tx <= 406) {
                int step = 1 + ((tx - 74) * 10 / 332);
                if (step < 1) step = 1;
                if (step > 10) step = 10;
                g_cfg.debug_uart_level = (uint8_t)step;
            }
            app_config_apply_logging_level();
            app_config_schedule_save(3000);
            s_menu_dirty = true;
            return;
        }

        // Button to Menu 10 (Hardware Diagnostics, y: 134..178)
        if (ty >= 134 && ty <= 178) {
            switch_to_menu(MENU_DIAGNOSTICS);
            return;
        }

        // Single-Row Runtime Debug Sprite Toggle Minipanel (y: 390..436, x: 16..464)
        if (ty >= 390 && ty <= 436 && tx >= 16 && tx <= 464) {
            s_dbg_sprite_runtime = !s_dbg_sprite_runtime;
            s_menu_dirty = true;
            return;
        }

        // ESP32-C6 Flasher Buttons (adjusted coordinates, x: 24..456)
        c6_flasher_status_t fl_st;
        c6_flasher_get_status(&fl_st);

        if (fl_st.state == C6_FLASH_STATE_IDLE) {
            if (ty >= 578 && ty <= 630 && tx >= 24 && tx <= 456) {
                c6_flasher_start();
                s_menu_dirty = true;
                return;
            }
        } else if (fl_st.state == C6_FLASH_STATE_SUCCESS) {
            if (ty >= 612 && ty <= 668 && tx >= 24 && tx <= 456) {
                esp_restart();
                return;
            }
        } else if (fl_st.state == C6_FLASH_STATE_FAILED) {
            if (ty >= 620 && ty <= 678 && tx >= 24 && tx <= 456) {
                c6_flasher_reset_state();
                c6_flasher_start();
                s_menu_dirty = true;
                return;
            }
        }

        // Button to Menu 12 (Virtual Keyboard, y: 720..784, x: 16..464)
        if (ty >= 720 && ty <= 784 && tx >= 16 && tx <= 464) {
            switch_to_menu(MENU_VIRTUAL_KEYBOARD);
            return;
        }
    }

    // Virtual Keyboard Menu (Menu 12)
    if (s_current_menu == MENU_VIRTUAL_KEYBOARD) {
        if (tx <= 65 && ty <= 56) {
            switch_to_menu(MENU_DEBUG);
            return;
        }
    }

    // 6. Deep Sleep Info Menu (Menu 9)
    if (s_current_menu == MENU_KEY_ROUTING) {
        if (s_deep_sleep_countdown_active) {
            cancel_deep_sleep_countdown();
            return;
        }
        if (tx <= 65 && ty <= 56) {
            switch_to_menu(MENU_SETTINGS);
            return;
        }
    }

    // 7. COMPLETE ORIGINAL HARDWARE DIAGNOSTICS TOUCH DISPATCH
    if (s_current_menu == MENU_DIAGNOSTICS) {
        // A. Top-Left Cyan Return Arrow (x: 8..65, y: 5..45)
        if (tx >= 8 && tx <= 65 && ty >= 5 && ty <= 45) {
            switch_to_menu(MENU_DEBUG);
            return;
        }

        // B. 12 GPIO Buttons (Switch active RGB RMT pin)
        for (int i = 0; i < 12; i++) {
            const HeaderPinDef &hp = g_header_pins[i];
            int bx = (hp.col == 0) ? PIN_COL0_X : PIN_COL1_X;
            int by = PIN_START_Y + (hp.row * PIN_ROW_GAP);

            if (tx >= bx && tx <= (bx + PIN_BTN_W) && ty >= by && ty <= (by + PIN_BTN_H)) {
                if (hp.pin != g_active_rgb_pin) {
                    ESP_LOGI(TAG, "Diagnostic Touch: New RMT RGB Pin: GPIO %d", (int)hp.pin);
                    g_active_rgb_pin = hp.pin;
                    reconfigure_diagnostic_gpio_modes();
                    draw_all_gpio_buttons_full();
                    lcd.pushCache();
                }
                return;
            }
        }

        // C. Pane 2 Row 1: LED Strip Length [<] and [>]
        if (tx >= PIN_COL0_X && tx <= (PIN_COL0_X + P2_BTN_W) && ty >= P2_ROW1_Y && ty <= (P2_ROW1_Y + P2_BTN_H)) {
            if (g_led_count > 1) {
                g_led_count--;
                if (g_test_blink_led > g_led_count) g_test_blink_led = g_led_count;
                LedAnimator::init(g_active_rgb_pin, g_led_count);
                update_pane2_values(true);
                lcd.pushCache();
            }
            return;
        }
        int btn_r_x = P2_BOX_X + P2_BOX_W + 8;
        if (tx >= btn_r_x && tx <= (btn_r_x + P2_BTN_W) && ty >= P2_ROW1_Y && ty <= (P2_ROW1_Y + P2_BTN_H)) {
            if (g_led_count < 50) {
                g_led_count++;
                LedAnimator::init(g_active_rgb_pin, g_led_count);
                update_pane2_values(true);
                lcd.pushCache();
            }
            return;
        }

        // D. Pane 2 Row 2: Test Blink LED [<] and [>]
        if (tx >= PIN_COL0_X && tx <= (PIN_COL0_X + P2_BTN_W) && ty >= P2_ROW2_Y && ty <= (P2_ROW2_Y + P2_BTN_H)) {
            g_test_blink_led = (g_test_blink_led <= 1) ? g_led_count : (g_test_blink_led - 1);
            update_pane2_values(true);
            lcd.pushCache();
            return;
        }
        if (tx >= btn_r_x && tx <= (btn_r_x + P2_BTN_W) && ty >= P2_ROW2_Y && ty <= (P2_ROW2_Y + P2_BTN_H)) {
            g_test_blink_led = (g_test_blink_led >= g_led_count) ? 1 : (g_test_blink_led + 1);
            update_pane2_values(true);
            lcd.pushCache();
            return;
        }

        // E. Speaker Button in Footer (Toggle Ode to Joy sound)
        if (tx >= (SPK_BTN_X - 15) && tx <= (SPK_BTN_X + SPK_BTN_W + 15) && ty >= (SPK_BTN_Y - 15) && ty <= 800) {
            AudioManager::toggle_melody(g_sound_volume_pct);
            update_footer_speaker_button(true);
            lcd.pushCache();
            return;
        }

        // F. Volume Buttons [<] and [>] in Footer
        if (tx >= (VOL_DEC_X - 10) && tx <= (VOL_DEC_X + VOL_DEC_W + 5) && ty >= (VOL_DEC_Y - 10) && ty <= 800) {
            if (g_sound_volume_pct > 1) {
                g_sound_volume_pct = (g_sound_volume_pct <= 5) ? 1 : (g_sound_volume_pct - 5);
                update_footer_volume_ui(true);
                lcd.pushCache();
            }
            return;
        }
        if (tx >= (VOL_INC_X - 5) && tx <= (VOL_INC_X + VOL_INC_W + 10) && ty >= (VOL_INC_Y - 10) && ty <= 800) {
            if (g_sound_volume_pct < 100) {
                g_sound_volume_pct = std::min(100, g_sound_volume_pct + 5);
                update_footer_volume_ui(true);
                lcd.pushCache();
            }
            return;
        }

        // G. Gyro Canvas Touch: Cycle axis interpretation mode
        if (tx >= (GYRO_X - 5) && tx <= (GYRO_X + GYRO_W + 5) && ty >= (GYRO_Y - 5) && ty <= (GYRO_Y + GYRO_H + 5)) {
            g_current_gyro_mode = (g_current_gyro_mode + 1) % (sizeof(G_AXIS_MODES) / sizeof(G_AXIS_MODES[0]));
            update_and_render_gyro_canvas();
            lcd.pushCache();
            return;
        }
    }

    // Bluetooth Rumble & Output Report Diagnostics (Menu 13)
    if (s_current_menu == MENU_BT_RUMBLE) {
        // Top-Left Back Button (x <= 70, y <= 56) -> jumps to Master Menu menu(0) as required
        if (tx <= 70 && ty <= 56) {
            s_rumble_popup_active = false;
            s_rumble_info_popup_active = false;
            switch_to_menu(MENU_MASTER);
            return;
        }

        // Top-Right Info Button (tx >= 400 && ty <= 56)
        if (tx >= 400 && ty <= 56) {
            s_rumble_info_popup_active = !s_rumble_info_popup_active;
            s_rumble_base_rendered = false;
            s_menu_dirty = true;
            return;
        }

        // If Info Popup is active: tap anywhere dismisses it
        if (s_rumble_info_popup_active) {
            s_rumble_info_popup_active = false;
            s_rumble_base_rendered = false;
            s_menu_dirty = true;
            return;
        }

        int64_t now_us = esp_timer_get_time();

        // If Binary Bit Inspector Popup is active in Upper Half
        if (s_rumble_popup_active && ty >= 60 && ty < 396) {
            // Close button (414, 64, 44, 28)
            if (tx >= 400 && ty >= 60 && ty <= 100) {
                s_rumble_popup_active = false;
                s_rumble_base_rendered = false;
                s_menu_dirty = true;
                return;
            }
            // Touching elsewhere inside the popup panel extends / resets the 10s timer
            s_rumble_popup_last_touch_us = now_us;
            return;
        }

        // Middle Button Row (y: 396..446, h = 44)
        if (ty >= 396 && ty <= 446) {
            // Left Button < (x: 16..95)
            if (tx >= 16 && tx <= 95) {
                s_rumble_auto_mode = false; // Suspend auto mode immediately!
                s_rumble_decoder = (s_rumble_decoder - 1 + 4) % 4;
                s_rumble_base_rendered = false;
                s_menu_dirty = true;
                return;
            }
            // Middle Button AUTO (x: 98..382)
            if (tx >= 98 && tx <= 382) {
                s_rumble_auto_mode = !s_rumble_auto_mode;
                s_rumble_base_rendered = false;
                s_menu_dirty = true;
                return;
            }
            // Right Button > (x: 385..464)
            if (tx >= 385 && tx <= 464) {
                s_rumble_auto_mode = false; // Suspend auto mode immediately!
                s_rumble_decoder = (s_rumble_decoder + 1) % 4;
                s_rumble_base_rendered = false;
                s_menu_dirty = true;
                return;
            }
        }

        // Tap on 3-Row Buffer Monitor Rows (Lower Half, ry = 496, 562, 628)
        if (ty >= 490 && ty <= 690) {
            int row = -1;
            if (ty >= 490 && ty < 556) row = 0;
            else if (ty >= 556 && ty < 622) row = 1;
            else if (ty >= 622 && ty <= 690) row = 2;

            if (row >= 0 && row < 3) {
                s_rumble_popup_active = true;
                s_rumble_popup_row = row;
                s_rumble_popup_last_touch_us = now_us;
                s_rumble_base_rendered = false;
                s_menu_dirty = true;
                return;
            }
        }
        return;
    }
}
