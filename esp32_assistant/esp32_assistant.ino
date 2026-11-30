// ============================================================================
// EVA — ESP32-S3 Multimodal Voice & Vision Assistant (Single-File .ino Sketch)
// ============================================================================
// Required Arduino IDE Settings:
//   - Board: "ESP32S3 Dev Module"
//   - PSRAM: "OPI PSRAM" (or "QSPI PSRAM" depending on your ESP32-S3 module)
//   - Required Libraries (Install via Arduino Library Manager):
//       1. "U8g2" (by oliver) -> Supports ALL SSD1306 & SH1106 0.96"/1.3"
//       OLEDs!
//
// Hardware Pin Connections (ESP32-S3):
//   - OLED (I2C)         : SDA  -> GPIO 8,  SCL -> GPIO 9,  VCC -> 3.3V, GND ->
//   GND
//   - INMP441 Mic (I2S0) : SCK  -> GPIO 4,  WS  -> GPIO 5,  SD  -> GPIO 6,  VDD
//   -> 3.3V, L/R -> GND
//   - MAX98357A Amp(I2S1): BCLK -> GPIO 12, LRC -> GPIO 13, DIN -> GPIO 14, VIN
//   -> 5V,   GND -> GND
//   - Push-Button (Voice): GPIO 1 -> Button -> GND (Hold to record Voice query)
//   - Push-Button (Cam)  : GPIO 2 -> Button -> GND (Hold to snap Camera +
//   record Voice query)
// ============================================================================

#include "esp_camera.h"
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <Arduino.h>
#include <U8g2lib.h>
#include <WiFi.h>
#include <driver/i2s.h>

// ============================================================================
// 1. Wi-Fi & FastAPI Backend Server Settings (EDIT THESE 3 LINES!)
// ============================================================================
#define WIFI_SSID "nothing"
#define WIFI_PASSWORD "nothing12"
#define BACKEND_HOST                                                           \
  "10.73.87.217" // Your Laptop's IPv4 address (from `ipconfig`)
#define BACKEND_PORT 8000
#define BACKEND_PATH "/api/query"

// ============================================================================
// 2. Audio Parameters (16 kHz, 16-bit, Mono)
// ============================================================================
#define AUDIO_SAMPLE_RATE 16000
#define AUDIO_BITS 16
#define AUDIO_CHANNELS 1
#define MAX_RECORD_SECONDS 6

// ============================================================================
// 3. Exact ESP32-S3 GPIO Pin Definitions
// ============================================================================
// OLED Display (I2C: SDA = GPIO 8, SCL = GPIO 9)
#define OLED_SDA_PIN 8
#define OLED_SCL_PIN 9

// INMP441 Microphone (I2S_NUM_0)
#define I2S_MIC_PORT I2S_NUM_0
#define I2S_MIC_BCLK 4 // SCK
#define I2S_MIC_WS 5   // WS
#define I2S_MIC_DOUT 6 // SD

// MAX98357A Speaker Amplifier (I2S_NUM_1)
#define I2S_SPK_PORT I2S_NUM_1
#define I2S_SPK_BCLK 12 // BCLK
#define I2S_SPK_LRC 13  // LRC
#define I2S_SPK_DIN 14  // DIN

// Trigger Buttons & Status LED
#define BTN_VOICE_PIN 1  // Hold for Voice-Only Query
#define BTN_VISION_PIN 2 // Hold for Camera + Voice + OCR Query
#define STATUS_LED_PIN 48

// OV2640 Camera Pins (Non-conflicting with GPIO 4,5,6,8,9,12,13,14)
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

// ============================================================================
// 4. Universal OLED Driver (Software I2C on SCL=9, SDA=8)
//    Works reliably regardless of Hardware Wire pinmux conflicts and supports
//    both SSD1306 (0.96") and SH1106 (1.3") 128x64 OLED controllers!
// ============================================================================
// Software I2C on clock=GPIO 9, data=GPIO 8
static U8G2_SSD1306_128X64_NONAME_F_SW_I2C
    u8g2_ssd1306(U8G2_R0, /* clock=*/OLED_SCL_PIN, /* data=*/OLED_SDA_PIN,
                 /* reset=*/U8X8_PIN_NONE);
static U8G2_SH1106_128X64_NONAME_F_SW_I2C u8g2_sh1106(U8G2_R0,
                                                      /* clock=*/OLED_SCL_PIN,
                                                      /* data=*/OLED_SDA_PIN,
                                                      /* reset=*/U8X8_PIN_NONE);

static bool g_oledReady = false;
static bool g_cameraReady = false;
static uint8_t g_oledI2cAddr = 0x3C; // Auto-detected in display_init()
static volatile uint8_t g_lastDisconnectReason = 0;

// Idle -> Home screen timer
#define HOME_SCREEN_IDLE_MS 5000
static bool g_onHomeScreen = true;
static uint32_t g_lastScreenActivityMs = 0;
static inline bool wifi_ok() { return WiFi.status() == WL_CONNECTED; }
void wifi_block_until_connected();

