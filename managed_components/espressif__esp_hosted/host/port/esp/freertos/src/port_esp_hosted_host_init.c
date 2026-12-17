/*
 * SPDX-FileCopyrightText: 2024-2025 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "esp_log.h"
#include "esp_hosted.h"

#include "port_esp_hosted_host_log.h"

#include "esp_private/startup_internal.h"

DEFINE_LOG_TAG(host_init);

// Auto-constructor disabled: PBWZ-2026 initializes ESP-Hosted asynchronously in c6_ble_bringup_task
void esp_hosted_host_auto_init(void)
{
	ESP_LOGD(TAG, "ESP Hosted auto-init suppressed for async startup");
}

void esp_hosted_host_auto_deinit(void)
{
	// no-op
}
