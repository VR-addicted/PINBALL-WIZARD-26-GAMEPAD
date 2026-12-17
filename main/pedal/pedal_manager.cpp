#include "pedal_manager.hpp"
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_mac.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "lwip/sockets.h"
#include "lwip/netdb.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "bridge/wireless_bridge.hpp"
#include "pbwz_pedal_protocol.h"

static const char *TAG = "PEDAL_MGR";

typedef struct {
    uint32_t           magic;
    uint8_t            peer_mac[6];
    uint8_t            remap_target;
    bool               has_peer;
} pedal_storage_t;

static pedal_storage_t    s_cfg;
static bool               s_pairing_active = false;
static int64_t            s_pairing_start_us = 0;
static volatile bool      s_pedal_pressed = false;
static bool               s_connected = false;
static int64_t            s_last_rx_us = 0;
static uint32_t           s_avg_interval_ms = 1000;
static float              s_battery_volts = 4.15f;
static int8_t             s_rssi = -50;

// Telemetry & Statistics
static uint32_t           s_click_counter = 0;
static uint16_t           s_fw_version = 0;
static uint16_t           s_last_seq = 0;
static uint32_t           s_total_rx_packets = 0;
static uint32_t           s_lost_packets = 0;

static char               s_logs[16][80];
static int                s_log_head = 0;
static int                s_log_count = 0;

static void save_cfg(void) {
    s_cfg.magic = PEDAL_STORAGE_MAGIC;
    FILE *f = fopen(PEDAL_CONFIG_FILE, "wb");
    if (!f) return;
    fwrite(&s_cfg, 1, sizeof(s_cfg), f);
    fclose(f);
}

static void load_cfg(void) {
    FILE *f = fopen(PEDAL_CONFIG_FILE, "rb");
    if (!f) {
        memset(&s_cfg, 0, sizeof(s_cfg));
        s_cfg.magic = PEDAL_STORAGE_MAGIC;
        s_cfg.remap_target = PEDAL_MAP_BUTTON_X;
        s_cfg.has_peer = false;
        save_cfg();
        return;
    }
    size_t r = fread(&s_cfg, 1, sizeof(s_cfg), f);
    fclose(f);

    if (r != sizeof(s_cfg) || s_cfg.magic != PEDAL_STORAGE_MAGIC) {
        memset(&s_cfg, 0, sizeof(s_cfg));
        s_cfg.magic = PEDAL_STORAGE_MAGIC;
        s_cfg.remap_target = PEDAL_MAP_BUTTON_X;
        s_cfg.has_peer = false;
        save_cfg();
    }
}

static portMUX_TYPE s_pedal_log_mux = portMUX_INITIALIZER_UNLOCKED;

void PedalManager::log_debug(const char *fmt, ...) {
    char buf[80];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);

    portENTER_CRITICAL(&s_pedal_log_mux);
    int idx = (s_log_head + s_log_count) % 16;
    if (s_log_count < 16) {
        s_log_count++;
    } else {
        s_log_head = (s_log_head + 1) % 16;
    }
    snprintf(s_logs[idx], sizeof(s_logs[idx]), "%s", buf);
    portEXIT_CRITICAL(&s_pedal_log_mux);

    ESP_LOGI(TAG, "%s", buf);
}

int PedalManager::get_debug_logs(char out_logs[][80], int max_lines) {
    if (!out_logs || max_lines <= 0) return 0;
    portENTER_CRITICAL(&s_pedal_log_mux);
    int count = (s_log_count < max_lines) ? s_log_count : max_lines;
    for (int i = 0; i < count; i++) {
        int idx = (s_log_head + i) % 16;
        snprintf(out_logs[i], 80, "%s", s_logs[idx]);
    }
    portEXIT_CRITICAL(&s_pedal_log_mux);
    return count;
}

esp_err_t PedalManager::init(void) {
    load_cfg();
    s_pairing_active = false;
    s_pedal_pressed = false;
    s_connected = s_cfg.has_peer;
    s_click_counter = 0;
    s_fw_version = 0;
    s_total_rx_packets = 0;
    s_lost_packets = 0;
    s_last_seq = 0;

    log_debug("[PEDAL] PBWZ C&C Protocol Subsystem initialized.");
    if (s_cfg.has_peer) {
        log_debug("[PEDAL] Paired Peer: %02X:%02X:%02X:%02X:%02X:%02X | Map: %s",
                  s_cfg.peer_mac[0], s_cfg.peer_mac[1], s_cfg.peer_mac[2],
                  s_cfg.peer_mac[3], s_cfg.peer_mac[4], s_cfg.peer_mac[5],
                  get_remap_target_name());
        s_last_rx_us = esp_timer_get_time();
    } else {
        log_debug("[PEDAL] No paired foot pedal stored. Standing by.");
    }
    return ESP_OK;
}