#pragma pack(push, 1)
struct WavHeader {
  char riff[4];             // "RIFF"
  uint32_t overall_size;    // 36 + data_size
  char wave[4];             // "WAVE"
  char fmt_chunk[4];        // "fmt "
  uint32_t fmt_length;      // 16
  uint16_t format_type;     // 1 (PCM)
  uint16_t channels;        // 1
  uint32_t sample_rate;     // 16000
  uint32_t byte_rate;       // sample_rate * channels * 2
  uint16_t block_align;     // channels * 2
  uint16_t bits_per_sample; // 16
  char data_header[4];      // "data"
  uint32_t data_size;       // payload size
};
#pragma pack(pop)

// ============================================================================
// 5. OLED Display Functions (SDA = GPIO 8, SCL = GPIO 9)
//    - Auto-scans I2C bus (0x3C / 0x3D)
//    - Drives both SSD1306 and SH1106 controllers so any 4-pin OLED lights up!
//    - Shows "Hello EVA" on boot, "Listening..." on button hold, and AI
//    response!
// ============================================================================
static void oled_draw_Wrapped(U8G2 &disp, const char *header,
                              const String &body, bool bigHeader = false) {
  disp.clearBuffer();

  if (bigHeader) {
    // Large centered "Hello EVA" boot screen
    disp.setFont(u8g2_font_helvB14_tr);
    int w = disp.getStrWidth(header);
    disp.drawStr((128 - w) / 2, 26, header);
    disp.drawHLine(10, 33, 108);

    disp.setFont(u8g2_font_6x12_tr);
    int bw = disp.getStrWidth(body.c_str());
    int bx = (bw < 124) ? (128 - bw) / 2 : 2;
    disp.drawStr(bx, 50, body.c_str());
  } else {
    // Standard header bar + multi-line word-wrapped text (up to 4 lines)
    disp.setFont(u8g2_font_helvB08_tr);
    disp.drawStr(0, 11, header);
    disp.drawHLine(0, 14, 128);

    disp.setFont(u8g2_font_6x12_tr);
    const int maxCharsPerLine = 21;
    int y = 27;
    int len = body.length();
    int idx = 0;
    int lineCount = 0;
    while (idx < len && lineCount < 4) {
      String line = body.substring(idx, min(idx + maxCharsPerLine, len));
      disp.drawStr(0, y, line.c_str());
      idx += maxCharsPerLine;
      y += 12;
      lineCount++;
    }
  }

  disp.sendBuffer();
}

void display_show_boot_hello(const char *subtext = "Booting up...") {
  g_onHomeScreen = true;
  if (!g_oledReady)
    return;
  oled_draw_Wrapped(u8g2_ssd1306, "Hello EVA", String(subtext), true);
  oled_draw_Wrapped(u8g2_sh1106, "Hello EVA", String(subtext), true);
}

void display_show_status(const char *title, const char *subtitle = "") {
  g_onHomeScreen = false;
  g_lastScreenActivityMs = millis();
  if (!g_oledReady)
    return;
  oled_draw_Wrapped(u8g2_ssd1306, title, String(subtitle), false);
  oled_draw_Wrapped(u8g2_sh1106, title, String(subtitle), false);
}

void display_show_conversation(const String &query, const String &reply) {
  g_onHomeScreen = false;
  g_lastScreenActivityMs = millis();
  if (!g_oledReady)
    return;
  String combined = "";
  if (reply.length() > 0) {
    combined = reply;
  } else if (query.length() > 0) {
    combined = "Heard: " + query;
  } else {
    combined = "Speaking response...";
  }
  oled_draw_Wrapped(u8g2_ssd1306, "EVA Response:", combined, false);
  oled_draw_Wrapped(u8g2_sh1106, "EVA Response:", combined, false);
}

bool display_init() {
  // 1. Scan I2C bus on SDA=GPIO8, SCL=GPIO9 to verify wiring & detect
  // address (0x3C or 0x3D)
  Wire.begin(OLED_SDA_PIN, OLED_SCL_PIN, 100000);
  delay(50);
  Serial.println("[OLED] Scanning I2C bus on SDA=GPIO 8, SCL=GPIO 9...");
  uint8_t foundAddr = 0;
  for (uint8_t addr = 1; addr < 127; addr++) {
    Wire.beginTransmission(addr);
    if (Wire.endTransmission() == 0) {
      Serial.printf("[OLED] Found I2C device at address 0x%02X!\n", addr);
      if (addr == 0x3C || addr == 0x3D) {
        foundAddr = addr;
      }
    }
  }
  Wire.end(); // Release hardware Wire so U8g2 Software I2C has exclusive
              // control of GPIO 8 & 9

  if (foundAddr != 0) {
    g_oledI2cAddr = foundAddr;
  } else {
    Serial.println("[OLED] WARNING: No I2C ACK on SDA=8, SCL=9! Defaulting "
                   "to 0x3C (check VCC/GND/SDA/SCL wires).");
    g_oledI2cAddr = 0x3C;
  }

  // 2. Initialize both SSD1306 and SH1106 drivers at the detected address
  // (U8g2 uses 8-bit address = 7-bit * 2)
  u8g2_ssd1306.setI2CAddress(g_oledI2cAddr * 2);
  u8g2_sh1106.setI2CAddress(g_oledI2cAddr * 2);

  u8g2_ssd1306.begin();
  u8g2_sh1106.begin();
  g_oledReady = true;

  // 3. Immediately display "Hello EVA" on boot!
  display_show_boot_hello("Starting system...");
  Serial.println("[OLED] Display showing: 'Hello EVA'");
  return true;
}

