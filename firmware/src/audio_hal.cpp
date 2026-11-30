#include "audio_hal.h"
#include "config.h"
#include <driver/i2s.h>

#pragma pack(push, 1)
struct WavHeader {
    char     riff[4];        // "RIFF"
    uint32_t overall_size;   // 36 + data_size
    char     wave[4];        // "WAVE"
    char     fmt_chunk[4];   // "fmt "
    uint32_t fmt_length;     // 16
    uint16_t format_type;    // 1 (PCM)
    uint16_t channels;       // 1
    uint32_t sample_rate;    // 16000
    uint32_t byte_rate;      // sample_rate * channels * 2
    uint16_t block_align;    // channels * 2
    uint16_t bits_per_sample;// 16
    char     data_header[4]; // "data"
    uint32_t data_size;      // payload size
};
#pragma pack(pop)

static void write_wav_header(uint8_t* buffer, uint32_t pcmDataSize) {
    WavHeader hdr;
    memcpy(hdr.riff, "RIFF", 4);
    hdr.overall_size    = 36 + pcmDataSize;
    memcpy(hdr.wave, "WAVE", 4);
    memcpy(hdr.fmt_chunk, "fmt ", 4);
    hdr.fmt_length      = 16;
    hdr.format_type     = 1;
    hdr.channels        = AUDIO_CHANNELS;
    hdr.sample_rate     = AUDIO_SAMPLE_RATE;
    hdr.bits_per_sample = AUDIO_BITS;
    hdr.byte_rate       = AUDIO_SAMPLE_RATE * AUDIO_CHANNELS * (AUDIO_BITS / 8);
    hdr.block_align     = AUDIO_CHANNELS * (AUDIO_BITS / 8);
    memcpy(hdr.data_header, "data", 4);
    hdr.data_size       = pcmDataSize;
    memcpy(buffer, &hdr, sizeof(WavHeader));
}

bool audio_init() {
    // 1. Initialize I2S0 for INMP441 Microphone Input
    i2s_config_t mic_cfg = {
        .mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX),
        .sample_rate = AUDIO_SAMPLE_RATE,
        .bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT,
        .channel_format = I2S_CHANNEL_FMT_ONLY_LEFT,
        .communication_format = I2S_COMM_FORMAT_STAND_I2S,
        .intr_alloc_flags = ESP_INTR_FLAG_LEVEL1,
        .dma_buf_count = 8,
        .dma_buf_len = 512,
        .use_apll = false,
        .tx_desc_auto_clear = false,
        .fixed_mclk = 0
    };
    i2s_pin_config_t mic_pins = {
        .bck_io_num = I2S_MIC_BCLK,
        .ws_io_num = I2S_MIC_WS,
        .data_out_num = I2S_PIN_NO_CHANGE,
        .data_in_num = I2S_MIC_DOUT
    };

    if (i2s_driver_install(I2S_MIC_PORT, &mic_cfg, 0, NULL) != ESP_OK ||
        i2s_set_pin(I2S_MIC_PORT, &mic_pins) != ESP_OK) {
        Serial.println("[Audio] Failed to initialize I2S Microphone!");
        return false;
    }

    // 2. Initialize I2S1 for MAX98357A Speaker Amplifier Output
    i2s_config_t spk_cfg = {
        .mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX),
        .sample_rate = AUDIO_SAMPLE_RATE,
        .bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT,
        .channel_format = I2S_CHANNEL_FMT_ONLY_LEFT,
        .communication_format = I2S_COMM_FORMAT_STAND_I2S,
        .intr_alloc_flags = ESP_INTR_FLAG_LEVEL1,
        .dma_buf_count = 8,
        .dma_buf_len = 512,
        .use_apll = false,
        .tx_desc_auto_clear = true,
        .fixed_mclk = 0
    };
    i2s_pin_config_t spk_pins = {
        .bck_io_num = I2S_SPK_BCLK,
        .ws_io_num = I2S_SPK_LRC,
        .data_out_num = I2S_SPK_DIN,
        .data_in_num = I2S_PIN_NO_CHANGE
    };

    if (i2s_driver_install(I2S_SPK_PORT, &spk_cfg, 0, NULL) != ESP_OK ||
        i2s_set_pin(I2S_SPK_PORT, &spk_pins) != ESP_OK) {
        Serial.println("[Audio] Failed to initialize I2S Speaker!");
        return false;
    }

    Serial.println("[Audio] I2S Microphone & Speaker initialized (16kHz, 16-bit Mono).");
    return true;
}

uint8_t* audio_record_wav_while_pressed(int buttonPin, size_t* outWavLen) {
    *outWavLen = 0;
    const size_t maxPcmBytes = AUDIO_SAMPLE_RATE * (AUDIO_BITS / 8) * AUDIO_CHANNELS * MAX_RECORD_SECONDS;
    const size_t totalAlloc  = sizeof(WavHeader) + maxPcmBytes;

    uint8_t* wavBuf = (uint8_t*)(psramFound() ? ps_malloc(totalAlloc) : malloc(totalAlloc));
    if (!wavBuf) {
        Serial.println("[Audio] Failed to allocate WAV recording buffer!");
        return nullptr;
    }

    uint8_t* pcmPtr = wavBuf + sizeof(WavHeader);
    size_t recordedBytes = 0;
    const size_t chunkBytes = 1024;

    i2s_zero_dma_buffer(I2S_MIC_PORT);
    Serial.println("[Audio] Recording voice query... (keep holding button)");

    uint32_t startMs = millis();
    while (digitalRead(buttonPin) == LOW && (recordedBytes + chunkBytes) <= maxPcmBytes) {
        size_t bytesRead = 0;
        esp_err_t err = i2s_read(I2S_MIC_PORT, pcmPtr + recordedBytes, chunkBytes, &bytesRead, pdMS_TO_TICKS(100));
        if (err == ESP_OK && bytesRead > 0) {
            // Optional digital gain boost (x2) for INMP441
            int16_t* samples = (int16_t*)(pcmPtr + recordedBytes);
            size_t count = bytesRead / sizeof(int16_t);
            for (size_t i = 0; i < count; ++i) {
                int32_t amplified = (int32_t)samples[i] * 2;
                if (amplified > 32767) amplified = 32767;
                if (amplified < -32768) amplified = -32768;
                samples[i] = (int16_t)amplified;
            }
            recordedBytes += bytesRead;
        }
    }

    uint32_t elapsedMs = millis() - startMs;
    Serial.printf("[Audio] Finished recording: %u bytes (%u ms)\n", (unsigned)recordedBytes, (unsigned)elapsedMs);

    if (recordedBytes < 3200) { // Less than 0.1s
        Serial.println("[Audio] Recording too short, ignoring.");
        free(wavBuf);
        return nullptr;
    }

    write_wav_header(wavBuf, (uint32_t)recordedBytes);
    *outWavLen = sizeof(WavHeader) + recordedBytes;
    return wavBuf;
}

void audio_play_pcm_chunk(const uint8_t* pcmData, size_t len) {
    if (!pcmData || len == 0) return;
    size_t bytesWritten = 0;
    i2s_write(I2S_SPK_PORT, pcmData, len, &bytesWritten, portMAX_DELAY);
}

void audio_speaker_silence() {
    i2s_zero_dma_buffer(I2S_SPK_PORT);
}
