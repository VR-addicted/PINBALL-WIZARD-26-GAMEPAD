#include "ble_manager.hpp"
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <inttypes.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_mac.h"
#include "nvs_flash.h"
#include "config/app_config.hpp"
#include "config/profile_mapper.hpp"
#include "bridge/wireless_bridge.hpp"

#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_store.h"
#include "host/util/util.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "services/bas/ble_svc_bas.h"
#include "services/dis/ble_svc_dis.h"
#include "services/hid/ble_svc_hid.h"
#include "store/config/ble_store_config.h"
#include "esp_hidd.h"
#include "ble_hid_std.hpp"
#include "ble_xinput.hpp"
#include "pedal/pedal_manager.hpp"
#include "pbwz_pedal_protocol.h"

extern "C" void ble_store_config_init(void);

static const char *TAG = "BLE_MGR";

#define BLE_SLOTS_FILE "/littlefs/ble_slots.bin"
#define BLE_SLOTS_MAGIC 0x42545339 // 'BTS9' (Dual Locked Base Slots & Generic Profiles)

typedef struct {
    uint32_t magic;
    uint8_t  active_slot;
    ble_slot_state_t slots[BLE_SLOT_MAX];
} ble_slots_storage_t;

static uint8_t         s_active_slot = BLE_SLOT_1;
static bool            s_connected = false;
static uint16_t        s_conn_handle = 0;
static bool            s_ble_subscribed = false;
static bool            s_pairing_active = false;
static bool            s_adv_in_progress = false;
static int64_t         s_pairing_start_us = 0;
static uint32_t        s_tx_packet_count = 0;
static uint8_t         s_own_addr_type = BLE_OWN_ADDR_RANDOM;
static bool            s_nimble_started = false;
static esp_hidd_dev_t *s_hidd_dev = NULL;
static uint16_t        s_cc_tx_val_handle = 0;
static int64_t         s_conn_subscribe_us = 0;
static bool            s_conn_param_updated = false;
static bool            s_pedal_scanner_active = false;

// Output Report Tracking for Host Rumble / Force Feedback Diagnostics
static uint8_t         s_last_output_report[128] = {0};
static uint16_t        s_last_output_len = 0;
static uint16_t        s_last_output_id = 0;
static uint32_t        s_output_packet_count = 0;
static int64_t         s_last_output_time_us = 0;

// NimBLE GATT Hook to intercept Host Output Reports (Rumble / Force Feedback)
static ble_gatt_register_fn *s_orig_gatts_register_cb = NULL;
static ble_gatt_access_fn   *s_orig_hid_access_cb = NULL;
static uint16_t             s_output_val_handle = 0;
static uint8_t              s_output_report_id = 3;

static int custom_hid_access_cb(uint16_t conn_handle, uint16_t attr_handle,
                                struct ble_gatt_access_ctxt *ctxt, void *arg) {
    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR && ctxt->om != NULL) {
        uint8_t buf[128] = {0};
        uint16_t len = 0;
        int rc = ble_hs_mbuf_to_flat(ctxt->om, buf, sizeof(buf), &len);
        if (rc == 0 && len > 0) {
            size_t copy_len = (len <= sizeof(s_last_output_report)) ? len : sizeof(s_last_output_report);
            memcpy(s_last_output_report, buf, copy_len);
            s_last_output_len = copy_len;
            s_last_output_id = s_output_report_id;
            s_output_packet_count++;
            s_last_output_time_us = esp_timer_get_time();
            ESP_LOGI(TAG, "[BLE-RUMBLE] Host wrote %uB to handle %u (Report ID %u, pkts=%lu)",
                     (unsigned int)len, (unsigned int)attr_handle, (unsigned int)s_output_report_id,
                     (unsigned long)s_output_packet_count);
        }
    }
    if (s_orig_hid_access_cb) {
        return s_orig_hid_access_cb(conn_handle, attr_handle, ctxt, arg);
    }
    return 0;
}

static void custom_gatts_register_cb(struct ble_gatt_register_ctxt *ctxt, void *arg) {
    if (s_orig_gatts_register_cb) {
        s_orig_gatts_register_cb(ctxt, arg);
    }

    if (ctxt->op == BLE_GATT_REGISTER_OP_CHR) {
        uint16_t uuid16 = ble_uuid_u16(ctxt->chr.chr_def->uuid);
        if (uuid16 == BLE_SVC_HID_CHR_UUID16_RPT) {
            if (ctxt->chr.chr_def->access_cb && ctxt->chr.chr_def->access_cb != custom_hid_access_cb) {
                s_orig_hid_access_cb = ctxt->chr.chr_def->access_cb;
            }
            ((struct ble_gatt_chr_def *)ctxt->chr.chr_def)->access_cb = custom_hid_access_cb;
        }
    } else if (ctxt->op == BLE_GATT_REGISTER_OP_DSC) {
        uint16_t uuid16 = ble_uuid_u16(ctxt->dsc.dsc_def->uuid);
        if (uuid16 == BLE_SVC_HID_DSC_UUID16_RPT_REF) {
            struct os_mbuf *om = NULL;
            int rc = ble_att_svr_read_local(ctxt->dsc.handle, &om);
            if (rc == 0 && om != NULL) {
                uint16_t report_info = 0;
                ble_hs_mbuf_to_flat(om, &report_info, sizeof(report_info), NULL);
                os_mbuf_free_chain(om);
                uint8_t r_id = report_info & 0xFF;
                uint8_t r_type = (uint8_t)((report_info & 0xFF00) >> 8);
                uint16_t report_handle = (*(uint16_t *)(ctxt->dsc.dsc_def->arg));
                if (r_type == BLE_SVC_HID_RPT_TYPE_OUTPUT || r_id == 3) {
                    s_output_val_handle = report_handle;
                    s_output_report_id = r_id;
                    ESP_LOGI(TAG, "[BLE-HOOK] Bound Output Report: Handle=%u, ID=%u, Type=%u",
                             report_handle, r_id, r_type);
                }
            }
        }
    }
}

static void update_ble_battery_level(uint8_t level = 100) {
    ble_svc_bas_battery_level_set(level);
}

// Custom C&C Data Channel GATT Access Callback (Service 0xFF00: TX 0xFF01 Notify, RX 0xFF02 Write)
static int ble_cc_gatt_access_cb(uint16_t conn_handle, uint16_t attr_handle,
                                 struct ble_gatt_access_ctxt *ctxt, void *arg) {
    (void)conn_handle;
    (void)attr_handle;
    (void)arg;
    uint16_t uuid16 = ble_uuid_u16(ctxt->chr->uuid);
    if (uuid16 == BLE_UUID_CC_CHAR_RX &&
        (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR)) {
        uint16_t om_len = OS_MBUF_PKTLEN(ctxt->om);
        if (om_len >= 1 && om_len <= 128) {
            uint8_t rx_buf[128] = {0};
            uint16_t copied = 0;
            ble_hs_mbuf_to_flat(ctxt->om, rx_buf, sizeof(rx_buf), &copied);
            if (copied >= 1) {
                BleManager::handle_cc_command(rx_buf[0], &rx_buf[1], copied - 1);
            }
        }
        return 0;
    }
    return 0;
}

static const ble_uuid16_t s_cc_svc_uuid   = BLE_UUID16_INIT(BLE_UUID_CC_SERVICE);
static const ble_uuid16_t s_cc_chr_tx_uuid = BLE_UUID16_INIT(BLE_UUID_CC_CHAR_TX);
static const ble_uuid16_t s_cc_chr_rx_uuid = BLE_UUID16_INIT(BLE_UUID_CC_CHAR_RX);

static const struct ble_gatt_chr_def s_cc_gatt_chars[] = {
    {
        .uuid       = &s_cc_chr_tx_uuid.u,
        .access_cb  = ble_cc_gatt_access_cb,
        .arg        = NULL,
        .descriptors = NULL,
        .flags      = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY,
        .min_key_size = 0,
        .val_handle = &s_cc_tx_val_handle,
        .cpfd       = NULL,
    },
    {
        .uuid       = &s_cc_chr_rx_uuid.u,
        .access_cb  = ble_cc_gatt_access_cb,
        .arg        = NULL,
        .descriptors = NULL,
        .flags      = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP,
        .min_key_size = 0,
        .val_handle = NULL,
        .cpfd       = NULL,
    },
    { 0 }
};

static const struct ble_gatt_svc_def s_cc_gatt_svcs[] = {
    {
        .type            = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid            = &s_cc_svc_uuid.u,
        .includes        = NULL,
        .characteristics = s_cc_gatt_chars,
    },
    { 0 }
};

static ble_slot_state_t s_slots[BLE_SLOT_MAX] = {
    { .has_bond = false, .mac = {0}, .addr_type = 0, .name = "Xbox Wireless Controller", .mac_salt = 41, .map_idx = 0 },
    { .has_bond = false, .mac = {0}, .addr_type = 0, .name = "X-Arcade",                 .mac_salt = 42, .map_idx = 1 },
    { .has_bond = false, .mac = {0}, .addr_type = 0, .name = "",                          .mac_salt = 43, .map_idx = -1 },
    { .has_bond = false, .mac = {0}, .addr_type = 0, .name = "",                          .mac_salt = 44, .map_idx = -1 }
};

