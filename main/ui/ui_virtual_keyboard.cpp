#include "ui/ui_virtual_keyboard.hpp"
#include "ui/ui_manager.hpp"
#include "ble/ble_manager.hpp"
#include "usb/usb_hid_std.hpp"
#include "LGFX_Config.hpp"
#include "esp_log.h"
#include "esp_timer.h"
#include <string.h>
#include <stdio.h>

static const char *TAG = "UI_VKEYBOARD";

#define lcd (UIManager::get_lcd())

// Color Palette consistent with PBWZ Lopaka UI
static const uint32_t COL_BG          = 0x0D1117; // Deep Dark
static const uint32_t COL_PANEL_BG   = 0x161B22; // Panel Card Background
static const uint32_t COL_PANEL_BD   = 0x30363D; // Subtle Border
static const uint32_t COL_BTN_BG     = 0x21262D; // Standard Key Background
static const uint32_t COL_BTN_BD     = 0x484F58; // Standard Key Border
static const uint32_t COL_TEXT_LIGHT = 0xF0F6FC; // Bright White
static const uint32_t COL_TEXT_MUTED = 0x8B949E; // Muted Gray
static const uint32_t COL_CYAN       = 0x58A6FF; // Pinball Accent Cyan
static const uint32_t COL_GREEN      = 0x3FB950; // Active Pressed Green
static const uint32_t COL_GREEN_BG   = 0x13381B; // Active Pressed Background
static const uint32_t COL_AMBER      = 0xD29922; // Latched Modifier Amber
static const uint32_t COL_CORAL      = 0xF85149; // Warning / Reset Coral

struct vk_key_t {
    int16_t     x;
    int16_t     y;
    int16_t     w;
    int16_t     h;
    const char *label;
    uint8_t     hid_code;      // Standard USB HID Usage ID (Page 0x07)
    uint8_t     modifier_bit;  // Bit in HID modifier byte (0x01..0x80)
    bool        is_modifier;   // True for Shift, Ctrl, Alt, Win, Caps
    bool        is_hotkey;     // True for dedicated Pinball hotkeys
};

