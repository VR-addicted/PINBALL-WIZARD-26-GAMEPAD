#include "audio_manager.hpp"
#include "esp_log.h"
#include <cmath>
#include <cstring>
#include <algorithm>

static const char *TAG = "AUDIO_MGR";

#define AUDIO_PA_GPIO GPIO_NUM_11
#define I2S_DO_GPIO   GPIO_NUM_9
#define I2S_WS_GPIO   GPIO_NUM_10
#define I2S_BCLK_GPIO GPIO_NUM_12
#define I2S_MCLK_GPIO GPIO_NUM_13

static i2s_chan_handle_t       s_i2s_tx_handle = nullptr;
static i2c_master_dev_handle_t s_es8311_dev = nullptr;
static uint8_t                 s_es8311_addr = 0x19;
static volatile bool           s_is_playing = false;
static TaskHandle_t            s_audio_task_handle = nullptr;

struct WavHeader {
    char     riff_tag[4];      // "RIFF"
    uint32_t riff_size;
    char     wave_tag[4];      // "WAVE"
    char     fmt_tag[4];       // "fmt "
    uint32_t fmt_size;
    uint16_t audio_format;     // 1 = PCM
    uint16_t num_channels;     // 1 = Mono, 2 = Stereo
    uint32_t sample_rate;      // e.g. 16000
    uint32_t byte_rate;
    uint16_t block_align;
    uint16_t bits_per_sample;  // 16
};

esp_err_t AudioManager::init(i2c_master_bus_handle_t i2c_bus, SemaphoreHandle_t i2c_mutex) {
    ESP_LOGI(TAG, "Initializing Audio Subsystem (NS4150 PA GPIO 11 + ES8311 I2S)...");

    // 1. Enable NS4150 Power Amplifier via GPIO 11 (Active-HIGH)
    gpio_config_t pa_cfg = {};
    pa_cfg.pin_bit_mask = (1ULL << AUDIO_PA_GPIO);
    pa_cfg.mode = GPIO_MODE_OUTPUT;
    pa_cfg.pull_up_en = GPIO_PULLUP_DISABLE;
    pa_cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
    pa_cfg.intr_type = GPIO_INTR_DISABLE;
    gpio_config(&pa_cfg);
    gpio_set_level(AUDIO_PA_GPIO, 1);
    ESP_LOGI(TAG, "NS4150 PA activated on GPIO %d.", (int)AUDIO_PA_GPIO);

    // 2. Initialize I2S Master Channel (16 kHz, 16-bit Stereo Philips)
    if (!s_i2s_tx_handle) {
        i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
        chan_cfg.dma_desc_num = 8;
        chan_cfg.dma_frame_num = 512;
        chan_cfg.auto_clear = true;
        if (i2s_new_channel(&chan_cfg, &s_i2s_tx_handle, NULL) == ESP_OK) {
            i2s_std_config_t std_cfg = {
                .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(16000),
                .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
                .gpio_cfg = {
                    .mclk = I2S_MCLK_GPIO,
                    .bclk = I2S_BCLK_GPIO,
                    .ws   = I2S_WS_GPIO,
                    .dout = I2S_DO_GPIO,
                    .din  = GPIO_NUM_NC,
                    .invert_flags = {
                        .mclk_inv = false,
                        .bclk_inv = false,
                        .ws_inv   = false,
                    },
                },
            };
            std_cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
            i2s_channel_init_std_mode(s_i2s_tx_handle, &std_cfg);
            i2s_channel_enable(s_i2s_tx_handle);
            ESP_LOGI(TAG, "I2S0 Master initialized (MCLK:13, BCLK:12, WS:10, DOUT:9).");
        }
    }

    // 3. Allow MCLK clock to stabilize before I2C codec configuration
    vTaskDelay(pdMS_TO_TICKS(30));

    // 4. Configure ES8311 Codec over I2C
    if (i2c_bus) {
        if (i2c_mutex) xSemaphoreTake(i2c_mutex, portMAX_DELAY);

        uint8_t codec_addr = s_es8311_addr;
        if (i2c_master_probe(i2c_bus, 0x19, 50) == ESP_OK) {
            codec_addr = 0x19;
            ESP_LOGI(TAG, "ES8311 Codec verified at I2C address 0x19.");
        } else if (i2c_master_probe(i2c_bus, 0x18, 50) == ESP_OK) {
            codec_addr = 0x18;
            ESP_LOGI(TAG, "ES8311 Codec verified at I2C address 0x18.");
        } else {
            ESP_LOGW(TAG, "ES8311 Codec probe without ACK at 0x19/0x18; using default 0x19.");
        }

        s_es8311_addr = codec_addr;
        if (!s_es8311_dev) {
            i2c_device_config_t dev_cfg = {};
            dev_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
            dev_cfg.device_address = s_es8311_addr;
            dev_cfg.scl_speed_hz = 400000;
            i2c_master_bus_add_device(i2c_bus, &dev_cfg, &s_es8311_dev);
        }

        if (s_es8311_dev) {
            struct RegCmd { uint8_t reg; uint8_t val; };
            const RegCmd init_cmds[] = {
                {0x00, 0x1F}, // Reset digital core
                {0x00, 0x00}, // Normal operation
                {0x00, 0x80}, // CSM_ON: Start chip state machine
                {0x01, 0x3F}, // Clock manager: MCLK from pin, enable clocks
                {0x02, 0x00}, // Pre-divider = 1, Pre-mult = 1
                {0x03, 0x10}, // ADC OSR = 32, single speed
                {0x04, 0x10}, // DAC OSR = 32
                {0x05, 0x00}, // Divider = 1
                {0x06, 0x03}, // BCLK divider = 4
                {0x07, 0x00}, // LRCK divider high
                {0x08, 0xFF}, // LRCK divider low = 255
                {0x09, 0x0C}, // SDP In: Standard Philips I2S, 16-bit
                {0x0A, 0x0C}, // SDP Out: Standard Philips I2S, 16-bit
                {0x0B, 0x00}, // Slave mode
                {0x0C, 0x00}, // Normal mode
                {0x0D, 0x01}, // Power up sequence
                {0x0E, 0x02}, // VREF setup
                {0x12, 0x00}, // Power up DAC & output stage
                {0x13, 0x10}, // Analog bias
                {0x14, 0x1A}, // Analog system power & PGA
                {0x1C, 0x6A}, // ADC filter
                {0x31, 0x00}, // DAC unmute
                {0x32, 0xDF}, // DAC volume (~90%)
                {0x37, 0x08}, // DAC output power on
            };

            int errs = 0;
            for (const auto &c : init_cmds) {
                uint8_t buf[2] = { c.reg, c.val };
                if (i2c_master_transmit(s_es8311_dev, buf, 2, 20) != ESP_OK) {
                    errs++;
                }
                if (c.reg == 0x00 && c.val == 0x1F) {
                    vTaskDelay(pdMS_TO_TICKS(20));
                }
            }
            if (errs == 0) {
                ESP_LOGI(TAG, "ES8311 Codec successfully configured on I2C 0x%02X.", s_es8311_addr);
            } else {
                ESP_LOGW(TAG, "ES8311 initialized with %d I2C errors.", errs);
            }
        }

        if (i2c_mutex) xSemaphoreGive(i2c_mutex);
    }
    return ESP_OK;
}

