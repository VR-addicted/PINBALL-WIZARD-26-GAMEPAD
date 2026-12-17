#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "driver/gpio.h"
#include "led_strip.h"
#include "config/app_config.hpp"
#include "input/physical_pins.hpp"

// ============================================================================
// PHYSICAL LED DEFINITIONS (32 Total LEDs, 0-Indexed)
// ============================================================================
//
// Left Half (Indices 0..15):
//   seg0 [4]  - Physical Side Segment L:
//                 0: Deco light (right of buttons)
//                 1: Button small (Button X, up)
//                 2: Button big (Flipper L, down)
//                 3: Deco light (left of buttons)
//   seg1 [1]  - Physical Front Segment L:
//                 4: Button small (Button B, front)
//   seg2 [10] - Physical Top Segment L (Flipper inside):
//                 5 (outer) .. 14 (inner)
//   seg3 [1]  - Physical Underbody Light L:
//                 15: Underbody L
//
// Right Half (Indices 16..31, Exactly Mirrored +16):
//   seg4 [4]  - Physical Side Segment R:
//                 16: Deco light (right of buttons)
//                 17: Button small (Button Y, up)
//                 18: Button big (Flipper R, down)
//                 19: Deco light (left of buttons)
//   seg5 [1]  - Physical Front Segment R:
//                 20: Button small (Button A, front)
//   seg6 [10] - Physical Top Segment R (Flipper inside):
//                 21 (outer) .. 30 (inner)
//   seg7 [1]  - Physical Underbody Light R:
//                 31: Underbody R
// ============================================================================

#define TOTAL_LEDS_COUNT        32
#define HALF_LEDS_COUNT         16

// Physical Pin Identifiers
#define LED_L_DECO_R            0
#define LED_L_BTN_X             1
#define LED_L_FLIPPER           2
#define LED_L_DECO_L            3
#define LED_L_FRONT_B           4
#define LED_L_TOP_OUTER         5
#define LED_L_TOP_INNER         14
#define LED_L_UNDERBODY         15

#define LED_R_DECO_R            16
#define LED_R_BTN_Y             17
#define LED_R_FLIPPER           18
#define LED_R_DECO_L            19
#define LED_R_FRONT_A           20
#define LED_R_TOP_OUTER         21
#define LED_R_TOP_INNER         30
#define LED_R_UNDERBODY         31

class LedAnimator {
public:
    static void init(gpio_num_t pin, uint32_t count = TOTAL_LEDS_COUNT);
    static void deinit(void);
    static led_strip_handle_t get_strip_handle(void);

    // Basic Color & Pixel Operations
    static void set_pixel(uint32_t index, uint8_t r, uint8_t g, uint8_t b);
    static void set_pixel_mirrored(uint8_t left_index, uint8_t r, uint8_t g, uint8_t b);
    static void set_all(uint8_t r, uint8_t g, uint8_t b);
    static void clear(void);
    static void refresh(void);

    // Color conversion
    static void hsv_to_rgb(uint32_t h, uint32_t s, uint32_t v, uint32_t *r, uint32_t *g, uint32_t *b);

    // Symmetry & Mirroring Helpers
    static inline uint8_t get_mirrored_led(uint8_t left_led) {
        return (left_led < HALF_LEDS_COUNT) ? (left_led + HALF_LEDS_COUNT) : left_led;
    }
    static inline bool is_left_half(uint8_t led) {
        return led < HALF_LEDS_COUNT;
    }

    // Multimedia Intro Boot Animations
    static void step_rainbow_demo(void);
    static void run_rainbow_demo(uint32_t duration_ms);

    // Main Runtime Animation Engine (called from main loop Priority 3)
    static void update_runtime(const physical_pin_state_t &keys, bool solo_test, led_segment_id_t selected_seg);

    // Diagnostics Blinking Tool (Menu 10)
    static void update_diagnostic(uint32_t target_led_1based, bool blink_phase);
};
