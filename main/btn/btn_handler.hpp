#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PIN_GPIO0_SWITCH 0

typedef enum {
    BTN_ACTION_NONE = 0,
    BTN_ACTION_SLOT_TOGGLE,     // < 2000 ms: Toggle Bank 1 / Bank 2 (Auto-pair 30s if unbonded)
    BTN_ACTION_START_PAIRING,   // 5000..8000 ms: Pairing mode on current bank (30s)
    BTN_ACTION_FACTORY_RESET,   // > 19000 ms: Full config reset to default & NVS format
    BTN_ACTION_SAFETY_ZONE      // 2..5s or 8..19s: Safe release zone (no action taken)
} btn_action_target_t;

typedef void (*btn_slot_toggle_cb_t)(void);
typedef void (*btn_start_pairing_cb_t)(void);
typedef void (*btn_factory_reset_cb_t)(void);

class ButtonHandler {
public:
    static esp_err_t init(btn_slot_toggle_cb_t on_toggle,
                          btn_start_pairing_cb_t on_pair,
                          btn_factory_reset_cb_t on_reset);

    static bool is_pressed(void);
    static uint32_t get_press_duration_ms(void);
    static btn_action_target_t get_current_target_action(void);
    static const char *get_current_action_label(void);
};

#ifdef __cplusplus
}
#endif
