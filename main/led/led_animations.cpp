#include "led_animations.hpp"
#include "config/profile_mapper.hpp"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <cmath>
#include <algorithm>
#include <cstring>

static const char *TAG = "LED_ANIM";

static led_strip_handle_t s_led_strip = nullptr;
static uint32_t           s_led_count = TOTAL_LEDS_COUNT;
static gpio_num_t         s_active_pin = GPIO_NUM_29;
static uint16_t           s_rainbow_hue = 0;

void LedAnimator::deinit(void) {
    if (s_led_strip) {
        led_strip_clear(s_led_strip);
        led_strip_del(s_led_strip);
        s_led_strip = nullptr;
    }
}

void LedAnimator::init(gpio_num_t pin, uint32_t count) {
    deinit();
    s_active_pin = pin;
    s_led_count = count;

    ESP_LOGI(TAG, "Initializing RMT LED Strip on GPIO %d (%lu LEDs)...", (int)pin, (unsigned long)count);

    led_strip_config_t strip_config = {};
    strip_config.strip_gpio_num = pin;
    strip_config.max_leds = count;
    strip_config.led_pixel_format = LED_PIXEL_FORMAT_GRB;
    strip_config.led_model = LED_MODEL_WS2812;

    led_strip_rmt_config_t rmt_config = {};
    rmt_config.clk_src = RMT_CLK_SRC_DEFAULT;
    rmt_config.resolution_hz = 10 * 1000 * 1000; // 10 MHz
    rmt_config.mem_block_symbols = 64;

    esp_err_t err = led_strip_new_rmt_device(&strip_config, &rmt_config, &s_led_strip);
    if (err == ESP_OK) {
        led_strip_clear(s_led_strip);
    } else {
        ESP_LOGE(TAG, "Failed to initialize RMT LED strip device (err=%d)", (int)err);
    }
}

led_strip_handle_t LedAnimator::get_strip_handle(void) {
    return s_led_strip;
}

void LedAnimator::set_pixel(uint32_t index, uint8_t r, uint8_t g, uint8_t b) {
    if (s_led_strip && index < s_led_count) {
        led_strip_set_pixel(s_led_strip, index, r, g, b);
    }
}

void LedAnimator::set_pixel_mirrored(uint8_t left_index, uint8_t r, uint8_t g, uint8_t b) {
    if (s_led_strip && left_index < HALF_LEDS_COUNT) {
        led_strip_set_pixel(s_led_strip, left_index, r, g, b);
        uint8_t right_index = left_index + HALF_LEDS_COUNT;
        if (right_index < s_led_count) {
            led_strip_set_pixel(s_led_strip, right_index, r, g, b);
        }
    }
}

void LedAnimator::set_all(uint8_t r, uint8_t g, uint8_t b) {
    if (!s_led_strip) return;
    for (uint32_t i = 0; i < s_led_count; i++) {
        led_strip_set_pixel(s_led_strip, i, r, g, b);
    }
}

void LedAnimator::clear(void) {
    if (s_led_strip) {
        led_strip_clear(s_led_strip);
    }
}

void LedAnimator::refresh(void) {
    if (s_led_strip) {
        led_strip_refresh(s_led_strip);
    }
}

void LedAnimator::hsv_to_rgb(uint32_t h, uint32_t s, uint32_t v, uint32_t *r, uint32_t *g, uint32_t *b) {
    h %= 360;
    uint32_t rgb_max = v * 255 / 255;
    uint32_t rgb_min = rgb_max * (255 - s) / 255;
    uint32_t i = h / 60;
    uint32_t diff = h % 60;
    uint32_t rgb_adj = (rgb_max - rgb_min) * diff / 60;

    switch (i) {
        case 0:  *r = rgb_max; *g = rgb_min + rgb_adj; *b = rgb_min; break;
        case 1:  *r = rgb_max - rgb_adj; *g = rgb_max; *b = rgb_min; break;
        case 2:  *r = rgb_min; *g = rgb_max; *b = rgb_min + rgb_adj; break;
        case 3:  *r = rgb_min; *g = rgb_max - rgb_adj; *b = rgb_max; break;
        case 4:  *r = rgb_min + rgb_adj; *g = rgb_min; *b = rgb_max; break;
        default: *r = rgb_max; *g = rgb_min; *b = rgb_max - rgb_adj; break;
    }
}

