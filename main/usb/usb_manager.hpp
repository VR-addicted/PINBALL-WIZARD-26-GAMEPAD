#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "config/app_config.hpp"
#include "config/profile_mapper.hpp"
#include "usb_cdc.hpp"
#include "usb_hid_std.hpp"
#include "usb_xinput.hpp"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    USB_SPEED_LOW  = 0, // 1.5 Mbps
    USB_SPEED_FULL = 1, // 12 Mbps
    USB_SPEED_HIGH = 2  // 480 Mbps (ESP32-P4 UTMI PHY)
} usb_phy_speed_t;

class UsbManager {
public:
    static esp_err_t       init(usb_mode_t mode, vid_pid_preset_t vid_pid);
    static esp_err_t       init_from_profile(const controller_profile_t &prof);
    static usb_phy_speed_t get_speed(void);
    static const char*     get_speed_str(void);
    static uint16_t        get_vid(void);
    static uint16_t        get_pid(void);
    static bool            is_ready(void);
};

#ifdef __cplusplus
}
#endif