void AudioManager::set_pa_enabled(bool enabled) {
    gpio_set_level(AUDIO_PA_GPIO, enabled ? 1 : 0);
}

bool AudioManager::is_playing(void) {
    return s_is_playing;
}

void AudioManager::stop(void) {
    s_is_playing = false;
}

void AudioManager::play_silence(uint32_t duration_ms) {
    if (!s_i2s_tx_handle) return;
    uint32_t total_samples = (16000 * duration_ms) / 1000;
    int16_t zero_buf[128 * 2] = {0};
    uint32_t generated = 0;

    while (generated < total_samples) {
        uint32_t chunk = std::min<uint32_t>(128, total_samples - generated);
        size_t written = 0;
        i2s_channel_write(s_i2s_tx_handle, zero_buf, chunk * sizeof(int16_t) * 2, &written, portMAX_DELAY);
        generated += chunk;
    }
}

void AudioManager::play_wav_file(const char *path, float volume_pct) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        ESP_LOGW(TAG, "WAV file '%s' not found.", path);
        return;
    }

    WavHeader hdr = {};
    if (fread(&hdr, 1, sizeof(hdr), f) != sizeof(hdr)) {
        ESP_LOGE(TAG, "WAV header too short: '%s'", path);
        fclose(f);
        return;
    }

    if (memcmp(hdr.riff_tag, "RIFF", 4) != 0 || memcmp(hdr.wave_tag, "WAVE", 4) != 0) {
        ESP_LOGE(TAG, "Invalid WAV format in '%s'", path);
        fclose(f);
        return;
    }

    // Locate data chunk
    char chunk_id[4];
    uint32_t chunk_size = 0;
    if (hdr.fmt_size > 16) {
        fseek(f, hdr.fmt_size - 16, SEEK_CUR);
    }

    bool data_found = false;
    while (fread(chunk_id, 1, 4, f) == 4 && fread(&chunk_size, 1, 4, f) == 4) {
        if (memcmp(chunk_id, "data", 4) == 0) {
            data_found = true;
            break;
        }
        fseek(f, chunk_size, SEEK_CUR);
    }

    if (!data_found) {
        ESP_LOGE(TAG, "No 'data' chunk found in WAV: '%s'", path);
        fclose(f);
        return;
    }

    ESP_LOGI(TAG, "WAV Start: '%s' (%lu Hz, %d-ch, %d-bit, %lu Bytes Data, Vol: %.0f%%)",
             path, (unsigned long)hdr.sample_rate, (int)hdr.num_channels, (int)hdr.bits_per_sample,
             (unsigned long)chunk_size, volume_pct);

    float norm_vol = volume_pct / 100.0f;
    float gain = powf(norm_vol, 2.2f);

    s_is_playing = true;

    // Pre-buffer entire WAV into PSRAM (intro.wav is ~470KB) to completely eliminate Flash I/O contention!
    uint8_t *psram_wav = nullptr;
    if (chunk_size > 0 && chunk_size <= 2 * 1024 * 1024) {
        psram_wav = (uint8_t *)heap_caps_malloc(chunk_size, MALLOC_CAP_SPIRAM);
        if (psram_wav) {
            size_t rb = fread(psram_wav, 1, chunk_size, f);
            fclose(f);
            f = nullptr;
            (void)rb;
        }
    }

    constexpr size_t CHUNK_SAMPLES = 512;
    int16_t *in_buf = (int16_t *)heap_caps_malloc(CHUNK_SAMPLES * 2 * sizeof(int16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    int16_t *out_buf = (int16_t *)heap_caps_malloc(CHUNK_SAMPLES * 2 * sizeof(int16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!in_buf || !out_buf) {
        ESP_LOGE(TAG, "Failed to allocate audio conversion buffers!");
        if (in_buf) free(in_buf);
        if (out_buf) free(out_buf);
        if (psram_wav) free(psram_wav);
        if (f) fclose(f);
        s_is_playing = false;
        return;
    }

    uint32_t total_samples_played = 0;
    constexpr uint32_t FADE_SAMPLES = 160; // 10ms anti-pop fade-in
    size_t psram_byte_offset = 0;

    while (s_is_playing) {
        size_t samples_to_read = CHUNK_SAMPLES * (hdr.num_channels == 2 ? 2 : 1);
        size_t read_samples = 0;

        if (psram_wav) {
            size_t bytes_left = (chunk_size > psram_byte_offset) ? (chunk_size - psram_byte_offset) : 0;
            size_t bytes_to_copy = std::min(samples_to_read * sizeof(int16_t), bytes_left);
            if (bytes_to_copy == 0) break;
            memcpy(in_buf, psram_wav + psram_byte_offset, bytes_to_copy);
            psram_byte_offset += bytes_to_copy;
            read_samples = bytes_to_copy / sizeof(int16_t);
        } else {
            if (!f) break;
            read_samples = fread(in_buf, sizeof(int16_t), samples_to_read, f);
            if (read_samples == 0) break;
        }

        size_t frames = read_samples / (hdr.num_channels == 2 ? 2 : 1);
        for (size_t i = 0; i < frames; i++) {
            float env = 1.0f;
            if (total_samples_played < FADE_SAMPLES) {
                env = (float)total_samples_played / (float)FADE_SAMPLES;
            }
            total_samples_played++;

            int16_t s_left, s_right;
            if (hdr.num_channels == 1) {
                float sample_val = (float)in_buf[i] * gain * env;
                int16_t smp = (int16_t)std::clamp(sample_val, -32768.0f, 32767.0f);
                s_left = smp;
                s_right = smp;
            } else {
                float sl = (float)in_buf[i * 2]     * gain * env;
                float sr = (float)in_buf[i * 2 + 1] * gain * env;
                s_left  = (int16_t)std::clamp(sl, -32768.0f, 32767.0f);
                s_right = (int16_t)std::clamp(sr, -32768.0f, 32767.0f);
            }
            out_buf[i * 2]     = s_left;
            out_buf[i * 2 + 1] = s_right;
        }

        size_t written = 0;
        i2s_channel_write(s_i2s_tx_handle, out_buf, frames * sizeof(int16_t) * 2, &written, portMAX_DELAY);
    }

    if (in_buf) free(in_buf);
    if (out_buf) free(out_buf);

    if (psram_wav) {
        free(psram_wav);
    }
    if (f) {
        fclose(f);
    }
    play_silence(50);
    s_is_playing = false;
    ESP_LOGI(TAG, "WAV playback ended: '%s'", path);
}

void AudioManager::play_tone(float freq_hz, uint32_t duration_ms, uint8_t volume_pct) {
    if (!s_i2s_tx_handle) return;
    uint32_t total_samples = (16000 * duration_ms) / 1000;
    if (total_samples == 0) return;

    int16_t buf[128 * 2];
    uint32_t generated = 0;
    float phase = 0.0f;
    float phase_step = (2.0f * (float)M_PI * freq_hz) / 16000.0f;

    float norm_vol = (float)volume_pct / 100.0f;
    float log_gain = powf(norm_vol, 2.2f);
    int32_t peak_vol = (int32_t)(24000.0f * log_gain);
    if (peak_vol < 15) peak_vol = 15;

    uint32_t ramp_samples = std::min<uint32_t>(80, total_samples / 4);

    while (generated < total_samples) {
        uint32_t chunk = std::min<uint32_t>(128, total_samples - generated);
        for (uint32_t i = 0; i < chunk; i++) {
            uint32_t sample_idx = generated + i;
            float envelope = 1.0f;

            if (sample_idx < ramp_samples) {
                envelope = (float)sample_idx / (float)ramp_samples;
            } else if (sample_idx >= (total_samples - ramp_samples)) {
                envelope = (float)(total_samples - 1 - sample_idx) / (float)ramp_samples;
            }

            int16_t val = (freq_hz > 20.0f) ? (int16_t)(sinf(phase) * ((float)peak_vol * envelope)) : 0;
            buf[i * 2]     = val;
            buf[i * 2 + 1] = val;
            phase += phase_step;
            if (phase >= 2.0f * (float)M_PI) phase -= 2.0f * (float)M_PI;
        }
        size_t written = 0;
        i2s_channel_write(s_i2s_tx_handle, buf, chunk * sizeof(int16_t) * 2, &written, portMAX_DELAY);
        generated += chunk;
    }
}

static void intro_wav_task(void *arg) {
    float vol = *(float *)arg;
    free(arg);
    AudioManager::play_wav_file("/littlefs/wav/intro.wav", vol);
    vTaskDelete(NULL);
}

void AudioManager::start_intro_wav(float volume_pct) {
    float *p_vol = (float *)malloc(sizeof(float));
    if (p_vol) {
        *p_vol = volume_pct;
        xTaskCreatePinnedToCore(intro_wav_task, "intro_wav", 8192, p_vol, 12, &s_audio_task_handle, 1);
    }
}

struct ToneNote { float freq; uint16_t dur; };
static const ToneNote ODE_JOY[] = {
  { 329.63f, 260 }, { 329.63f, 260 }, { 349.23f, 260 }, { 392.00f, 260 },
  { 392.00f, 260 }, { 349.23f, 260 }, { 329.63f, 260 }, { 293.66f, 260 },
  { 261.63f, 260 }, { 261.63f, 260 }, { 293.66f, 260 }, { 329.63f, 260 },
  { 329.63f, 380 }, { 293.66f, 140 }, { 293.66f, 500 },
  { 0.0f,    100 },
  { 329.63f, 260 }, { 329.63f, 260 }, { 349.23f, 260 }, { 392.00f, 260 },
  { 392.00f, 260 }, { 349.23f, 260 }, { 329.63f, 260 }, { 293.66f, 260 },
  { 261.63f, 260 }, { 261.63f, 260 }, { 293.66f, 260 }, { 329.63f, 260 },
  { 293.66f, 380 }, { 261.63f, 140 }, { 261.63f, 500 }
};

static volatile bool s_melody_playing = false;
static TaskHandle_t  s_melody_task_handle = nullptr;

static void audio_melody_task(void *arg) {
    uint8_t vol = (uint8_t)(uintptr_t)arg;
    ESP_LOGI(TAG, "Audio Task: Playing Ode to Joy melody (Vol: %d%%)...", (int)vol);
    size_t count = sizeof(ODE_JOY) / sizeof(ODE_JOY[0]);

    AudioManager::play_silence(80);

    for (size_t i = 0; i < count && s_melody_playing; i++) {
        AudioManager::play_tone(ODE_JOY[i].freq, ODE_JOY[i].dur, vol);
        AudioManager::play_silence(20);
    }

    AudioManager::play_silence(40);
    s_melody_playing = false;
    s_melody_task_handle = nullptr;
    ESP_LOGI(TAG, "Audio melody ended.");
    vTaskDelete(NULL);
}

void AudioManager::toggle_melody(uint8_t volume_pct) {
    if (s_melody_playing) {
        s_melody_playing = false;
    } else {
        s_melody_playing = true;
        xTaskCreatePinnedToCore(audio_melody_task, "melody_task", 4096, (void *)(uintptr_t)volume_pct, 4, &s_melody_task_handle, 0);
    }
}

bool AudioManager::is_melody_playing(void) {
    return s_melody_playing;
}

