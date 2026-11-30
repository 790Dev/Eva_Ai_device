#pragma once

// ============================================================================
// 1. Wi-Fi & FastAPI Backend Server Settings
// ============================================================================
#define WIFI_SSID "YOUR_WIFI_SSID"
#define WIFI_PASSWORD "YOUR_WIFI_PASSWORD"

// Point to the IP address of the Laptop running `python backend/main.py`
#define BACKEND_HOST "192.168.1.100"
#define BACKEND_PORT 8000
#define BACKEND_PATH "/api/query"

// ============================================================================
// 2. Audio Recording & Playback Parameters
// ============================================================================
#define AUDIO_SAMPLE_RATE 16000
#define AUDIO_BITS 16
#define AUDIO_CHANNELS 1
#define MAX_RECORD_SECONDS                                                     \
  6 // Max push-to-talk duration per query (stored in PSRAM)

// ============================================================================
// 3. Hardware Pin Map (Matched to Your Exact ESP32-S3 Wiring Table)
// ============================================================================
// I2C OLED Display (SSD1306 128x64)
#define OLED_SDA_PIN 8
#define OLED_SCL_PIN 9
#define OLED_WIDTH 128
#define OLED_HEIGHT 64
#define OLED_I2C_ADDR 0x3C

// I2S0 Microphone (INMP441: VDD -> 3.3V, GND & L/R -> GND)
#define I2S_MIC_PORT I2S_NUM_0
#define I2S_MIC_BCLK 4 // INMP441 SCK  -> GPIO 4
#define I2S_MIC_WS 5   // INMP441 WS   -> GPIO 5
#define I2S_MIC_DOUT 6 // INMP441 SD   -> GPIO 6

// I2S1 Speaker Amplifier (MAX98357A: VIN -> 5V, GND -> GND)
#define I2S_SPK_PORT I2S_NUM_1
#define I2S_SPK_BCLK 12 // MAX98357A BCLK -> GPIO 12
#define I2S_SPK_LRC 13  // MAX98357A LRC  -> GPIO 13
#define I2S_SPK_DIN 14  // MAX98357A DIN  -> GPIO 14

// Push-to-Talk Button & Mode/Trigger Pins (Active LOW with internal pull-up)
#define BTN_VOICE_PIN 1  // Push-Button (SW2): Hold to record query
#define BTN_VISION_PIN 2 // Optional Vision Trigger / Mode Slider input

// Status LED Pin
#define STATUS_LED_PIN 48

// ============================================================================
// 4. Camera Pin Map (OV2640 on ESP32-S3)
// ============================================================================
#if defined(CAMERA_MODEL_AI_THINKER)
#define PWDN_GPIO_NUM 32
#define RESET_GPIO_NUM -1
#define XCLK_GPIO_NUM 0
#define SIOD_GPIO_NUM 26
#define SIOC_GPIO_NUM 27
#define Y9_GPIO_NUM 35
#define Y8_GPIO_NUM 34
#define Y7_GPIO_NUM 39
#define Y6_GPIO_NUM 36
#define Y5_GPIO_NUM 21
#define Y4_GPIO_NUM 19
#define Y3_GPIO_NUM 18
#define Y2_GPIO_NUM 5
#define VSYNC_GPIO_NUM 25
#define HREF_GPIO_NUM 23
#define PCLK_GPIO_NUM 22
#else
  // Non-conflicting ESP32-S3 OV2640 DVP pinout (frees GPIO 4,5,6,8,9,12,13,14
  // for OLED, Mic & Amp)
#define PWDN_GPIO_NUM -1
#define RESET_GPIO_NUM -1
#define XCLK_GPIO_NUM 15
#define SIOD_GPIO_NUM 17
#define SIOC_GPIO_NUM 18
#define Y9_GPIO_NUM 16
#define Y8_GPIO_NUM 38
#define Y7_GPIO_NUM 39
#define Y6_GPIO_NUM 40
#define Y5_GPIO_NUM 41
#define Y4_GPIO_NUM 42
#define Y3_GPIO_NUM 45
#define Y2_GPIO_NUM 46
#define VSYNC_GPIO_NUM 7
#define HREF_GPIO_NUM 10
#define PCLK_GPIO_NUM 11
#endif