// ============================================================================
// 6. Camera HAL Functions (OV2640)
// ============================================================================
bool camera_init() {
  camera_config_t config;
  config.ledc_channel = LEDC_CHANNEL_0;
  config.ledc_timer = LEDC_TIMER_0;
  config.pin_d0 = Y2_GPIO_NUM;
  config.pin_d1 = Y3_GPIO_NUM;
  config.pin_d2 = Y4_GPIO_NUM;
  config.pin_d3 = Y5_GPIO_NUM;
  config.pin_d4 = Y6_GPIO_NUM;
  config.pin_d5 = Y7_GPIO_NUM;
  config.pin_d6 = Y8_GPIO_NUM;
  config.pin_d7 = Y9_GPIO_NUM;
  config.pin_xclk = XCLK_GPIO_NUM;
  config.pin_pclk = PCLK_GPIO_NUM;
  config.pin_vsync = VSYNC_GPIO_NUM;
  config.pin_href = HREF_GPIO_NUM;
  config.pin_sccb_sda = SIOD_GPIO_NUM;
  config.pin_sccb_scl = SIOC_GPIO_NUM;
  config.pin_pwdn = PWDN_GPIO_NUM;
  config.pin_reset = RESET_GPIO_NUM;
  config.xclk_freq_hz = 20000000;
  config.pixel_format = PIXFORMAT_JPEG;
  config.grab_mode = CAMERA_GRAB_LATEST;

  if (psramFound()) {
    config.frame_size = FRAMESIZE_SXGA;
    config.jpeg_quality = 10;
    config.fb_count = 2;
    config.fb_location = CAMERA_FB_IN_PSRAM;
  } else {
    config.frame_size = FRAMESIZE_VGA;
    config.jpeg_quality = 12;
    config.fb_count = 1;
    config.fb_location = CAMERA_FB_IN_DRAM;
  }

  esp_err_t err = esp_camera_init(&config);
  if (err != ESP_OK) {
    Serial.printf("[Camera] Init skipped/failed (0x%x) - Voice-Only mode "
                  "still active.\n",
                  err);
    return false;
  }

  sensor_t *s = esp_camera_sensor_get();
  if (s != nullptr) {
    s->set_brightness(s, 1);
    s->set_contrast(s, 1);
    s->set_sharpness(s, 2);
  }

  Serial.println("[Camera] OV2640 initialized successfully.");
  return true;
}

camera_fb_t *camera_capture_jpeg() {
  camera_fb_t *fb = esp_camera_fb_get();
  if (fb)
    esp_camera_fb_return(fb);
  fb = esp_camera_fb_get();
  if (!fb) {
    Serial.println("[Camera] Failed to capture frame buffer!");
    return nullptr;
  }
  Serial.printf("[Camera] Captured JPEG: %u bytes (%ux%u)\n", fb->len,
                fb->width, fb->height);
  return fb;
}

void camera_release_fb(camera_fb_t *fb) {
  if (fb)
    esp_camera_fb_return(fb);
}

// ============================================================================
// 7. Audio HAL Functions (INMP441 on GPIO 4,5,6 & MAX98357A on GPIO
// 12,13,14)
// ============================================================================
static void write_wav_header(uint8_t *buffer, uint32_t pcmDataSize) {
  WavHeader hdr;
  memcpy(hdr.riff, "RIFF", 4);
  hdr.overall_size = 36 + pcmDataSize;
  memcpy(hdr.wave, "WAVE", 4);
  memcpy(hdr.fmt_chunk, "fmt ", 4);
  hdr.fmt_length = 16;
  hdr.format_type = 1;
  hdr.channels = AUDIO_CHANNELS;
  hdr.sample_rate = AUDIO_SAMPLE_RATE;
  hdr.bits_per_sample = AUDIO_BITS;
  hdr.byte_rate = AUDIO_SAMPLE_RATE * AUDIO_CHANNELS * (AUDIO_BITS / 8);
  hdr.block_align = AUDIO_CHANNELS * (AUDIO_BITS / 8);
  memcpy(hdr.data_header, "data", 4);
  hdr.data_size = pcmDataSize;
  memcpy(buffer, &hdr, sizeof(WavHeader));
}