static void start_advertising(bool pairing_mode);

static void save_slots_to_fs(void) {
    ble_slots_storage_t st;
    st.magic = BLE_SLOTS_MAGIC;
    st.active_slot = s_active_slot;
    memcpy(st.slots, s_slots, sizeof(s_slots));

    FILE *f = fopen(BLE_SLOTS_FILE, "wb");
    if (!f) {
        ESP_LOGE(TAG, "Cannot open %s for writing", BLE_SLOTS_FILE);
        return;
    }
    fwrite(&st, 1, sizeof(st), f);
    fclose(f);
    ESP_LOGI(TAG, "BLE slot configuration persisted.");
}

static bool s_slots_loaded = false;

static void load_slots_from_fs(void) {
    if (s_slots_loaded) return;
    FILE *f = fopen(BLE_SLOTS_FILE, "rb");
    if (!f) {
        ESP_LOGI(TAG, "No %s found. Initializing fresh defaults...", BLE_SLOTS_FILE);
        s_slots[0].map_idx = 0; // Slot 1 is permanently locked to Map 01
        s_slots[1].map_idx = 1; // Slot 2 is permanently locked to Map 02
        s_slots[2].map_idx = -1; // Slot 3 is dynamic / free
        s_slots[3].map_idx = -1; // Slot 4 is dynamic / free
        s_active_slot = g_cfg.active_ble_slot % BLE_SLOT_MAX;
        save_slots_to_fs();
        s_slots_loaded = true;
        return;
    }
    ble_slots_storage_t st;
    size_t r = fread(&st, 1, sizeof(st), f);
    fclose(f);

    if (r == sizeof(st) && st.magic == BLE_SLOTS_MAGIC) {
        if (st.active_slot < BLE_SLOT_MAX) {
            s_active_slot = st.active_slot;
            g_cfg.active_ble_slot = s_active_slot;
        }
        memcpy(s_slots, st.slots, sizeof(s_slots));
        s_slots[0].map_idx = 0; // Slot 1 is always permanently locked to Map 01
        s_slots[1].map_idx = 1; // Slot 2 is always permanently locked to Map 02

        // Reset dynamic slots to free (-1) if they hold no active bond
        for (int i = 2; i < BLE_SLOT_MAX; i++) {
            if (!s_slots[i].has_bond) {
                s_slots[i].map_idx = -1;
            }
        }
        ESP_LOGI(TAG, "Loaded BLE slots: Active Slot=%d (S1=%s [Map %d], S2=%s [Map %d], S3=%s [Map %d], S4=%s [Map %d])",
                 s_active_slot + 1,
                 s_slots[0].has_bond ? "BONDED" : "OPEN", BleManager::get_slot_map(0) + 1,
                 s_slots[1].has_bond ? "BONDED" : "OPEN", BleManager::get_slot_map(1) + 1,
                 s_slots[2].has_bond ? "BONDED" : "FREE", BleManager::get_slot_map(2) + 1,
                 s_slots[3].has_bond ? "BONDED" : "FREE", BleManager::get_slot_map(3) + 1);
    } else {
        s_slots[0].map_idx = 0;
        s_slots[1].map_idx = 1;
        s_slots[2].map_idx = -1;
        s_slots[3].map_idx = -1;
        s_active_slot = g_cfg.active_ble_slot % BLE_SLOT_MAX;
        save_slots_to_fs();
    }
    s_slots_loaded = true;
}

void BleManager::load_slots(void) {
    load_slots_from_fs();
    const controller_profile_t &act = ProfileMapper::get_active_profile();
    uint8_t act_idx = ProfileMapper::get_active_index();
    if (act_idx == 0) {
        s_active_slot = 0; // Map 01 is firmly connected to Slot 1
    } else if (act_idx == 1) {
        s_active_slot = 1; // Map 02 is firmly connected to Slot 2
    } else if (act.ble_slot < BLE_SLOT_MAX && act.ble_slot >= 2) {
        s_active_slot = act.ble_slot;
    } else {
        if (s_slots[2].has_bond && s_slots[2].map_idx == (int8_t)act_idx) {
            s_active_slot = 2;
        } else if (s_slots[3].has_bond && s_slots[3].map_idx == (int8_t)act_idx) {
            s_active_slot = 3;
        } else if (!s_slots[2].has_bond) {
            s_active_slot = 2;
        } else if (!s_slots[3].has_bond) {
            s_active_slot = 3;
        } else {
            s_active_slot = 2;
        }
    }
    g_cfg.active_ble_slot = s_active_slot;
    ESP_LOGI(TAG, "Synchronized active BLE Slot %d from active Map %02d ('%s')",
             s_active_slot + 1, act_idx + 1, act.name);
}

static void update_dis_and_pnp(uint8_t slot) {
    if (!s_nimble_started || !s_hidd_dev) {
        ESP_LOGW(TAG, "[BLE] Skipping update_dis_and_pnp: HID subsystem not ready");
        return;
    }
    int8_t map_idx = BleManager::get_slot_map(slot);
    if (map_idx < 0 || map_idx >= ProfileMapper::get_profile_count()) {
        map_idx = (slot < ProfileMapper::get_profile_count()) ? (int8_t)slot : 0;
    }
    const controller_profile_t &prof = ProfileMapper::get_profile_at((uint8_t)map_idx);

    uint16_t vid = prof.vid ? prof.vid : 0x045E;
    uint16_t pid = prof.pid ? prof.pid : 0x0B13;
    uint16_t ver = (prof.xinput_mode || vid == 0x045E) ? 0x0509 : 0x0100;
    const char *mfg = (prof.xinput_mode || vid == 0x045E) ? "Microsoft" : "PBWZ";
    const char *sn  = (prof.xinput_mode || vid == 0x045E) ? "0987654321" : "PBWZ-01";
    const char *fw  = (prof.xinput_mode || vid == 0x045E) ? "5.17.3202.0" : "1.0.0";
    const char *hw  = (prof.xinput_mode || vid == 0x045E) ? "0x0509" : "1.0.0";
    const char *sw  = (prof.xinput_mode || vid == 0x045E) ? "5.17.3202.0" : "1.0.0";
    const char *model = (prof.xinput_mode || vid == 0x045E) ? "Xbox Wireless Controller" : BleManager::get_device_name();

    static uint8_t s_pnp_buf[7];
    s_pnp_buf[0] = 0x02; // USB Implementers Forum
    s_pnp_buf[1] = vid & 0xFF;
    s_pnp_buf[2] = (vid >> 8) & 0xFF;
    s_pnp_buf[3] = pid & 0xFF;
    s_pnp_buf[4] = (pid >> 8) & 0xFF;
    s_pnp_buf[5] = ver & 0xFF;
    s_pnp_buf[6] = (ver >> 8) & 0xFF;

    ble_svc_dis_pnp_id_set((char *)s_pnp_buf);
    ble_svc_dis_manufacturer_name_set(mfg);
    ble_svc_dis_serial_number_set(sn);
    ble_svc_dis_model_number_set(model);
    ble_svc_dis_firmware_revision_set(fw);
    ble_svc_dis_hardware_revision_set(hw);
    ble_svc_dis_software_revision_set(sw);

    ESP_LOGI(TAG, "[BLE] DIS updated for Bank %d (Map %d): VID=0x%04X, PID=0x%04X, FW=%s, HW=%s, Mfg=%s, Model=%s",
             slot + 1, map_idx + 1, vid, pid, fw, hw, mfg, model);
}

