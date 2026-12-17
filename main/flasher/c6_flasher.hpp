#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// HARDWARE PIN DEFINITIONS (Guition JC4880P443C JP1 Header)
// ============================================================================
// P4 TX (UART1 TX)  : GPIO 30 -> C6_U0RXD
// P4 RX (UART1 RX)  : GPIO 31 -> C6_U0TXD
// P4 BOOT CONTROL   : GPIO 33 -> C6_IO9   [Active-LOW Bootloader Entry]
// P4 RESET CONTROL  : GPIO 28 -> C6_CHIP_PU [Active-LOW Reset]
//
// NOTE: LED Strip WS2812 is on GPIO 29
// ============================================================================
#define C6_FLASHER_UART_NUM         1
#define C6_FLASHER_PIN_TX           30
#define C6_FLASHER_PIN_RX           31
#define C6_FLASHER_PIN_BOOT         33
#define C6_FLASHER_PIN_RESET        28

#define C6_FLASHER_FW_PATH          "/littlefs/firmware/network_adapter_esp32c6_V2.12.9.bin"

typedef enum {
    C6_FLASH_STATE_IDLE = 0,
    C6_FLASH_STATE_RUNNING,
    C6_FLASH_STATE_SUCCESS,
    C6_FLASH_STATE_FAILED
} c6_flash_state_t;

typedef struct {
    c6_flash_state_t state;
    int              progress_pct;     // 0..100
    uint32_t         bytes_written;
    uint32_t         total_bytes;
    char             status_msg[64];
    uint32_t         target_offset;
    int64_t          elapsed_ms;
} c6_flasher_status_t;

/**
 * @brief Start asynchronous flashing of the ESP32-C6 from LittleFS firmware binary.
 * @return ESP_OK if started, ESP_ERR_INVALID_STATE if already running.
 */
esp_err_t c6_flasher_start(void);

/**
 * @brief Check if flashing operation is actively running in background.
 */
bool c6_flasher_is_busy(void);

/**
 * @brief Retrieve snapshot of current flashing status and progress.
 */
void c6_flasher_get_status(c6_flasher_status_t *out_status);

/**
 * @brief Reset flasher state back to IDLE (e.g. to dismiss result banner).
 */
void c6_flasher_reset_state(void);

#ifdef __cplusplus
}
#endif