void PedalManager::start_pairing(uint32_t timeout_s) {
    s_pairing_active = true;
    s_pairing_start_us = esp_timer_get_time();
    log_debug("[PEDAL] Pairing scan active (Window: %lu s)...", (unsigned long)timeout_s);
    log_debug("[PEDAL] Listening for Pedal beacons (Magic: 'PB')...");
}

void PedalManager::cancel_pairing(void) {
    if (s_pairing_active) {
        s_pairing_active = false;
        log_debug("[PEDAL] Pairing cancelled by user.");
    }
}

void PedalManager::unpair(void) {
    s_cfg.has_peer = false;
    memset(s_cfg.peer_mac, 0, 6);
    s_connected = false;
    s_pedal_pressed = false;
    save_cfg();
    log_debug("[PEDAL] Foot pedal unpaired. Stored peer cleared.");
}

bool PedalManager::is_pairing(void) {
    if (!s_pairing_active) return false;
    int64_t elapsed_us = esp_timer_get_time() - s_pairing_start_us;
    if (elapsed_us >= 30000000LL) {
        s_pairing_active = false;
        log_debug("[PEDAL] Pairing window expired (30s timeout).");
        return false;
    }
    return true;
}

uint8_t PedalManager::get_pairing_remaining_s(void) {
    if (!s_pairing_active) return 0;
    int64_t elapsed_us = esp_timer_get_time() - s_pairing_start_us;
    if (elapsed_us >= 30000000LL) {
        s_pairing_active = false;
        return 0;
    }
    return (uint8_t)((30000000LL - elapsed_us) / 1000000LL);
}

bool PedalManager::is_connected(void) {
    if (!s_cfg.has_peer) return false;
    if (s_last_rx_us == 0) return false;
    int64_t elapsed_ms = (esp_timer_get_time() - s_last_rx_us) / 1000LL;
    return (elapsed_ms < 3500); // 3.5s timeout
}

bool PedalManager::is_pressed(void) {
    return s_pedal_pressed;
}

float PedalManager::get_battery_voltage(void) {
    return s_battery_volts;
}

int8_t PedalManager::get_rssi(void) {
    return s_rssi;
}

uint32_t PedalManager::get_last_heartbeat_ms_ago(void) {
    if (s_last_rx_us == 0) return 0;
    int64_t diff = (esp_timer_get_time() - s_last_rx_us) / 1000LL;
    return (diff > 0) ? (uint32_t)diff : 0;
}

uint32_t PedalManager::get_avg_heartbeat_interval_ms(void) {
    return s_avg_interval_ms;
}

void PedalManager::get_peer_mac_str(char *out_mac, size_t max_len) {
    if (!out_mac || max_len == 0) return;
    if (!s_cfg.has_peer) {
        strncpy(out_mac, "NOT PAIRED", max_len - 1);
        out_mac[max_len - 1] = '\0';
        return;
    }
    snprintf(out_mac, max_len, "%02X:%02X:%02X:%02X:%02X:%02X",
             s_cfg.peer_mac[0], s_cfg.peer_mac[1], s_cfg.peer_mac[2],
             s_cfg.peer_mac[3], s_cfg.peer_mac[4], s_cfg.peer_mac[5]);
}

uint32_t PedalManager::get_click_counter(void) {
    return s_click_counter;
}

uint16_t PedalManager::get_firmware_version(void) {
    return s_fw_version;
}

uint32_t PedalManager::get_packet_count(void) {
    return s_total_rx_packets;
}

uint32_t PedalManager::get_lost_packet_count(void) {
    return s_lost_packets;
}

float PedalManager::get_packet_loss_percent(void) {
    uint32_t total = s_total_rx_packets + s_lost_packets;
    if (total == 0) return 0.0f;
    return ((float)s_lost_packets / (float)total) * 100.0f;
}

pedal_map_target_t PedalManager::get_remap_target(void) {
    return (pedal_map_target_t)(s_cfg.remap_target % PEDAL_MAP_COUNT);
}

void PedalManager::cycle_remap_target(void) {
    s_cfg.remap_target = (s_cfg.remap_target + 1) % PEDAL_MAP_COUNT;
    save_cfg();
    log_debug("[PEDAL] Button routing changed -> %s", get_remap_target_name());
}