bool audio_init() {
  // 1. I2S0: INMP441 Microphone (SCK=4, WS=5, SD=6)
  i2s_config_t mic_cfg = {.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX),
                          .sample_rate = AUDIO_SAMPLE_RATE,
                          .bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT,
                          .channel_format = I2S_CHANNEL_FMT_ONLY_LEFT,
                          .communication_format = I2S_COMM_FORMAT_STAND_I2S,
                          .intr_alloc_flags = ESP_INTR_FLAG_LEVEL1,
                          .dma_buf_count = 8,
                          .dma_buf_len = 512,
                          .use_apll = false,
                          .tx_desc_auto_clear = false,
                          .fixed_mclk = 0};
  i2s_pin_config_t mic_pins = {.bck_io_num = I2S_MIC_BCLK,
                               .ws_io_num = I2S_MIC_WS,
                               .data_out_num = I2S_PIN_NO_CHANGE,
                               .data_in_num = I2S_MIC_DOUT};

  if (i2s_driver_install(I2S_MIC_PORT, &mic_cfg, 0, NULL) != ESP_OK ||
      i2s_set_pin(I2S_MIC_PORT, &mic_pins) != ESP_OK) {
    Serial.println(
        "[Audio] Failed to initialize I2S Microphone on GPIO 4,5,6!");
    return false;
  }

  // 2. I2S1: MAX98357A Speaker Amplifier (BCLK=12, LRC=13, DIN=14)
  i2s_config_t spk_cfg = {.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX),
                          .sample_rate = AUDIO_SAMPLE_RATE,
                          .bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT,
                          .channel_format = I2S_CHANNEL_FMT_ONLY_LEFT,
                          .communication_format = I2S_COMM_FORMAT_STAND_I2S,
                          .intr_alloc_flags = ESP_INTR_FLAG_LEVEL1,
                          .dma_buf_count = 8,
                          .dma_buf_len = 512,
                          .use_apll = false,
                          .tx_desc_auto_clear = true,
                          .fixed_mclk = 0};
  i2s_pin_config_t spk_pins = {.bck_io_num = I2S_SPK_BCLK,
                               .ws_io_num = I2S_SPK_LRC,
                               .data_out_num = I2S_SPK_DIN,
                               .data_in_num = I2S_PIN_NO_CHANGE};

  if (i2s_driver_install(I2S_SPK_PORT, &spk_cfg, 0, NULL) != ESP_OK ||
      i2s_set_pin(I2S_SPK_PORT, &spk_pins) != ESP_OK) {
    Serial.println(
        "[Audio] Failed to initialize I2S Speaker on GPIO 12,13,14!");
    return false;
  }

  Serial.println("[Audio] I2S Mic (4,5,6) & Speaker (12,13,14) initialized "
                 "at 16kHz 16-bit Mono.");
  return true;
}

uint8_t *audio_record_wav_while_pressed(int buttonPin, size_t *outWavLen) {
  *outWavLen = 0;
  const size_t maxPcmBytes = AUDIO_SAMPLE_RATE * (AUDIO_BITS / 8) *
                             AUDIO_CHANNELS * MAX_RECORD_SECONDS;
  const size_t totalAlloc = sizeof(WavHeader) + maxPcmBytes;

  // 1. Allocate in PSRAM if enabled; otherwise fall back to safe 3.5-second
  // DRAM buffer (112 KB)
  size_t actualMaxPcm = maxPcmBytes;
  uint8_t *wavBuf = nullptr;
  if (psramFound()) {
    wavBuf = (uint8_t *)ps_malloc(totalAlloc);
  }
  if (!wavBuf) {
    actualMaxPcm = AUDIO_SAMPLE_RATE * (AUDIO_BITS / 8) * AUDIO_CHANNELS *
                   3; // 96 KB DRAM fallback
    wavBuf = (uint8_t *)malloc(sizeof(WavHeader) + actualMaxPcm);
  }
  if (!wavBuf) {
    Serial.println("[Audio] CRITICAL: Out of memory allocating WAV buffer!");
    return nullptr;
  }

  uint8_t *pcmPtr = wavBuf + sizeof(WavHeader);
  size_t recordedBytes = 0;
  const size_t chunkBytes = 1024;

  i2s_zero_dma_buffer(I2S_MIC_PORT);
  Serial.println("[Audio] Listening... (Hold button to keep recording, or tap "
                 "for auto 3.0s recording)");

  uint32_t startMs = millis();
  uint32_t lastLowMs = startMs;
  const uint32_t minRecordMs = 3000; // Always record at least 3.0 seconds
                                     // even on a quick tap or contact bounce!
  const uint32_t releaseDebounceMs =
      250; // Button must stay HIGH continuously for 250ms before stopping

  while ((recordedBytes + chunkBytes) <= actualMaxPcm) {
    if (!wifi_ok()) {
      Serial.println("[Audio] WiFi lost during recording -> ABORTED");
      free(wavBuf);
      return nullptr;
    }
    uint32_t now = millis();
    if (digitalRead(buttonPin) == LOW) {
      lastLowMs = now;
    } else {
      if ((now - startMs >= minRecordMs) &&
          (now - lastLowMs >= releaseDebounceMs)) {
        break;
      }
    }

    size_t bytesRead = 0;
    esp_err_t err = i2s_read(I2S_MIC_PORT, pcmPtr + recordedBytes, chunkBytes,
                             &bytesRead, pdMS_TO_TICKS(100));
    if (err == ESP_OK && bytesRead > 0) {
      int16_t *samples = (int16_t *)(pcmPtr + recordedBytes);
      size_t count = bytesRead / sizeof(int16_t);
      for (size_t i = 0; i < count; ++i) {
        int32_t amplified = (int32_t)samples[i] * 2;
        if (amplified > 32767)
          amplified = 32767;
        if (amplified < -32768)
          amplified = -32768;
        samples[i] = (int16_t)amplified;
      }
      recordedBytes += bytesRead;
    } else {
      delay(5);
    }
  }

  uint32_t elapsedMs = millis() - startMs;
  Serial.printf("[Audio] Finished recording: %u bytes (%u ms)\n",
                (unsigned)recordedBytes, (unsigned)elapsedMs);

  if (recordedBytes < 3200) {
    Serial.println(
        "[Audio] Mic returned 0 bytes! Check INMP441 wiring on GPIO 4,5,6.");
    free(wavBuf);
    return nullptr;
  }

  write_wav_header(wavBuf, (uint32_t)recordedBytes);
  *outWavLen = sizeof(WavHeader) + recordedBytes;
  return wavBuf;
}