// ----------------------------------------------------------------------------
// 101-KEY LAYOUT DEFINITION (Optimized for 480x800 Portrait MIPI DSI)
// ----------------------------------------------------------------------------
static const vk_key_t s_keys[] = {
    // --- ROW 0 (y=90): F1 .. F6 + ESC ---
    {  8,  90, 62, 52, "ESC",  0x29, 0, false, false },
    { 74,  90, 62, 52, "F1",   0x3A, 0, false, false },
    { 140, 90, 62, 52, "F2",   0x3B, 0, false, false },
    { 206, 90, 62, 52, "F3",   0x3C, 0, false, false },
    { 272, 90, 62, 52, "F4",   0x3D, 0, false, false },
    { 338, 90, 62, 52, "F5",   0x3E, 0, false, false },
    { 404, 90, 68, 52, "F6",   0x3F, 0, false, false },

    // --- ROW 1 (y=147): F7 .. F12 + PRTSC ---
    {  8, 147, 62, 52, "F7",   0x40, 0, false, false },
    { 74, 147, 62, 52, "F8",   0x41, 0, false, false },
    { 140, 147, 62, 52, "F9",  0x42, 0, false, false },
    { 206, 147, 62, 52, "F10", 0x43, 0, false, false },
    { 272, 147, 62, 52, "F11", 0x44, 0, false, false },
    { 338, 147, 62, 52, "F12", 0x45, 0, false, false },
    { 404, 147, 68, 52, "PRT", 0x46, 0, false, false },

    // --- ROW 2 (y=204): Numbers 1..0, Grave, Backspace ---
    {  8, 204, 34, 52, "`",    0x35, 0, false, false },
    { 45, 204, 34, 52, "1",    0x1E, 0, false, false },
    { 82, 204, 34, 52, "2",    0x1F, 0, false, false },
    { 119, 204, 34, 52, "3",   0x20, 0, false, false },
    { 156, 204, 34, 52, "4",   0x21, 0, false, false },
    { 193, 204, 34, 52, "5",   0x22, 0, false, false },
    { 230, 204, 34, 52, "6",   0x23, 0, false, false },
    { 267, 204, 34, 52, "7",   0x24, 0, false, false },
    { 304, 204, 34, 52, "8",   0x25, 0, false, false },
    { 341, 204, 34, 52, "9",   0x26, 0, false, false },
    { 378, 204, 34, 52, "0",   0x27, 0, false, false },
    { 415, 204, 57, 52, "BS",  0x2A, 0, false, false },

    // --- ROW 3 (y=261): TAB, QWERTYUIOP, -, = ---
    {  8, 261, 46, 52, "TAB",  0x2B, 0, false, false },
    { 57, 261, 31, 52, "Q",    0x14, 0, false, false },
    { 91, 261, 31, 52, "W",    0x1A, 0, false, false },
    { 125, 261, 31, 52, "E",   0x08, 0, false, false },
    { 159, 261, 31, 52, "R",   0x15, 0, false, false },
    { 193, 261, 31, 52, "T",   0x17, 0, false, false },
    { 227, 261, 31, 52, "Y",   0x1C, 0, false, false },
    { 261, 261, 31, 52, "U",   0x18, 0, false, false },
    { 295, 261, 31, 52, "I",   0x0C, 0, false, false },
    { 329, 261, 31, 52, "O",   0x12, 0, false, false },
    { 363, 261, 31, 52, "P",   0x13, 0, false, false },
    { 397, 261, 34, 52, "-",   0x2D, 0, false, false },
    { 434, 261, 38, 52, "=",   0x2E, 0, false, false },

    // --- ROW 4 (y=318): CAPS, ASDFGHJKL, [, ], \ ---
    {  8, 318, 52, 52, "CAPS", 0x39, 0, true,  false },
    { 63, 318, 31, 52, "A",    0x04, 0, false, false },
    { 97, 318, 31, 52, "S",    0x16, 0, false, false },
    { 131, 318, 31, 52, "D",   0x07, 0, false, false },
    { 165, 318, 31, 52, "F",   0x09, 0, false, false },
    { 199, 318, 31, 52, "G",   0x0A, 0, false, false },
    { 233, 318, 31, 52, "H",   0x0B, 0, false, false },
    { 267, 318, 31, 52, "J",   0x0D, 0, false, false },
    { 301, 318, 31, 52, "K",   0x0E, 0, false, false },
    { 335, 318, 31, 52, "L",   0x0F, 0, false, false },
    { 369, 318, 32, 52, "[",   0x2F, 0, false, false },
    { 404, 318, 32, 52, "]",   0x30, 0, false, false },
    { 439, 318, 33, 52, "\\",  0x31, 0, false, false },

    // --- ROW 5 (y=375): SHIFT, ZXCVBNM, ;, ', ,, ., / ---
    {  8, 375, 48, 52, "SHFT", 0x00, 0x02, true, false },
    { 59, 375, 31, 52, "Z",    0x1D, 0, false, false },
    { 93, 375, 31, 52, "X",    0x1B, 0, false, false },
    { 127, 375, 31, 52, "C",   0x06, 0, false, false },
    { 161, 375, 31, 52, "V",   0x19, 0, false, false },
    { 195, 375, 31, 52, "B",   0x05, 0, false, false },
    { 229, 375, 31, 52, "N",   0x11, 0, false, false },
    { 263, 375, 31, 52, "M",   0x10, 0, false, false },
    { 297, 375, 31, 52, ";",   0x33, 0, false, false },
    { 331, 375, 31, 52, "'",   0x34, 0, false, false },
    { 365, 375, 31, 52, ",",   0x36, 0, false, false },
    { 399, 375, 31, 52, ".",   0x37, 0, false, false },
    { 433, 375, 39, 52, "/",   0x38, 0, false, false },

    // --- ROW 6 (y=432): CTRL, WIN, ALT, SPACE, ALTGR, ENTER ---
    {  8, 432, 58, 52, "CTRL", 0x00, 0x01, true,  false },
    { 70, 432, 48, 52, "WIN",  0x00, 0x08, true,  false },
    { 122, 432, 48, 52, "ALT",  0x00, 0x04, true,  false },
    { 174, 432, 166, 52, "SPACE", 0x2C, 0, false, false },
    { 344, 432, 52, 52, "AGR",  0x00, 0x40, true,  false },
    { 400, 432, 72, 52, "ENTER", 0x28, 0, false, false },

    // --- ROW 7 (y=489): INS, DEL, HOME, END, PGUP, PGDN ---
    {  8, 489, 72, 52, "INS",   0x49, 0, false, false },
    { 85, 489, 72, 52, "DEL",   0x4C, 0, false, false },
    { 162, 489, 72, 52, "HOME", 0x4A, 0, false, false },
    { 239, 489, 72, 52, "END",  0x4D, 0, false, false },
    { 316, 489, 72, 52, "PGUP", 0x4B, 0, false, false },
    { 393, 489, 79, 52, "PGDN", 0x4E, 0, false, false },

    // --- ROW 8 (y=546): PAUSE, LEFT, UP, DOWN, RIGHT, MENU ---
    {  8, 546, 72, 52, "PAUSE", 0x48, 0, false, false },
    { 85, 546, 72, 52, "<",     0x50, 0, false, false },
    { 162, 546, 72, 52, "^",    0x52, 0, false, false },
    { 239, 546, 72, 52, "v",    0x51, 0, false, false },
    { 316, 546, 72, 52, ">",    0x4F, 0, false, false },
    { 393, 546, 79, 52, "APP",  0x65, 0, false, false },

    // --- ROW 9 (y=603): PINBALL QUICK TEST HOTKEYS ---
    {  8, 603, 72, 52, "L-FLIP", 0x18, 0, false, true }, // 'U'
    { 85, 603, 72, 52, "R-FLIP", 0x23, 0, false, true }, // '6'
    { 162, 603, 72, 52, "PLUNG", 0x25, 0, false, true }, // '8'
    { 239, 603, 72, 52, "COIN",  0x22, 0, false, true }, // '5'
    { 316, 603, 72, 52, "START", 0x1E, 0, false, true }, // '1'
    { 393, 603, 79, 52, "CLR-MOD", 0x00, 0, false, false }, // Clears latched modifiers

    // --- ROW 10 (y=660): NUMPAD 1 ---
    {  8, 660, 62, 52, "NLK",   0x53, 0, false, false },
    { 74, 660, 62, 52, "KP /",  0x54, 0, false, false },
    { 140, 660, 62, 52, "KP *", 0x55, 0, false, false },
    { 206, 660, 62, 52, "KP -", 0x56, 0, false, false },
    { 272, 660, 62, 52, "KP 7", 0x5F, 0, false, false },
    { 338, 660, 62, 52, "KP 8", 0x60, 0, false, false },
    { 404, 660, 68, 52, "KP 9", 0x61, 0, false, false },

    // --- ROW 11 (y=717): NUMPAD 2 ---
    {  8, 717, 62, 52, "KP +",  0x57, 0, false, false },
    { 74, 717, 62, 52, "KP 4",  0x5C, 0, false, false },
    { 140, 717, 62, 52, "KP 5", 0x5D, 0, false, false },
    { 206, 717, 62, 52, "KP 6", 0x5E, 0, false, false },
    { 272, 717, 62, 52, "KP 1", 0x59, 0, false, false },
    { 338, 717, 62, 52, "KP 2", 0x5A, 0, false, false },
    { 404, 717, 68, 52, "KP 3", 0x5B, 0, false, false },
};

