#include "physical_pins.hpp"
#include "driver/gpio.h"
#include "esp_log.h"

static const char *TAG = "PHYS_PINS";

esp_err_t PhysicalPins::init(void) {
    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << 32) | (1ULL << 34) | (1ULL << 35) |
                        (1ULL << 49) | (1ULL << 50) | (1ULL << 51),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t ret = gpio_config(&io_conf);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to configure upper GPIO pins (>31): %s", esp_err_to_name(ret));
        return ret;
    }
    ESP_LOGI(TAG, "Physical pins initialized on GPIO 32, 34, 35, 49, 50, 51.");
    return ESP_OK;
}
