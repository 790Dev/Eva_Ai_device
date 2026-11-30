#pragma once
// ============================================================================
// esp32_cam.h — Camera Pinout & OV2640 Capture Header for ESP32-S3 (EVA)
// ============================================================================
// Standard ESP32-S3-CAM / Freenove ESP32-S3 WROOM CAM Pin Map:
//   - Avoids conflict with your peripherals:
//       * OLED (I2C)        : SDA = GPIO 8,  SCL = GPIO 9
//       * INMP441 Mic (I2S0): SCK = GPIO 4,  WS  = GPIO 5,  SD  = GPIO 6
//       * MAX98357A (I2S1)  : BCLK= GPIO 12, LRC = GPIO 13, DIN = GPIO 14
// ============================================================================

#include <Arduino.h>
#include "esp_camera.h"

// OV2640 Camera Pin Map
#if defined(CAMERA_MODEL_AI_THINKER)
  #define PWDN_GPIO_NUM     32
  #define RESET_GPIO_NUM    -1
  #define XCLK_GPIO_NUM      0
  #define SIOD_GPIO_NUM     26
  #define SIOC_GPIO_NUM     27
  #define Y9_GPIO_NUM       35
  #define Y8_GPIO_NUM       34
  #define Y7_GPIO_NUM       39
  #define Y6_GPIO_NUM       36
  #define Y5_GPIO_NUM       21
  #define Y4_GPIO_NUM       19
  #define Y3_GPIO_NUM       18
  #define Y2_GPIO_NUM        5
  #define VSYNC_GPIO_NUM    25
  #define HREF_GPIO_NUM     23
  #define PCLK_GPIO_NUM     22
#else
  // ESP32-S3 Camera Pinout (Non-conflicting with GPIO 4,5,6,8,9,12,13,14)
  #define PWDN_GPIO_NUM     -1
  #define RESET_GPIO_NUM    -1
  #define XCLK_GPIO_NUM     15
  #define SIOD_GPIO_NUM     17
  #define SIOC_GPIO_NUM     18
  #define Y9_GPIO_NUM       16
  #define Y8_GPIO_NUM       38
  #define Y7_GPIO_NUM       39
  #define Y6_GPIO_NUM       40
  #define Y5_GPIO_NUM       41
  #define Y4_GPIO_NUM       42
  #define Y3_GPIO_NUM       45
  #define Y2_GPIO_NUM       46
  #define VSYNC_GPIO_NUM     7
  #define HREF_GPIO_NUM     10
  #define PCLK_GPIO_NUM     11
#endif

inline bool camera_init() {
    camera_config_t config;
    config.ledc_channel = LEDC_CHANNEL_0;
    config.ledc_timer   = LEDC_TIMER_0;
    config.pin_d0       = Y2_GPIO_NUM;
    config.pin_d1       = Y3_GPIO_NUM;
    config.pin_d2       = Y4_GPIO_NUM;
    config.pin_d3       = Y5_GPIO_NUM;
    config.pin_d4       = Y6_GPIO_NUM;
    config.pin_d5       = Y7_GPIO_NUM;
    config.pin_d6       = Y8_GPIO_NUM;
    config.pin_d7       = Y9_GPIO_NUM;
    config.pin_xclk     = XCLK_GPIO_NUM;
    config.pin_pclk     = PCLK_GPIO_NUM;
    config.pin_vsync    = VSYNC_GPIO_NUM;
    config.pin_href     = HREF_GPIO_NUM;
    config.pin_sccb_sda = SIOD_GPIO_NUM;
    config.pin_sccb_scl = SIOC_GPIO_NUM;
    config.pin_pwdn     = PWDN_GPIO_NUM;
    config.pin_reset    = RESET_GPIO_NUM;
    config.xclk_freq_hz = 20000000;
    config.pixel_format = PIXFORMAT_JPEG;
    config.grab_mode    = CAMERA_GRAB_LATEST;

    if (psramFound()) {
        config.frame_size   = FRAMESIZE_SXGA; // 1280x1024 for sharp OCR
        config.jpeg_quality = 10;
        config.fb_count     = 2;
        config.fb_location  = CAMERA_FB_IN_PSRAM;
    } else {
        config.frame_size   = FRAMESIZE_VGA;  // 640x480 fallback
        config.jpeg_quality = 12;
        config.fb_count     = 1;
        config.fb_location  = CAMERA_FB_IN_DRAM;
    }

    esp_err_t err = esp_camera_init(&config);
    if (err != ESP_OK) {
        Serial.printf("[Camera] Init skipped/failed (0x%x) - Voice-Only mode still active.\n", err);
        return false;
    }

    sensor_t* s = esp_camera_sensor_get();
    if (s != nullptr) {
        s->set_brightness(s, 1);
        s->set_contrast(s, 1);
        s->set_sharpness(s, 2);
    }

    Serial.println("[Camera] OV2640 initialized successfully.");
    return true;
}

inline camera_fb_t* camera_capture_jpeg() {
    camera_fb_t* fb = esp_camera_fb_get();
    if (fb) esp_camera_fb_return(fb);
    fb = esp_camera_fb_get();
    if (!fb) {
        Serial.println("[Camera] Failed to capture frame buffer!");
        return nullptr;
    }
    Serial.printf("[Camera] Captured JPEG: %u bytes (%ux%u)\n", fb->len, fb->width, fb->height);
    return fb;
}

inline void camera_release_fb(camera_fb_t* fb) {
    if (fb) esp_camera_fb_return(fb);
}
