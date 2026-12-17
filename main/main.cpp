#include "esp_log.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_littlefs.h"
#include "sdkconfig.h"

// Hard safety guard: Never allow building with throttled PSRAM clock (causes MIPI DSI underrun flicker)
#if defined(CONFIG_SPIRAM) && (!defined(CONFIG_SPIRAM_SPEED_200M) || (CONFIG_SPIRAM_SPEED != 200))
#error "FATAL CONFIG ERROR: ESP32-P4 SPIRAM speed MUST be 200 MHz! Building with lower clock causes ST7701 MIPI DSI underruns."
#endif
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "led_strip.h"
#include "version.h"

#include "config/app_config.hpp"
#include "config/profile_mapper.hpp"
#include "input/physical_pins.hpp"
#include "btn/btn_handler.hpp"
#include "ui/ui_manager.hpp"
#include "bridge/wireless_bridge.hpp"
#include "ble/ble_manager.hpp"
#include "wifi/wifi_manager.hpp"
#include "usb/usb_manager.hpp"
#include "audio/audio_manager.hpp"
#include "pedal/pedal_manager.hpp"
#include "soc/usb_dwc_struct.h"

#include <cmath>
#include <algorithm>
#include <cstdio>
#include <cstring>

static const char *TAG = "PBWZ_MAIN";

// Hardware Audio & I2C Pin Definitions
#define AUDIO_PA_GPIO GPIO_NUM_11
#define I2S_DO_GPIO   GPIO_NUM_9
#define I2S_WS_GPIO   GPIO_NUM_10
#define I2S_BCLK_GPIO GPIO_NUM_12
#define I2S_MCLK_GPIO GPIO_NUM_13

#define I2C_SDA_PIN   GPIO_NUM_7
#define I2C_SCL_PIN   GPIO_NUM_8

static i2c_master_bus_handle_t g_i2c_bus = nullptr;
static SemaphoreHandle_t       g_i2c_mutex = nullptr;
static i2c_master_dev_handle_t g_gt911_dev = nullptr;
static i2c_master_dev_handle_t g_qmi_dev = nullptr;
static uint8_t g_gt911_addr = 0x5D;
static uint8_t g_qmi_addr = 0x6B;

// Touch State
static bool g_touch_active = false;
static int  g_touch_x = -1;
static int  g_touch_y = -1;

// QMI8658 Gyro State
static volatile float g_raw_ax = 0.0f, g_raw_ay = 0.0f, g_raw_az = 0.0f;
static volatile float g_target_pitch = 0.0f, g_target_roll = 0.0f;

// LED Strip State
static bool    g_blink_phase = false;
static int64_t g_last_blink_toggle_us = 0;

// Core Loop Counters (Loops per second)
volatile uint32_t g_core0_loops_sec = 0;
volatile uint32_t g_core1_loops_sec = 0;
static volatile uint32_t s_core1_loop_acc = 0;

// Fast inverse square root (Doom / Quake 3 with safe union)
static inline float fast_rsqrt(float number) {
    if (number <= 0.0001f) return 100.0f;
    union {
        float f;
        uint32_t i;
    } conv;
    conv.f = number;
    conv.i = 0x5f3759df - (conv.i >> 1);
    return conv.f * (1.5f - (0.5f * number * conv.f * conv.f));
}

// ----------------------------------------------------------------------------
// HARDWARE INITIALIZATIONS
// ----------------------------------------------------------------------------

