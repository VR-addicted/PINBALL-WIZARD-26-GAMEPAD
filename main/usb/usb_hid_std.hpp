#pragma once

#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// Standard USB HID Gamepad Report (Report ID 1)
typedef struct __attribute__((packed)) {
    int16_t  x;       // Left Stick X (-32768..32767)
    int16_t  y;       // Left Stick Y (-32768..32767)
    int16_t  z;       // Right Stick X (-32768..32767)
    int16_t  rz;      // Right Stick Y (-32768..32767)
    uint16_t rx;      // Left Trigger / Brake (0..1023)
    uint16_t ry;      // Right Trigger / Throttle (0..1023)
    uint8_t  hat;     // Hat switch / D-Pad (0..8)
    uint16_t buttons; // 16 Gamepad Buttons
} usb_gamepad_report_t;

class UsbHidStd {
public:
    static esp_err_t init(uint16_t vid, uint16_t pid);
    static esp_err_t deinit(void);
    static esp_err_t send_report(const usb_gamepad_report_t *report);
    static esp_err_t send_keyboard_report(const uint8_t *report8);
    static void      flush(void);
    static bool      is_ready(void);
};

#ifdef __cplusplus
}
#endif