static const size_t s_keys_count = sizeof(s_keys) / sizeof(s_keys[0]);

// Live State
static bool            s_caps_lock_active = false;
static uint8_t         s_latched_modifiers = 0; // Bitmask of active modifier keys
static const vk_key_t *s_active_pressed_key = nullptr;
static char            s_status_buf[64] = "IDLE (WAITING FOR INPUT)";
static uint32_t        s_tx_count = 0;

static void send_hid_packet(uint8_t keycode, uint8_t modifiers) {
    uint8_t rep[8] = {0};
    rep[0] = modifiers;
    rep[1] = 0x00;
    rep[2] = keycode;

    BleManager::send_keyboard_report(rep);
    UsbHidStd::send_keyboard_report(rep);
    s_tx_count++;
}

static void draw_single_key(const vk_key_t &k, uint32_t bg_col, uint32_t bd_col, uint32_t txt_col) {
    lcd.sprite.fillRoundRect(k.x, k.y, k.w, k.h, 4, bg_col);
    lcd.sprite.drawRoundRect(k.x, k.y, k.w, k.h, 4, bd_col);
    lcd.sprite.setTextDatum(textdatum_t::middle_center);
    if (strlen(k.label) <= 2) {
        lcd.sprite.setFont(&fonts::Font2);
    } else {
        lcd.sprite.setFont(&fonts::Font0);
    }
    lcd.sprite.setTextColor(txt_col, bg_col);
    lcd.sprite.drawString(k.label, k.x + k.w / 2, k.y + k.h / 2);
}