void audio_play_pcm_chunk(const uint8_t *pcmData, size_t len) {
  if (!pcmData || len == 0)
    return;
  size_t bytesWritten = 0;
  i2s_write(I2S_SPK_PORT, pcmData, len, &bytesWritten, portMAX_DELAY);
}

void audio_speaker_silence() { i2s_zero_dma_buffer(I2S_SPK_PORT); }

// ============================================================================
// 8. HTTP Multipart Client + Real-Time OLED & Speaker Streaming
// ============================================================================
static String url_decode(const String &str) {
  String decoded = "";
  char temp[] = "0x00";
  unsigned int len = str.length();
  unsigned int i = 0;
  while (i < len) {
    char c = str.charAt(i);
    if (c == '+') {
      decoded += ' ';
      i++;
    } else if (c == '%' && i + 2 < len) {
      temp[2] = str.charAt(i + 1);
      temp[3] = str.charAt(i + 2);
      decoded += (char)strtol(temp, NULL, 16);
      i += 3;
    } else {
      decoded += c;
      i++;
    }
  }
  return decoded;
}

bool backend_send_query_and_play_response(const uint8_t *wavData, size_t wavLen,
                                          const uint8_t *jpegData,
                                          size_t jpegLen, const char *mode) {
  if (!wifi_ok()) {
    Serial.println("[Net] WiFi lost before upload -> ABORTED");
    return false; // loop() will reconnect before anything else happens
  }

  WiFiClient client;
  client.setTimeout(45);

  display_show_status("Processing...", BACKEND_HOST);
  Serial.printf("[Net] Connecting to %s:%d (ESP32 IP: %s)...\n", BACKEND_HOST,
                BACKEND_PORT, WiFi.localIP().toString().c_str());
  if (!client.connect(BACKEND_HOST, BACKEND_PORT)) {
    Serial.println("[Net] Connection to backend server failed!");
    String sub = "ESP:" + WiFi.localIP().toString();
    display_show_status("Server Offline!", sub.c_str());
    return false;
  }

  const String boundary = "----ESP32MultimodalBoundary7MA4YWxkTrZu0gW";

  String partMode = "--" + boundary +
                    "\r\n"
                    "Content-Disposition: form-data; name=\"mode\"\r\n\r\n" +
                    String(mode) + "\r\n";

  String partFmt =
      "--" + boundary +
      "\r\n"
      "Content-Disposition: form-data; name=\"response_format\"\r\n\r\n"
      "pcm\r\n";

  String partAudioHdr = "--" + boundary +
                        "\r\n"
                        "Content-Disposition: form-data; name=\"audio\"; "
                        "filename=\"query.wav\"\r\n"
                        "Content-Type: audio/wav\r\n\r\n";

  String partImageHdr = "";
  if (jpegData != nullptr && jpegLen > 0) {
    partImageHdr = "\r\n--" + boundary +
                   "\r\n"
                   "Content-Disposition: form-data; name=\"image\"; "
                   "filename=\"frame.jpg\"\r\n"
                   "Content-Type: image/jpeg\r\n\r\n";
  }

  String closingBoundary = "\r\n--" + boundary + "--\r\n";

  size_t contentLength = partMode.length() + partFmt.length() +
                         partAudioHdr.length() + wavLen +
                         closingBoundary.length();

  if (jpegData != nullptr && jpegLen > 0) {
    contentLength += partImageHdr.length() + jpegLen;
  }

  client.printf("POST %s HTTP/1.1\r\n", BACKEND_PATH);
  client.printf("Host: %s:%d\r\n", BACKEND_HOST, BACKEND_PORT);
  client.printf("Content-Type: multipart/form-data; boundary=%s\r\n",
                boundary.c_str());
  client.printf("Content-Length: %u\r\n", (unsigned)contentLength);
  client.print("Connection: close\r\n\r\n");

  client.print(partMode);
  client.print(partFmt);
  client.print(partAudioHdr);

  const size_t txChunk = 4096;
  for (size_t offset = 0; offset < wavLen; offset += txChunk) {
    if (!wifi_ok() || !client.connected()) {
      Serial.println("[Net] WiFi/connection lost during audio upload -> "
                     "ABORTED");
      client.stop();
      return false;
    }
    size_t n = (offset + txChunk <= wavLen) ? txChunk : (wavLen - offset);
    client.write(wavData + offset, n);
  }

  if (jpegData != nullptr && jpegLen > 0) {
    client.print(partImageHdr);
    for (size_t offset = 0; offset < jpegLen; offset += txChunk) {
      if (!wifi_ok() || !client.connected()) {
        Serial.println("[Net] WiFi/connection lost during image upload -> "
                       "ABORTED");
        client.stop();
        return false;
      }
      size_t n = (offset + txChunk <= jpegLen) ? txChunk : (jpegLen - offset);
      client.write(jpegData + offset, n);
    }
  }

  client.print(closingBoundary);
  display_show_status("EVA Thinking...", "Generating reply");
  Serial.println("[Net] Upload complete. Waiting for STT + OCR + Gemma-4 + "
                 "TTS stream...");

  bool isChunked = false;
  uint32_t waitStart = millis();
  while (client.connected() && !client.available()) {
    if (!wifi_ok()) {
      Serial.println("[Net] WiFi lost while waiting for AI -> ABORTED");
      client.stop();
      return false;
    }
    if (millis() - waitStart > 45000) {
      Serial.println("[Net] Timeout waiting for backend response!");
      display_show_status("AI Timeout!", "Try again");
      client.stop();
      return false;
    }
    delay(5);
  }

  String sttText = "";
  String llmReply = "";

  while (client.connected()) {
    String line = client.readStringUntil('\n');
    line.trim();
    if (line.length() == 0)
      break;

    if (line.startsWith("X-STT-Transcript:")) {
      sttText = url_decode(line.substring(17));
      sttText.trim();
      Serial.printf("[Backend STT] %s\n", sttText.c_str());
    } else if (line.startsWith("X-OCR-Text:")) {
      Serial.printf("[Backend OCR] %s\n", line.c_str());
    } else if (line.startsWith("X-LLM-Reply:")) {
      llmReply = url_decode(line.substring(12));
      llmReply.trim();
      Serial.printf("[Backend LLM] %s\n", llmReply.c_str());
    } else if (line.equalsIgnoreCase("Transfer-Encoding: chunked")) {
      isChunked = true;
    }
  }

  // Show the AI Response on the OLED screen while speaking!
  display_show_conversation(sttText, llmReply);

  Serial.println("[Audio] Streaming spoken answer to speaker...");
  uint8_t rxBuf[2048];
  size_t totalPcmPlayed = 0;

  if (isChunked) {
    while ((client.connected() || client.available()) && wifi_ok()) {
      String hexLine = client.readStringUntil('\n');
      hexLine.trim();
      if (hexLine.length() == 0)
        continue;
      long chunkSize = strtol(hexLine.c_str(), NULL, 16);
      if (chunkSize <= 0)
        break;

      long remaining = chunkSize;
      while (remaining > 0 && (client.connected() || client.available()) &&
             wifi_ok()) {
        size_t toRead = (remaining > (long)sizeof(rxBuf)) ? sizeof(rxBuf)
                                                          : (size_t)remaining;
        int bytesRead = client.readBytes(rxBuf, toRead);
        if (bytesRead <= 0)
          break;
        audio_play_pcm_chunk(rxBuf, (size_t)bytesRead);
        remaining -= bytesRead;
        totalPcmPlayed += bytesRead;
      }
      client.readStringUntil('\n');
    }
  } else {
    while ((client.connected() || client.available()) && wifi_ok()) {
      int avail = client.available();
      if (avail > 0) {
        size_t toRead =
            ((size_t)avail > sizeof(rxBuf)) ? sizeof(rxBuf) : (size_t)avail;
        int bytesRead = client.read(rxBuf, toRead);
        if (bytesRead > 0) {
          audio_play_pcm_chunk(rxBuf, (size_t)bytesRead);
          totalPcmPlayed += bytesRead;
        }
      } else {
        delay(2);
      }
    }
  }

  audio_speaker_silence();
  client.stop();
  if (!wifi_ok()) {
    Serial.println("[Audio] WiFi lost during playback -> ABORTED");
    return false;
  }
  Serial.printf("[Audio] Playback finished (%u PCM bytes played).\n",
                (unsigned)totalPcmPlayed);
  return totalPcmPlayed > 0;
}