const char* PedalManager::get_remap_target_name(void) {
    switch (s_cfg.remap_target) {
        case PEDAL_MAP_BUTTON_X:  return "BUTTON X (DEFAULT)";
        case PEDAL_MAP_FLIPPER_L: return "FLIPPER LEFT (LB)";
        case PEDAL_MAP_BUTTON_A:  return "BUTTON FRONT R (A)";
        case PEDAL_MAP_BUTTON_B:  return "BUTTON FRONT L (B)";
        default:                  return "BUTTON X";
    }
}

static TaskHandle_t s_udp_task_handle = NULL;
static bool         s_radio_running = false;
static int          s_udp_sock = -1;

static void send_pair_ack(const uint8_t *dest_mac, uint16_t peer_fw_ver) {
    pbwz_pedal_packet_t ack = {};
    ack.pkt_type = PBWZ_PKT_PAIR_ACK;
    ack.seq_num = ++s_last_seq;
    ack.fw_version = peer_fw_ver;
    esp_read_mac(ack.sender_mac, ESP_MAC_WIFI_STA);
    pbwz_finalize_packet(&ack);

    if (s_udp_sock >= 0) {
        struct sockaddr_in bcast = {};
        bcast.sin_family = AF_INET;
        bcast.sin_port = htons(PBWZ_UDP_PORT);
        
        // Unicast directly to pedal static IP
        bcast.sin_addr.s_addr = esp_ip4addr_aton("192.168.4.2");
        sendto(s_udp_sock, &ack, sizeof(ack), 0, (struct sockaddr *)&bcast, sizeof(bcast));

        // Subnet broadcast fallback
        bcast.sin_addr.s_addr = esp_ip4addr_aton("192.168.4.255");
        sendto(s_udp_sock, &ack, sizeof(ack), 0, (struct sockaddr *)&bcast, sizeof(bcast));
    }
}

void PedalManager::handle_rx_packet(const uint8_t *mac, const uint8_t *data, size_t len, int8_t rssi) {
    if (!pbwz_validate_packet((const pbwz_pedal_packet_t *)data, len)) {
        return;
    }
    const pbwz_pedal_packet_t *pkt = (const pbwz_pedal_packet_t *)data;

    // Intelligent Pairing Binding:
    // If user clicked "PAIR PEDAL" (s_pairing_active), bind immediately to ANY valid pedal packet!
    // Or if not currently paired and the packet is explicitly a PAIR_REQ beacon:
    if (s_pairing_active || (!s_cfg.has_peer && pkt->pkt_type == PBWZ_PKT_PAIR_REQ)) {
        memcpy(s_cfg.peer_mac, pkt->sender_mac, 6);
        s_cfg.has_peer = true;
        save_cfg();
        s_pairing_active = false;
        log_debug("[PEDAL] PAIRED SUCCESS! Stored MAC: %02X:%02X:%02X:%02X:%02X:%02X (RSSI: %d dBm)",
                  pkt->sender_mac[0], pkt->sender_mac[1], pkt->sender_mac[2],
                  pkt->sender_mac[3], pkt->sender_mac[4], pkt->sender_mac[5], rssi);

        send_pair_ack(pkt->sender_mac, pkt->fw_version);
    }

    // If paired, only accept packets from our paired peer
    if (s_cfg.has_peer) {
        if (memcmp(s_cfg.peer_mac, pkt->sender_mac, 6) != 0 && memcmp(s_cfg.peer_mac, mac, 6) != 0) {
            return; // Ignore other devices
        }
    }

    // Packet Loss Tracking (Sequence Gap Detection)
    if (s_total_rx_packets > 0) {
        uint16_t expected_seq = s_last_seq + 1;
        if (pkt->seq_num > expected_seq) {
            uint16_t diff = pkt->seq_num - expected_seq;
            s_lost_packets += diff;
            log_debug("[PEDAL] Packet loss detected: %u missing (seq %u -> %u)",
                      diff, expected_seq, pkt->seq_num);
        }
    }
    s_last_seq = pkt->seq_num;
    s_total_rx_packets++;

    // Update Telemetry
    int64_t now_us = esp_timer_get_time();
    if (s_last_rx_us > 0) {
        uint32_t interval = (uint32_t)((now_us - s_last_rx_us) / 1000LL);
        s_avg_interval_ms = (s_avg_interval_ms * 3 + interval) / 4;
    }
    s_last_rx_us = now_us;
    s_rssi = rssi;
    s_pedal_pressed = (pkt->button_state == PBWZ_BUTTON_PRESSED);
    s_battery_volts = (float)pkt->battery_mv / 1000.0f;
    s_click_counter = pkt->click_counter;
    s_fw_version = pkt->fw_version;

    if (pkt->pkt_type == PBWZ_PKT_DATA_EVENT) {
        log_debug("[PEDAL] Key Event: %s | Clicks: %lu",
                  s_pedal_pressed ? "PRESSED" : "RELEASED",
                  (unsigned long)s_click_counter);
    } else if (pkt->pkt_type == PBWZ_PKT_HEARTBEAT) {
        static int64_t s_last_hb_log_us = 0;
        if ((now_us - s_last_hb_log_us) >= 5000000LL) {
            s_last_hb_log_us = now_us;
            log_debug("[PEDAL] Heartbeat OK | Bat: %.2fV | Wear: %lu",
                      s_battery_volts, (unsigned long)s_click_counter);
        }
    }
}