static void ble_apply_slot_address(uint8_t slot) {
    if (!s_nimble_started) {
        ESP_LOGW(TAG, "[BLE] Skipping ble_apply_slot_address: NimBLE not started yet");
        return;
    }
    uint8_t base_mac[6] = {0};
    esp_err_t err = esp_read_mac(base_mac, ESP_MAC_BASE);
    if (err == ESP_OK) {
        base_mac[5] ^= 0x02;
    }
    uint8_t rnd_addr[6];
    int8_t map_idx = BleManager::get_slot_map(slot);
    if (map_idx < 0 || map_idx >= ProfileMapper::get_profile_count()) {
        map_idx = (slot < ProfileMapper::get_profile_count()) ? (int8_t)slot : 0;
    }
    const controller_profile_t &prof = ProfileMapper::get_profile_at((uint8_t)map_idx);

    if (prof.xinput_mode || prof.vid == 0x045E) {
        // Genuine Microsoft IEEE OUI C0:D6:D5 for Xbox Controller emulation
        // MSB 0xC0 has bits 7 and 6 as 11, strictly satisfying BLE Static Random requirements
        // and matching the Microsoft OUI required by Meta Quest QuickPair!
        rnd_addr[5] = 0xC0;
        rnd_addr[4] = 0xD6;
        rnd_addr[3] = 0xD5;
        rnd_addr[2] = base_mac[2] ^ (uint8_t)(s_slots[slot].mac_salt * 7);
        rnd_addr[1] = base_mac[1] ^ s_slots[slot].mac_salt;
        rnd_addr[0] = (base_mac[0] & 0xFC) | (slot & 0x03);
    } else {
        for (int i = 0; i < 6; i++) {
            rnd_addr[i] = base_mac[5 - i]; // Reverse for NimBLE little-endian
        }
        rnd_addr[5] |= 0xC0; // Static Random Address requirements: two MSB bits must be 11
        rnd_addr[2] ^= (uint8_t)(s_slots[slot].mac_salt * 7);
        rnd_addr[1] ^= s_slots[slot].mac_salt;
        rnd_addr[0] = (rnd_addr[0] & 0xFC) | (slot & 0x03); // Differentiate Bank 1..4 (bits 0..1 = 0..3)
    }

    int rc = ble_hs_id_set_rnd(rnd_addr);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_hs_id_set_rnd failed: %d", rc);
    } else {
        ESP_LOGI(TAG, "[BLE] Bank %d Hardware MAC: %02x:%02x:%02x:%02x:%02x:%02x (Salt: %d)",
                 slot + 1, rnd_addr[5], rnd_addr[4], rnd_addr[3], rnd_addr[2], rnd_addr[1], rnd_addr[0], s_slots[slot].mac_salt);
    }
    s_own_addr_type = BLE_OWN_ADDR_RANDOM;
}

static void ble_host_task(void *param) {
    ESP_LOGI(TAG, "NimBLE Host Task Started");
    nimble_port_run();
    nimble_port_freertos_deinit();
}

static void ble_on_sync(void) {
    // Initialize Battery Service (0x180F) level to 100% after GATT server is started
    update_ble_battery_level(100);

    // Synchronize GAP Device Name and Appearance upon host sync
    ble_svc_gap_device_name_set(BleManager::get_device_name());
    ble_svc_gap_device_appearance_set(0x03C4);

    ble_apply_slot_address(s_active_slot);

    int rc = ble_hs_util_ensure_addr(1); // Prefer random address
    if (rc != 0) {
        ESP_LOGE(TAG, "Failed to ensure address: %d", rc);
        return;
    }

    // Strictly enforce BLE_OWN_ADDR_RANDOM for our 4-slot static random architecture.
    // Do NOT call ble_hs_id_infer_auto(0, ...) as privacy=0 forces BLE_OWN_ADDR_PUBLIC,
    // which causes Link Layer CONNECT_IND address-type mismatches (HCI error 0x3E CONN_FAILED_ESTABLISHMENT).
    s_own_addr_type = BLE_OWN_ADDR_RANDOM;

    uint8_t addr_val[6] = {0};
    rc = ble_hs_id_copy_addr(BLE_ADDR_RANDOM, addr_val, NULL);
    if (rc == 0) {
        ESP_LOGI(TAG, "NimBLE Host synchronized with C6 Co-Proc! Device Address (Bank %d): %02X:%02X:%02X:%02X:%02X:%02X",
                 s_active_slot + 1, addr_val[5], addr_val[4], addr_val[3], addr_val[2], addr_val[1], addr_val[0]);
    }

    // Auto-advertise on boot only if the active profile has Bluetooth enabled AND the active slot already holds a bond!
    // If the active profile operates in USB mode, Bluetooth remains in idle standby to save power.
    const controller_profile_t &act_prof = ProfileMapper::get_active_profile();
    if (!act_prof.bt_enabled) {
        ESP_LOGI(TAG, "[BLE] Active profile '%s' operates in USB mode (BT disabled) -> BLE remaining in idle standby.",
                 act_prof.name);
        return;
    }

    if (s_slots[s_active_slot].has_bond) {
        start_advertising(false);
    } else {
        ESP_LOGI(TAG, "[BLE] Bank %d is unbonded on boot -> waiting in standby for PAIR [+].", s_active_slot + 1);
    }
}

static void ble_on_reset(int reason) {
    ESP_LOGE(TAG, "NimBLE Host reset; reason=%d", reason);
}

static int ble_gap_event_cb(struct ble_gap_event *event, void *arg) {
    struct ble_gap_conn_desc desc;
    int rc;

    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        ESP_LOGI(TAG, "[BLE] Connected: handle=%d, status=%d",
                 event->connect.conn_handle, event->connect.status);

        if (event->connect.status == 0) {
            s_connected = true;
            s_conn_handle = event->connect.conn_handle;
            s_pairing_active = false;
            s_adv_in_progress = false;
            s_conn_subscribe_us = 0;
            s_conn_param_updated = false;

            if (ble_gap_conn_find(event->connect.conn_handle, &desc) == 0) {
                memcpy(s_slots[s_active_slot].mac, desc.peer_id_addr.val, 6);
                s_slots[s_active_slot].addr_type = desc.peer_id_addr.type;

                ESP_LOGI(TAG, "[BLE] Bank %d connected to Peer: %02x:%02x:%02x:%02x:%02x:%02x (Bonded=%s)",
                         s_active_slot + 1,
                         desc.peer_id_addr.val[5], desc.peer_id_addr.val[4],
                         desc.peer_id_addr.val[3], desc.peer_id_addr.val[2],
                         desc.peer_id_addr.val[1], desc.peer_id_addr.val[0],
                         s_slots[s_active_slot].has_bond ? "YES" : "NO");

                // For bonded hosts, initiate security handshake (re-encrypt).
                // For unbonded hosts, DO NOT send peripheral Security Request!
                // Sending an unsolicited Security Request collides with the Central's (Quest 3)
                // native bonding flow and causes SMP state machine collisions / consent hangs.
                if (s_slots[s_active_slot].has_bond) {
                    rc = ble_gap_security_initiate(event->connect.conn_handle);
                    if (rc != 0 && rc != BLE_HS_EALREADY) {
                        ESP_LOGD(TAG, "[BLE] ble_gap_security_initiate rc=%d", rc);
                    }
                } else {
                    ESP_LOGI(TAG, "[BLE] New unbonded peer: waiting for Central to initiate SMP...");
                }
            }

            // Single exclusive connection: stop advertising immediately
            if (ble_gap_adv_active() || s_adv_in_progress) {
                ble_gap_adv_stop();
                s_adv_in_progress = false;
            }
            ESP_LOGI(TAG, "[BLE] Session active. Advertising stopped for Bank %d.", s_active_slot + 1);
        } else {
            s_connected = false;
            start_advertising(false);
        }
        return 0;

    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "[BLE] Disconnected: handle=%d, reason=%d",
                 event->disconnect.conn.conn_handle, event->disconnect.reason);
        s_connected = false;
        s_ble_subscribed = false;
        s_conn_subscribe_us = 0;
        s_conn_param_updated = false;
        // Only resume reconnect advertising if the active slot is actually bonded!
        if (s_slots[s_active_slot].has_bond) {
            start_advertising(false);
        } else {
            ESP_LOGI(TAG, "[BLE] Bank %d unbonded -> remaining in idle standby.", s_active_slot + 1);
        }
        return 0;

    case BLE_GAP_EVENT_CONN_UPDATE:
        ESP_LOGI(TAG, "[BLE] Connection updated: handle=%d, status=%d",
                 event->conn_update.conn_handle, event->conn_update.status);
        return 0;

    case BLE_GAP_EVENT_SUBSCRIBE:
        if (event->subscribe.cur_notify != 0) {
            s_ble_subscribed = true;
        }
        ESP_LOGI(TAG, "[BLE] Subscribe event: handle=%d, cur_notify=%d, cur_indicate=%d (Subscribed=%s)",
                 event->subscribe.conn_handle, event->subscribe.cur_notify, event->subscribe.cur_indicate,
                 s_ble_subscribed ? "YES" : "NO");
        if (s_ble_subscribed && !s_conn_param_updated) {
            // Defer fast connection interval request by 1.5s to let Android/Quest complete GATT discovery & CCCD writes
            s_conn_subscribe_us = esp_timer_get_time();
        }
        return 0;

    case BLE_GAP_EVENT_MTU:
        ESP_LOGI(TAG, "[BLE] MTU update: handle=%d, cid=%d, mtu=%d",
                 event->mtu.conn_handle, event->mtu.channel_id, event->mtu.value);
        return 0;

    case BLE_GAP_EVENT_ADV_COMPLETE:
        ESP_LOGI(TAG, "[BLE] Advertising finished (reason=%d)", event->adv_complete.reason);
        s_adv_in_progress = false;
        s_pairing_active = false;
        if (event->adv_complete.reason == BLE_HS_ETIMEOUT && !s_connected) {
            ESP_LOGW(TAG, "[BLE] Pairing mode timed out (30s) without connection.");
            if (s_slots[s_active_slot].has_bond) {
                start_advertising(false);
            }
        }
        return 0;

    case BLE_GAP_EVENT_REPEAT_PAIRING:
        ESP_LOGI(TAG, "[BLE] Repeat pairing requested by peer. Wiping old keys and accepting new link...");
        rc = ble_gap_conn_find(event->repeat_pairing.conn_handle, &desc);
        if (rc == 0) {
            ble_store_util_delete_peer(&desc.peer_id_addr);
        }
        ble_store_clear(); // Clear RAM key cache so NimBLE never drops repeating request
        s_slots[s_active_slot].has_bond = false;
        save_slots_to_fs();
        return BLE_GAP_REPEAT_PAIRING_RETRY;

    case BLE_GAP_EVENT_PASSKEY_ACTION: {
        if (event->passkey.params.action == BLE_SM_IOACT_NONE) {
            return 0;
        }
        ESP_LOGI(TAG, "[BLE] Passkey Action event: action=%d", event->passkey.params.action);
        struct ble_sm_io pkey;
        memset(&pkey, 0, sizeof(pkey));
        pkey.action = event->passkey.params.action;
        if (event->passkey.params.action == BLE_SM_IOACT_NUMCMP) {
            ESP_LOGI(TAG, "[BLE] Auto-accepting Numeric Comparison: %" PRIu32, event->passkey.params.numcmp);
            pkey.numcmp_accept = 1;
        } else if (event->passkey.params.action == BLE_SM_IOACT_DISP) {
            ESP_LOGI(TAG, "[BLE] Displaying Passkey: 000000");
            pkey.passkey = 0;
        } else if (event->passkey.params.action == BLE_SM_IOACT_INPUT) {
            ESP_LOGI(TAG, "[BLE] Inputting default Passkey: 000000");
            pkey.passkey = 0;
        } else if (event->passkey.params.action == BLE_SM_IOACT_OOB) {
            ESP_LOGI(TAG, "[BLE] Providing empty OOB data");
            memset(pkey.oob, 0, sizeof(pkey.oob));
        }
        rc = ble_sm_inject_io(event->passkey.conn_handle, &pkey);
        if (rc != 0) {
            ESP_LOGW(TAG, "[BLE] ble_sm_inject_io returned %d", rc);
        }
        return 0;
    }

    case BLE_GAP_EVENT_ENC_CHANGE:
        ESP_LOGI(TAG, "[BLE] Encryption change event: handle=%d status=%d",
                 event->enc_change.conn_handle, event->enc_change.status);
        if (event->enc_change.status == 0) {
            rc = ble_gap_conn_find(event->enc_change.conn_handle, &desc);
            if (rc == 0) {
                memcpy(s_slots[s_active_slot].mac, desc.peer_id_addr.val, 6);
                s_slots[s_active_slot].addr_type = desc.peer_id_addr.type;
                s_slots[s_active_slot].has_bond = true;
                s_slots[s_active_slot].map_idx = (int8_t)ProfileMapper::get_active_index();
                save_slots_to_fs();
                ProfileMapper::set_active_profile_ble_slot(s_active_slot);
                ESP_LOGI(TAG, "[BLE] Link encrypted. Bank %d bond confirmed & bound to Map %02d.",
                         s_active_slot + 1, s_slots[s_active_slot].map_idx + 1);
            }
        }
        return 0;

    case BLE_GAP_EVENT_PARING_COMPLETE:
        ESP_LOGI(TAG, "[BLE] Pairing complete event: handle=%d status=%d",
                 event->pairing_complete.conn_handle, event->pairing_complete.status);
        if (event->pairing_complete.status == 0) {
            rc = ble_gap_conn_find(event->pairing_complete.conn_handle, &desc);
            if (rc == 0) {
                memcpy(s_slots[s_active_slot].mac, desc.peer_id_addr.val, 6);
                s_slots[s_active_slot].addr_type = desc.peer_id_addr.type;
                s_slots[s_active_slot].has_bond = true;
                s_slots[s_active_slot].map_idx = (int8_t)ProfileMapper::get_active_index();
                save_slots_to_fs();
                ProfileMapper::set_active_profile_ble_slot(s_active_slot);
                ESP_LOGI(TAG, "[BLE] Pairing successful. Bank %d bond persisted & bound to Map %02d.",
                         s_active_slot + 1, s_slots[s_active_slot].map_idx + 1);
            }
        } else {
            ESP_LOGW(TAG, "[BLE] Pairing failed with status=%d", event->pairing_complete.status);
        }
        return 0;

    default:
        return 0;
    }
}

