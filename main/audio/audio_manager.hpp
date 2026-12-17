#pragma once

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_err.h"
#include <stdint.h>
#include <stdbool.h>

class AudioManager {
public:
    static esp_err_t init(i2c_master_bus_handle_t i2c_bus, SemaphoreHandle_t i2c_mutex);
    static void      start_intro_wav(float volume_pct = 20.0f);
    static void      play_wav_file(const char *path, float volume_pct);
    static void      play_tone(float freq_hz, uint32_t duration_ms, uint8_t volume_pct = 70);
    static void      play_silence(uint32_t duration_ms);
    static void      toggle_melody(uint8_t volume_pct = 10);
    static bool      is_melody_playing(void);
    static void      stop(void);
    static bool      is_playing(void);
    static void      set_pa_enabled(bool enabled);
};