void UIVirtualKeyboard::init(void) {
    s_active_pressed_key = nullptr;
    s_latched_modifiers = 0;
    s_caps_lock_active = false;
    snprintf(s_status_buf, sizeof(s_status_buf), "IDLE (BLE & USB KEYBOARD ACTIVE)");
    release_all();
}

void UIVirtualKeyboard::release_all(void) {
    s_active_pressed_key = nullptr;
    send_hid_packet(0, 0);
}

void UIVirtualKeyboard::render(bool full_redraw) {
    if (full_redraw) {
        lcd.sprite.fillSprite(COL_BG);
        UIManager::draw_menu_header("VIRTUAL KEYBOARD");

        // Status Console Bar (y: 54..86, h: 32)
        lcd.sprite.fillRoundRect(8, 54, 464, 32, 4, COL_PANEL_BG);
        lcd.sprite.drawRoundRect(8, 54, 464, 32, 4, COL_PANEL_BD);

        // Draw all keys initially
        for (size_t i = 0; i < s_keys_count; i++) {
            const vk_key_t &k = s_keys[i];
            bool is_pressed = (&k == s_active_pressed_key);
            bool is_latched = false;

            if (k.is_modifier) {
                if (k.hid_code == 0x39) is_latched = s_caps_lock_active;
                else is_latched = (s_latched_modifiers & k.modifier_bit) != 0;
            }

            uint32_t bg_col = is_pressed ? COL_GREEN_BG :
                              (is_latched ? 0x3D2B05 : (k.is_hotkey ? 0x142838 : COL_BTN_BG));
            uint32_t bd_col = is_pressed ? COL_GREEN :
                              (is_latched ? COL_AMBER : (k.is_hotkey ? COL_CYAN : COL_BTN_BD));
            uint32_t txt_col = is_pressed ? COL_GREEN :
                               (is_latched ? COL_AMBER : (k.is_hotkey ? COL_CYAN : COL_TEXT_LIGHT));

            draw_single_key(k, bg_col, bd_col, txt_col);
        }

        // Info strip at bottom (y: 776)
        lcd.sprite.setTextDatum(textdatum_t::top_center);
        lcd.sprite.setFont(&fonts::Font0);
        lcd.sprite.setTextColor(COL_TEXT_MUTED, COL_BG);
        lcd.sprite.drawString("* REAL-TIME TRANSMISSION * HOLD TO SEND, RELEASE FOR KEY-UP *", 240, 776);
    }

    // Dynamic Status Bar update (runs on every tick)
    lcd.sprite.fillRoundRect(8, 54, 464, 32, 4, COL_PANEL_BG);
    lcd.sprite.drawRoundRect(8, 54, 464, 32, 4, (s_active_pressed_key ? COL_GREEN : COL_PANEL_BD));

    lcd.sprite.setTextDatum(textdatum_t::middle_left);
    lcd.sprite.setFont(&fonts::Font0);
    lcd.sprite.setTextColor(s_active_pressed_key ? COL_GREEN : COL_CYAN, COL_PANEL_BG);
    lcd.sprite.drawString(s_status_buf, 16, 70);

    // Modifier flags in top right of status bar
    char mod_buf[32] = "";
    if (s_caps_lock_active) strcat(mod_buf, "CAPS ");
    if (s_latched_modifiers & 0x02) strcat(mod_buf, "SHFT ");
    if (s_latched_modifiers & 0x01) strcat(mod_buf, "CTRL ");
    if (s_latched_modifiers & 0x04) strcat(mod_buf, "ALT ");
    if (s_latched_modifiers & 0x08) strcat(mod_buf, "WIN ");

    lcd.sprite.setTextDatum(textdatum_t::middle_right);
    lcd.sprite.setTextColor(COL_AMBER, COL_PANEL_BG);
    lcd.sprite.drawString(mod_buf[0] ? mod_buf : "MOD: NONE", 464, 70);
}