// ============================================================================
// 9. Wi-Fi Setup, Heartbeat to Frontend, Arduino setup() and loop()
// ============================================================================
static uint32_t g_lastHeartbeatMs = 0;

// Logs WHY the ESP32 drops off Wi-Fi. Common reasons:
//   2/15 = wrong password / auth timeout, 201 = SSID not found
//   (check 2.4 GHz!), 8 = left network, 200/4 = beacon/assoc timeout (weak
//   signal or power)
void on_wifi_event(WiFiEvent_t event, WiFiEventInfo_t info) {
  if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
    g_lastDisconnectReason = info.wifi_sta_disconnected.reason;
    Serial.printf("\n[WiFi] DISCONNECTED, reason=%d\n",
                  (int)g_lastDisconnectReason);
  } else if (event == ARDUINO_EVENT_WIFI_STA_GOT_IP) {
    Serial.printf("[WiFi] Got IP: %s\n", WiFi.localIP().toString().c_str());
  }
}

void send_esp32_heartbeat(const char *stateStr = "ready") {
  if (WiFi.status() != WL_CONNECTED)
    return;
  WiFiClient hbClient;
  // Short 800 ms connect timeout so an offline server never freezes the
  // buttons
  if (hbClient.connect(BACKEND_HOST, BACKEND_PORT, 800)) {
    String body = "ip=" + WiFi.localIP().toString() +
                  "&rssi=" + String(WiFi.RSSI()) + "&state=" + String(stateStr);
    hbClient.print("POST /api/esp32/heartbeat HTTP/1.1\r\n");
    hbClient.printf("Host: %s:%d\r\n", BACKEND_HOST, BACKEND_PORT);
    hbClient.println("Content-Type: application/x-www-form-urlencoded");
    hbClient.printf("Content-Length: %u\r\n", (unsigned)body.length());
    hbClient.println("Connection: close\r\n");
    hbClient.print(body);
    hbClient.flush();
    delay(20);
    hbClient.stop();
    Serial.printf("[Heartbeat] OK -> %s (RSSI %d dBm)\n", BACKEND_HOST,
                  WiFi.RSSI());
  } else {
    Serial.printf("[Heartbeat] FAILED: WiFi OK (IP %s) but server %s:%d "
                  "unreachable (server stopped / wrong IP / firewall)\n",
                  WiFi.localIP().toString().c_str(), BACKEND_HOST,
                  BACKEND_PORT);
  }
}

