#pragma once

#include "LGFX_Config.hpp"
#include "config/app_config.hpp"
#include "input/physical_pins.hpp"
#include "btn/btn_handler.hpp"
#include "ble/ble_manager.hpp"
#include "usb/usb_manager.hpp"
#include "audio/audio_manager.hpp"
#include "led_strip.h"
#include <stdint.h>
#include <stdbool.h>

enum MenuId {
  MENU_MASTER       = 0,  // menu(0): Master menu (animated sprites & banner)
  MENU_PLAY_TABLE   = 1,  // menu(1): Play Table
  MENU_PLAY_CHEAT   = 2,  // menu(2): Play Cheat
  MENU_SETTINGS     = 3,  // menu(3): System Settings
  MENU_LED          = 4,  // menu(4): LED Control
  MENU_BLUETOOTH    = 5,  // menu(5): Bluetooth Gamepad
  MENU_FOOT_PEDAL   = 6,  // menu(6): Foot Pedal
  MENU_WIFI         = 7,  // menu(7): WIFI & Network
  MENU_DEBUG        = 8,  // menu(8): Debug & System
  MENU_KEY_ROUTING     = 9,  // menu(9): Deep Sleep Info & Countdown
  MENU_DEEP_SLEEP_INFO = 9,  // Alias for menu(9)
  MENU_DIAGNOSTICS     = 10, // menu(10): Hardware Diagnostics Panel
  MENU_PROFILES        = 11, // menu(11): Controller Profile & Key Mapper (Lopaka UI)
  MENU_VIRTUAL_KEYBOARD = 12, // menu(12): Real-time Virtual Keyboard (101-Key Tester)
  MENU_BT_RUMBLE       = 13  // menu(13): Bluetooth Rumble & Output Report Diagnostics
};

class UIManager {
public:
    static esp_err_t init(void);
    static void      switch_to_menu(MenuId new_menu);
    static MenuId    get_current_menu(void);
    static void      draw_menu_header(const char *title, bool show_back_button = true);
    static void      render_current_menu(const physical_pin_state_t &keys, int current_fps = 60);
    static void      handle_touch(int tx, int ty, bool is_new_touch);
    static void      render_debug_overlay(int current_fps);
    static void      render_gpio0_hold_overlay(void);
    static void      set_display_idle(bool idle);
    static bool      is_display_idle(void);
    static void      start_deep_sleep_countdown(void);
    static void      cancel_deep_sleep_countdown(void);
    static bool      is_deep_sleep_countdown_active(void);
    static int       get_deep_sleep_countdown_sec(void);
    static void      enter_deep_sleep(void);
    static void      apply_brightness(uint8_t pct);
    static void      push_frame(void);
    static void      mark_dirty(void);
    static LGFX_ST7701_P4& get_lcd(void);
    static int16_t   get_plunger_ry(void);

    static void      run_intro_demo(void);
    static void      show_unpaired_slot_notice(uint8_t slot);

    // RGB LED Strip Engine & Animations
    static void      init_led_strip(gpio_num_t pin = GPIO_NUM_29, uint32_t max_leds = 50);
    static void      step_rainbow_demo(void);
    static void      run_rainbow_demo(uint32_t duration_ms);
    static void      set_ambient_glow(void);
    static void      clear_led_strip(void);
    static void      update_runtime_leds(const physical_pin_state_t &keys);

    // Hardware Diagnostics Inspector Integration
    static void      init_diagnostics(i2c_master_bus_handle_t bus, SemaphoreHandle_t mutex);
    static void      set_touch_state(bool active, int x, int y);
    static void      update_diagnostic_leds(bool blink_phase);
    static void      run_i2c_scan(void);
    static void      update_gyro_data(float pitch, float roll, float yaw);
    static gpio_num_t get_active_rgb_pin(void);
    static uint32_t  get_led_count(void);
    static led_strip_handle_t get_led_strip_handle(void);
};
