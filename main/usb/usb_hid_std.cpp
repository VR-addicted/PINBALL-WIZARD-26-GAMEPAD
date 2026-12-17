#include "usb_hid_std.hpp"
#include <string.h>
#include "esp_log.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "class/hid/hid_device.h"
#include "ble/ble_hid_std.hpp"
#include "soc/usb_dwc_struct.h"

static const char *TAG = "USB_HID_STD";
static bool s_installed = false;

// Device Descriptor
static tusb_desc_device_t s_device_desc = {
    .bLength            = sizeof(tusb_desc_device_t),
    .bDescriptorType    = TUSB_DESC_DEVICE,
    .bcdUSB             = 0x0200,
    .bDeviceClass       = 0x00,
    .bDeviceSubClass    = 0x00,
    .bDeviceProtocol    = 0x00,
    .bMaxPacketSize0    = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor           = 0x303A,
    .idProduct          = 0x8001,
    .bcdDevice          = 0x0100,
    .iManufacturer      = 1,
    .iProduct           = 2,
    .iSerialNumber      = 3,
    .bNumConfigurations = 1
};

// Qualifier Descriptor for High-Speed capability
static const tusb_desc_device_qualifier_t s_qualifier_desc = {
    .bLength            = sizeof(tusb_desc_device_qualifier_t),
    .bDescriptorType    = TUSB_DESC_DEVICE_QUALIFIER,
    .bcdUSB             = 0x0200,
    .bDeviceClass       = 0x00,
    .bDeviceSubClass    = 0x00,
    .bDeviceProtocol    = 0x00,
    .bMaxPacketSize0    = CFG_TUD_ENDPOINT0_SIZE,
    .bNumConfigurations = 1,
    .bReserved          = 0
};

// String Descriptors
static const char *s_string_desc[] = {
    (const char[]){ 0x09, 0x04 },    // 0: Supported language: English (0x0409)
    "Antigravity Electronics",       // 1: Manufacturer
    "PBWZ-2026 Gamepad",             // 2: Product
    "PBWZ-USB-01",                   // 3: Serial
    "PBWZ Dual HID",                 // 4: Interface
};

// Configuration Descriptors (1 Configuration, 1 Interface)
#define PBWZ_HID_REPORT_DESC_LEN BLE_STD_HID_REPORT_MAP_LEN
#define HID_CONFIG_TOTAL_LEN  (TUD_CONFIG_DESC_LEN + TUD_HID_DESC_LEN)

// Full-Speed: Interval 1 = 1 ms (1000 Hz)
static const uint8_t s_fs_config_desc[] = {
    TUD_CONFIG_DESCRIPTOR(1, 1, 0, HID_CONFIG_TOTAL_LEN, TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP, 100),
    TUD_HID_DESCRIPTOR(0, 4, false, PBWZ_HID_REPORT_DESC_LEN, 0x81, 64, 1),
};

// High-Speed: Interval 3 = 4 * 125us = 500us (2000 Hz)
static const uint8_t s_hs_config_desc[] = {
    TUD_CONFIG_DESCRIPTOR(1, 1, 0, HID_CONFIG_TOTAL_LEN, TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP, 100),
    TUD_HID_DESCRIPTOR(0, 4, false, PBWZ_HID_REPORT_DESC_LEN, 0x81, 64, 3),
};

// ============================================================================
// TinyUSB Callbacks
// ============================================================================

extern "C" uint8_t const * tud_hid_descriptor_report_cb(uint8_t instance) {
    (void)instance;
    return s_ble_std_hid_report_map;
}

extern "C" uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type, uint8_t *buffer, uint16_t reqlen) {
    (void)instance;
    (void)report_id;
    (void)report_type;
    (void)buffer;
    (void)reqlen;
    return 0;
}

extern "C" void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type, uint8_t const *buffer, uint16_t bufsize) {
    (void)instance;
    (void)report_id;
    (void)report_type;
    (void)buffer;
    (void)bufsize;
    ESP_LOGD(TAG, "[USB-RUMBLE] Host sent report ID %u (%u bytes)", report_id, bufsize);
}

static void usb_event_cb(tinyusb_event_t *event, void *arg) {
    (void)arg;
    if (event->id == TINYUSB_EVENT_ATTACHED) {
        ESP_LOGI(TAG, "USB Device attached and mounted by Host! Speed: %s",
                 (tud_speed_get() == TUSB_SPEED_HIGH) ? "HIGH-SPEED (480 Mbps)" : "FULL-SPEED (12 Mbps)");
    } else if (event->id == TINYUSB_EVENT_DETACHED) {
        ESP_LOGW(TAG, "USB Device unmounted / detached from Host.");
    }
}

extern "C" void tud_hid_report_complete_cb(uint8_t instance, uint8_t const* report, uint16_t len) {
    (void)instance;
    (void)report;
    (void)len;
    UsbHidStd::flush();
}

// ============================================================================
// Internal State & Queue
// ============================================================================
static portMUX_TYPE s_usb_mux = portMUX_INITIALIZER_UNLOCKED;

// Discrete Keyboard Event FIFO (up to 8 reports: press, chords, release)
static uint8_t s_kb_fifo[8][8];
static uint8_t s_kb_head = 0;
static uint8_t s_kb_tail = 0;
static uint8_t s_last_enqueued_kb[8] = {};

// Gamepad Continuous Streaming State
static usb_gamepad_report_t s_latest_gp_report = {};
static bool s_gp_pending = false;

// ============================================================================
// UsbHidStd API Implementation
// ============================================================================