static void init_i2c_bus(void) {
    g_i2c_mutex = xSemaphoreCreateMutex();
    ESP_LOGI(TAG, "Initializing I2C Master Bus (SDA: %d, SCL: %d)...", (int)I2C_SDA_PIN, (int)I2C_SCL_PIN);
    i2c_master_bus_config_t bus_cfg = {};
    bus_cfg.i2c_port = I2C_NUM_0;
    bus_cfg.sda_io_num = I2C_SDA_PIN;
    bus_cfg.scl_io_num = I2C_SCL_PIN;
    bus_cfg.clk_source = I2C_CLK_SRC_DEFAULT;
    bus_cfg.glitch_ignore_cnt = 7;
    bus_cfg.flags.enable_internal_pullup = true;

    i2c_new_master_bus(&bus_cfg, &g_i2c_bus);

    // Probe GT911 address (0x5D or 0x14)
    if (i2c_master_probe(g_i2c_bus, 0x5D, 20) == ESP_OK) {
        g_gt911_addr = 0x5D;
    } else if (i2c_master_probe(g_i2c_bus, 0x14, 20) == ESP_OK) {
        g_gt911_addr = 0x14;
    }

    // Add GT911 Device
    i2c_device_config_t touch_cfg = {};
    touch_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    touch_cfg.device_address = g_gt911_addr;
    touch_cfg.scl_speed_hz = 400000;
    i2c_master_bus_add_device(g_i2c_bus, &touch_cfg, &g_gt911_dev);

    // Probe QMI8658 address (0x6B or 0x6A)
    if (i2c_master_probe(g_i2c_bus, 0x6B, 20) == ESP_OK) {
        g_qmi_addr = 0x6B;
    } else if (i2c_master_probe(g_i2c_bus, 0x6A, 20) == ESP_OK) {
        g_qmi_addr = 0x6A;
    }

    // Add QMI8658 Device
    i2c_device_config_t qmi_cfg = {};
    qmi_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    qmi_cfg.device_address = g_qmi_addr;
    qmi_cfg.scl_speed_hz = 400000;
    if (i2c_master_bus_add_device(g_i2c_bus, &qmi_cfg, &g_qmi_dev) == ESP_OK) {
        // CTRL1 (0x02) = 0x40: ADDR_AI=1 (auto-increment), BE=0 (Little-Endian! Bit 5 BE=1 in 0x60 swapped MSB/LSB!)
        // CTRL2 (0x03) = 0x23: Accel ±8g, 1000 Hz ODR
        // CTRL3 (0x04) = 0x63: Gyro ±1024 dps, 1000 Hz ODR
        // CTRL7 (0x08) = 0x03: Enable Accel & Gyro
        uint8_t cmds[][2] = { {0x02, 0x40}, {0x03, 0x23}, {0x04, 0x63}, {0x08, 0x03} };
        for (auto &c : cmds) i2c_master_transmit(g_qmi_dev, c, 2, 20);
    }
}

