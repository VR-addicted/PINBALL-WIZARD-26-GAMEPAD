#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CONFIG_BACKUP_JSON_PATH "/littlefs/backup_config.json"

esp_err_t   config_backup_save_json(const char *filepath = CONFIG_BACKUP_JSON_PATH);
esp_err_t   config_backup_restore_json(const char *filepath = CONFIG_BACKUP_JSON_PATH);
const char* config_backup_get_last_status(void);
void        config_backup_clear_last_status(void);

#ifdef __cplusplus
}
#endif
