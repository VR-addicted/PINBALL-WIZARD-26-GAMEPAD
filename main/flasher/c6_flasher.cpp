#include "c6_flasher.hpp"
#include <stdio.h>
#include <string.h>
#include <sys/param.h>
#include <inttypes.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_loader.h"
#include "esp32_port.h"
#include "bridge/wireless_bridge.hpp"
#include "ble/ble_manager.hpp"
#include "esp_hosted.h"
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_system.h"

static const char *TAG = "C6_FLASHER";

static c6_flasher_status_t s_status = {
    .state = C6_FLASH_STATE_IDLE,
    .progress_pct = 0,
    .bytes_written = 0,
    .total_bytes = 0,
    .status_msg = "IDLE",
    .target_offset = 0x10000,
    .elapsed_ms = 0
};

static SemaphoreHandle_t s_status_mux = NULL;
static TaskHandle_t      s_task_handle = NULL;

static void update_status(c6_flash_state_t state, int pct, uint32_t written, uint32_t total, const char *msg, uint32_t offset = 0) {
    if (s_status_mux && xSemaphoreTake(s_status_mux, pdMS_TO_TICKS(50)) == pdTRUE) {
        s_status.state = state;
        s_status.progress_pct = pct;
        s_status.bytes_written = written;
        s_status.total_bytes = total;
        if (offset != 0) {
            s_status.target_offset = offset;
        }
        if (msg) {
            strncpy(s_status.status_msg, msg, sizeof(s_status.status_msg) - 1);
            s_status.status_msg[sizeof(s_status.status_msg) - 1] = '\0';
        }
        xSemaphoreGive(s_status_mux);
    }
}

// ----------------------------------------------------------------------------
// ESP32-C6 ESP-HOSTED FIRMWARE PARTITION LAYOUT:
// - otadata  : 0x0000d000 (8 KB, erased to reset active slot to ota_0)
// - ota_0    : 0x00010000 (1920 KB, destination of network_adapter_esp32c6_V2.12.9.bin)
// - ota_1    : 0x001f0000 (1920 KB)
// ----------------------------------------------------------------------------