static void ble_hidd_event_cb(void *handler_args, esp_event_base_t base, int32_t id, void *event_data) {
    esp_hidd_event_t event = (esp_hidd_event_t)id;
    esp_hidd_event_data_t *param = (esp_hidd_event_data_t *)event_data;

    switch (event) {
    case ESP_HIDD_START_EVENT:
        ESP_LOGI(TAG, "[HOGP] HID Device service started successfully.");
        break;

    case ESP_HIDD_CONNECT_EVENT:
        ESP_LOGI(TAG, "[HOGP] Gamepad Host connected! (status=%d)", param->connect.status);
        break;

    case ESP_HIDD_DISCONNECT_EVENT:
        ESP_LOGI(TAG, "[HOGP] Gamepad Host disconnected (reason=%d).", param->disconnect.reason);
        break;

    case ESP_HIDD_PROTOCOL_MODE_EVENT:
        ESP_LOGI(TAG, "[HOGP] Protocol Mode: %s",
                 param->protocol_mode.protocol_mode ? "REPORT" : "BOOT");
        break;

    case ESP_HIDD_CONTROL_EVENT:
        ESP_LOGI(TAG, "[HOGP] Control: %s",
                 param->control.control ? "EXIT_SUSPEND" : "SUSPEND");
        break;

    case ESP_HIDD_OUTPUT_EVENT:
        ESP_LOGI(TAG, "[HOGP] Output Report received (Id=%d, Len=%d)", param->output.report_id, param->output.length);
        if (param->output.data && param->output.length > 0) {
            size_t copy_len = (param->output.length <= sizeof(s_last_output_report)) ? param->output.length : sizeof(s_last_output_report);
            memcpy(s_last_output_report, param->output.data, copy_len);
            s_last_output_len = copy_len;
            s_last_output_id = param->output.report_id;
            s_output_packet_count++;
            s_last_output_time_us = esp_timer_get_time();
        }
        break;

    case ESP_HIDD_FEATURE_EVENT:
        ESP_LOGI(TAG, "[HOGP] Feature Report received (Id=%d, Len=%d)", param->feature.report_id, param->feature.length);
        if (param->feature.data && param->feature.length > 0) {
            size_t copy_len = (param->feature.length <= sizeof(s_last_output_report)) ? param->feature.length : sizeof(s_last_output_report);
            memcpy(s_last_output_report, param->feature.data, copy_len);
            s_last_output_len = copy_len;
            s_last_output_id = param->feature.report_id;
            s_output_packet_count++;
            s_last_output_time_us = esp_timer_get_time();
        }
        break;

    default:
        break;
    }
}