// ----------------------------------------------------------------------------
// MULTIMEDIA INTRO BOOT ANIMATIONS
// ----------------------------------------------------------------------------
void LedAnimator::step_rainbow_demo(void) {
    if (!s_led_strip) return;
    for (uint32_t i = 0; i < s_led_count; i++) {
        uint32_t hue = (s_rainbow_hue + (i * 360 / s_led_count)) % 360;
        uint32_t r = 0, g = 0, b = 0;
        hsv_to_rgb(hue, 255, 100, &r, &g, &b);
        led_strip_set_pixel(s_led_strip, i, r, g, b);
    }
    led_strip_refresh(s_led_strip);
    s_rainbow_hue = (s_rainbow_hue + 3) % 360;
}

void LedAnimator::run_rainbow_demo(uint32_t duration_ms) {
    TickType_t start_tick = xTaskGetTickCount();
    TickType_t duration_ticks = pdMS_TO_TICKS(duration_ms);
    while ((xTaskGetTickCount() - start_tick) < duration_ticks) {
        step_rainbow_demo();
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

// ----------------------------------------------------------------------------
// DIAGNOSTIC TOOL BLINKING (Menu 10)
// ----------------------------------------------------------------------------
void LedAnimator::update_diagnostic(uint32_t target_led_1based, bool blink_phase) {
    if (!s_led_strip) return;
    led_strip_clear(s_led_strip);
    if (blink_phase) {
        uint32_t target_idx = (target_led_1based > 0) ? (target_led_1based - 1) : 0;
        if (target_idx < s_led_count) {
            led_strip_set_pixel(s_led_strip, target_idx, 0, 220, 255); // Cyan marker
        }
    }
    led_strip_refresh(s_led_strip);
}

// ----------------------------------------------------------------------------
// MAIN RUNTIME ANIMATION ENGINE
// ----------------------------------------------------------------------------
void LedAnimator::update_runtime(const physical_pin_state_t &keys, bool solo_test, led_segment_id_t selected_seg) {
    if (!s_led_strip) return;

    static int64_t s_last_led_refresh_us = 0;
    int64_t now_us = esp_timer_get_time();

    // 1. SOLO LIVE TEST MODE (for physical segment & LED verification)
    if (solo_test) {
        if (now_us - s_last_led_refresh_us < 20000LL) return; // ~50 Hz
        s_last_led_refresh_us = now_us;

        led_strip_clear(s_led_strip);

        if ((int)selected_seg >= 0 && (int)selected_seg < SEG_COUNT) {
            const led_segment_t &seg = g_cfg.led_segments[selected_seg];
            if (seg.count > 0 && seg.start_idx < s_led_count) {
                int step = (int)((now_us / 90000LL) % seg.count);
                int local_idx = seg.reversed ? (seg.count - 1 - step) : step;
                int phys_idx = seg.start_idx + local_idx;

                if (phys_idx >= 0 && phys_idx < (int)s_led_count) {
                    uint8_t br = seg.brightness;
                    led_strip_set_pixel(s_led_strip, phys_idx, br, br, br);

                    int prev_step = (step == 0) ? (seg.count - 1) : (step - 1);
                    int prev_local = seg.reversed ? (seg.count - 1 - prev_step) : prev_step;
                    int prev_phys = seg.start_idx + prev_local;
                    if (prev_phys >= 0 && prev_phys < (int)s_led_count && seg.count > 1) {
                        led_strip_set_pixel(s_led_strip, prev_phys, 0, (uint32_t)(br * 0.4f), (uint32_t)(br * 0.8f));
                    }
                }
            }
        }
        led_strip_refresh(s_led_strip);
        return;
    }

    // 2. NORMAL DYNAMIC & EVENT DRIVEN MODE
    static physical_pin_state_t s_prev_keys = {};
    static int64_t s_flip_l_press_us = 0, s_flip_l_rel_us = 0;
    static int64_t s_flip_r_press_us = 0, s_flip_r_rel_us = 0;
    static int64_t s_btn_x_press_us  = 0, s_btn_x_rel_us  = 0;
    static int64_t s_btn_y_press_us  = 0, s_btn_y_rel_us  = 0;
    static int64_t s_btn_b_press_us  = 0, s_btn_b_rel_us  = 0;
    static int64_t s_btn_a_press_us  = 0, s_btn_a_rel_us  = 0;
    static int64_t s_last_key_activity_us = 0;

    // Track state transitions per button
    if (keys.flipper_l && !s_prev_keys.flipper_l) { s_flip_l_press_us = now_us; s_last_key_activity_us = now_us; }
    if (!keys.flipper_l && s_prev_keys.flipper_l) s_flip_l_rel_us = now_us;

    if (keys.flipper_r && !s_prev_keys.flipper_r) { s_flip_r_press_us = now_us; s_last_key_activity_us = now_us; }
    if (!keys.flipper_r && s_prev_keys.flipper_r) s_flip_r_rel_us = now_us;

    if (keys.btn_x_l && !s_prev_keys.btn_x_l)     { s_btn_x_press_us = now_us;  s_last_key_activity_us = now_us; }
    if (!keys.btn_x_l && s_prev_keys.btn_x_l)     s_btn_x_rel_us = now_us;

    if (keys.btn_y_r && !s_prev_keys.btn_y_r)     { s_btn_y_press_us = now_us;  s_last_key_activity_us = now_us; }
    if (!keys.btn_y_r && s_prev_keys.btn_y_r)     s_btn_y_rel_us = now_us;

    if (keys.btn_front_l && !s_prev_keys.btn_front_l) { s_btn_b_press_us = now_us; s_last_key_activity_us = now_us; }
    if (!keys.btn_front_l && s_prev_keys.btn_front_l) s_btn_b_rel_us = now_us;

    if (keys.btn_front_r && !s_prev_keys.btn_front_r) { s_btn_a_press_us = now_us; s_last_key_activity_us = now_us; }
    if (!keys.btn_front_r && s_prev_keys.btn_front_r) s_btn_a_rel_us = now_us;

    if (keys.flipper_l || keys.flipper_r || keys.btn_x_l || keys.btn_y_r || keys.btn_front_l || keys.btn_front_r) {
        s_last_key_activity_us = now_us;
    }
    s_prev_keys = keys;

    // Refresh LED strip at ~83 Hz (every 12 ms)
    if (now_us - s_last_led_refresh_us < 12000LL) {
        return;
    }
    s_last_led_refresh_us = now_us;

    // SHIFT MODE OVERRIDE: When Front Left (B) is held >= shift_hold_ms, all LEDs turn Blue!
    if (ProfileMapper::is_shift_mode_active()) {
        for (uint32_t i = 0; i < s_led_count; i++) {
            led_strip_set_pixel(s_led_strip, i, 0, 35, 255);
        }
        led_strip_refresh(s_led_strip);
        return;
    }

    // Check Idle Condition
    int64_t idle_thresh_us = (int64_t)g_cfg.led_idle_timeout_s * 1000000LL;
    bool is_idle = (idle_thresh_us > 0) && (now_us - s_last_key_activity_us >= idle_thresh_us);

    if (is_idle) {
        // IDLE PLAYLIST MODE: Random show every 3..12 seconds
        static int s_idle_show = 0;
        static int64_t s_next_idle_switch_us = 0;
        if (now_us >= s_next_idle_switch_us) {
            s_idle_show = (s_idle_show + 1) % 4; // 4 idle shows
            s_next_idle_switch_us = now_us + (4000 + (esp_random() % 8000)) * 1000LL;
        }

        if (s_idle_show == 0) {
            // Show 0: Dual Bat K.I.T.T. Cylon Scanner (Top Bats) + US Police Pulsing (Sides, Front & Underbody)
            for (uint32_t i = 0; i < s_led_count; i++) {
                led_strip_set_pixel(s_led_strip, i, 0, 0, 0);
            }

            // 1. Top Bats: Red K.I.T.T. Cylon Scanner (symmetrically sweeping on flipper bats)
            float phase = (float)(now_us % 1200000LL) / 1200000.0f; // 1.2s sweep
            float norm_pos = 0.5f * (1.0f + sinf(phase * 6.2831853f));

            auto draw_kitt_bat = [&](led_segment_id_t seg_id) {
                const led_segment_t &seg = g_cfg.led_segments[seg_id];
                if (seg.count == 0) return;
                float bat_pos = norm_pos * (seg.count - 1);
                for (int j = 0; j < seg.count; j++) {
                    int local_idx = seg.reversed ? (seg.count - 1 - j) : j;
                    int phys_idx = seg.start_idx + local_idx;
                    if (phys_idx >= 0 && phys_idx < (int)s_led_count) {
                        float dist = fabsf((float)j - bat_pos);
                        if (dist < 2.5f) {
                            float b = (1.0f - dist / 2.5f);
                            uint8_t r = (uint8_t)(255.0f * b);
                            uint8_t g = (uint8_t)(20.0f * b);
                            led_strip_set_pixel(s_led_strip, phys_idx, r, g, 0);
                        }
                    }
                }
            };
            draw_kitt_bat(SEG_TOP_L);
            draw_kitt_bat(SEG_TOP_R);

            // 2. Side 4-LED Segments: American Police Pulsing (Red & Blue smooth double-pulse curves)
            // Period: 1200ms with smooth sinusoidal pulsing waves
            uint32_t police_ms = (uint32_t)((now_us / 1000LL) % 1200);
            uint32_t sub_ms = police_ms % 600;
            bool swap_colors = (((now_us / 1000LL) / 1200) % 2) != 0; // Swap colors every 1.2s

            // Double-pulse smooth sinusoidal curve within 600ms half-period
            auto get_pulse = [](uint32_t ms) -> float {
                if (ms >= 40 && ms < 220) {
                    float p = (float)(ms - 40) / 180.0f;
                    return sinf(p * 3.14159265f);
                } else if (ms >= 260 && ms < 440) {
                    float p = (float)(ms - 260) / 180.0f;
                    return sinf(p * 3.14159265f);
                }
                return 0.0f;
            };

            float pulse = get_pulse(sub_ms);
            bool g1_active = (police_ms < 600);
            bool g1_is_red = (!swap_colors);

            auto calc_police_rgb = [](bool active, float p, bool is_red, uint8_t &out_r, uint8_t &out_g, uint8_t &out_b) {
                if (is_red) {
                    if (active) {
                        out_r = (uint8_t)(20 + 220.0f * p);
                        out_g = (uint8_t)(0  + 8.0f * p);
                        out_b = (uint8_t)(0);
                    } else {
                        // Soft idle red glow
                        out_r = 16;
                        out_g = 0;
                        out_b = 0;
                    }
                } else {
                    if (active) {
                        out_r = (uint8_t)(0);
                        out_g = (uint8_t)(8  + 35.0f * p);
                        out_b = (uint8_t)(25 + 230.0f * p);
                    } else {
                        // Soft idle blue glow
                        out_r = 0;
                        out_g = 2;
                        out_b = 20;
                    }
                }
            };

            uint8_t seg0_r[4], seg0_g[4], seg0_b[4];
            // LEDs 0 and 1: Group 1 (Deco R & Btn X)
            calc_police_rgb(g1_active, pulse, g1_is_red, seg0_r[0], seg0_g[0], seg0_b[0]);
            calc_police_rgb(g1_active, pulse, g1_is_red, seg0_r[1], seg0_g[1], seg0_b[1]);
            // LEDs 2 and 3: Group 2 (Flipper & Deco L)
            calc_police_rgb(!g1_active, pulse, !g1_is_red, seg0_r[2], seg0_g[2], seg0_b[2]);
            calc_police_rgb(!g1_active, pulse, !g1_is_red, seg0_r[3], seg0_g[3], seg0_b[3]);

            // Side Segment Left (seg0: LEDs 0..3)
            for (int i = 0; i < 4; i++) {
                led_strip_set_pixel(s_led_strip, LED_L_DECO_R + i, seg0_r[i], seg0_g[i], seg0_b[i]);
            }

            // Side Segment Right (seg4: LEDs 16..19, mirrored)
            for (int i = 0; i < 4; i++) {
                led_strip_set_pixel(s_led_strip, LED_R_DECO_R + i, seg0_r[i], seg0_g[i], seg0_b[i]);
            }

            // 3. Front LEDs: Tap directly from calculated LED 1 of segment 0 (Zero CPU overhead)
            // Left Front Button B (LED 4)
            led_strip_set_pixel(s_led_strip, LED_L_FRONT_B, seg0_r[1], seg0_g[1], seg0_b[1]);
            // Right Front Button A (LED 20)
            led_strip_set_pixel(s_led_strip, LED_R_FRONT_A, seg0_r[1], seg0_g[1], seg0_b[1]);

            // 4. Bottom/Underbody LEDs: Tap directly from calculated LED 2 of segment 0 (Zero CPU overhead)
            // Left Underbody (LED 15)
            led_strip_set_pixel(s_led_strip, LED_L_UNDERBODY, seg0_r[2], seg0_g[2], seg0_b[2]);
            // Right Underbody (LED 31)
            led_strip_set_pixel(s_led_strip, LED_R_UNDERBODY, seg0_r[2], seg0_g[2], seg0_b[2]);

        } else if (s_idle_show == 1) {
            // Show 1: Full 360 Spectral Rainbow Wave
            float base_hue = (float)(now_us / 16000LL % 360);
            for (uint32_t i = 0; i < s_led_count; i++) {
                uint32_t h = (uint32_t)(base_hue + (i * 360 / s_led_count)) % 360;
                uint32_t r = 0, g = 0, b = 0;
                hsv_to_rgb(h, 255, 90, &r, &g, &b);
                led_strip_set_pixel(s_led_strip, i, r, g, b);
            }

        } else if (s_idle_show == 2) {
            // Show 2: Smooth Breathing Color Plasma
            float p_phase = (float)(now_us / 28000LL) * 0.08f;
            float breath = 0.5f * (1.0f + sinf((float)(now_us / 350000LL)));
            for (uint32_t i = 0; i < s_led_count; i++) {
                float wave = 0.5f * (1.0f + sinf((float)i * 0.25f + p_phase));
                float val = 0.3f + 0.7f * (wave * breath);
                uint32_t r = 0, g = 0, b = 0;
                switch (g_cfg.led_theme) {
                    case LED_THEME_ACID_GREEN: r = 4; g = (uint32_t)(160 * val); b = (uint32_t)(20 * val); break;
                    case LED_THEME_CYBER_CYAN: r = 0; g = (uint32_t)(140 * val); b = (uint32_t)(220 * val); break;
                    case LED_THEME_CYLON_KITT: r = (uint32_t)(200 * val); g = 0; b = 0; break;
                    case LED_THEME_RAINBOW: {
                        uint32_t h = (uint32_t)((now_us / 25000LL) + i * 8) % 360;
                        hsv_to_rgb(h, 255, (uint32_t)(120 * val), &r, &g, &b);
                        break;
                    }
                    default: // LED_THEME_AMBER_GOLD
                        r = (uint32_t)(200 * val); g = (uint32_t)(60 * val); b = 0; break;
                }
                led_strip_set_pixel(s_led_strip, i, r, g, b);
            }

        } else {
            // Show 3: Random Cyber Flash Sparkles across all 32 LEDs (Non-mirrored independent flashes)
            static float s_sparkles[TOTAL_LEDS_COUNT] = {0};
            static uint32_t s_sparkle_hue[TOTAL_LEDS_COUNT] = {0};
            static int64_t s_last_sparkle_spawn_us = 0;

            if (now_us - s_last_sparkle_spawn_us >= 110000LL) { // Spawn every 110 ms
                s_last_sparkle_spawn_us = now_us;
                int rand_led = esp_random() % s_led_count;
                s_sparkles[rand_led] = 1.0f; // 100% boost
                s_sparkle_hue[rand_led] = (esp_random() % 360);
            }

            for (uint32_t i = 0; i < s_led_count; i++) {
                if (s_sparkles[i] > 0.05f) {
                    s_sparkles[i] *= 0.88f; // Decay
                    uint32_t r = 0, g = 0, b = 0;
                    hsv_to_rgb(s_sparkle_hue[i], 240, (uint32_t)(220 * s_sparkles[i]), &r, &g, &b);
                    led_strip_set_pixel(s_led_strip, i, r, g, b);
                } else {
                    s_sparkles[i] = 0.0f;
                    // Low ambient glow for dark LEDs
                    led_strip_set_pixel(s_led_strip, i, 4, 1, 0);
                }
            }
        }
        led_strip_refresh(s_led_strip);
        return;
    }

    // ACTIVE PINBALL MODE
    // 1. Base Ambient Layer (Calculated per LED)
    float phase = (float)(now_us / 25000LL) * 0.08f;
    float amb_r[TOTAL_LEDS_COUNT] = {0};
    float amb_g[TOTAL_LEDS_COUNT] = {0};
    float amb_b[TOTAL_LEDS_COUNT] = {0};

    for (uint32_t i = 0; i < s_led_count && i < TOTAL_LEDS_COUNT; i++) {
        float wave = 0.5f * (1.0f + sinf((float)i * 0.35f + phase));
        switch (g_cfg.led_theme) {
            case LED_THEME_ACID_GREEN:
                amb_r[i] = 1.0f + 2.0f * wave;
                amb_g[i] = 12.0f + 16.0f * wave;
                amb_b[i] = 2.0f + 4.0f * wave;
                break;
            case LED_THEME_CYBER_CYAN:
                amb_r[i] = 0.0f;
                amb_g[i] = 6.0f + 14.0f * wave;
                amb_b[i] = 18.0f + 24.0f * wave;
                break;
            case LED_THEME_CYLON_KITT:
                amb_r[i] = 12.0f + 20.0f * wave;
                amb_g[i] = 0.0f;
                amb_b[i] = 0.0f;
                break;
            case LED_THEME_RAINBOW: {
                uint32_t h = (uint32_t)((now_us / 35000LL) + i * (360 / s_led_count)) % 360;
                uint32_t tr = 0, tg = 0, tb = 0;
                hsv_to_rgb(h, 255, 30, &tr, &tg, &tb);
                amb_r[i] = (float)tr;
                amb_g[i] = (float)tg;
                amb_b[i] = (float)tb;
                break;
            }
            default: // LED_THEME_AMBER_GOLD
                amb_r[i] = 10.0f + 16.0f * wave;
                amb_g[i] = 3.0f + 6.0f * wave;
                amb_b[i] = 0.0f;
                break;
        }
    }

    // 2. Render Reactive Segment Effects
    auto apply_seg_reactive = [&](led_segment_id_t seg_id, int64_t press_us, int64_t rel_us, bool held,
                                  float col_r, float col_g, float col_b, bool is_side_seg) {
        if ((int)seg_id < 0 || (int)seg_id >= SEG_COUNT) return;
        const led_segment_t &seg = g_cfg.led_segments[seg_id];
        if (seg.count == 0) return;

        float press_age_ms = (press_us > 0) ? (float)(now_us - press_us) / 1000.0f : 99999.0f;
        float rel_age_ms   = (rel_us > 0)   ? (float)(now_us - rel_us) / 1000.0f   : 99999.0f;
        float seg_intensity = (float)seg.brightness / 255.0f;

        for (int j = 0; j < seg.count; j++) {
            int local_idx = seg.reversed ? (seg.count - 1 - j) : j;
            int phys_idx = seg.start_idx + local_idx;
            if (phys_idx < 0 || phys_idx >= (int)s_led_count || phys_idx >= TOTAL_LEDS_COUNT) continue;

            float boost = 0.0f;

            switch (g_cfg.led_press_effect) {
                case LED_PRESS_FLASH:
                    if (press_age_ms < 160.0f) {
                        boost = (1.0f - (press_age_ms / 160.0f));
                    }
                    break;
                case LED_PRESS_SHOCKWAVE:
                    if (press_age_ms < 280.0f) {
                        float wave_pos = (press_age_ms / 280.0f) * (seg.count + 2);
                        float dist = fabsf((float)j - wave_pos);
                        if (dist < 3.0f) {
                            boost = (1.0f - dist / 3.0f) * (1.0f - press_age_ms / 280.0f);
                        }
                    }
                    break;
                case LED_PRESS_PULSE:
                    if (held) {
                        boost = 0.5f * (1.0f + sinf((float)now_us / 40000.0f));
                    }
                    break;
                case LED_PRESS_SOLID:
                    if (held) {
                        boost = 1.0f;
                    }
                    break;
                default: break;
            }

            if (!held && rel_age_ms < 300.0f) {
                switch (g_cfg.led_release_effect) {
                    case LED_RELEASE_DECAY: {
                        float decay = expf(-rel_age_ms / 90.0f);
                        boost = std::max(boost, decay);
                        break;
                    }
                    case LED_RELEASE_ECHO: {
                        float echo_pos = (1.0f - (rel_age_ms / 300.0f)) * seg.count;
                        float dist = fabsf((float)j - echo_pos);
                        if (dist < 2.5f) {
                            boost = std::max(boost, (1.0f - dist / 2.5f) * (1.0f - rel_age_ms / 300.0f));
                        }
                        break;
                    }
                    case LED_RELEASE_OFF:
                    default:
                        break;
                }
            }

            if (is_side_seg) {
                // In side segments: deco LEDs (j=0 and j=3) get 60% boost, button LEDs (j=1, j=2) get 100% boost
                if (j == 0 || j == 3) {
                    boost *= 0.60f;
                }
            }

            boost *= seg_intensity;
            amb_r[phys_idx] += boost * col_r;
            amb_g[phys_idx] += boost * col_g;
            amb_b[phys_idx] += boost * col_b;
        }
    };

    // Colors for events
    float col_flip_r = 240.0f, col_flip_g = 180.0f, col_flip_b = 60.0f;
    float col_side_r = 50.0f,  col_side_g = 220.0f, col_side_b = 255.0f;
    float col_front_r = 255.0f, col_front_g = 80.0f, col_front_b = 220.0f;

    // Apply reactive animations to Left Side segments
    apply_seg_reactive(SEG_TOP_L,   s_flip_l_press_us, s_flip_l_rel_us, keys.flipper_l,   col_flip_r, col_flip_g, col_flip_b, false);
    apply_seg_reactive(SEG_SIDE_L,  s_btn_x_press_us,  s_btn_x_rel_us,  keys.btn_x_l,     col_side_r, col_side_g, col_side_b, true);
    apply_seg_reactive(SEG_FRONT_L, s_btn_b_press_us,  s_btn_b_rel_us,  keys.btn_front_l, col_front_r, col_front_g, col_front_b, false);
    apply_seg_reactive(SEG_UNDER_L, s_flip_l_press_us, s_flip_l_rel_us, keys.flipper_l,   col_flip_r * 0.7f, col_flip_g * 0.7f, col_flip_b * 0.7f, false);

    // Apply reactive animations to Right Side segments
    apply_seg_reactive(SEG_TOP_R,   s_flip_r_press_us, s_flip_r_rel_us, keys.flipper_r,   col_flip_r, col_flip_g, col_flip_b, false);
    apply_seg_reactive(SEG_SIDE_R,  s_btn_y_press_us,  s_btn_y_rel_us,  keys.btn_y_r,     col_side_r, col_side_g, col_side_b, true);
    apply_seg_reactive(SEG_FRONT_R, s_btn_a_press_us,  s_btn_a_rel_us,  keys.btn_front_r, col_front_r, col_front_g, col_front_b, false);
    apply_seg_reactive(SEG_UNDER_R, s_flip_r_press_us, s_flip_r_rel_us, keys.flipper_r,   col_flip_r * 0.7f, col_flip_g * 0.7f, col_flip_b * 0.7f, false);

    // Output all pixels
    for (uint32_t i = 0; i < s_led_count && i < TOTAL_LEDS_COUNT; i++) {
        uint32_t ur = std::clamp((int)amb_r[i], 0, 255);
        uint32_t ug = std::clamp((int)amb_g[i], 0, 255);
        uint32_t ub = std::clamp((int)amb_b[i], 0, 255);
        led_strip_set_pixel(s_led_strip, i, ur, ug, ub);
    }
    led_strip_refresh(s_led_strip);
}
