#include "usb_manager.hpp"
#include "esp_log.h"

static const char *TAG = "USB_MGR";

static usb_phy_speed_t s_speed = USB_SPEED_HIGH;
static uint16_t s_vid = 0x303A;
static uint16_t s_pid = 0x8001;
static bool s_ready = false;

static void resolve_vid_pid(vid_pid_preset_t preset) {
    switch (preset) {
        case VID_PID_XBOX_360:
            s_vid = 0x045E;
            s_pid = 0x028E;
            break;
        case VID_PID_PBWZ_USB_HS:
            s_vid = 0x303A;
            s_pid = 0x8002;
            break;
        case VID_PID_SONY_DS4:
            s_vid = 0x054C;
            s_pid = 0x05C4;
            break;
        case VID_PID_DEFAULT_PINBALL:
        default:
            s_vid = 0x303A;
            s_pid = 0x8001;
            break;
    }
}

esp_err_t UsbManager::init(usb_mode_t mode, vid_pid_preset_t vid_pid) {
    resolve_vid_pid(vid_pid);

    if (mode == USB_MODE_HIGHSPEED_CDC) {
        s_speed = USB_SPEED_HIGH;
        ESP_LOGI(TAG, "Initializing USB in HIGH-SPEED (480 Mbps UTMI PHY) CDC Mode...");
        UsbCdc::init();
    } else if (mode == USB_MODE_FULLSPEED_CDC) {
        s_speed = USB_SPEED_FULL;
        ESP_LOGI(TAG, "Initializing USB in FULL-SPEED (12 Mbps) CDC Mode...");
        UsbCdc::init();
    } else if (mode == USB_MODE_HID_GAMEPAD) {
        s_speed = USB_SPEED_HIGH;
        ESP_LOGI(TAG, "Initializing USB in HIGH-SPEED Standard HID Gamepad Mode (VID: 0x%04X, PID: 0x%04X)...", s_vid, s_pid);
        UsbHidStd::init(s_vid, s_pid);
    } else if (mode == USB_MODE_XINPUT) {
        s_speed = USB_SPEED_FULL;
        ESP_LOGI(TAG, "Initializing USB in Native XInput Controller Mode (VID: 0x%04X, PID: 0x%04X)...", s_vid, s_pid);
        UsbXInput::init(s_vid, s_pid);
    }

    s_ready = true;
    return ESP_OK;
}

esp_err_t UsbManager::init_from_profile(const controller_profile_t &prof) {
    if (prof.usb_speed_mode == 0) {
        // Output Bus is Bluetooth Wireless -> USB stays in CDC standby mode
        UsbHidStd::deinit();
        s_speed = USB_SPEED_HIGH;
        s_vid = 0x303A;
        s_pid = 0x8001;
        UsbCdc::init();
        s_ready = true;
        ESP_LOGI(TAG, "USB initialized in CDC Idle standby (Profile Output Bus is Bluetooth).");
        return ESP_OK;
    }

    // USB mode is active (1 = Full-Speed 12 Mbps, 2 = High-Speed 480 Mbps)
    s_speed = (prof.usb_speed_mode == 2) ? USB_SPEED_HIGH : USB_SPEED_FULL;
    s_vid = prof.vid ? prof.vid : 0x303A;
    s_pid = prof.pid ? prof.pid : 0x8001;

    if (prof.xinput_mode) {
        ESP_LOGI(TAG, "Initializing USB in %s Native XInput Controller Mode (VID: 0x%04X, PID: 0x%04X)...",
                 (s_speed == USB_SPEED_HIGH) ? "HIGH-SPEED (480 Mbps)" : "FULL-SPEED (12 Mbps)", s_vid, s_pid);
        UsbXInput::init(s_vid, s_pid);
    } else {
        ESP_LOGI(TAG, "Initializing USB in %s Standard HID Gamepad Mode (VID: 0x%04X, PID: 0x%04X)...",
                 (s_speed == USB_SPEED_HIGH) ? "HIGH-SPEED (480 Mbps)" : "FULL-SPEED (12 Mbps)", s_vid, s_pid);
        UsbHidStd::init(s_vid, s_pid);
    }

    s_ready = true;
    return ESP_OK;
}

usb_phy_speed_t UsbManager::get_speed(void) {
    return s_speed;
}

const char* UsbManager::get_speed_str(void) {
    switch (s_speed) {
        case USB_SPEED_HIGH: return "HIGH-SPEED (480 Mbps)";
        case USB_SPEED_FULL: return "FULL-SPEED (12 Mbps)";
        case USB_SPEED_LOW:  return "LOW-SPEED (1.5 Mbps)";
        default:             return "UNKNOWN";
    }
}

uint16_t UsbManager::get_vid(void) {
    return s_vid;
}

uint16_t UsbManager::get_pid(void) {
    return s_pid;
}

bool UsbManager::is_ready(void) {
    return s_ready;
}