// 1000 Hz Gyro Sampling Task on Core 1
static void qmi_poll_task_1000hz(void *arg) {
    uint8_t reg = 0x35;
    uint8_t raw[6] = {0};
    bool filter_init = false;

    while (1) {
        s_core1_loop_acc = s_core1_loop_acc + 1;
        if (g_qmi_dev && g_i2c_mutex) {
            if (xSemaphoreTake(g_i2c_mutex, 0) == pdTRUE) {
                if (i2c_master_transmit_receive(g_qmi_dev, &reg, 1, raw, 6, 5) == ESP_OK) {
                    int16_t ax = (int16_t)(raw[0] | (raw[1] << 8));
                    int16_t ay = (int16_t)(raw[2] | (raw[3] << 8));
                    int16_t az = (int16_t)(raw[4] | (raw[5] << 8));

                    if (!filter_init) {
                        g_raw_ax = (float)ax;
                        g_raw_ay = (float)ay;
                        g_raw_az = (float)az;
                        filter_init = true;
                    } else {
                        g_raw_ax = g_raw_ax * 0.90f + (float)ax * 0.10f;
                        g_raw_ay = g_raw_ay * 0.90f + (float)ay * 0.10f;
                        g_raw_az = g_raw_az * 0.90f + (float)az * 0.10f;
                    }

                    float norm_sq = g_raw_ax * g_raw_ax + g_raw_ay * g_raw_ay + g_raw_az * g_raw_az;
                    float inv_norm = (norm_sq > 1000.0f) ? fast_rsqrt(norm_sq) : 0.001f;
                    g_target_pitch = asinf(std::clamp(g_raw_ax * inv_norm, -0.999f, 0.999f));
                    g_target_roll  = asinf(std::clamp(g_raw_ay * inv_norm, -0.999f, 0.999f));
                    UIManager::update_gyro_data(g_target_pitch, g_target_roll, 0.0f);
                    ProfileMapper::feed_imu_sample(ax, ay, az, g_raw_ax, g_raw_ay, g_target_pitch, g_target_roll);
                }
                xSemaphoreGive(g_i2c_mutex);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(1)); // 1ms = 1000 Hz
    }
}

// Touch Input Polling Function
static void poll_touch_input(void) {
    if (!g_gt911_dev || !g_i2c_mutex) {
        g_touch_active = false;
        return;
    }

    if (xSemaphoreTake(g_i2c_mutex, pdMS_TO_TICKS(2)) != pdTRUE) return;

    uint8_t reg_addr[2] = {0x81, 0x4E};
    uint8_t read_buf[7] = {0};
    static int s_gt911_stale_count = 0;

    if (i2c_master_transmit_receive(g_gt911_dev, reg_addr, 2, read_buf, 7, 6) == ESP_OK) {
        uint8_t status = read_buf[0];
        if (status & 0x80) {
            s_gt911_stale_count = 0;
            uint8_t points = status & 0x0F;
            if (points > 0) {
                int raw_x = read_buf[2] | (read_buf[3] << 8);
                int raw_y = read_buf[4] | (read_buf[5] << 8);

                int tx = raw_x;
                int ty = raw_y;
                if (raw_x > 480 && raw_y <= 480) {
                    tx = raw_y;
                    ty = raw_x;
                }
                if (tx >= 0 && tx < 480 && ty >= 0 && ty < 800) {
                    g_touch_active = true;
                    g_touch_x = tx;
                    g_touch_y = ty;
                }
            } else {
                g_touch_active = false;
            }

            uint8_t clr_cmd[3] = {0x81, 0x4E, 0x00};
            i2c_master_transmit(g_gt911_dev, clr_cmd, 3, 5);
        } else {
            // GT911 scan in progress: keep current touch active for up to 30ms (3 polls at 100Hz)
            if (++s_gt911_stale_count > 3) {
                g_touch_active = false;
            }
        }
    }
    xSemaphoreGive(g_i2c_mutex);
}

// ----------------------------------------------------------------------------
// GPIO 0 CALLBACKS
// ----------------------------------------------------------------------------
static void on_gpio0_toggle_slot(void) {
    uint8_t next_slot = (BleManager::get_active_slot() == 0) ? 1 : 0;
    BleManager::switch_slot(next_slot);
    UIManager::mark_dirty();
}

static void on_gpio0_start_pairing(void) {
    BleManager::start_pairing();
    UIManager::mark_dirty();
}

static void on_gpio0_factory_reset(void) {
    app_config_factory_reset();
    esp_restart();
}

static void c6_ble_bringup_task(void *pvParameters) {
    ESP_LOGI(TAG, "[ASYNC_INIT] Starting C6 SDIO Bridge & Bluetooth bringup in background...");
    WirelessBridgeManager::init();
    BleManager::init();
    PedalManager::start_radio();
    ESP_LOGI(TAG, "[ASYNC_INIT] C6 SDIO Bridge, Bluetooth & Pedal Radio bringup completed.");
    vTaskDelete(NULL);
}

// ----------------------------------------------------------------------------
// APPLICATION MAIN ENTRY POINT
// ----------------------------------------------------------------------------
extern "C" void app_main(void) {
    // Elevate main task priority so UI, graphics rendering and physical pin polling never starve
    vTaskPrioritySet(NULL, 15);

    ESP_LOGI(TAG, "==========================================================");
    ESP_LOGI(TAG, " Pinball Wizard 2026 - Controller Framework v%s", FIRMWARE_VERSION_STR);
    ESP_LOGI(TAG, " Pure ESP-IDF C++ (Pinned to v5.4.4, Optimized Architecture)");
    ESP_LOGI(TAG, "==========================================================");

    // 1. Initialize NVS Flash
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    // 2. Initialize UI & Display Subsystem (mounts /littlefs partition, initializes ST7701 panel & sprites)
    UIManager::init();

    // 3. Load Persistent Configuration from /littlefs/app_config.bin & /littlefs/profiles.bin
    app_config_init();
    ProfileMapper::init();
    BleManager::load_slots();

    // Apply loaded persistent display brightness immediately so screen is bright from start
    UIManager::apply_brightness(g_cfg.display_brightness_pct);

    // 4. Initialize I2C Bus & Sensor Tasks
    init_i2c_bus();

    // 5. Initialize Hardware Diagnostics subsystem with I2C bus & mutex
    UIManager::init_diagnostics(g_i2c_bus, g_i2c_mutex);

    // 6. Initialize Audio Subsystem (NS4150 PA GPIO 11 + ES8311 Codec I2S)
    AudioManager::init(g_i2c_bus, g_i2c_mutex);

    // 7. Initialize Upper Bank Physical Pins (>31)
    PhysicalPins::init();

    // 8. Start dedicated 1000 Hz Gyro Sampling Task on Core 1 (Priority 10)
    xTaskCreatePinnedToCore(qmi_poll_task_1000hz, "qmi_1000hz", 4096, NULL, 10, NULL, 1);

    // 9. Start Synchronized Multimedia Intro Demo (Audio + 8x8 Fisher-Yates + Rainbow LEDs)
    // Starts Audio, Display reveals blocks over exactly 3.0s, caches Menu 0 sprites in PSRAM
    UIManager::run_intro_demo();

    // 10. Initialize fast local peripherals (ButtonHandler, Wi-Fi, Pedal, USB Gamepad)
    ButtonHandler::init(on_gpio0_toggle_slot, on_gpio0_start_pairing, on_gpio0_factory_reset);
    WifiManager::init();
    PedalManager::init();
    UsbManager::init_from_profile(ProfileMapper::get_active_profile());

    // 11. Start C6 Wireless Bridge & Bluetooth asynchronously in background on Core 0 (Strict Anti-Regression Rule)
    xTaskCreatePinnedToCore(c6_ble_bringup_task, "c6_ble_boot", 6144, NULL, 3, NULL, 0);

    // 12. View the completed Fisher-Yates splash image for 3 seconds with Rainbow celebration wave
    ESP_LOGI(TAG, "Splash reveal complete. Viewing splash image for 3.0 seconds...");
    UIManager::run_rainbow_demo(3000);

    // 13. Transition LEDs to subtle pinball ambient glow
    UIManager::set_ambient_glow();

    // 14. Switch to Master Menu 0 (or Menu Bluetooth if active boot map is BT but unbonded)
    const controller_profile_t &boot_prof = ProfileMapper::get_active_profile();
    uint8_t boot_slot = boot_prof.ble_slot % BLE_SLOT_MAX;
    const ble_slot_state_t *slot_st = BleManager::get_slot_state(boot_slot);
    bool is_unpaired_bt = (boot_prof.bt_enabled && (slot_st == nullptr || !slot_st->has_bond));

    if (is_unpaired_bt) {
        ESP_LOGW(TAG, "Active boot profile '%s' requires Bluetooth, but Slot %d is unbonded! Redirecting to Menu Bluetooth...",
                 boot_prof.name, boot_slot + 1);
        UIManager::show_unpaired_slot_notice(boot_slot);
        UIManager::switch_to_menu(MENU_BLUETOOTH);
    } else {
        ESP_LOGI(TAG, "Intro sequence complete at %lld ms. Switching to Menu 0 and starting sprite scroll animation...", esp_timer_get_time() / 1000LL);
        UIManager::switch_to_menu(MENU_MASTER);
    }

    ESP_LOGI(TAG, "System bringup complete. Entering prioritized main processing loop...");

    // Timing tracking
    int64_t last_touch_poll_us = 0;
    int64_t last_display_render_us = 0;
    int64_t last_touch_interaction_us = esp_timer_get_time();
    int64_t last_user_activity_us = esp_timer_get_time();
    int64_t last_fps_us = esp_timer_get_time();
    int     frame_count = 0;
    int     measured_fps = g_cfg.display_hz;
    bool    prev_touch_active = false;

    // Previous report states for BLE rate-limiting (133 Hz max, min 7.5 ms interval)
    ble_gamepad_report_t  prev_ble_gp_rep = {};
    hid_keyboard_report_t prev_ble_kb_rep = {};
    int64_t last_ble_send_us = 0;

    // ========================================================================
    // PRIORITIZED MAIN EXECUTION LOOP
    // ========================================================================
    uint32_t core0_loop_acc = 0;
    while (1) {
        core0_loop_acc++;
        int64_t now_us = esp_timer_get_time();

        // --------------------------------------------------------------------
        // PRIORITY 1: Physical Key Acquisition + Profile Mapper Evaluation
        // --------------------------------------------------------------------
        physical_pin_state_t keys = PhysicalPins::poll(g_cfg.remap_btn_y_to_x,
                                                       PedalManager::is_pressed(),
                                                       (uint8_t)PedalManager::get_remap_target(),
                                                       g_cfg.debounce_ms);

        bool any_key_down = (keys.flipper_l || keys.btn_x_l || keys.btn_front_l ||
                             keys.btn_front_r || keys.flipper_r || keys.btn_y_r);
        if (any_key_down) {
            last_user_activity_us = now_us;
            if (UIManager::is_deep_sleep_countdown_active()) {
                UIManager::cancel_deep_sleep_countdown();
            }
        }

        ble_gamepad_report_t  ble_rep = {};
        usb_gamepad_report_t  usb_rep = {};
        xinput_gamepad_report_t xrep  = {};
        hid_keyboard_report_t kb_rep  = {};
        bool has_gp = false;
        bool has_kb = false;

        ProfileMapper::evaluate_loop(keys, now_us, ble_rep, usb_rep, xrep, kb_rep, has_gp, has_kb);
        const controller_profile_t &active_prof = ProfileMapper::get_editing_profile();

        static bool s_prev_plunger_active = false;
        int16_t plunger_val = UIManager::get_plunger_ry();
        if (plunger_val > 0 || s_prev_plunger_active) {
            mapped_action_t pact = (mapped_action_t)active_prof.plunger_action;
            if (pact == ACT_NONE && active_prof.plunger_action == 0) {
                pact = ACT_JOY_RY_NEG;
            }
            int16_t stick_val  = (int16_t)plunger_val;
            uint16_t trig_1023 = (uint16_t)(((int32_t)plunger_val * 1023) / 32766);
            uint8_t  trig_255  = (uint8_t)(((int32_t)plunger_val * 255) / 32766);

            switch (pact) {
                case ACT_JOY_RY_NEG:
                    ble_rep.right_stick_y = -stick_val;
                    usb_rep.rz            = -stick_val;
                    xrep.thumb_ry         = -stick_val;
                    break;
                case ACT_JOY_RY_POS:
                    ble_rep.right_stick_y = stick_val;
                    usb_rep.rz            = stick_val;
                    xrep.thumb_ry         = stick_val;
                    break;
                case ACT_JOY_RX_NEG:
                    ble_rep.right_stick_x = -stick_val;
                    usb_rep.z             = -stick_val;
                    xrep.thumb_rx         = -stick_val;
                    break;
                case ACT_JOY_RX_POS:
                    ble_rep.right_stick_x = stick_val;
                    usb_rep.z             = stick_val;
                    xrep.thumb_rx         = stick_val;
                    break;
                case ACT_JOY_LY_NEG:
                    ble_rep.left_stick_y  = -stick_val;
                    usb_rep.y             = -stick_val;
                    xrep.thumb_ly         = -stick_val;
                    break;
                case ACT_JOY_LY_POS:
                    ble_rep.left_stick_y  = stick_val;
                    usb_rep.y             = stick_val;
                    xrep.thumb_ly         = stick_val;
                    break;
                case ACT_JOY_LX_NEG:
                    ble_rep.left_stick_x  = -stick_val;
                    usb_rep.x             = -stick_val;
                    xrep.thumb_lx         = -stick_val;
                    break;
                case ACT_JOY_LX_POS:
                    ble_rep.left_stick_x  = stick_val;
                    usb_rep.x             = stick_val;
                    xrep.thumb_lx         = stick_val;
                    break;
                case ACT_GYRO_LT_X:
                    ble_rep.brake         = trig_1023;
                    usb_rep.rx            = trig_1023;
                    xrep.trigger_l        = trig_255;
                    break;
                case ACT_GYRO_RT_X:
                    ble_rep.throttle      = trig_1023;
                    usb_rep.ry            = trig_1023;
                    xrep.trigger_r        = trig_255;
                    break;
                default:
                    break;
            }
            if (pact != ACT_NONE) {
                has_gp = true;
            }
            s_prev_plunger_active = (plunger_val > 0);
        }

        // --------------------------------------------------------------------
        // PRIORITY 2: Host Output (Single-Packet Gamepad + 6KRO Keyboard)
        // --------------------------------------------------------------------
        // 1. Bluetooth Low Energy Output (Rate-limited to >= 7.5ms = 133 Hz standard)
        if (active_prof.bt_enabled && UIManager::get_current_menu() != MENU_VIRTUAL_KEYBOARD) {
            bool gp_changed = (memcmp(&ble_rep, &prev_ble_gp_rep, sizeof(ble_gamepad_report_t)) != 0);
            bool kb_changed = (memcmp(&kb_rep,  &prev_ble_kb_rep, sizeof(hid_keyboard_report_t)) != 0);

            if (gp_changed || kb_changed || (now_us - last_ble_send_us) >= 500000LL) {
                if ((now_us - last_ble_send_us) >= 7500LL) { // 7.5 ms interval guard
                    last_ble_send_us = now_us;

                    bool is_xinput = active_prof.xinput_mode;
                    if (gp_changed || (is_xinput && !kb_changed) || (has_gp && !kb_changed)) {
                        prev_ble_gp_rep = ble_rep;
                        BleManager::send_gamepad_report(&ble_rep);
                    }
                    if (!is_xinput && (kb_changed || has_kb || (!has_gp && !gp_changed))) {
                        prev_ble_kb_rep = kb_rep;
                        BleManager::send_keyboard_report((const uint8_t *)&kb_rep);
                    }

                    if (BleManager::is_cc_telemetry_active()) {
                        BleManager::send_cc_telemetry(ble_rep.buttons, g_target_pitch, g_target_roll,
                                                      PedalManager::get_battery_voltage(),
                                                      PedalManager::get_rssi());
                    }
                }
            }
        }

        // 2. USB Gamepad / XInput / Keyboard Output (1000 Hz FS / 2000 Hz HS max rate)
        if (active_prof.usb_speed_mode > 0 && UIManager::get_current_menu() != MENU_VIRTUAL_KEYBOARD) {
            static int64_t s_last_usb_diag_us = 0;
            if ((now_us - s_last_usb_diag_us) >= 3000000LL) {
                s_last_usb_diag_us = now_us;
                ESP_LOGI("USB_DIAG", "DWC2 HS gotgctl=0x%08lX gintsts=0x%08lX dsts=0x%08lX",
                         (unsigned long)USB_DWC_HS.gotgctl_reg.val,
                         (unsigned long)USB_DWC_HS.gintsts_reg.val,
                         (unsigned long)USB_DWC_HS.dsts_reg.val);
            }

            static int64_t s_last_usb_send_us = 0;
            int64_t min_usb_interval_us = (active_prof.usb_speed_mode >= 2) ? 500LL : 1000LL; // 2000 Hz (500us) for High-Speed, 1000 Hz (1000us) for Full-Speed
            if ((now_us - s_last_usb_send_us) >= min_usb_interval_us) {
                s_last_usb_send_us = now_us;
                if (active_prof.xinput_mode) {
                    UsbXInput::send_report(&xrep);
                } else {
                    UsbHidStd::send_report(&usb_rep);
                }
            }

            if (!active_prof.xinput_mode) {
                UsbHidStd::send_keyboard_report((const uint8_t *)&kb_rep);
                UsbHidStd::flush();
            }
        }

        // --------------------------------------------------------------------
        // PRIORITY 3: LED Strip Engine
        // --------------------------------------------------------------------
        if (UIManager::get_current_menu() == MENU_DIAGNOSTICS) {
            if ((now_us - g_last_blink_toggle_us) >= 300000LL) {
                g_blink_phase = !g_blink_phase;
                g_last_blink_toggle_us = now_us;
                UIManager::update_diagnostic_leds(g_blink_phase);
            }
        } else {
            UIManager::update_runtime_leds(keys);
        }

        // --------------------------------------------------------------------
        // PRIORITY 4: Touchscreen Polling (Dynamically Configurable: 10..100 Hz)
        // --------------------------------------------------------------------
        int64_t touch_interval_us = 1000000LL / std::clamp((int)g_cfg.touch_hz, 10, 100);
        // Boost polling to 100 Hz (10 ms) during active touch or playfield interaction to eliminate all latency
        if (g_touch_active || UIManager::get_current_menu() == MENU_PLAY_TABLE || UIManager::get_current_menu() == MENU_PLAY_CHEAT) {
            touch_interval_us = 10000LL;
        }
        if ((now_us - last_touch_poll_us) >= touch_interval_us) {
            last_touch_poll_us = now_us;
            poll_touch_input();
            UIManager::set_touch_state(g_touch_active, g_touch_x, g_touch_y);
        }

        static bool s_was_woken_from_idle = false;
        static int64_t s_wake_ignore_until_us = 0;

        bool is_new_touch = (g_touch_active && !prev_touch_active);
        if (g_touch_active) {
            last_touch_interaction_us = now_us;
            last_user_activity_us = now_us;
            if (UIManager::is_display_idle()) {
                UIManager::set_display_idle(false);
                s_was_woken_from_idle = true;
                s_wake_ignore_until_us = now_us + 250000LL; // 250ms lockout after wake-up
            }
            if (s_was_woken_from_idle) {
                s_wake_ignore_until_us = now_us + 150000LL; // extend lockout while finger is held
            }
            if (UIManager::is_deep_sleep_countdown_active()) {
                UIManager::cancel_deep_sleep_countdown();
            }
        } else {
            s_was_woken_from_idle = false;
        }

        // Screen Sleep Idle Timeout (Physical keys MUST NOT wake display; only touch!)
        if (!UIManager::is_display_idle() && g_cfg.display_idle_timeout_s > 0) {
            if ((now_us - last_touch_interaction_us) >= ((int64_t)g_cfg.display_idle_timeout_s * 1000000LL)) {
                UIManager::set_display_idle(true);
            }
        }

        // Deep Sleep Inactivity Timeout (5..120 minutes)
        if (g_cfg.deep_sleep_timeout_m > 0 && !UIManager::is_deep_sleep_countdown_active()) {
            int64_t deep_sleep_timeout_us = (int64_t)g_cfg.deep_sleep_timeout_m * 60LL * 1000000LL;
            if ((now_us - last_user_activity_us) >= deep_sleep_timeout_us) {
                UIManager::start_deep_sleep_countdown();
            }
        }

        // Touch dispatch: Discard wake-up touches completely until released + debounce window has elapsed!
        if (is_new_touch && !s_was_woken_from_idle && (now_us > s_wake_ignore_until_us)) {
            UIManager::handle_touch(g_touch_x, g_touch_y, is_new_touch);
        }
        prev_touch_active = g_touch_active;

        // --------------------------------------------------------------------
        // PRIORITY 5: HMI & Screen Router (Dynamically Configurable: 25..60 Hz)
        // --------------------------------------------------------------------
        int64_t display_interval_us = 1000000LL / std::clamp((int)g_cfg.display_hz, 25, 60);
        if ((now_us - last_display_render_us) >= display_interval_us) {
            last_display_render_us = now_us;
            UIManager::render_current_menu(keys, measured_fps);

            frame_count++;
            if ((now_us - last_fps_us) >= 1000000LL) {
                measured_fps = frame_count;
                frame_count = 0;
                last_fps_us = now_us;

                g_core0_loops_sec = core0_loop_acc;
                core0_loop_acc = 0;

                g_core1_loops_sec = s_core1_loop_acc;
                s_core1_loop_acc = 0;
            }
        }

        // High-precision microsecond pacing for 2000 Hz loop rate (500 µs interval)
        int64_t loop_end_us = esp_timer_get_time();
        int64_t elapsed_in_loop = loop_end_us - now_us;
        if (elapsed_in_loop < 500LL) {
            esp_rom_delay_us((uint32_t)(500LL - elapsed_in_loop));
        }
        taskYIELD();
    }
}