static void c6_flasher_task(void *pvParam) {
    int64_t start_time = esp_timer_get_time();
    ESP_LOGI(TAG, ">>> Starting Autonomous ESP32-C6 Flash Process <<<");
    ESP_LOGI(TAG, "P4 Hardware Pins: TX=%d, RX=%d, BOOT=%d, RESET=%d",
             C6_FLASHER_PIN_TX, C6_FLASHER_PIN_RX, C6_FLASHER_PIN_BOOT, C6_FLASHER_PIN_RESET);

    update_status(C6_FLASH_STATE_RUNNING, 0, 0, 0, "Checking LittleFS firmware...");

    // Search candidate firmware paths on LittleFS partition
    const char *candidates[] = {
        C6_FLASHER_FW_PATH,
        "/littlefs/firmware/network_adapter_esp32c6_v2.12.9.bin",
        "/littlefs/firmware/network_adapter_esp32c6.bin",
        "/littlefs/network_adapter_esp32c6_V2.12.9.bin",
        "/littlefs/network_adapter_esp32c6.bin"
    };

    FILE *f = nullptr;
    const char *opened_path = nullptr;
    for (size_t idx = 0; idx < sizeof(candidates)/sizeof(candidates[0]); idx++) {
        f = fopen(candidates[idx], "rb");
        if (f) {
            opened_path = candidates[idx];
            break;
        }
    }

    if (!f) {
        ESP_LOGE(TAG, "Failed to open firmware file from LittleFS (checked %u candidates)", (unsigned int)(sizeof(candidates)/sizeof(candidates[0])));
        update_status(C6_FLASH_STATE_FAILED, 0, 0, 0, "Error: Firmware binary not found on LittleFS!");
        s_task_handle = NULL;
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGI(TAG, "Firmware binary opened: %s", opened_path);

    fseek(f, 0, SEEK_END);
    long file_size = ftell(f);
    fseek(f, 0, SEEK_SET);

    if (file_size <= 0 || file_size > (4 * 1024 * 1024)) {
        ESP_LOGE(TAG, "Invalid firmware file size: %ld bytes", file_size);
        fclose(f);
        update_status(C6_FLASH_STATE_FAILED, 0, 0, 0, "Error: Invalid firmware image size!");
        s_task_handle = NULL;
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGI(TAG, "Firmware verified: %ld bytes (%.2f MB)", file_size, file_size / (1024.0f * 1024.0f));
    // 1. Release SDIO 4-Bit bus and disable Bluetooth before flashing
    update_status(C6_FLASH_STATE_RUNNING, 1, 0, (uint32_t)file_size, "Stopping Bluetooth & SDIO bus...");
    ESP_LOGI(TAG, "Releasing SDIO bus and stopping Bluetooth before flashing...");

    BleManager::stop_advertising();
    vTaskDelay(pdMS_TO_TICKS(100));

    esp_hosted_bt_controller_disable();
    esp_hosted_bt_controller_deinit(false);
    esp_hosted_deinit();
    vTaskDelay(pdMS_TO_TICKS(150));

    // Float all 6 SDIO lines to eliminate phantom power and bus conflicts
    const gpio_num_t s_sdio_pins[] = {
        GPIO_NUM_14, // SDIO D0
        GPIO_NUM_15, // SDIO D1
        GPIO_NUM_16, // SDIO D2
        GPIO_NUM_17, // SDIO D3
        GPIO_NUM_18, // SDIO CLK
        GPIO_NUM_19  // SDIO CMD
    };
    for (size_t i = 0; i < sizeof(s_sdio_pins)/sizeof(s_sdio_pins[0]); i++) {
        gpio_reset_pin(s_sdio_pins[i]);
        gpio_set_direction(s_sdio_pins[i], GPIO_MODE_INPUT);
        gpio_set_pull_mode(s_sdio_pins[i], GPIO_FLOATING);
    }

    // Ensure on-board reset GPIO 54 is idle (LOW)
    gpio_reset_pin(GPIO_NUM_54);
    gpio_set_direction(GPIO_NUM_54, GPIO_MODE_OUTPUT);
    gpio_set_level(GPIO_NUM_54, 0);

    vTaskDelay(pdMS_TO_TICKS(100));

    update_status(C6_FLASH_STATE_RUNNING, 2, 0, (uint32_t)file_size, "Init UART1 & Bootloader pins...");

    esp_loader_t loader;
    esp32_port_t port = {};
    port.port.ops          = &esp32_uart_ops;
    port.baud_rate         = 115200;
    port.uart_port         = (uint32_t)C6_FLASHER_UART_NUM;
    port.uart_rx_pin       = (gpio_num_t)C6_FLASHER_PIN_RX;
    port.uart_tx_pin       = (gpio_num_t)C6_FLASHER_PIN_TX;
    port.reset_pin         = (gpio_num_t)C6_FLASHER_PIN_RESET;
    port.boot_pin          = (gpio_num_t)C6_FLASHER_PIN_BOOT;
    port.rx_buffer_size    = 16384; // 16 KB RX ring buffer for reliable high-speed SLIP packets
    port.tx_buffer_size    = 4096;  // 4 KB TX ring buffer
    port.queue_size        = 0;
    port.uart_queue        = NULL;
    port.dont_initialize_peripheral = false;

    esp_loader_error_t err = esp_loader_init_serial(&loader, &port.port);
    if (err != ESP_LOADER_SUCCESS) {
        ESP_LOGE(TAG, "esp_loader_init_serial failed: %d", (int)err);
        fclose(f);
        update_status(C6_FLASH_STATE_FAILED, 0, 0, (uint32_t)file_size, "Error: UART1 init failed!");
        s_task_handle = NULL;
        vTaskDelete(NULL);
        return;
    }

    update_status(C6_FLASH_STATE_RUNNING, 3, 0, (uint32_t)file_size, "Connecting to C6 ROM bootloader...");
    esp_loader_connect_args_t connect_args = ESP_LOADER_CONNECT_DEFAULT();
    connect_args.trials = 25;
    connect_args.sync_timeout = 250;

    err = esp_loader_connect_with_stub(&loader, &connect_args);
    if (err != ESP_LOADER_SUCCESS) {
        ESP_LOGW(TAG, "Stub connect failed (%d), falling back to ROM direct connect...", (int)err);
        err = esp_loader_connect(&loader, &connect_args);
    }

    if (err != ESP_LOADER_SUCCESS) {
        ESP_LOGE(TAG, "Failed to connect to target C6 (err: %d). Check JP1 wiring!", (int)err);
        esp_loader_deinit(&loader);
        fclose(f);
        update_status(C6_FLASH_STATE_FAILED, 0, 0, (uint32_t)file_size, "Connect failed! Check JP1 jumpers.");
        s_task_handle = NULL;
        vTaskDelete(NULL);
        return;
    }

    target_chip_t target = esp_loader_get_target(&loader);
    ESP_LOGI(TAG, "Successfully connected to target! Chip type: %d (ESP32-C6)", (int)target);

    // Speed up transmission rate to 460,800 bps
    update_status(C6_FLASH_STATE_RUNNING, 5, 0, (uint32_t)file_size, "Connected! Switching to 460.8 kbps...");
    err = esp_loader_change_transmission_rate(&loader, 460800);
    if (err == ESP_LOADER_SUCCESS) {
        ESP_LOGI(TAG, "Switched UART transmission rate to 460800 baud");
        vTaskDelay(pdMS_TO_TICKS(50));
        uart_flush_input((uart_port_t)C6_FLASHER_UART_NUM);
    } else {
        ESP_LOGW(TAG, "Baud change failed (%d), continuing at 115200", (int)err);
    }

    // Standard ESP-Hosted partition layout on ESP32-C6:
    // ota_0 is at 0x10000, otadata sector is at 0xd000 (8 KB)
    const uint32_t target_offset = 0x10000;
    const uint32_t otadata_offset = 0xd000;
    ESP_LOGI(TAG, "Flashing target offset: 0x%08" PRIx32 " (ota_0)", target_offset);

    // Reset OTA state sector (0xd000, 8KB) to ensure C6 bootloader boots ota_0
    ESP_LOGI(TAG, "Clearing otadata sector at 0x%08" PRIx32 " (8 KB)...", otadata_offset);
    update_status(C6_FLASH_STATE_RUNNING, 7, 0, (uint32_t)file_size, "Resetting OTA state sector...", target_offset);
    err = esp_loader_flash_erase_region(&loader, otadata_offset, 0x2000);
    if (err == ESP_LOADER_SUCCESS) {
        ESP_LOGI(TAG, "otadata cleared successfully (forces C6 bootloader to ota_0)");
    } else {
        ESP_LOGW(TAG, "otadata erase returned %d (proceeding with flash write)", (int)err);
    }

    // Begin flash write operation
    char status_buf[64];
    snprintf(status_buf, sizeof(status_buf), "Erasing C6 flash @ 0x%05" PRIx32 "...", target_offset);
    update_status(C6_FLASH_STATE_RUNNING, 10, 0, (uint32_t)file_size, status_buf, target_offset);

    uint8_t payload[1024];
    esp_loader_flash_cfg_t flash_cfg = {
        .offset = target_offset,
        .image_size = (uint32_t)file_size,
        .block_size = sizeof(payload),
        .skip_verify = false, // Verify MD5 automatically on finish
    };

    err = esp_loader_flash_start(&loader, &flash_cfg);
    if (err != ESP_LOADER_SUCCESS) {
        ESP_LOGE(TAG, "esp_loader_flash_start failed: %d", (int)err);
        esp_loader_reset_target(&loader);
        esp_loader_deinit(&loader);
        fclose(f);
        update_status(C6_FLASH_STATE_FAILED, 0, 0, (uint32_t)file_size, "Flash erase failed!");
        s_task_handle = NULL;
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGI(TAG, "Flash prepared. Starting write loop (%ld bytes)...", file_size);
    uint32_t bytes_written = 0;

    while (bytes_written < (uint32_t)file_size) {
        size_t to_read = MIN(sizeof(payload), (size_t)(file_size - bytes_written));
        size_t read_bytes = fread(payload, 1, to_read, f);
        if (read_bytes != to_read) {
            ESP_LOGE(TAG, "File read error at offset %" PRIu32, bytes_written);
            err = ESP_LOADER_ERROR_FAIL;
            break;
        }

        err = esp_loader_flash_write(&loader, &flash_cfg, payload, read_bytes);
        if (err != ESP_LOADER_SUCCESS) {
            ESP_LOGE(TAG, "esp_loader_flash_write failed at %" PRIu32 " (err: %d)", bytes_written, (int)err);
            break;
        }

        bytes_written += read_bytes;
        int pct = 10 + (int)((bytes_written * 80LL) / file_size); // 10% to 90%
        snprintf(status_buf, sizeof(status_buf), "Flashing v2.12.9: %d%% (%u/%u KB)",
                 pct, (unsigned int)(bytes_written / 1024), (unsigned int)(file_size / 1024));
        update_status(C6_FLASH_STATE_RUNNING, pct, bytes_written, (uint32_t)file_size, status_buf);

        // Yield briefly so display rendering & input polling are never starved
        vTaskDelay(pdMS_TO_TICKS(1));
    }

    fclose(f);

    if (err != ESP_LOADER_SUCCESS) {
        esp_loader_reset_target(&loader);
        esp_loader_deinit(&loader);
        update_status(C6_FLASH_STATE_FAILED, 0, bytes_written, (uint32_t)file_size, "Write error during flash!");
        s_task_handle = NULL;
        vTaskDelete(NULL);
        return;
    }

    // Finish flash and perform hardware MD5 check
    update_status(C6_FLASH_STATE_RUNNING, 95, bytes_written, (uint32_t)file_size, "Verifying target MD5 checksum...");
    ESP_LOGI(TAG, "Payload complete. Verifying hardware MD5 checksum on C6...");
    err = esp_loader_flash_finish(&loader, &flash_cfg);

    if (err == ESP_LOADER_ERROR_INVALID_MD5) {
        ESP_LOGE(TAG, "MD5 mismatch! Flash verification failed.");
        esp_loader_reset_target(&loader);
        esp_loader_deinit(&loader);
        update_status(C6_FLASH_STATE_FAILED, 0, bytes_written, (uint32_t)file_size, "MD5 checksum mismatch!");
        s_task_handle = NULL;
        vTaskDelete(NULL);
        return;
    } else if (err != ESP_LOADER_SUCCESS) {
        ESP_LOGE(TAG, "esp_loader_flash_finish failed: %d", (int)err);
        esp_loader_reset_target(&loader);
        esp_loader_deinit(&loader);
        update_status(C6_FLASH_STATE_FAILED, 0, bytes_written, (uint32_t)file_size, "Verification error!");
        s_task_handle = NULL;
        vTaskDelete(NULL);
        return;
    }

    // Reset ESP32-C6 into newly flashed firmware
    ESP_LOGI(TAG, "Flash and MD5 verified! Rebooting ESP32-C6 into normal operation...");
    esp_loader_reset_target(&loader);
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_loader_deinit(&loader);

    int64_t total_time_ms = (esp_timer_get_time() - start_time) / 1000;

    // Persist C6 firmware version info to LittleFS and update active bridge
    FILE *f_info = fopen("/littlefs/c6_fw_info.txt", "w");
    if (f_info) {
        fputs("ESP-Hosted v2.12.9\n", f_info);
        fclose(f_info);
        ESP_LOGI(TAG, "Persisted '/littlefs/c6_fw_info.txt' (ESP-Hosted v2.12.9)");
    }
    IWirelessBridge *bridge = WirelessBridgeManager::get_active_bridge();
    if (bridge) {
        bridge_status_t &bst = const_cast<bridge_status_t&>(bridge->get_status());
        snprintf(bst.fw_version, sizeof(bst.fw_version), "ESP-Hosted v2.12.9");
    }

    snprintf(status_buf, sizeof(status_buf), "SUCCESS! Flashed %u KB in %llds",
             (unsigned int)(file_size / 1024), (long long)(total_time_ms / 1000));
    update_status(C6_FLASH_STATE_SUCCESS, 100, (uint32_t)file_size, (uint32_t)file_size, status_buf);
    ESP_LOGI(TAG, ">>> C6 Flash Finished Successfully in %lld ms <<<", (long long)total_time_ms);

    s_task_handle = NULL;
    vTaskDelete(NULL);
}

esp_err_t c6_flasher_start(void) {
    if (!s_status_mux) {
        s_status_mux = xSemaphoreCreateMutex();
    }

    if (c6_flasher_is_busy()) {
        ESP_LOGW(TAG, "Flash task already running");
        return ESP_ERR_INVALID_STATE;
    }

    update_status(C6_FLASH_STATE_RUNNING, 0, 0, 0, "Starting background flasher task...");

    BaseType_t res = xTaskCreatePinnedToCore(
        c6_flasher_task,
        "c6_flasher_tsk",
        12288,
        NULL,
        4,
        &s_task_handle,
        0 // Run on Core 0 (leaving Core 1 for high-priority input & display rendering)
    );

    return (res == pdPASS) ? ESP_OK : ESP_FAIL;
}

bool c6_flasher_is_busy(void) {
    bool busy = false;
    if (s_status_mux && xSemaphoreTake(s_status_mux, pdMS_TO_TICKS(50)) == pdTRUE) {
        busy = (s_status.state == C6_FLASH_STATE_RUNNING);
        xSemaphoreGive(s_status_mux);
    }
    return busy;
}

void c6_flasher_get_status(c6_flasher_status_t *out_status) {
    if (!out_status) return;
    if (!s_status_mux) {
        s_status_mux = xSemaphoreCreateMutex();
    }
    if (xSemaphoreTake(s_status_mux, pdMS_TO_TICKS(50)) == pdTRUE) {
        *out_status = s_status;
        xSemaphoreGive(s_status_mux);
    }
}

void c6_flasher_reset_state(void) {
    if (!s_status_mux) {
        s_status_mux = xSemaphoreCreateMutex();
    }
    if (xSemaphoreTake(s_status_mux, pdMS_TO_TICKS(50)) == pdTRUE) {
        if (s_status.state != C6_FLASH_STATE_RUNNING) {
            s_status.state = C6_FLASH_STATE_IDLE;
            s_status.progress_pct = 0;
            s_status.bytes_written = 0;
            s_status.total_bytes = 0;
            strncpy(s_status.status_msg, "READY", sizeof(s_status.status_msg) - 1);
        }
        xSemaphoreGive(s_status_mux);
    }
}
