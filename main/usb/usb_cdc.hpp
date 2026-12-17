#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

class UsbCdc {
public:
    static esp_err_t init(void);
    static bool      is_connected(void);
    static size_t    write(const uint8_t *buffer, size_t len);
    static int       printf(const char *fmt, ...);
    static size_t    read(uint8_t *buffer, size_t max_len);
};

#ifdef __cplusplus
}
#endif