bool UIVirtualKeyboard::process_touch(bool touch_active, int tx, int ty) {
    if (touch_active) {
        // Back Button (Top Left 12..65, 10..56)
        if (tx <= 65 && ty <= 56) {
            release_all();
            return true; // Signal UIManager to switch back to MENU_DEBUG
        }

        // Check which key is touched
        const vk_key_t *hit_key = nullptr;
        for (size_t i = 0; i < s_keys_count; i++) {
            const vk_key_t &k = s_keys[i];
            if (tx >= k.x && tx < (k.x + k.w) && ty >= k.y && ty < (k.y + k.h)) {
                hit_key = &k;
                break;
            }
        }

        if (hit_key != nullptr) {
            if (hit_key != s_active_pressed_key) {
                // Key changed or newly pressed
                s_active_pressed_key = hit_key;

                if (hit_key->is_modifier) {
                    if (hit_key->hid_code == 0x39) {
                        // CAPS LOCK Toggle
                        s_caps_lock_active = !s_caps_lock_active;
                        snprintf(s_status_buf, sizeof(s_status_buf), "CAPS LOCK: %s", s_caps_lock_active ? "ON" : "OFF");
                        send_hid_packet(0x39, s_latched_modifiers);
                    } else {
                        // Modifier key toggle/latch (Ctrl, Shift, Alt, Win)
                        s_latched_modifiers ^= hit_key->modifier_bit;
                        snprintf(s_status_buf, sizeof(s_status_buf), "MODIFIER [%s]: %s",
                                 hit_key->label, (s_latched_modifiers & hit_key->modifier_bit) ? "ACTIVE" : "OFF");
                        send_hid_packet(0, s_latched_modifiers);
                    }
                } else if (strcmp(hit_key->label, "CLR-MOD") == 0) {
                    // Reset all modifiers
                    s_latched_modifiers = 0;
                    s_caps_lock_active = false;
                    snprintf(s_status_buf, sizeof(s_status_buf), "ALL MODIFIERS CLEARED");
                    send_hid_packet(0, 0);
                } else {
                    // Regular key or pinball hotkey
                    uint8_t effective_mod = s_latched_modifiers;
                    if (s_caps_lock_active && (hit_key->hid_code >= 0x04 && hit_key->hid_code <= 0x1D)) {
                        effective_mod |= 0x02; // Set Shift for uppercase letter
                    }
                    send_hid_packet(hit_key->hid_code, effective_mod);
                    snprintf(s_status_buf, sizeof(s_status_buf), "SENT: [%s]  HID: 0x%02X", hit_key->label, hit_key->hid_code);
                }

                // Visual refresh: Redraw pressed key highlighted
                draw_single_key(*hit_key, COL_GREEN_BG, COL_GREEN, COL_GREEN);
            }
        }
    } else {
        // Finger lifted / touch released
        if (s_active_pressed_key != nullptr) {
            const vk_key_t *prev = s_active_pressed_key;
            s_active_pressed_key = nullptr;

            // Send Key-Up release report (0 keycode, keeping latched modifiers)
            send_hid_packet(0, s_latched_modifiers);
            snprintf(s_status_buf, sizeof(s_status_buf), "RELEASED: [%s]", prev->label);

            // Redraw released key back to its normal color
            bool is_latched = false;
            if (prev->is_modifier) {
                if (prev->hid_code == 0x39) is_latched = s_caps_lock_active;
                else is_latched = (s_latched_modifiers & prev->modifier_bit) != 0;
            }

            uint32_t bg_col = is_latched ? 0x3D2B05 : (prev->is_hotkey ? 0x142838 : COL_BTN_BG);
            uint32_t bd_col = is_latched ? COL_AMBER : (prev->is_hotkey ? COL_CYAN : COL_BTN_BD);
            uint32_t txt_col = is_latched ? COL_AMBER : (prev->is_hotkey ? COL_CYAN : COL_TEXT_LIGHT);

            draw_single_key(*prev, bg_col, bd_col, txt_col);
        }
    }

    return false;
}
