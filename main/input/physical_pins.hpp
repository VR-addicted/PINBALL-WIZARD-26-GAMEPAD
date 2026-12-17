#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "esp_timer.h"
#include "soc/gpio_struct.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool flipper_l;    // GPIO 32 (Active LOW: true = pressed)
    bool btn_x_l;      // GPIO 34 (Active LOW)
    bool btn_front_l;  // GPIO 35 (Active LOW)
    bool btn_front_r;  // GPIO 49 (Active LOW)
    bool flipper_r;    // GPIO 50 (Active LOW)
    bool btn_y_r;      // GPIO 51 (Active LOW, remappable to X)
    uint32_t raw_reg;  // Raw GPIO.in1 register word
} physical_pin_state_t;

class PhysicalPins {
public:
    static esp_err_t init(void);

    // Eager Debounce: 0 µs instant activation on the very first edge (falling to GND),
    // followed by a configurable lockout window (5..20 ms) that completely absorbs contact bounce.
    static inline physical_pin_state_t poll(bool remap_btn_y_to_x = false,
                                            bool pedal_pressed = false,
                                            uint8_t pedal_remap = 0,
                                            uint8_t debounce_ms = 5) {
        uint32_t reg1 = GPIO.in1.in1_data_next;
        int64_t now_us = esp_timer_get_time();
        int64_t lockout_us = (int64_t)debounce_ms * 1000LL;

        bool raw_flipper_l   = ((reg1 & (1UL << (32 - 32))) == 0);
        bool raw_btn_x_l     = ((reg1 & (1UL << (34 - 32))) == 0);
        bool raw_btn_front_l = ((reg1 & (1UL << (35 - 32))) == 0);
        bool raw_btn_front_r = ((reg1 & (1UL << (49 - 32))) == 0);
        bool raw_flipper_r   = ((reg1 & (1UL << (50 - 32))) == 0);
        bool raw_btn_y_r     = ((reg1 & (1UL << (51 - 32))) == 0);

        static struct {
            bool    state;
            int64_t last_edge_us;
        } s_db[6] = {};

        auto eager_filter = [&](uint8_t idx, bool raw) -> bool {
            if (raw != s_db[idx].state) {
                if ((now_us - s_db[idx].last_edge_us) >= lockout_us) {
                    s_db[idx].state = raw;
                    s_db[idx].last_edge_us = now_us;
                }
            }
            return s_db[idx].state;
        };

        physical_pin_state_t s;
        s.raw_reg     = reg1;
        s.flipper_l   = eager_filter(0, raw_flipper_l);
        s.btn_x_l     = eager_filter(1, raw_btn_x_l);
        s.btn_front_l = eager_filter(2, raw_btn_front_l);
        s.btn_front_r = eager_filter(3, raw_btn_front_r);
        s.flipper_r   = eager_filter(4, raw_flipper_r);
        s.btn_y_r     = eager_filter(5, raw_btn_y_r);

        if (remap_btn_y_to_x && s.btn_y_r) {
            s.btn_x_l = true;
        }

        if (pedal_pressed) {
            switch (pedal_remap) {
                case 0: s.btn_x_l = true; break;     // PEDAL_MAP_BUTTON_X
                case 1: s.flipper_l = true; break;   // PEDAL_MAP_FLIPPER_L
                case 2: s.btn_front_r = true; break; // PEDAL_MAP_BUTTON_A
                case 3: s.btn_front_l = true; break; // PEDAL_MAP_BUTTON_B
                default: s.btn_x_l = true; break;
            }
        }
        return s;
    }
};

#ifdef __cplusplus
}
#endif