// Blocks FOREVER until Wi-Fi is back. Nothing else (buttons, recording,
// queries) runs until this returns. Resets the Wi-Fi stack before every
// attempt, because WiFi.begin() on a half-dead link usually fails.
void wifi_block_until_connected() {
  if (wifi_ok())
    return;

  audio_speaker_silence();
  digitalWrite(STATUS_LED_PIN, LOW);

  uint32_t attempt = 0;
  while (!wifi_ok()) {
    attempt++;
    Serial.printf("[WiFi] Not connected (reason=%d). Attempt #%u to join "
                  "'%s'...\n",
                  (int)g_lastDisconnectReason, (unsigned)attempt, WIFI_SSID);

    char sub[40];
    snprintf(sub, sizeof(sub), "%s  try #%u", WIFI_SSID, (unsigned)attempt);
    display_show_status("WiFi Lost! Retrying", sub);

    WiFi.disconnect(false, false);
    delay(300);
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

    uint32_t t0 = millis();
    while (!wifi_ok() && (millis() - t0 < 10000)) {
      delay(250);
      digitalWrite(STATUS_LED_PIN, !digitalRead(STATUS_LED_PIN)); // blink
    }
  }

  digitalWrite(STATUS_LED_PIN, LOW);
  Serial.printf("[WiFi] Reconnected! IP: %s\n",
                WiFi.localIP().toString().c_str());
  display_show_status("WiFi Connected!", WiFi.localIP().toString().c_str());
  delay(1200);
  display_show_boot_hello("Press button to ask");
}

void connect_wifi() {
  // Keep "Hello EVA" on screen during boot & Wi-Fi connection (non-blocking
  // 8s timeout so screen works even without Wi-Fi!)
  display_show_boot_hello("Connecting WiFi...");
  Serial.printf("[WiFi] Connecting to '%s'", WIFI_SSID);
  WiFi.onEvent(on_wifi_event);
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);       // Power-save mode causes random drops on S3
  WiFi.setAutoReconnect(true);
  // Lower TX power = smaller current spikes (prevents brownout drops when
  // the camera/amp are also drawing current). Hotspot is close by anyway.
  WiFi.setTxPower(WIFI_POWER_11dBm);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  uint32_t startAttempt = millis();
  while (WiFi.status() != WL_CONNECTED && (millis() - startAttempt < 15000)) {
    delay(400);
    Serial.print(".");
  }

  if (WiFi.status() == WL_CONNECTED) {
    String ipStr = WiFi.localIP().toString();
    Serial.printf("\n[WiFi] Connected! IP: %s\n", ipStr.c_str());
    display_show_boot_hello("Press button to ask");
  } else {
    Serial.println("\n[WiFi] Not connected yet - will keep retrying.");
    wifi_block_until_connected(); // Do not proceed without Wi-Fi
  }
}

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println("\n=======================================================");
  Serial.println("  ESP32-S3 Voice & Vision Assistant (EVA .ino)");
  Serial.println("  OLED: SDA=8, SCL=9 | Mic: 4,5,6 | Amp: 12,13,14");
  Serial.println("=======================================================");

  pinMode(BTN_VOICE_PIN, INPUT_PULLUP);
  pinMode(BTN_VISION_PIN, INPUT_PULLUP);
  pinMode(STATUS_LED_PIN, OUTPUT);
  digitalWrite(STATUS_LED_PIN, LOW);

  // 1. Initialize OLED first so "Hello EVA" appears immediately on
  // power-up!
  display_init();
  delay(1200);

  // 2. Initialize Audio, Camera, and Wi-Fi
  audio_init();
  g_cameraReady = camera_init();
  connect_wifi();

  Serial.println("\n[Ready] Hold BTN_VOICE_PIN (GPIO 1) for Voice-Only Query.");
  Serial.println("[Ready] Hold BTN_VISION_PIN (GPIO 2) for Image + Voice "
                 "+ OCR Query.");
}