esp_err_t UsbHidStd::init(uint16_t vid, uint16_t pid) {
    ESP_LOGI(TAG, "Initializing USB Standard HID Driver (VID: 0x%04X, PID: 0x%04X)...", vid, pid);

    if (s_installed) {
        ESP_LOGI(TAG, "Reinstalling TinyUSB driver with new parameters...");
        deinit();
    }

    s_device_desc.idVendor  = vid ? vid : 0x303A;
    s_device_desc.idProduct = pid ? pid : 0x8001;

    tinyusb_config_t tusb_cfg = TINYUSB_DEFAULT_CONFIG(usb_event_cb);
    tusb_cfg.port = TINYUSB_PORT_HIGH_SPEED_0; // Connects to the High-Speed USB PHY on Guition board
    tusb_cfg.descriptor.device = &s_device_desc;
    tusb_cfg.descriptor.qualifier = &s_qualifier_desc;
    tusb_cfg.descriptor.string = s_string_desc;
    tusb_cfg.descriptor.string_count = sizeof(s_string_desc) / sizeof(s_string_desc[0]);
    tusb_cfg.descriptor.full_speed_config = s_fs_config_desc;
    tusb_cfg.descriptor.high_speed_config = s_hs_config_desc;

    esp_err_t err = tinyusb_driver_install(&tusb_cfg);
    if (err == ESP_OK) {
        s_installed = true;
        // Force B-session valid (VBUS present) override so the DWC2 controller initiates USB handshake
        // even if hardware VBUS pin is not connected to the SoC GPIO on the board.
        USB_DWC_HS.gotgctl_reg.bvalidoven = 1;
        USB_DWC_HS.gotgctl_reg.bvalidovval = 1;
        USB_DWC_HS.gotgctl_reg.vbvalidoven = 1;
        USB_DWC_HS.gotgctl_reg.vbvalidovval = 1;
        ESP_LOGI(TAG, "TinyUSB HID driver installed successfully on High-Speed port (VBUS override active).");
    } else {
        ESP_LOGE(TAG, "Failed to install TinyUSB driver: %s", esp_err_to_name(err));
        return err;
    }

    return ESP_OK;
}

esp_err_t UsbHidStd::deinit(void) {
    if (!s_installed) return ESP_OK;
    ESP_LOGI(TAG, "Uninstalling TinyUSB driver...");
    tinyusb_driver_uninstall();
    s_installed = false;

    portENTER_CRITICAL(&s_usb_mux);
    s_kb_head = 0;
    s_kb_tail = 0;
    memset(s_last_enqueued_kb, 0, sizeof(s_last_enqueued_kb));
    s_gp_pending = false;
    portEXIT_CRITICAL(&s_usb_mux);

    return ESP_OK;
}

void UsbHidStd::flush(void) {
    if (!s_installed || !tud_mounted() || !tud_hid_n_ready(0)) {
        return;
    }

    portENTER_CRITICAL(&s_usb_mux);

    // 1. Absolute Priority: Discrete Keyboard Events (FIFO)
    if (s_kb_head != s_kb_tail) {
        uint8_t kb_pkt[8];
        memcpy(kb_pkt, s_kb_fifo[s_kb_tail], 8);
        portEXIT_CRITICAL(&s_usb_mux);

        if (tud_hid_n_report(0, 2, kb_pkt, 8)) {
            portENTER_CRITICAL(&s_usb_mux);
            s_kb_tail = (s_kb_tail + 1) % 8;
            portEXIT_CRITICAL(&s_usb_mux);
        }
        return; // Endpoint 0x81 is now busy transmitting the keyboard packet
    }

    // 2. Normal Priority: Continuous Gamepad Streaming
    if (s_gp_pending) {
        usb_gamepad_report_t gp_pkt;
        memcpy(&gp_pkt, &s_latest_gp_report, sizeof(usb_gamepad_report_t));
        s_gp_pending = false;
        portEXIT_CRITICAL(&s_usb_mux);

        if (!tud_hid_n_report(0, 1, &gp_pkt, sizeof(usb_gamepad_report_t))) {
            portENTER_CRITICAL(&s_usb_mux);
            s_gp_pending = true;
            portEXIT_CRITICAL(&s_usb_mux);
        }
        return;
    }

    portEXIT_CRITICAL(&s_usb_mux);
}

esp_err_t UsbHidStd::send_report(const usb_gamepad_report_t *report) {
    if (!s_installed || !report) return ESP_ERR_INVALID_STATE;

    portENTER_CRITICAL(&s_usb_mux);
    memcpy(&s_latest_gp_report, report, sizeof(usb_gamepad_report_t));
    s_gp_pending = true;
    portEXIT_CRITICAL(&s_usb_mux);

    flush();
    return ESP_OK;
}

esp_err_t UsbHidStd::send_keyboard_report(const uint8_t *report8) {
    if (!s_installed || !report8) return ESP_ERR_INVALID_STATE;

    portENTER_CRITICAL(&s_usb_mux);
    if (memcmp(report8, s_last_enqueued_kb, 8) != 0) {
        memcpy(s_last_enqueued_kb, report8, 8);
        uint8_t next_head = (s_kb_head + 1) % 8;
        if (next_head != s_kb_tail) {
            memcpy(s_kb_fifo[s_kb_head], report8, 8);
            s_kb_head = next_head;
        } else {
            // Buffer full: overwrite oldest to prevent stall
            memcpy(s_kb_fifo[s_kb_head], report8, 8);
            s_kb_head = next_head;
            s_kb_tail = (s_kb_tail + 1) % 8;
        }
    }
    portEXIT_CRITICAL(&s_usb_mux);

    flush();
    return ESP_OK;
}

bool UsbHidStd::is_ready(void) {
    return s_installed && tud_mounted();
}
