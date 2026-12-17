#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char    ssid[33];
    int8_t  rssi;
    uint8_t authmode;
} wifi_scan_item_t;

class WifiManager {
public:
    static esp_err_t init(void);
    static bool      is_enabled(void);
    static void      set_enabled(bool en);
    static void      start_scan(void);
    static bool      is_scanning(void);

    static int       get_ap_count(void);
    static const wifi_scan_item_t* get_ap(int idx);
    static int       get_selected_ap_idx(void);
    static void      select_ap_idx(int idx);

    static bool      is_dropdown_open(void);
    static void      toggle_dropdown(void);
    static void      set_dropdown_open(bool open);

    static void      update(void);
};

#ifdef __cplusplus
}
#endif
