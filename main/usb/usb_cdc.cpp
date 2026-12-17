#include "usb_cdc.hpp"
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include "esp_log.h"
#include "driver/usb_serial_jtag.h"

static const char *TAG = "USB_CDC";
static bool s_initialized = false;

esp_err_t UsbCdc::init(void) {
    if (s_initialized) return ESP_OK;

    usb_serial_jtag_driver_config_t jtag_config = {
        .tx_buffer_size = 1024,
        .rx_buffer_size = 1024,
    };
    esp_err_t ret = usb_serial_jtag_driver_install(&jtag_config);
    if (ret == ESP_OK) {
        s_initialized = true;
        ESP_LOGI(TAG, "USB CDC Serial driver installed successfully.");
    } else {
        ESP_LOGW(TAG, "USB Serial JTAG driver install returned: %s", esp_err_to_name(ret));
    }
    return ret;
}

bool UsbCdc::is_connected(void) {
    if (!s_initialized) return false;
    return usb_serial_jtag_is_connected();
}

size_t UsbCdc::write(const uint8_t *buffer, size_t len) {
    if (!s_initialized || !buffer || len == 0) return 0;
    return (size_t)usb_serial_jtag_write_bytes(buffer, len, 0);
}

int UsbCdc::printf(const char *fmt, ...) {
    if (!s_initialized) return 0;
    char buf[256];
    va_list args;
    va_start(args, fmt);
    int written = vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    if (written > 0) {
        write((const uint8_t *)buf, (size_t)written);
    }
    return written;
}

size_t UsbCdc::read(uint8_t *buffer, size_t max_len) {
    if (!s_initialized || !buffer || max_len == 0) return 0;
    return (size_t)usb_serial_jtag_read_bytes(buffer, max_len, 0);
}