void loop() {
  // Wi-Fi is mandatory: if it dropped, stop here and keep retrying until it
  // is back. Buttons are ignored until then.
  if (!wifi_ok()) {
    wifi_block_until_connected();
    return;
  }

  // Send a lightweight heartbeat ping every 4 seconds so the localhost:8000
  // web frontend shows "ESP32 Connected: <IP> (<RSSI> dBm)" with a green dot!
  if (WiFi.status() == WL_CONNECTED && (millis() - g_lastHeartbeatMs >= 4000)) {
    g_lastHeartbeatMs = millis();
    send_esp32_heartbeat("ready");
  }

  // Mode A: Voice-Only Query Button (GPIO 1)
  if (digitalRead(BTN_VOICE_PIN) == LOW) {
    delay(30);
    if (digitalRead(BTN_VOICE_PIN) == LOW) {
      digitalWrite(STATUS_LED_PIN, HIGH);
      display_show_status("Listening...", "Speak into mic now");
      Serial.println("\n>>> [Mode A] VOICE-ONLY QUERY TRIGGERED <<<");

      size_t wavLen = 0;
      uint8_t *wavBuf = audio_record_wav_while_pressed(BTN_VOICE_PIN, &wavLen);
      if (wavBuf && wavLen > 0) {
        backend_send_query_and_play_response(wavBuf, wavLen, nullptr, 0,
                                             "voice");
        free(wavBuf);
      } else if (!wifi_ok()) {
        Serial.println("[Mode A] Aborted: WiFi lost.");
      } else {
        display_show_status("Listening...", "Hold button longer!");
        delay(1000);
        display_show_boot_hello("Press button to ask");
      }

      digitalWrite(STATUS_LED_PIN, LOW);
      g_lastScreenActivityMs = millis(); // 5s idle countdown starts now
      Serial.println("[Ready] Waiting for next query...");
    }
  }

  // Mode B: Image + Voice + OCR Query Button (GPIO 2)
  // Flow when Button 2 (GPIO 2) is pressed:
  //   1. OLED shows live countdown: "Clicking photo
  //   in 5... 4... 3... 2... 1..."
  //   2. Snaps JPEG photo from OV2640 camera and stores it in RAM
  //   3. OLED shows "Stored in RAM!" -> "Ask your query now!"
  //   4. Records user's voice query from INMP441 microphone into RAM
  //   5. Sends both Photo + Voice query to FastAPI backend, displays response
  //   on OLED & speaks on Speaker!
  if (digitalRead(BTN_VISION_PIN) == LOW) {
    delay(30);
    if (digitalRead(BTN_VISION_PIN) == LOW) {
      digitalWrite(STATUS_LED_PIN, HIGH);
      Serial.println(
          "\n>>> [Mode B] IMAGE + VOICE + OCR QUERY TRIGGERED (GPIO 2) <<<");

      // Step 1: 5-second countdown on OLED screen ("Clicking photo
      // in 5... 4... 3... 2... 1...")
      for (int sec = 5; sec >= 1; --sec) {
        if (!wifi_ok())
          break; // aborted below
        char countLine[32];
        snprintf(countLine, sizeof(countLine), "Clicking in %d...", sec);
        display_show_status("Camera Mode", countLine);
        Serial.printf("[Camera] Clicking photo in %d...\n", sec);
        delay(1000);
      }

      // Step 2: Capture JPEG frame into ESP32 RAM (PSRAM)
      display_show_status("Camera Mode", "Saving to RAM...");
      camera_fb_t *fb = nullptr;
      if (g_cameraReady) {
        fb = camera_capture_jpeg();
      }

      if (fb != nullptr) {
        display_show_status("Photo Stored in RAM!", "Get ready to speak...");
        Serial.printf("[Camera] Photo stored in RAM (%u bytes).\n",
                      (unsigned)fb->len);
      } else {
        display_show_status("Snapshot Ready!", "Get ready to speak...");
      }
      delay(800);

      // Step 3: Prompt user on OLED screen to ask their voice query &
      // record from Mic
      display_show_status("Ask your query now!", "Listening (Mic)...");
      Serial.println("[Audio] Ask your query about the image now!");

      size_t wavLen = 0;
      uint8_t *wavBuf = audio_record_wav_while_pressed(BTN_VISION_PIN, &wavLen);
      if (wavBuf && wavLen > 0) {
        const uint8_t *jpgPtr = (fb != nullptr) ? fb->buf : nullptr;
        size_t jpgLen = (fb != nullptr) ? fb->len : 0;
        backend_send_query_and_play_response(wavBuf, wavLen, jpgPtr, jpgLen,
                                             "vision");
        free(wavBuf);
      } else if (!wifi_ok()) {
        Serial.println("[Mode B] Aborted: WiFi lost.");
      } else {
        display_show_status("Mic Error!", "Check GPIO 4, 5, 6");
        delay(1000);
        display_show_boot_hello("Press button to ask");
      }

      if (fb != nullptr) {
        camera_release_fb(fb);
      }

      digitalWrite(STATUS_LED_PIN, LOW);
      g_lastScreenActivityMs = millis(); // 5s idle countdown starts now
      Serial.println("[Ready] Waiting for next query...");
    }
  }

  // Return to the "Hello EVA" home screen after 5 s with no button press
  if (!g_onHomeScreen &&
      (millis() - g_lastScreenActivityMs >= HOME_SCREEN_IDLE_MS)) {
    display_show_boot_hello("Press button to ask");
  }

  delay(15);
}