static void start_advertising(bool pairing_mode) {
    if (s_connected) {
        ESP_LOGD(TAG, "[BLE] Skipping advertising: session is already connected.");
        return;
    }

    if (!s_nimble_started) {
        return;
    }

    if (ble_gap_adv_active() || s_adv_in_progress) {
        ble_gap_adv_stop();
        s_adv_in_progress = false;
        s_pairing_active = false;
        vTaskDelay(pdMS_TO_TICKS(20));
    }

    struct ble_gap_adv_params adv_params;
    struct ble_hs_adv_fields fields;
    struct ble_hs_adv_fields rsp_fields;
    int rc;

    memset(&fields, 0, sizeof(fields));
    memset(&rsp_fields, 0, sizeof(rsp_fields));

    const char *full_dev_name = BleManager::get_device_name();

    // Synchronize GAP Device Name and Appearance
    ble_svc_gap_device_name_set(full_dev_name);
    ble_svc_gap_device_appearance_set(0x03C4);

    size_t name_len = strlen(full_dev_name);

    // Primary Advertising Packet (Strictly <= 31 bytes):
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;

    static ble_uuid16_t s_hid_uuid[1] = {
        BLE_UUID16_INIT(0x1812) // HID
    };

    // Microsoft Swift Pair payload (Company ID 0x0006 + Beacon ID 0x03,0x00,0x80).
    // Meta Quest Horizon OS (com.oculus.connectivity.bluetooth / QuestQuickPairScanner)
    // filters specifically for Manufacturer ID 0x0006 with exact 3-byte payload {0x03, 0x00, 0x80}.
    // When detected together with Gamepad Appearance (0x03C4 -> COD 0x000508), QuestQuickPair
    // displays the native VR "Pair" toast and confirms PAIRING_VARIANT_CONSENT (3) directly
    // inside com.oculus.connectivity.bluetooth, bypassing com.android.settings completely.
    static const uint8_t s_ms_swift_pair[] = { 0x06, 0x00, 0x03, 0x00, 0x80 };
    static char s_adv_name_buf[28];

    int8_t adv_map_idx = BleManager::get_slot_map(s_active_slot);
    if (adv_map_idx < 0 || adv_map_idx >= ProfileMapper::get_profile_count()) {
        adv_map_idx = (s_active_slot < ProfileMapper::get_profile_count()) ? (int8_t)s_active_slot : 0;
    }
    const controller_profile_t &adv_prof = ProfileMapper::get_profile_at((uint8_t)adv_map_idx);
    bool is_xbox_adv = (adv_prof.xinput_mode || adv_prof.vid == 0x045E);

    if (pairing_mode) {
        // Active Pairing Mode (60s):
        fields.appearance = 0x03C4;
        fields.appearance_is_present = 1;
        fields.uuids16 = s_hid_uuid;
        fields.num_uuids16 = 1;
        fields.uuids16_is_complete = 1;

        if (is_xbox_adv) {
            fields.mfg_data = s_ms_swift_pair;
            fields.mfg_data_len = sizeof(s_ms_swift_pair);

            if (name_len <= 11) {
                fields.name = (uint8_t *)full_dev_name;
                fields.name_len = (uint8_t)name_len;
                fields.name_is_complete = 1;
            }
        } else {
            if (name_len <= 18) {
                fields.name = (uint8_t *)full_dev_name;
                fields.name_len = (uint8_t)name_len;
                fields.name_is_complete = 1;
            }
        }

        // Scan Response Packet (Strictly <= 31 bytes):
        // Complete Local Name (0x09, up to 25 chars = 27B) + Appearance 0x03C4 (4B) <= 31 bytes.
        if (name_len > 25) {
            strncpy(s_adv_name_buf, full_dev_name, 25);
            s_adv_name_buf[25] = '\0';
            rsp_fields.name = (uint8_t *)s_adv_name_buf;
            rsp_fields.name_len = 25;
        } else {
            rsp_fields.name = (uint8_t *)full_dev_name;
            rsp_fields.name_len = (uint8_t)name_len;
        }
        rsp_fields.name_is_complete = 1;
        rsp_fields.appearance = 0x03C4;
        rsp_fields.appearance_is_present = 1;

        if (rsp_fields.name_len <= 21) {
            rsp_fields.uuids16 = s_hid_uuid;
            rsp_fields.num_uuids16 = 1;
            rsp_fields.uuids16_is_complete = 1;
        }
    } else {
        // Reconnect Mode (bonded host):
        // Do NOT broadcast Swift Pair beacon so bonded devices never trigger spurious QuickPair popups.
        if (name_len > 26) {
            strncpy(s_adv_name_buf, full_dev_name, 26);
            s_adv_name_buf[26] = '\0';
            fields.name = (uint8_t *)s_adv_name_buf;
            fields.name_len = 26;
        } else {
            fields.name = (uint8_t *)full_dev_name;
            fields.name_len = (uint8_t)name_len;
        }
        fields.name_is_complete = 1;

        if (fields.name_len <= 22) {
            fields.appearance = 0x03C4;
            fields.appearance_is_present = 1;
        }

        rsp_fields.appearance = 0x03C4;
        rsp_fields.appearance_is_present = 1;
        rsp_fields.uuids16 = s_hid_uuid;
        rsp_fields.num_uuids16 = 1;
        rsp_fields.uuids16_is_complete = 1;

        if (name_len <= 21) {
            rsp_fields.name = (uint8_t *)full_dev_name;
            rsp_fields.name_len = (uint8_t)name_len;
            rsp_fields.name_is_complete = 1;
        }
    }

    rc = ble_gap_adv_set_fields(&fields);
    if (rc != 0) {
        ESP_LOGE(TAG, "Error setting advertisement fields: rc=%d", rc);
        return;
    }

    rc = ble_gap_adv_rsp_set_fields(&rsp_fields);
    if (rc != 0) {
        ESP_LOGE(TAG, "Error setting scan response fields: rc=%d", rc);
        return;
    }

    memset(&adv_params, 0, sizeof(adv_params));
    adv_params.conn_mode = BLE_GAP_CONN_MODE_UND;
    adv_params.disc_mode = BLE_GAP_DISC_MODE_GEN;
    adv_params.itvl_min = pairing_mode ? 32 : BLE_GAP_ADV_FAST_INTERVAL1_MIN; // 20ms in pairing mode for instant QuickPair 3-packet confirmation
    adv_params.itvl_max = pairing_mode ? 40 : BLE_GAP_ADV_FAST_INTERVAL1_MAX; // 25ms in pairing mode

    rc = ble_gap_adv_start(s_own_addr_type, NULL, pairing_mode ? 60000 : BLE_HS_FOREVER,
                           &adv_params, ble_gap_event_cb, NULL);
    if (rc != 0) {
        ESP_LOGE(TAG, "Error starting advertising: rc=%d", rc);
        return;
    }

    s_adv_in_progress = true;
    s_pairing_active = pairing_mode;
    if (pairing_mode) {
        s_pairing_start_us = esp_timer_get_time();
        ESP_LOGI(TAG, "[BLE] Advertising ACTIVE as '%s' in Pairing Mode (60s)...", full_dev_name);
    } else {
        ESP_LOGI(TAG, "[BLE] Advertising ACTIVE as '%s' (Waiting for reconnect on Bank %d)...", full_dev_name, s_active_slot + 1);
    }
}

esp_err_t BleManager::init(void) {
    ESP_LOGI(TAG, "Initializing BLE Subsystem (4-Slot Architecture via C6 Bridge)...");
    load_slots_from_fs();

    IWirelessBridge *bridge = WirelessBridgeManager::get_active_bridge();
    if (bridge) {
        bridge->log_debug("[BLE] NimBLE Host initializing on %s...", bridge->get_status().transport_name);
        bridge->log_debug("[BLE] Active Slot: BANK %d (%s)", s_active_slot + 1, s_slots[s_active_slot].name);
        bridge->log_debug("[BLE] Bond State: S1=%s | S2=%s | S3=%s | S4=%s", 
                          s_slots[0].has_bond ? "BONDED" : "OPEN",
                          s_slots[1].has_bond ? "BONDED" : "OPEN",
                          s_slots[2].has_bond ? "BONDED" : "OPEN",
                          s_slots[3].has_bond ? "BONDED" : "OPEN");
    }

    if (bridge && !bridge->is_ready()) {
        ESP_LOGE(TAG, "[BLE] C6 Wireless Bridge is OFFLINE! Skipping NimBLE initialization to prevent system abort.");
        if (bridge) bridge->log_debug("[BLE] Error: C6 Bridge offline. Bluetooth Gamepad disabled.");
        return ESP_ERR_NOT_FOUND;
    }

    int rc = nimble_port_init();
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "Failed to init nimble port: %d", rc);
        if (bridge) bridge->log_debug("[BLE] NimBLE init failed: %d", rc);
        return rc;
    }

    // Configure VID/PID & report map based on active ProfileMapper profile
    int8_t boot_map_idx = s_slots[s_active_slot].map_idx;
    if (boot_map_idx < 0 || boot_map_idx >= ProfileMapper::get_profile_count()) {
        boot_map_idx = (s_active_slot < ProfileMapper::get_profile_count()) ? (int8_t)s_active_slot : 0;
    }
    const controller_profile_t &prof = ProfileMapper::get_profile_at((uint8_t)boot_map_idx);
    uint16_t vid = prof.vid ? prof.vid : 0x303A;
    uint16_t pid = prof.pid ? prof.pid : 0x8001;
    const char *mfg = (prof.xinput_mode || vid == 0x045E) ? "Microsoft" : "PBWZ";
    const char *sn = "PBWZ-01";
    if (vid == 0x054C) {
        mfg = "Sony";
        sn = "DS4-GAMEPAD-01";
    } else if (vid == 0x046D) {
        mfg = "Logitech";
        sn = "G29-BRIDGE-01";
    } else if (vid == 0x303A) {
        mfg = "Espressif";
        sn = "PBWZ-01";
    }

    const uint8_t *rpt_map = s_ble_std_hid_report_map;
    size_t rpt_map_len = s_ble_std_hid_report_map_len;
    if (prof.xinput_mode || prof.vid == 0x045E) {
        rpt_map = s_ble_xbox_report_map;
        rpt_map_len = s_ble_xbox_report_map_len;
    }

    static esp_hid_raw_report_map_t s_report_maps[1];
    s_report_maps[0].data = (uint8_t *)rpt_map;
    s_report_maps[0].len = rpt_map_len;

    static esp_hid_device_config_t s_hid_config;
    memset(&s_hid_config, 0, sizeof(s_hid_config));
    s_hid_config.vendor_id = vid;
    s_hid_config.product_id = pid;
    s_hid_config.version = (prof.xinput_mode || prof.vid == 0x045E) ? 0x0509 : 0x0100;
    s_hid_config.device_name = get_device_name();
    s_hid_config.manufacturer_name = mfg;
    s_hid_config.serial_number = sn;
    s_hid_config.report_maps = s_report_maps;
    s_hid_config.report_maps_len = 1;

    // Set GAP device name and appearance (0x03C4 = Gamepad)
    ble_svc_gap_device_name_set(get_device_name());
    ble_svc_gap_device_appearance_set(0x03C4);

    // Security Manager Config:
    // Just Works / No IO (BLE_SM_IO_CAP_NO_IO), Bonding enabled, LE Legacy Pairing (sm_sc = 0 for Meta Quest Horizon OS)
    ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_NO_IO;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 0;
    ble_hs_cfg.sm_sc = 0; // 0 = LE Legacy Just Works (Required for Meta Quest Horizon OS!)
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;

    // Initialize ESP HID Device (Registers HOGP 0x1812 with Gamepad ID 1 + Keyboard ID 2, Battery 0x180F, DIS 0x180A)
    rc = esp_hidd_dev_init(&s_hid_config, ESP_HID_TRANSPORT_BLE, ble_hidd_event_cb, &s_hidd_dev);
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "Failed to init esp_hidd_dev: %d", rc);
        if (bridge) bridge->log_debug("[BLE] esp_hidd_dev_init failed: %d", rc);
        return rc;
    }

    // Hook NimBLE GATT register callback to intercept Host Output Reports (Rumble)
    s_orig_gatts_register_cb = ble_hs_cfg.gatts_register_cb;
    ble_hs_cfg.gatts_register_cb = custom_gatts_register_cb;

    // Re-apply GAP Device Name and Appearance because esp_hidd_dev_init -> ble_svc_gap_init() overrides them
    ble_svc_gap_device_name_set(get_device_name());
    ble_svc_gap_device_appearance_set(0x03C4);

    // Dynamically synchronize DIS (0x180A) and PnP ID (0x2A50) for the active slot
    update_dis_and_pnp(s_active_slot);

    // Register Hybrid C&C Data Channel Service (0xFF00: TX 0xFF01 Notify, RX 0xFF02 Write)
    if (ble_gatts_count_cfg(s_cc_gatt_svcs) == 0) {
        ble_gatts_add_svcs(s_cc_gatt_svcs);
    }

    // Register our sync_cb and reset_cb AFTER esp_hidd_dev_init so they take effect
    ble_hs_cfg.sync_cb = ble_on_sync;
    ble_hs_cfg.reset_cb = ble_on_reset;

    // Enable NVS link encryption storage for bonding
    ble_store_config_init();

    // Start background thread for NimBLE
    nimble_port_freertos_init(ble_host_task);
    s_nimble_started = true;
    if (bridge) bridge->log_debug("[BLE] NimBLE Host & HOGP FreeRTOS task running.");
    ESP_LOGI(TAG, "NimBLE HOGP Gamepad subsystem initialized successfully.");

    return ESP_OK;
}

