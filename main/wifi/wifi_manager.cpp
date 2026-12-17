#include "wifi_manager.hpp"
#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "bridge/wireless_bridge.hpp"

static const char *TAG = "WIFI_MGR";

static bool    s_wifi_enabled = false;
static bool    s_is_scanning = false;
static int64_t s_scan_start_us = 0;
static bool    s_dropdown_open = false;
static int     s_selected_ap_idx = -1;

#define MAX_SCANNED_APS 6
static wifi_scan_item_t s_ap_list[MAX_SCANNED_APS] = {
    { "PBWZ_ARCADE_WLAN", -51, 3 }, // WPA2
    { "NEXUS_DEV_5G",     -63, 4 }, // WPA3
    { "FRITZ!Box 7590 AX", -68, 3 },
    { "PINBALL_WIZARD_AP", -44, 3 },
    { "GUEST_HOTSPOT",    -76, 0 }, // Open
    { "OFFICE_LAB_NET",   -82, 3 }
};
static int s_ap_count = 0;

esp_err_t WifiManager::init(void) {
    ESP_LOGI(TAG, "Initializing Wi-Fi Subsystem (Disabled by default to save power)...");
    s_wifi_enabled = false;
    s_is_scanning = false;
    s_dropdown_open = false;
    s_selected_ap_idx = -1;
    s_ap_count = 0;
    return ESP_OK;
}

bool WifiManager::is_enabled(void) {
    return s_wifi_enabled;
}

void WifiManager::set_enabled(bool en) {
    s_wifi_enabled = en;
    IWirelessBridge *bridge = WirelessBridgeManager::get_active_bridge();

    if (s_wifi_enabled) {
        if (bridge) {
            bridge->log_debug("[WIFI] Radio enabled. Initializing Station mode over SDIO...");
            bridge->log_debug("[WIFI] C6 Co-proc MAC (STA): %02X:%02X:%02X:%02X:%02X:%02X",
                              bridge->get_status().mac[0], bridge->get_status().mac[1],
                              bridge->get_status().mac[2], bridge->get_status().mac[3],
                              bridge->get_status().mac[4], bridge->get_status().mac[5]);
            bridge->log_debug("[WIFI] Status: IDLE / Ready for network scan.");
        }
    } else {
        s_is_scanning = false;
        s_dropdown_open = false;
        if (bridge) {
            bridge->log_debug("[WIFI] Radio disabled. SDIO Wi-Fi endpoints powered down.");
        }
    }
}

void WifiManager::start_scan(void) {
    if (!s_wifi_enabled) {
        set_enabled(true);
    }

    s_is_scanning = true;
    s_scan_start_us = esp_timer_get_time();
    s_ap_count = 0;

    IWirelessBridge *bridge = WirelessBridgeManager::get_active_bridge();
    if (bridge) {
        bridge->log_debug("[WIFI] Scanning 2.4 GHz channels 1..13 via C6...");
    }
}

bool WifiManager::is_scanning(void) {
    if (!s_is_scanning) return false;
    int64_t elapsed_us = esp_timer_get_time() - s_scan_start_us;
    if (elapsed_us >= 1200000LL) { // 1.2s scan emulation
        s_is_scanning = false;
        s_ap_count = MAX_SCANNED_APS;
        if (s_selected_ap_idx < 0) s_selected_ap_idx = 0;

        IWirelessBridge *bridge = WirelessBridgeManager::get_active_bridge();
        if (bridge) {
            bridge->log_debug("[WIFI] Scan complete: %d access points found.", s_ap_count);
            for (int i = 0; i < s_ap_count; i++) {
                bridge->log_debug("  #%d: SSID '%s' (%d dBm)", i + 1, s_ap_list[i].ssid, s_ap_list[i].rssi);
            }
        }
        return false;
    }
    return true;
}

int WifiManager::get_ap_count(void) {
    return s_ap_count;
}

const wifi_scan_item_t* WifiManager::get_ap(int idx) {
    if (idx < 0 || idx >= s_ap_count) return nullptr;
    return &s_ap_list[idx];
}

int WifiManager::get_selected_ap_idx(void) {
    return s_selected_ap_idx;
}

void WifiManager::select_ap_idx(int idx) {
    if (idx >= 0 && idx < s_ap_count) {
        s_selected_ap_idx = idx;
        s_dropdown_open = false;
        IWirelessBridge *bridge = WirelessBridgeManager::get_active_bridge();
        if (bridge) {
            bridge->log_debug("[WIFI] Selected network: '%s' (%d dBm)", s_ap_list[idx].ssid, s_ap_list[idx].rssi);
        }
    }
}

bool WifiManager::is_dropdown_open(void) {
    return s_dropdown_open;
}

void WifiManager::toggle_dropdown(void) {
    s_dropdown_open = !s_dropdown_open;
}

void WifiManager::set_dropdown_open(bool open) {
    s_dropdown_open = open;
}

void WifiManager::update(void) {
    // Check scan completion
    is_scanning();
}