void PedalManager::update(void) {
    is_pairing();
}

static void pedal_udp_rx_task(void *pvParameters) {
    PedalManager::log_debug("[RADIO] Pedal UDP Server listening on port %d...", PBWZ_UDP_PORT);

    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
    if (sock < 0) {
        PedalManager::log_debug("[RADIO] Failed to create UDP socket: errno %d", errno);
        vTaskDelete(NULL);
        return;
    }
    s_udp_sock = sock;

    struct sockaddr_in serv_addr = {};
    serv_addr.sin_family = AF_INET;
    serv_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    serv_addr.sin_port = htons(PBWZ_UDP_PORT);

    if (bind(sock, (struct sockaddr *)&serv_addr, sizeof(serv_addr)) < 0) {
        PedalManager::log_debug("[RADIO] Failed to bind UDP socket: errno %d", errno);
        close(sock);
        s_udp_sock = -1;
        vTaskDelete(NULL);
        return;
    }

    struct timeval tv = {};
    tv.tv_sec = 0;
    tv.tv_usec = 300000; // 300ms timeout
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    uint8_t rx_buf[128];
    while (s_radio_running) {
        struct sockaddr_in client_addr = {};
        socklen_t client_addr_len = sizeof(client_addr);
        int len = recvfrom(sock, rx_buf, sizeof(rx_buf), 0, (struct sockaddr *)&client_addr, &client_addr_len);
        if (len > 0) {
            if (pbwz_validate_packet((const pbwz_pedal_packet_t *)rx_buf, len)) {
                const pbwz_pedal_packet_t *pkt = (const pbwz_pedal_packet_t *)rx_buf;
                PedalManager::handle_rx_packet(pkt->sender_mac, rx_buf, len, -45);
            }
        }
    }

    close(sock);
    s_udp_sock = -1;
    vTaskDelete(NULL);
}

esp_err_t PedalManager::start_radio(void) {
    if (s_radio_running) return ESP_OK;

    log_debug("[RADIO] Initializing C6 Wi-Fi SoftAP (%s, Ch %d)...", PBWZ_LINK_SSID, PBWZ_DEFAULT_WIFI_CHANNEL);

    esp_netif_init();
    esp_event_loop_create_default();
    esp_netif_create_default_wifi_ap();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t err = esp_wifi_init(&cfg);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        log_debug("[RADIO] esp_wifi_init status: 0x%x", err);
    }

    wifi_config_t wifi_config = {};
    strncpy((char *)wifi_config.ap.ssid, PBWZ_LINK_SSID, sizeof(wifi_config.ap.ssid));
    wifi_config.ap.ssid_len = strlen(PBWZ_LINK_SSID);
    wifi_config.ap.channel = PBWZ_DEFAULT_WIFI_CHANNEL;
    wifi_config.ap.max_connection = 4;
    wifi_config.ap.authmode = WIFI_AUTH_OPEN;
    wifi_config.ap.pmf_cfg.required = false;

    esp_wifi_set_mode(WIFI_MODE_AP);
    esp_wifi_set_config(WIFI_IF_AP, &wifi_config);
    esp_wifi_start();

    s_radio_running = true;
    xTaskCreatePinnedToCore(pedal_udp_rx_task, "pedal_udp_rx", 4096, NULL, 6, &s_udp_task_handle, 0);

    log_debug("[RADIO] C6 SoftAP active: SSID='%s' Ch=%d Port=%d", PBWZ_LINK_SSID, PBWZ_DEFAULT_WIFI_CHANNEL, PBWZ_UDP_PORT);
    return ESP_OK;
}

esp_err_t PedalManager::stop_radio(void) {
    s_radio_running = false;
    esp_wifi_stop();
    return ESP_OK;
}