bool BleManager::is_ready(void) {
    return s_nimble_started;
}

void BleManager::switch_slot(uint8_t slot) {
    if (slot >= BLE_SLOT_MAX) return;
    if (s_active_slot == slot) {
        ESP_LOGI(TAG, "[BLE] Bank %d is already active.", slot + 1);
        return;
    }

    ESP_LOGI(TAG, "[BLE] Switching from Bank %d to Bank %d...", s_active_slot + 1, slot + 1);

    if (s_connected) {
        if (s_nimble_started) {
            ble_gap_terminate(s_conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        }
        s_connected = false;
        s_ble_subscribed = false;
    }
    stop_advertising();
    vTaskDelay(pdMS_TO_TICKS(40));

    s_active_slot = slot;
    g_cfg.active_ble_slot = slot;
    app_config_schedule_save(1000);

    // Save this slot into the currently active profile (even if locked)
    ProfileMapper::set_active_profile_ble_slot(slot);
    if (!s_slots[slot].has_bond) {
        s_slots[slot].map_idx = (int8_t)ProfileMapper::get_active_index();
    }
    save_slots_to_fs();

    if (!s_nimble_started) {
        ESP_LOGW(TAG, "[BLE] NimBLE not started yet; staged switch to Bank %d", slot + 1);
        return;
    }

    // Update GAP Device Name and Model Number for the newly activated slot
    const char *dev_name = get_device_name();
    ble_svc_gap_device_name_set(dev_name);
    ble_svc_gap_device_appearance_set(0x03C4);

    // Dynamically update DIS (0x180A) and PnP ID (0x2A50) for the active profile
    update_dis_and_pnp(slot);

    // Switch hardware static random address for slot isolation
    ble_apply_slot_address(slot);

    IWirelessBridge *bridge = WirelessBridgeManager::get_active_bridge();
    if (bridge) {
        bridge->log_debug("[BLE] Switched to BANK %d (%s)", s_active_slot + 1, dev_name);
    }

    if (!s_slots[s_active_slot].has_bond) {
        ESP_LOGI(TAG, "[BLE] Bank %d has no bond -> remaining in idle standby until PAIR [+] is tapped.", slot + 1);
    } else {
        start_advertising(false);
    }
}

void BleManager::activate_profile_slot(uint8_t slot, const char *dev_name) {
    if (slot >= BLE_SLOT_MAX) slot = 0;

    ESP_LOGI(TAG, "[BLE] Activating Profile BLE Slot: Bank %d (dev: '%s')...", slot + 1, dev_name ? dev_name : "");

    if (s_connected && s_active_slot != slot) {
        if (s_nimble_started) {
            ble_gap_terminate(s_conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        }
        s_connected = false;
        s_ble_subscribed = false;
    }
    stop_advertising();
    vTaskDelay(pdMS_TO_TICKS(20));

    s_active_slot = slot;
    g_cfg.active_ble_slot = slot;
    if (!s_slots[slot].has_bond) {
        s_slots[slot].map_idx = (int8_t)ProfileMapper::get_active_index();
    }
    save_slots_to_fs();

    if (!s_nimble_started) {
        ESP_LOGI(TAG, "[BLE] NimBLE not yet started; staged Bank %d for startup sync.", slot + 1);
        return;
    }

    if (dev_name && dev_name[0]) {
        ble_svc_gap_device_name_set(dev_name);
    }
    ble_svc_gap_device_appearance_set(0x03C4);

    update_dis_and_pnp(slot);
    ble_apply_slot_address(slot);

    IWirelessBridge *bridge = WirelessBridgeManager::get_active_bridge();
    if (bridge) {
        bridge->log_debug("[BLE] Activated Profile BANK %d (%s)", s_active_slot + 1, dev_name ? dev_name : "");
    }

    if (s_slots[slot].has_bond) {
        start_advertising(false);
    } else {
        ESP_LOGI(TAG, "[BLE] Bank %d has no bond -> remaining in idle standby until PAIR [+] is tapped.", slot + 1);
    }
}

void BleManager::start_pairing_slot(uint8_t slot) {
    if (slot >= BLE_SLOT_MAX) return;
    if (s_active_slot != slot) {
        switch_slot(slot);
    }
    start_pairing();
}

void BleManager::start_pairing(void) {
    if (s_connected) {
        ESP_LOGI(TAG, "[BLE] Disconnecting active session before pairing...");
        ble_gap_terminate(s_conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        s_connected = false;
        s_ble_subscribed = false;
    }
    stop_advertising();
    vTaskDelay(pdMS_TO_TICKS(40));

    // Dynamic MAC roll on pairing initiation to avoid stale Android Fluoride bond table collisions
    s_slots[s_active_slot].mac_salt++;
    save_slots_to_fs();
    update_dis_and_pnp(s_active_slot);
    ble_apply_slot_address(s_active_slot);

    // Clear stale keys from RAM so repeat pairing never drops handshake
    ble_store_clear();

    s_pairing_active = true;
    s_pairing_start_us = esp_timer_get_time();

    const char *dev_name = get_device_name();

    ESP_LOGI(TAG, "=======================================================");
    ESP_LOGI(TAG, "[BLE_PAIRING] >>> INITIATING BLE BROADCAST - BANK %d <<<", s_active_slot + 1);
    ESP_LOGI(TAG, "[BLE_PAIRING] Target SSID / Device Name : '%s'", dev_name);
    ESP_LOGI(TAG, "[BLE_PAIRING] Selected Profile           : %s", app_config_get_profile_name((gamepad_profile_t)g_cfg.gamepad_profile));
    ESP_LOGI(TAG, "[BLE_PAIRING] Hardware VID/PID Preset    : %s", app_config_get_vid_pid_name((vid_pid_preset_t)g_cfg.vid_pid_preset));
    ESP_LOGI(TAG, "[BLE_PAIRING] HOGP Appearance Code       : 0x03C4 (Gamepad / Joystick)");
    ESP_LOGI(TAG, "[BLE_PAIRING] BLE Service UUIDs          : 0x1812 (HID), 0x180F (Battery)");
    ESP_LOGI(TAG, "[BLE_PAIRING] Broadcast Mode             : ADV_IND (Connectable Undirected)");
    ESP_LOGI(TAG, "[BLE_PAIRING] Discovery Window           : 30 Seconds Active");

    IWirelessBridge *bridge = WirelessBridgeManager::get_active_bridge();
    if (bridge) {
        bridge->start_ble_adv(dev_name, g_cfg.gamepad_profile, g_cfg.vid_pid_preset);
    }

    start_advertising(true);
    ESP_LOGI(TAG, "=======================================================");
}

void BleManager::stop_advertising(void) {
    s_pairing_active = false;
    if (s_nimble_started && (ble_gap_adv_active() || s_adv_in_progress)) {
        ble_gap_adv_stop();
        s_adv_in_progress = false;
    }
    IWirelessBridge *bridge = WirelessBridgeManager::get_active_bridge();
    if (bridge) {
        bridge->stop_ble_adv();
        bridge->log_debug("[BLE] Advertising stopped for BANK %d.", s_active_slot + 1);
    }
    ESP_LOGI(TAG, "[BLE] Advertising stopped for BANK %d.", s_active_slot + 1);
}

void BleManager::disconnect(void) {
    if (s_nimble_started && s_connected) {
        ESP_LOGI(TAG, "[BLE] Disconnecting active session (Output Bus switched to USB)...");
        ble_gap_terminate(s_conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        s_connected = false;
        s_ble_subscribed = false;
    }
    stop_advertising();
}

void BleManager::unpair_slot(uint8_t slot) {
    clean_bonds(slot + 1);
}

void BleManager::clean_bonds(int slot_selection) {
    if (slot_selection >= 1 && slot_selection <= BLE_SLOT_MAX) {
        int idx = slot_selection - 1;
        ESP_LOGI(TAG, "[BLE] Cleaning bond keys for Bank %d...", slot_selection);
        if (s_nimble_started && s_slots[idx].has_bond) {
            ble_addr_t peer_addr;
            peer_addr.type = s_slots[idx].addr_type;
            memcpy(peer_addr.val, s_slots[idx].mac, 6);
            ble_store_util_delete_peer(&peer_addr);
        }
        s_slots[idx].has_bond = false;
        memset(s_slots[idx].mac, 0, 6);
        s_slots[idx].mac_salt++;
        if (idx >= 2) {
            s_slots[idx].map_idx = -1; // Slot is free again!
        }
        save_slots_to_fs();
        ble_apply_slot_address(s_active_slot);
        
        // Ensure pairing state is cleared and advertising is fully stopped
        s_pairing_active = false;
        if (s_nimble_started && s_connected && s_active_slot == idx) {
            ble_gap_terminate(s_conn_handle, BLE_ERR_REM_USER_CONN_TERM);
            s_connected = false;
            s_ble_subscribed = false;
        }
        stop_advertising();
        ESP_LOGI(TAG, "[BLE] Bank %d bonds cleared. Rolled MAC address (Salt: %d). In idle standby (no auto-pair).", slot_selection, s_slots[idx].mac_salt);
    } else { // 0 = all
        ESP_LOGI(TAG, "[BLE] Performing FULL Bluetooth & NVS Factory Reset...");
        if (s_nimble_started) {
            if (s_connected) {
                ble_gap_terminate(s_conn_handle, BLE_ERR_REM_USER_CONN_TERM);
                s_connected = false;
                s_ble_subscribed = false;
            }
            // 1. Clear NimBLE RAM keys
            ble_store_clear();
        }
        stop_advertising();

        // 2. Erase / Format NVS partition (annihilates all ghost bonds)
        nvs_flash_erase();
        nvs_flash_init();
        ble_store_config_init();

        // 3. Reset LittleFS slots and increment salts
        for (int i = 0; i < BLE_SLOT_MAX; i++) {
            s_slots[i].has_bond = false;
            memset(s_slots[i].mac, 0, 6);
            s_slots[i].mac_salt++;
            s_slots[i].map_idx = i;
        }
        unlink(BLE_SLOTS_FILE);
        save_slots_to_fs();

        // 4. Re-apply hardware MAC with new salt
        ble_apply_slot_address(s_active_slot);

        // 5. Do not auto-advertise unbonded slots
        ESP_LOGI(TAG, "[BLE] Full Factory Reset complete. Rolled MACs for all %d slots.", BLE_SLOT_MAX);
    }

    IWirelessBridge *bridge = WirelessBridgeManager::get_active_bridge();
    if (bridge) {
        bridge->unpair_remote_slot((slot_selection == 0) ? 0xFF : (slot_selection - 1));
    }
}

void BleManager::delete_all_bonds(void) {
    clean_bonds(0);
}

void BleManager::delete_nvs(void) {
    clean_bonds(0);
    IWirelessBridge *bridge = WirelessBridgeManager::get_active_bridge();
    if (bridge) {
        bridge->wipe_coproc_nvs();
    }
    ESP_LOGI(TAG, "[BLE] NVS wipe complete. Both P4 and C6 reset to pristine factory state.");
}

bool BleManager::is_connected(void) {
    return s_connected;
}

bool BleManager::is_subscribed(void) {
    return s_connected && s_ble_subscribed;
}

bool BleManager::is_pairing(void) {
    if (!s_pairing_active) return false;
    int64_t elapsed_us = esp_timer_get_time() - s_pairing_start_us;
    if (elapsed_us >= 60000000LL) {
        s_pairing_active = false;
        IWirelessBridge *bridge = WirelessBridgeManager::get_active_bridge();
        if (bridge) {
            bridge->log_debug("[BLE] Pairing window expired (60s timeout).");
        }
        ESP_LOGI(TAG, "[BLE_PAIRING] Pairing window expired (60s timeout).");
        return false;
    }

    static int64_t s_last_pairing_log_us = 0;
    if (esp_timer_get_time() - s_last_pairing_log_us >= 5000000LL) {
        s_last_pairing_log_us = esp_timer_get_time();
        int rem_s = 60 - (int)(elapsed_us / 1000000LL);
        ESP_LOGI(TAG, "[BLE_PAIRING] Bank %d listening for host ('%s')... %ds remaining",
                 s_active_slot + 1, get_device_name(), rem_s);
    }

    return true;
}

uint8_t BleManager::get_pairing_remaining_s(void) {
    if (!s_pairing_active) return 0;
    int64_t elapsed_us = esp_timer_get_time() - s_pairing_start_us;
    if (elapsed_us >= 60000000LL) {
        s_pairing_active = false;
        return 0;
    }
    return (uint8_t)((60000000LL - elapsed_us) / 1000000LL);
}

uint8_t BleManager::get_active_slot(void) {
    return s_active_slot;
}

const ble_slot_state_t* BleManager::get_slot_state(uint8_t slot) {
    if (slot >= BLE_SLOT_MAX) return NULL;
    return &s_slots[slot];
}

int8_t BleManager::get_slot_map(uint8_t slot) {
    if (slot >= BLE_SLOT_MAX) return -1;
    if (slot == 0) return 0; // Slot 1 is permanently locked to Map 01
    if (slot == 1) return 1; // Slot 2 is permanently locked to Map 02

    uint8_t prof_count = ProfileMapper::get_profile_count();
    // If this slot currently has an active bond, it is firmly bound to its paired map:
    if (s_slots[slot].has_bond && s_slots[slot].map_idx >= 0 && s_slots[slot].map_idx < prof_count) {
        return s_slots[slot].map_idx;
    }

    // Dynamic free slot (Slots 3 & 4): adopts the currently SELECTed map (except USB maps)
    uint8_t act_idx = ProfileMapper::get_active_index();
    const controller_profile_t &act_prof = ProfileMapper::get_active_profile();
    if (act_prof.bt_enabled) {
        return (int8_t)act_idx;
    }

    // If current selected map operates in USB mode, fall back to first BT profile
    for (uint8_t i = 0; i < prof_count; i++) {
        if (ProfileMapper::get_profile_at(i).bt_enabled) {
            return (int8_t)i;
        }
    }
    return 0;
}

void BleManager::set_slot_map(uint8_t slot, int8_t map_idx) {
    if (slot <= 1 || slot >= BLE_SLOT_MAX) {
        ESP_LOGW(TAG, "[BLE] Slot %d is locked to base template and cannot be reassigned.", slot + 1);
        return;
    }
    s_slots[slot].map_idx = map_idx;
    save_slots_to_fs();
    ESP_LOGI(TAG, "[BLE] Slot %d assigned to Map %d", slot + 1, map_idx + 1);
    if (slot == s_active_slot) {
        const char *new_name = get_device_name();
        ble_svc_gap_device_name_set(new_name);
        if (s_nimble_started && (ble_gap_adv_active() || s_adv_in_progress)) {
            stop_advertising();
            start_advertising(s_pairing_active);
        }
    }
}

uint32_t BleManager::get_tx_packet_count(void) {
    return s_tx_packet_count;
}

const char* BleManager::get_device_name(void) {
    int8_t map_idx = BleManager::get_slot_map(s_active_slot);
    if (map_idx < 0 || map_idx >= ProfileMapper::get_profile_count()) {
        map_idx = (s_active_slot < ProfileMapper::get_profile_count()) ? (int8_t)s_active_slot : 0;
    }
    const controller_profile_t &prof = ProfileMapper::get_profile_at((uint8_t)map_idx);
    if (prof.bt_name[0] != '\0') {
        return prof.bt_name;
    }
    if (prof.name[0] != '\0') {
        return prof.name;
    }
    return "profile-error";
}

void BleManager::set_device_name(const char *name) {
    int8_t map_idx = BleManager::get_slot_map(s_active_slot);
    if (map_idx < 0 || map_idx >= ProfileMapper::get_profile_count()) {
        map_idx = (s_active_slot < ProfileMapper::get_profile_count()) ? (int8_t)s_active_slot : 0;
    }
    if (ProfileMapper::is_profile_locked((uint8_t)map_idx)) {
        // Locked base template names are immutable
        return;
    }
    controller_profile_t &prof = ProfileMapper::get_profile_at((uint8_t)map_idx);
    if (!name || name[0] == '\0') {
        strncpy(prof.bt_name, "Pinball Wizard", sizeof(prof.bt_name) - 1);
    } else {
        strncpy(prof.bt_name, name, sizeof(prof.bt_name) - 1);
        prof.bt_name[sizeof(prof.bt_name) - 1] = '\0';
    }
    ProfileMapper::save_all();
    ble_svc_gap_device_name_set(prof.bt_name);
    if (s_nimble_started && (ble_gap_adv_active() || s_adv_in_progress)) {
        stop_advertising();
        start_advertising(s_pairing_active);
    }
    IWirelessBridge *bridge = WirelessBridgeManager::get_active_bridge();
    if (bridge) {
        bridge->log_debug("[BLE] Bank %d Device Name updated to: %s", s_active_slot + 1, prof.bt_name);
    }
}

void BleManager::get_slot_mac_str(uint8_t slot, char *out_str, size_t max_len) {
    if (!out_str || max_len < 18) return;
    if (slot >= BLE_SLOT_MAX) slot = s_active_slot;
    uint8_t base_mac[6] = {0};
    esp_err_t err = esp_read_mac(base_mac, ESP_MAC_BASE);
    if (err == ESP_OK) {
        base_mac[5] ^= 0x02;
    }
    uint8_t rnd_addr[6];
    int8_t map_idx = BleManager::get_slot_map(slot);
    if (map_idx < 0 || map_idx >= ProfileMapper::get_profile_count()) {
        map_idx = (slot < ProfileMapper::get_profile_count()) ? (int8_t)slot : 0;
    }
    const controller_profile_t &prof = ProfileMapper::get_profile_at((uint8_t)map_idx);

    if (prof.xinput_mode || prof.vid == 0x045E) {
        rnd_addr[5] = 0xC0;
        rnd_addr[4] = 0xD6;
        rnd_addr[3] = 0xD5;
        rnd_addr[2] = base_mac[2] ^ (uint8_t)(s_slots[slot].mac_salt * 7);
        rnd_addr[1] = base_mac[1] ^ s_slots[slot].mac_salt;
        rnd_addr[0] = (base_mac[0] & 0xFC) | (slot & 0x03);
    } else {
        for (int i = 0; i < 6; i++) {
            rnd_addr[i] = base_mac[5 - i];
        }
        rnd_addr[5] |= 0xC0;
        rnd_addr[2] ^= (uint8_t)(s_slots[slot].mac_salt * 7);
        rnd_addr[1] ^= s_slots[slot].mac_salt;
        rnd_addr[0] = (rnd_addr[0] & 0xFC) | (slot & 0x03);
    }
    snprintf(out_str, max_len, "%02X:%02X:%02X:%02X:%02X:%02X",
             rnd_addr[5], rnd_addr[4], rnd_addr[3], rnd_addr[2], rnd_addr[1], rnd_addr[0]);
}

static void maybe_update_connection_interval(void) {
    if (!s_conn_param_updated && s_conn_subscribe_us > 0 &&
        (esp_timer_get_time() - s_conn_subscribe_us) > 1500000LL) {
        s_conn_param_updated = true;
        struct ble_gap_upd_params params = {
            .itvl_min = 6,  // 6 * 1.25ms = 7.50ms (133.3 Hz)
            .itvl_max = 8,  // 8 * 1.25ms = 10.00ms (100.0 Hz)
            .latency = 0,
            .supervision_timeout = 500, // 500 * 10ms = 5000ms
            .min_ce_len = 0,
            .max_ce_len = 0,
        };
        int rc = ble_gap_update_params(s_conn_handle, &params);
        if (rc == 0) {
            ESP_LOGI(TAG, "[BLE] Fast 133 Hz gamepad connection interval negotiated with host.");
        }
    }
}

esp_err_t BleManager::send_gamepad_report(const ble_gamepad_report_t *report) {
    s_tx_packet_count++;
    if (!s_hidd_dev || !s_connected || !s_ble_subscribed) {
        return ESP_ERR_INVALID_STATE;
    }
    maybe_update_connection_interval();
    return esp_hidd_dev_input_set(s_hidd_dev, 0, 1, (uint8_t *)report, sizeof(ble_gamepad_report_t));
}

esp_err_t BleManager::send_keyboard_report(const uint8_t *report8) {
    s_tx_packet_count++;
    if (!s_hidd_dev || !s_connected || !s_ble_subscribed || !report8) {
        return ESP_ERR_INVALID_STATE;
    }
    maybe_update_connection_interval();
    esp_err_t err = esp_hidd_dev_input_set(s_hidd_dev, 0, 2, (uint8_t *)report8, 8);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "[BLE_KB] esp_hidd_dev_input_set failed: %d (%s)", err, esp_err_to_name(err));
    }
    return err;
}

static bool s_cc_telemetry_active = false;

bool BleManager::is_cc_telemetry_active(void) {
    return s_cc_telemetry_active;
}

void BleManager::set_cc_telemetry_active(bool active) {
    s_cc_telemetry_active = active;
    ESP_LOGI(TAG, "BLE C&C Telemetry Stream: %s", active ? "ENABLED" : "PAUSED (0.0% CPU)");
}

esp_err_t BleManager::send_cc_telemetry(uint16_t buttons, float pitch, float roll, float pedal_bat, int8_t pedal_rssi) {
    if (!s_cc_telemetry_active || !s_connected || s_cc_tx_val_handle == 0) return ESP_OK;

    cc_telemetry_packet_t pkt = {};
    pkt.opcode = CC_OP_NOTIFY_TELEMETRY;
    pkt.conn_flags = (s_connected ? 0x01 : 0x00);
    pkt.buttons = buttons;
    pkt.pitch = pitch;
    pkt.roll = roll;
    pkt.pedal_battery = pedal_bat;
    pkt.pedal_rssi = pedal_rssi;
    pkt.active_slot = s_active_slot;

    struct os_mbuf *om = ble_hs_mbuf_from_flat(&pkt, sizeof(pkt));
    if (om) {
        ble_gatts_notify_custom(s_conn_handle, s_cc_tx_val_handle, om);
        s_tx_packet_count++;
    }
    return ESP_OK;
}

void BleManager::handle_cc_command(uint8_t opcode, const uint8_t *data, size_t len) {
    ESP_LOGI(TAG, "Received C&C Command Opcode: 0x%02X (len %u)", opcode, (unsigned int)len);

    switch (opcode) {
        case CC_OP_START_TELEMETRY:
            set_cc_telemetry_active(true);
            break;
        case CC_OP_STOP_TELEMETRY:
            set_cc_telemetry_active(false);
            break;
        case CC_OP_GET_FW_VERSION: {
            ESP_LOGI(TAG, "C&C GET_FW_VERSION requested");
            break;
        }
        case CC_OP_SLOT_STATUS: {
            ESP_LOGI(TAG, "C&C SLOT_STATUS requested");
            break;
        }
        case CC_OP_PEDAL_STATUS: {
            ESP_LOGI(TAG, "C&C PEDAL_STATUS requested");
            break;
        }
        default:
            ESP_LOGW(TAG, "Unknown C&C Opcode: 0x%02X", opcode);
            break;
    }
}

uint32_t BleManager::get_output_packet_count(void) {
    return s_output_packet_count;
}

uint16_t BleManager::get_last_output_report(uint8_t *out_buf, size_t max_len, uint16_t *out_report_id, int64_t *out_time_us) {
    if (!out_buf || max_len == 0) return 0;
    size_t copy_len = (s_last_output_len < max_len) ? s_last_output_len : max_len;
    if (copy_len > 0) {
        memcpy(out_buf, s_last_output_report, copy_len);
    }
    if (out_report_id) *out_report_id = s_last_output_id;
    if (out_time_us) *out_time_us = s_last_output_time_us;
    return s_last_output_len;
}
