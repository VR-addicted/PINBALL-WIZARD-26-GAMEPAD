#include "usb_xinput.hpp"
#include "esp_log.h"

static const char *TAG = "USB_XINPUT";
static bool s_ready = false;

esp_err_t UsbXInput::init(uint16_t vid, uint16_t pid) {
    ESP_LOGI(TAG, "Initializing USB XInput Controller Driver (VID: 0x%04X, PID: 0x%04X)...", vid, pid);
    s_ready = true;
    return ESP_OK;
}

esp_err_t UsbXInput::send_report(const xinput_gamepad_report_t *report) {
    if (!s_ready || !report) return ESP_ERR_INVALID_STATE;
    return ESP_OK;
}

bool UsbXInput::is_ready(void) {
    return s_ready;
}
