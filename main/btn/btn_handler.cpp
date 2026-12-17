#include "btn_handler.hpp"
#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "BTN_HANDLER";

static btn_slot_toggle_cb_t  s_on_toggle = NULL;
static btn_start_pairing_cb_t s_on_pair   = NULL;
static btn_factory_reset_cb_t s_on_reset  = NULL;

static volatile bool     s_is_pressed = false;
static volatile uint32_t s_press_duration_ms = 0;

static void btn_monitor_task(void *pvParameters) {
    uint32_t consecutive_high_ms = 0;

    while (1) {
        int level = gpio_get_level((gpio_num_t)PIN_GPIO0_SWITCH);

        if (level == 0) { // Pressed (Active LOW)
            s_is_pressed = true;
            consecutive_high_ms = 0;
            s_press_duration_ms += 20;
        } else { // Released or momentary bounce
            if (s_press_duration_ms > 0) {
                consecutive_high_ms += 20;

                // Require at least 60ms of continuous HIGH before confirming user release
                if (consecutive_high_ms >= 60) {
                    uint32_t final_ms = s_press_duration_ms;
                    s_press_duration_ms = 0;
                    consecutive_high_ms = 0;
                    s_is_pressed = false;

                    if (final_ms > 19000) {
                        ESP_LOGW(TAG, "[GPIO 0] Confirmed release after %lu ms (> 19s) -> FULL FACTORY RESET!", (unsigned long)final_ms);
                        if (s_on_reset) s_on_reset();
                    } else if (final_ms >= 5000 && final_ms <= 8000) {
                        ESP_LOGI(TAG, "[GPIO 0] Confirmed release after %lu ms (5-8s window) -> START PAIRING CURRENT BANK (30s)!", (unsigned long)final_ms);
                        if (s_on_pair) s_on_pair();
                    } else if (final_ms >= 50 && final_ms < 2000) {
                        ESP_LOGI(TAG, "[GPIO 0] Confirmed release after %lu ms (< 2s) -> TOGGLE BT BANK!", (unsigned long)final_ms);
                        if (s_on_toggle) s_on_toggle();
                    } else {
                        ESP_LOGI(TAG, "[GPIO 0] Confirmed release after %lu ms -> Ignored (Safety buffer zone 2-5s or 8-19s).", (unsigned long)final_ms);
                    }
                }
            } else {
                s_is_pressed = false;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

esp_err_t ButtonHandler::init(btn_slot_toggle_cb_t on_toggle,
                              btn_start_pairing_cb_t on_pair,
                              btn_factory_reset_cb_t on_reset) {
    s_on_toggle = on_toggle;
    s_on_pair   = on_pair;
    s_on_reset  = on_reset;

    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << PIN_GPIO0_SWITCH),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t ret = gpio_config(&io_conf);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to configure GPIO %d: %s", PIN_GPIO0_SWITCH, esp_err_to_name(ret));
        return ret;
    }

    xTaskCreatePinnedToCore(btn_monitor_task, "btn_monitor", 3072, NULL, 3, NULL, 0);
    ESP_LOGI(TAG, "GPIO 0 stopwatch monitor task initialized.");
    return ESP_OK;
}

bool ButtonHandler::is_pressed(void) {
    return s_is_pressed;
}

uint32_t ButtonHandler::get_press_duration_ms(void) {
    return s_press_duration_ms;
}

btn_action_target_t ButtonHandler::get_current_target_action(void) {
    if (!s_is_pressed && s_press_duration_ms == 0) return BTN_ACTION_NONE;
    uint32_t ms = s_press_duration_ms;
    if (ms > 19000) return BTN_ACTION_FACTORY_RESET;
    if (ms >= 5000 && ms <= 8000) return BTN_ACTION_START_PAIRING;
    if (ms < 2000) return BTN_ACTION_SLOT_TOGGLE;
    return BTN_ACTION_SAFETY_ZONE;
}

const char *ButtonHandler::get_current_action_label(void) {
    switch (get_current_target_action()) {
        case BTN_ACTION_SLOT_TOGGLE:   return "RELEASE: TOGGLE BT BANK (OR AUTO-PAIR 30S)";
        case BTN_ACTION_START_PAIRING: return "RELEASE: START PAIRING ACTIVE BANK (30S)";
        case BTN_ACTION_FACTORY_RESET: return "RELEASE: !! FULL FACTORY RESET (NVS + CFG) !!";
        case BTN_ACTION_SAFETY_ZONE:   return "HOLDING... (SAFETY ZONE: RELEASE = CANCEL)";
        default:                       return "GPIO 0 IDLE";
    }
}
