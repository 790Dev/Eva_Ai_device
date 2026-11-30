// ============================================================================
// EVA — ESP32-S3 Voice & Vision Assistant (FINAL combined sketch)
// ============================================================================
// Arduino IDE settings:
//   Board : "ESP32S3 Dev Module"
//   PSRAM : "OPI PSRAM"
//   Library: "U8g2" (by oliver)  - Library Manager
//
// ---------------------------------------------------------------------------
// PIN MAP (no pin is used twice)
// ---------------------------------------------------------------------------
//   CAMERA (from the working camera test):
//     XCLK=15 SDA=4 SCL=5 VSYNC=6 HREF=7 PCLK=13
//     D7(Y9)=16 D6(Y8)=17 D5(Y7)=18 D4(Y6)=12 D3(Y5)=10 D2(Y4)=8
//     D1(Y3)=9  D0(Y2)=11
//   SPEAKER MAX98357A (from the working speaker test):
//     BCLK=41  LRC=42  DIN=40  VIN=5V  GND=GND  (SD, GAIN not connected)
//   MIC INMP441 (NEW pins):
//     SCK=39  WS=38  SD=14  VDD=3.3V  GND=GND  L/R=GND
//   OLED 0.96"/1.3" I2C (NEW pins):
//     SDA=21  SCL=3  VCC=3.3V  GND=GND
//   BUTTONS (to GND when pressed):
//     Voice query  = GPIO 1
//     Camera query = GPIO 2
//
// HOW IT WORKS
//   Button 1 : hold & speak -> answer is spoken + shown on the OLED
//   Button 2 : 5 s countdown -> photo -> speak your question about it
//              -> answer is spoken + shown on the OLED
// ============================================================================

#include "esp_camera.h"
#include "img_converters.h"
#include <Arduino.h>
#include <U8g2lib.h>
#include <WiFi.h>
#include <Wire.h>
#include <driver/i2s.h>
#include <math.h>

// ============================================================================
// 1. Wi-Fi & Backend settings  (EDIT IF YOUR NETWORK CHANGES)
// ============================================================================
#define WIFI_SSID "Galaxy S25"
#define WIFI_PASSWORD "09876543"
#define BACKEND_HOST "10.188.127.254" // laptop IPv4 (run `ipconfig`)
#define BACKEND_PORT 8000
#define BACKEND_PATH "/api/query"

// ============================================================================
// 2. Pins
// ============================================================================
// Camera
#define CAM_PWDN -1
#define CAM_RESET -1
#define CAM_XCLK 15
#define CAM_SIOD 4
#define CAM_SIOC 5
#define CAM_Y9 16
#define CAM_Y8 17
#define CAM_Y7 18
#define CAM_Y6 12
#define CAM_Y5 10
#define CAM_Y4 8
#define CAM_Y3 9
#define CAM_Y2 11
#define CAM_VSYNC 6
#define CAM_HREF 7
#define CAM_PCLK 13
#define CAM_VFLIP 0   // 1 if picture is upside down
#define CAM_HMIRROR 0 // 1 if picture is mirrored

// Speaker (MAX98357A) on I2S port 1
#define I2S_SPK_PORT I2S_NUM_1
#define I2S_SPK_BCLK 41
#define I2S_SPK_LRC 42
#define I2S_SPK_DIN 40

// Microphone (INMP441) on I2S port 0
#define I2S_MIC_PORT I2S_NUM_0
#define I2S_MIC_SCK 39
#define I2S_MIC_WS 38
#define I2S_MIC_SD 14

// OLED (software I2C)
#define OLED_SDA_PIN 21
#define OLED_SCL_PIN 3

// Buttons & LED
#define BTN_VOICE_PIN 1
#define BTN_VISION_PIN 2
#define STATUS_LED_PIN 48

// ============================================================================
// 3. Audio / camera / screen parameters
// ============================================================================
#define AUDIO_SAMPLE_RATE 16000
#define AUDIO_BITS 16
#define AUDIO_CHANNELS 1
#define MAX_RECORD_SECONDS 6
#define MIC_SHIFT 14 // 32-bit mic -> 16-bit (~4x gain). +1 = quieter

#define HW_JPEG_FRAMESIZE FRAMESIZE_VGA // OV2640-type cameras
#define HW_JPEG_QUALITY 12              // 10-63, lower = better
#define SOFT_FRAMESIZE FRAMESIZE_QVGA   // GC2145-type cameras
#define SOFT_JPEG_QUALITY 80            // 0-100, higher = better

#define HOME_SCREEN_IDLE_MS 5000 // back to "Hello EVA" after 5 s idle
#define REPLY_PAGE_MS 2500       // reply page flips every 2.5 s

// ============================================================================
// Types (defined at the top so Arduino's auto-prototypes can see them)
// ============================================================================
struct JpegOut {
  const uint8_t *buf;
  size_t len;
  uint8_t *owned; // free() if not null
};

struct RawTry {
  framesize_t size;
  int xclkMHz;
};

#pragma pack(push, 1)
struct WavHeader {
  char riff[4];
  uint32_t overall_size;
  char wave[4];
  char fmt_chunk[4];
  uint32_t fmt_length;
  uint16_t format_type;
  uint16_t channels;
  uint32_t sample_rate;
  uint32_t byte_rate;
  uint16_t block_align;
  uint16_t bits_per_sample;
  char data_header[4];
  uint32_t data_size;
};
#pragma pack(pop)

// ============================================================================
// Globals
// ============================================================================
static U8G2_SSD1306_128X64_NONAME_F_SW_I2C
    u8g2_ssd1306(U8G2_R0, OLED_SCL_PIN, OLED_SDA_PIN, U8X8_PIN_NONE);
static U8G2_SH1106_128X64_NONAME_F_SW_I2C
    u8g2_sh1106(U8G2_R0, OLED_SCL_PIN, OLED_SDA_PIN, U8X8_PIN_NONE);

static bool g_oledReady = false;
static bool g_cameraReady = false;
static bool g_softJpeg = false;
static volatile uint8_t g_lastDisconnectReason = 0;
static bool g_onHomeScreen = true;
static uint32_t g_lastScreenActivityMs = 0;
static uint32_t g_lastHeartbeatMs = 0;
static String g_ssid = WIFI_SSID;

static inline bool wifi_ok() { return WiFi.status() == WL_CONNECTED; }
void wifi_block_until_connected();

// ============================================================================
// 4. OLED display
// ============================================================================
static void oled_draw(U8G2 &d, const char *header, const String &body,
                      bool bigHeader) {
  d.clearBuffer();
  if (bigHeader) {
    d.setFont(u8g2_font_helvB14_tr);
    int w = d.getStrWidth(header);
    d.drawStr((128 - w) / 2, 26, header);
    d.drawHLine(10, 33, 108);
    d.setFont(u8g2_font_6x12_tr);
    int bw = d.getStrWidth(body.c_str());
    d.drawStr(bw < 124 ? (128 - bw) / 2 : 2, 50, body.c_str());
  } else {
    d.setFont(u8g2_font_helvB08_tr);
    d.drawStr(0, 11, header);
    d.drawHLine(0, 14, 128);
    d.setFont(u8g2_font_6x12_tr);
    int len = body.length(), idx = 0, y = 27;
    for (int line = 0; idx < len && line < 4; line++) {
      d.drawStr(0, y, body.substring(idx, min(idx + 21, len)).c_str());
      idx += 21;
      y += 12;
    }
  }
  d.sendBuffer();
}

void display_show_boot_hello(const char *subtext = "Press button to ask") {
  g_onHomeScreen = true;
  if (!g_oledReady) return;
  oled_draw(u8g2_ssd1306, "Hello EVA", String(subtext), true);
  oled_draw(u8g2_sh1106, "Hello EVA", String(subtext), true);
}

void display_show_status(const char *title, const char *subtitle = "") {
  g_onHomeScreen = false;
  g_lastScreenActivityMs = millis();
  if (!g_oledReady) return;
  oled_draw(u8g2_ssd1306, title, String(subtitle), false);
  oled_draw(u8g2_sh1106, title, String(subtitle), false);
}

// ---- Full reply on the OLED: word-wrapped, 4 lines per page ----------------
#define REPLY_MAX_LINES 40
#define REPLY_LINES_PER_PAGE 4
#define REPLY_CHARS_PER_LINE 21
static String g_replyLines[REPLY_MAX_LINES];
static int g_replyLineCount = 0, g_replyPageCount = 0, g_replyPage = 0;
static uint32_t g_replyPageShownMs = 0;

static void reply_prepare(const String &text) {
  g_replyLineCount = 0;
  String t = text;
  t.replace("\n", " ");
  t.trim();
  int n = t.length(), i = 0;
  while (i < n && g_replyLineCount < REPLY_MAX_LINES) {
    while (i < n && t[i] == ' ') i++;
    if (i >= n) break;
    int end = min(i + REPLY_CHARS_PER_LINE, n);
    if (end < n) {
      int sp = t.lastIndexOf(' ', end);
      if (sp > i) end = sp;
    }
    g_replyLines[g_replyLineCount++] = t.substring(i, end);
    i = end;
  }
  g_replyPageCount =
      (g_replyLineCount + REPLY_LINES_PER_PAGE - 1) / REPLY_LINES_PER_PAGE;
  if (g_replyPageCount < 1) g_replyPageCount = 1;
}

static void reply_draw(U8G2 &d, const char *header, int page) {
  d.clearBuffer();
  d.setFont(u8g2_font_helvB08_tr);
  d.drawStr(0, 11, header);
  d.drawHLine(0, 14, 128);
  d.setFont(u8g2_font_6x12_tr);
  for (int k = 0; k < REPLY_LINES_PER_PAGE; k++) {
    int idx = page * REPLY_LINES_PER_PAGE + k;
    if (idx >= g_replyLineCount) break;
    d.drawStr(0, 27 + k * 12, g_replyLines[idx].c_str());
  }
  d.sendBuffer();
}

static void reply_show_page(int page) {
  g_replyPage = page;
  g_replyPageShownMs = millis();
  g_onHomeScreen = false;
  g_lastScreenActivityMs = millis();
  if (!g_oledReady) return;
  char header[24];
  if (g_replyPageCount > 1)
    snprintf(header, sizeof(header), "EVA Response %d/%d", page + 1,
             g_replyPageCount);
  else
    snprintf(header, sizeof(header), "EVA Response:");
  reply_draw(u8g2_ssd1306, header, page);
  reply_draw(u8g2_sh1106, header, page);
}

static void reply_pager_tick() {
  if (g_replyPage < g_replyPageCount - 1 &&
      millis() - g_replyPageShownMs >= REPLY_PAGE_MS)
    reply_show_page(g_replyPage + 1);
}

static bool reply_has_more_pages() {
  return g_replyPage < g_replyPageCount - 1;
}

void display_show_conversation(const String &query, const String &reply) {
  String text;
  if (reply.length() > 0)
    text = reply;
  else if (query.length() > 0)
    text = "Heard: " + query;
  else
    text = "Speaking response...";
  Serial.printf("[OLED] Showing reply: %s\n", text.c_str());
  reply_prepare(text);
  reply_show_page(0);
}

bool display_init() {
  Wire.begin(OLED_SDA_PIN, OLED_SCL_PIN, 100000);
  delay(50);
  uint8_t addr = 0;
  for (uint8_t a = 1; a < 127; a++) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0 && (a == 0x3C || a == 0x3D)) addr = a;
  }
  Wire.end(); // give the pins to U8g2 software I2C
  if (addr) {
    Serial.printf("[OLED] Found display at 0x%02X (SDA=%d, SCL=%d)\n", addr,
                  OLED_SDA_PIN, OLED_SCL_PIN);
  } else {
    Serial.printf("[OLED] WARNING: no display found on SDA=%d SCL=%d "
                  "(check wires). Using 0x3C.\n",
                  OLED_SDA_PIN, OLED_SCL_PIN);
    addr = 0x3C;
  }
  u8g2_ssd1306.setI2CAddress(addr * 2);
  u8g2_sh1106.setI2CAddress(addr * 2);
  u8g2_ssd1306.begin();
  u8g2_sh1106.begin();
  g_oledReady = true;
  display_show_boot_hello("Starting system...");
  return true;
}

// ============================================================================
// 5. Camera (from the working camera test: hardware OR software JPEG)
// ============================================================================
static camera_config_t cam_base_config() {
  camera_config_t c = {};
  c.ledc_channel = LEDC_CHANNEL_0;
  c.ledc_timer = LEDC_TIMER_0;
  c.pin_pwdn = CAM_PWDN;
  c.pin_reset = CAM_RESET;
  c.pin_xclk = CAM_XCLK;
  c.pin_sccb_sda = CAM_SIOD;
  c.pin_sccb_scl = CAM_SIOC;
  c.pin_d7 = CAM_Y9;
  c.pin_d6 = CAM_Y8;
  c.pin_d5 = CAM_Y7;
  c.pin_d4 = CAM_Y6;
  c.pin_d3 = CAM_Y5;
  c.pin_d2 = CAM_Y4;
  c.pin_d1 = CAM_Y3;
  c.pin_d0 = CAM_Y2;
  c.pin_vsync = CAM_VSYNC;
  c.pin_href = CAM_HREF;
  c.pin_pclk = CAM_PCLK;
  c.xclk_freq_hz = 20000000;
  c.grab_mode = CAMERA_GRAB_LATEST;
  c.jpeg_quality = HW_JPEG_QUALITY;
  c.fb_count = psramFound() ? 2 : 1;
  c.fb_location = psramFound() ? CAMERA_FB_IN_PSRAM : CAMERA_FB_IN_DRAM;
  return c;
}

static bool cam_raw_init(framesize_t size, int xclkMHz) {
  camera_config_t c = cam_base_config();
  c.pixel_format = PIXFORMAT_RGB565;
  c.frame_size = size;
  c.xclk_freq_hz = xclkMHz * 1000000;
  if (esp_camera_init(&c) != ESP_OK) return false;
  int good = 0;
  for (int i = 0; i < 3; i++) {
    camera_fb_t *fb = esp_camera_fb_get();
    if (fb) {
      good++;
      esp_camera_fb_return(fb);
    }
  }
  Serial.printf("[Camera] raw %ux%u @ %d MHz: %d/3 frames\n",
                resolution[size].width, resolution[size].height, xclkMHz,
                good);
  if (good < 2) {
    esp_camera_deinit();
    return false;
  }
  return true;
}

bool camera_init() {
  camera_config_t c = cam_base_config();
  c.pixel_format = PIXFORMAT_JPEG;
  c.frame_size = HW_JPEG_FRAMESIZE;
  esp_err_t err = esp_camera_init(&c);

  sensor_t *s = (err == ESP_OK) ? esp_camera_sensor_get() : nullptr;
  camera_sensor_info_t *info =
      s ? esp_camera_sensor_get_info(&s->id) : nullptr;

  if (err != ESP_OK || (info && !info->support_jpeg)) {
    if (err == ESP_OK) esp_camera_deinit();
    static const RawTry tries[] = {
        {SOFT_FRAMESIZE, 20}, {SOFT_FRAMESIZE, 10}, {FRAMESIZE_QQVGA, 5}};
    bool ok = false;
    for (const RawTry &t : tries) {
      if (cam_raw_init(t.size, t.xclkMHz)) {
        ok = true;
        break;
      }
    }
    if (!ok) {
      Serial.println("[Camera] FAILED - voice mode still works. Run "
                     "camera_test.ino for diagnostics.");
      return false;
    }
    g_softJpeg = true;
    s = esp_camera_sensor_get();
    info = esp_camera_sensor_get_info(&s->id);
  }
  s->set_vflip(s, CAM_VFLIP);
  s->set_hmirror(s, CAM_HMIRROR);
  Serial.printf("[Camera] READY: %s (PID 0x%04X), %s JPEG\n",
                info ? info->name : "unknown", s->id.PID,
                g_softJpeg ? "software" : "hardware");
  return true;
}

// quality: 0-100 for software JPEG (ignored for hardware-JPEG cameras)
static bool to_jpeg(camera_fb_t *fb, JpegOut &out, int quality) {
  if (fb->format == PIXFORMAT_JPEG) {
    out = {fb->buf, fb->len, nullptr};
    return true;
  }
  uint8_t *jpg = nullptr;
  size_t len = 0;
  if (!frame2jpg(fb, quality, &jpg, &len)) return false;
  out = {jpg, len, jpg};
  return true;
}

// ============================================================================
// 6. Audio: speaker (from working speaker test) + microphone
// ============================================================================
bool audio_init() {
  // Speaker: MAX98357A, 16-bit mono
  i2s_config_t spk = {};
  spk.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX);
  spk.sample_rate = AUDIO_SAMPLE_RATE;
  spk.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  spk.channel_format = I2S_CHANNEL_FMT_ONLY_LEFT;
  spk.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  spk.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
  spk.dma_buf_count = 8;
  spk.dma_buf_len = 256;
  spk.use_apll = false;
  spk.tx_desc_auto_clear = true;
  i2s_pin_config_t spkPins = {};
  spkPins.mck_io_num = I2S_PIN_NO_CHANGE;
  spkPins.bck_io_num = I2S_SPK_BCLK;
  spkPins.ws_io_num = I2S_SPK_LRC;
  spkPins.data_out_num = I2S_SPK_DIN;
  spkPins.data_in_num = I2S_PIN_NO_CHANGE;
  if (i2s_driver_install(I2S_SPK_PORT, &spk, 0, NULL) != ESP_OK ||
      i2s_set_pin(I2S_SPK_PORT, &spkPins) != ESP_OK) {
    Serial.println("[Audio] Speaker init FAILED");
    return false;
  }
  i2s_zero_dma_buffer(I2S_SPK_PORT);

  // Mic: INMP441 sends 24-bit audio in 32-bit slots -> read 32-bit stereo
  i2s_config_t mic = {};
  mic.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX);
  mic.sample_rate = AUDIO_SAMPLE_RATE;
  mic.bits_per_sample = I2S_BITS_PER_SAMPLE_32BIT;
  mic.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
  mic.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  mic.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
  mic.dma_buf_count = 8;
  mic.dma_buf_len = 256;
  mic.use_apll = false;
  i2s_pin_config_t micPins = {};
  micPins.mck_io_num = I2S_PIN_NO_CHANGE;
  micPins.bck_io_num = I2S_MIC_SCK;
  micPins.ws_io_num = I2S_MIC_WS;
  micPins.data_out_num = I2S_PIN_NO_CHANGE;
  micPins.data_in_num = I2S_MIC_SD;
  if (i2s_driver_install(I2S_MIC_PORT, &mic, 0, NULL) != ESP_OK ||
      i2s_set_pin(I2S_MIC_PORT, &micPins) != ESP_OK) {
    Serial.println("[Audio] Mic init FAILED");
    return false;
  }
  Serial.printf("[Audio] Speaker (BCLK=%d LRC=%d DIN=%d) + Mic (SCK=%d WS=%d "
                "SD=%d) ready\n",
                I2S_SPK_BCLK, I2S_SPK_LRC, I2S_SPK_DIN, I2S_MIC_SCK,
                I2S_MIC_WS, I2S_MIC_SD);
  return true;
}

void audio_play_pcm_chunk(const uint8_t *pcm, size_t len) {
  if (!pcm || !len) return;
  size_t written = 0;
  i2s_write(I2S_SPK_PORT, pcm, len, &written, portMAX_DELAY);
}

void audio_speaker_silence() { i2s_zero_dma_buffer(I2S_SPK_PORT); }

void speaker_beep(float freq, uint32_t ms) {
  static int16_t tone[256];
  float phase = 0, step = 2.0f * PI * freq / AUDIO_SAMPLE_RATE;
  uint32_t total = AUDIO_SAMPLE_RATE * ms / 1000, n = 0;
  while (n < total) {
    size_t cnt = min((uint32_t)256, total - n);
    for (size_t i = 0; i < cnt; i++, n++) {
      tone[i] = (int16_t)(8000 * sinf(phase));
      phase += step;
      if (phase > 2.0f * PI) phase -= 2.0f * PI;
    }
    audio_play_pcm_chunk((const uint8_t *)tone, cnt * 2);
  }
  audio_speaker_silence();
}

static void write_wav_header(uint8_t *buf, uint32_t pcmSize) {
  WavHeader h;
  memcpy(h.riff, "RIFF", 4);
  h.overall_size = 36 + pcmSize;
  memcpy(h.wave, "WAVE", 4);
  memcpy(h.fmt_chunk, "fmt ", 4);
  h.fmt_length = 16;
  h.format_type = 1;
  h.channels = AUDIO_CHANNELS;
  h.sample_rate = AUDIO_SAMPLE_RATE;
  h.bits_per_sample = AUDIO_BITS;
  h.byte_rate = AUDIO_SAMPLE_RATE * AUDIO_CHANNELS * (AUDIO_BITS / 8);
  h.block_align = AUDIO_CHANNELS * (AUDIO_BITS / 8);
  memcpy(h.data_header, "data", 4);
  h.data_size = pcmSize;
  memcpy(buf, &h, sizeof(WavHeader));
}

// Records while the button is held (min 3 s, max 6 s). Returns a WAV buffer.
uint8_t *audio_record_wav_while_pressed(int buttonPin, size_t *outWavLen) {
  *outWavLen = 0;
  size_t maxPcm = AUDIO_SAMPLE_RATE * 2 * MAX_RECORD_SECONDS;
  uint8_t *wav = psramFound() ? (uint8_t *)ps_malloc(sizeof(WavHeader) + maxPcm)
                              : nullptr;
  if (!wav) {
    maxPcm = AUDIO_SAMPLE_RATE * 2 * 3;
    wav = (uint8_t *)malloc(sizeof(WavHeader) + maxPcm);
  }
  if (!wav) {
    Serial.println("[Audio] Out of memory!");
    return nullptr;
  }

  int16_t *pcm16 = (int16_t *)(wav + sizeof(WavHeader));
  size_t recorded = 0; // bytes
  static int32_t raw[256 * 2];
  int micSlot = -1;
  int32_t dc = 0, peak = 0;
  double sumSq = 0;
  size_t samples = 0;

  i2s_zero_dma_buffer(I2S_MIC_PORT);
  delay(50);
  Serial.println("[Audio] Listening...");

  uint32_t start = millis(), lastLow = start;
  while (recorded + 512 <= maxPcm) {
    if (!wifi_ok()) {
      Serial.println("[Audio] WiFi lost during recording -> ABORTED");
      free(wav);
      return nullptr;
    }
    uint32_t now = millis();
    if (digitalRead(buttonPin) == LOW) lastLow = now;
    else if (now - start >= 3000 && now - lastLow >= 250) break;

    size_t got = 0;
    if (i2s_read(I2S_MIC_PORT, raw, sizeof(raw), &got, pdMS_TO_TICKS(100)) !=
            ESP_OK ||
        got == 0) {
      delay(5);
      continue;
    }
    size_t frames = got / 8;

    if (micSlot < 0) { // find which stereo slot carries the mic
      int64_t e0 = 0, e1 = 0;
      for (size_t f = 0; f < frames; f++) {
        e0 += llabs((int64_t)(raw[2 * f] >> 8));
        e1 += llabs((int64_t)(raw[2 * f + 1] >> 8));
      }
      if (e0 || e1) {
        micSlot = (e1 > e0) ? 1 : 0;
        dc = raw[micSlot] >> 8;
      }
    }
    int slot = micSlot < 0 ? 1 : micSlot;
    size_t room = (maxPcm - recorded) / 2;
    if (frames > room) frames = room;

    int16_t *out = pcm16 + recorded / 2;
    for (size_t f = 0; f < frames; f++) {
      int32_t s24 = raw[2 * f + slot] >> 8;
      dc += (s24 - dc) >> 10; // remove DC offset
      int32_t s = (s24 - dc) >> (MIC_SHIFT - 8);
      s = constrain(s, -32768, 32767);
      out[f] = (int16_t)s;
      if (abs(s) > peak) peak = abs(s);
      sumSq += (double)s * s;
    }
    samples += frames;
    recorded += frames * 2;
  }

  Serial.printf("[Audio] Recorded %u bytes (%u ms) peak=%ld rms=%d\n",
                (unsigned)recorded, (unsigned)(millis() - start), (long)peak,
                samples ? (int)sqrt(sumSq / samples) : 0);
  if (peak < 300)
    Serial.printf("[Audio] WARNING: almost SILENT -> check mic SD=GPIO%d\n",
                  I2S_MIC_SD);
  if (recorded < 3200) {
    free(wav);
    return nullptr;
  }
  write_wav_header(wav, recorded);
  *outWavLen = sizeof(WavHeader) + recorded;
  return wav;
}

// ============================================================================
// 7. Backend request: upload WAV (+ JPEG), show reply, play reply audio
// ============================================================================
static String url_decode(const String &str) {
  String out;
  char hex[] = "0x00";
  for (unsigned i = 0; i < str.length();) {
    char c = str[i];
    if (c == '+') {
      out += ' ';
      i++;
    } else if (c == '%' && i + 2 < str.length()) {
      hex[2] = str[i + 1];
      hex[3] = str[i + 2];
      out += (char)strtol(hex, NULL, 16);
      i += 3;
    } else {
      out += c;
      i++;
    }
  }
  return out;
}

static bool net_read_line(WiFiClient &c, String &out, uint32_t timeoutMs) {
  out = "";
  uint32_t t0 = millis();
  while (true) {
    if (c.available()) {
      char ch = (char)c.read();
      if (ch == '\n') {
        out.trim();
        return true;
      }
      if (ch != '\r') out += ch;
      t0 = millis();
    } else {
      if (!c.connected()) return out.length() > 0;
      if (millis() - t0 > timeoutMs || !wifi_ok()) return false;
      delay(1);
    }
  }
}

// >0 bytes read, 0 = server closed (normal end), -1 = timeout / Wi-Fi lost
static int net_read_some(WiFiClient &c, uint8_t *buf, size_t maxLen,
                         uint32_t timeoutMs) {
  uint32_t t0 = millis();
  while (true) {
    int a = c.available();
    if (a > 0) return c.read(buf, min((size_t)a, maxLen));
    if (!c.connected()) return 0;
    if (!wifi_ok() || millis() - t0 > timeoutMs) return -1;
    delay(1);
  }
}

// Sends one JPEG to the dashboard (live preview frame, or final=true for the
// captured photo). Re-uses the same connection (keep-alive) for speed.
static bool post_camera_frame(WiFiClient &c, const uint8_t *jpg, size_t len,
                              int secondsLeft, bool final) {
  if (!c.connected()) {
    c.stop();
    if (!c.connect(BACKEND_HOST, BACKEND_PORT, 1500)) return false;
  }
  c.printf("POST /api/esp32/camera_frame?seconds_left=%d&final=%d HTTP/1.1\r\n",
           secondsLeft, final ? 1 : 0);
  c.printf("Host: %s:%d\r\n", BACKEND_HOST, BACKEND_PORT);
  c.print("Content-Type: image/jpeg\r\n");
  c.printf("Content-Length: %u\r\n", (unsigned)len);
  c.print(final ? "Connection: close\r\n\r\n" : "Connection: keep-alive\r\n\r\n");
  for (size_t off = 0; off < len; off += 4096) {
    if (!c.connected()) return false;
    c.write(jpg + off, min((size_t)4096, len - off));
  }

  // Read the small reply so the connection can be re-used
  String line;
  if (!net_read_line(c, line, 3000)) {
    c.stop();
    return false;
  }
  bool ok = line.indexOf(" 200") > 0;
  int bodyLen = 0;
  while (net_read_line(c, line, 3000) && line.length() > 0) {
    String lower = line;
    lower.toLowerCase();
    if (lower.startsWith("content-length:")) bodyLen = line.substring(15).toInt();
  }
  uint8_t skip[64];
  while (bodyLen > 0) {
    int n = net_read_some(c, skip, min((size_t)bodyLen, sizeof(skip)), 2000);
    if (n <= 0) break;
    bodyLen -= n;
  }
  if (final) c.stop();
  return ok;
}

// 5 s countdown with LIVE preview on the web dashboard, then the final photo.
// Returns the captured photo (fb may be kept for hardware-JPEG cameras).
static camera_fb_t *camera_preview_and_capture(JpegOut &jpg) {
  jpg = {nullptr, 0, nullptr};
  sensor_t *s = esp_camera_sensor_get();
  if (!g_softJpeg) s->set_framesize(s, FRAMESIZE_QVGA); // small = fast preview

  WiFiClient pc;
  uint32_t start = millis();
  int lastSec = -1, frames = 0;
  while (millis() - start < 5000 && wifi_ok()) {
    int secLeft = 5 - (int)((millis() - start) / 1000);
    if (secLeft != lastSec) {
      lastSec = secLeft;
      char line[24];
      snprintf(line, sizeof(line), "Photo in %d...", secLeft);
      display_show_status("Camera Mode", line);
      Serial.printf("[Camera] Live preview... photo in %d\n", secLeft);
    }
    camera_fb_t *fb = esp_camera_fb_get();
    if (!fb) {
      delay(50);
      continue;
    }
    JpegOut pj;
    if (to_jpeg(fb, pj, 50)) { // lower quality = faster live preview
      if (post_camera_frame(pc, pj.buf, pj.len, secLeft, false)) frames++;
      if (pj.owned) free(pj.owned);
    }
    esp_camera_fb_return(fb);
  }
  pc.stop();
  Serial.printf("[Camera] Live preview sent %d frames (%.1f fps)\n", frames,
                frames / 5.0f);

  // Final photo at full size / quality
  if (!g_softJpeg) {
    s->set_framesize(s, HW_JPEG_FRAMESIZE);
    for (int i = 0; i < 2; i++) // drop frames still at preview size
      esp_camera_fb_return(esp_camera_fb_get());
  }
  display_show_status("Camera Mode", "Click!");
  camera_fb_t *fb = esp_camera_fb_get();
  if (!fb || !to_jpeg(fb, jpg, SOFT_JPEG_QUALITY)) {
    if (fb) esp_camera_fb_return(fb);
    jpg = {nullptr, 0, nullptr};
    return nullptr;
  }
  Serial.printf("[Camera] Photo: %ux%u, %u bytes JPEG\n", fb->width,
                fb->height, (unsigned)jpg.len);

  // Show the captured photo on the dashboard right away
  WiFiClient fc;
  post_camera_frame(fc, jpg.buf, jpg.len, 0, true);

  if (jpg.owned) { // software JPEG: camera buffer no longer needed
    esp_camera_fb_return(fb);
    fb = nullptr;
  }
  return fb;
}

bool backend_query(const uint8_t *wav, size_t wavLen, const uint8_t *jpg,
                   size_t jpgLen, const char *mode) {
  if (!wifi_ok()) return false;

  WiFiClient client;
  display_show_status("Processing...", "Sending to EVA");
  Serial.printf("[Net] Connecting to %s:%d...\n", BACKEND_HOST, BACKEND_PORT);
  if (!client.connect(BACKEND_HOST, BACKEND_PORT, 5000)) {
    Serial.println("[Net] Server unreachable!");
    display_show_status("Server Offline!", BACKEND_HOST);
    return false;
  }

  const String B = "----EVABoundary7MA4YWxkTrZu0gW";
  String pMode = "--" + B +
                 "\r\nContent-Disposition: form-data; name=\"mode\"\r\n\r\n" +
                 String(mode) + "\r\n";
  String pFmt = "--" + B +
                "\r\nContent-Disposition: form-data; "
                "name=\"response_format\"\r\n\r\npcm\r\n";
  String pAudio = "--" + B +
                  "\r\nContent-Disposition: form-data; name=\"audio\"; "
                  "filename=\"query.wav\"\r\nContent-Type: audio/wav\r\n\r\n";
  String pImage = "";
  if (jpg && jpgLen)
    pImage = "\r\n--" + B +
             "\r\nContent-Disposition: form-data; name=\"image\"; "
             "filename=\"frame.jpg\"\r\nContent-Type: image/jpeg\r\n\r\n";
  String pEnd = "\r\n--" + B + "--\r\n";

  size_t contentLen = pMode.length() + pFmt.length() + pAudio.length() +
                      wavLen + pEnd.length();
  if (jpg && jpgLen) contentLen += pImage.length() + jpgLen;

  client.printf("POST %s HTTP/1.0\r\n", BACKEND_PATH);
  client.printf("Host: %s:%d\r\n", BACKEND_HOST, BACKEND_PORT);
  client.printf("Content-Type: multipart/form-data; boundary=%s\r\n",
                B.c_str());
  client.printf("Content-Length: %u\r\n", (unsigned)contentLen);
  client.print("Connection: close\r\n\r\n");
  client.print(pMode);
  client.print(pFmt);
  client.print(pAudio);

  for (size_t off = 0; off < wavLen; off += 4096) {
    if (!wifi_ok() || !client.connected()) {
      Serial.println("[Net] Connection lost during upload");
      client.stop();
      return false;
    }
    client.write(wav + off, min((size_t)4096, wavLen - off));
  }
  if (jpg && jpgLen) {
    client.print(pImage);
    for (size_t off = 0; off < jpgLen; off += 4096) {
      if (!wifi_ok() || !client.connected()) {
        Serial.println("[Net] Connection lost during image upload");
        client.stop();
        return false;
      }
      client.write(jpg + off, min((size_t)4096, jpgLen - off));
    }
  }
  client.print(pEnd);

  display_show_status("EVA Thinking...", "Please wait");
  Serial.println("[Net] Uploaded. Waiting for AI reply...");

  // --- wait for reply (cloud STT + LLM + TTS can take 1-2 min) ---
  uint32_t waitStart = millis();
  while (!client.available()) {
    if (!wifi_ok()) {
      client.stop();
      return false;
    }
    if (!client.connected()) {
      Serial.println("[Net] Server closed without reply");
      display_show_status("Server Error!", "No reply");
      client.stop();
      return false;
    }
    if (millis() - waitStart > 180000) {
      Serial.println("[Net] Timeout waiting for reply");
      display_show_status("AI Timeout!", "Try again");
      client.stop();
      return false;
    }
    delay(10);
  }
  Serial.printf("[Net] Reply after %lu ms\n",
                (unsigned long)(millis() - waitStart));

  // --- headers ---
  String stt, llm, displayText;
  int status = 0;
  bool chunked = false, first = true;
  while (true) {
    String line;
    if (!net_read_line(client, line, 15000)) break;
    if (first) {
      first = false;
      int sp = line.indexOf(' ');
      status = sp > 0 ? line.substring(sp + 1, sp + 4).toInt() : 0;
      continue;
    }
    if (line.length() == 0) break;
    String lower = line;
    lower.toLowerCase();
    if (lower.startsWith("x-stt-transcript:")) {
      stt = url_decode(line.substring(17));
      stt.trim();
      Serial.printf("[You said] %s\n", stt.c_str());
    } else if (lower.startsWith("x-llm-reply:")) {
      llm = url_decode(line.substring(12));
      llm.trim();
      Serial.printf("[EVA] %s\n", llm.c_str());
    } else if (lower.startsWith("x-display-text:")) {
      displayText = url_decode(line.substring(15));
      displayText.trim();
    } else if (lower.startsWith("transfer-encoding:") &&
               lower.indexOf("chunked") > 0) {
      chunked = true;
    }
  }

  if (status != 200) {
    Serial.printf("[Net] Server returned HTTP %d\n", status);
    char sub[24];
    snprintf(sub, sizeof(sub), "HTTP %d", status);
    display_show_status("Server Error!", sub);
    client.stop();
    return false;
  }

  // --- show text on OLED (ASCII version for Hindi/Punjabi) ---
  display_show_conversation(stt, displayText.length() ? displayText : llm);

  // --- play audio on speaker ---
  static uint8_t rx[2048];
  size_t played = 0;
  bool haveCarry = false;
  uint8_t carry = 0;
  auto play = [&](uint8_t *buf, size_t n) {
    size_t idx = 0;
    if (haveCarry && n) {
      uint8_t pair[2] = {carry, buf[0]};
      audio_play_pcm_chunk(pair, 2);
      haveCarry = false;
      idx = 1;
    }
    size_t remain = n - idx, even = remain & ~((size_t)1);
    if (even) audio_play_pcm_chunk(buf + idx, even);
    if (remain & 1) {
      carry = buf[idx + even];
      haveCarry = true;
    }
    played += n;
    reply_pager_tick();
  };

  if (chunked) {
    while (wifi_ok()) {
      String sz;
      if (!net_read_line(client, sz, 15000)) break;
      if (!sz.length()) continue;
      long chunk = strtol(sz.c_str(), NULL, 16);
      if (chunk <= 0) break;
      while (chunk > 0) {
        int n = net_read_some(client, rx, min((size_t)chunk, sizeof(rx)),
                              15000);
        if (n <= 0) break;
        play(rx, n);
        chunk -= n;
      }
      if (chunk > 0) break;
      String crlf;
      net_read_line(client, crlf, 5000);
    }
  } else {
    while (true) {
      int n = net_read_some(client, rx, sizeof(rx), 15000);
      if (n <= 0) break;
      play(rx, n);
    }
  }
  audio_speaker_silence();
  client.stop();
  Serial.printf("[Audio] Played %u bytes (%.1f s)\n", (unsigned)played,
                played / 32000.0f);

  // finish showing remaining reply pages (press a button to skip)
  while (reply_has_more_pages() && wifi_ok() &&
         digitalRead(BTN_VOICE_PIN) == HIGH &&
         digitalRead(BTN_VISION_PIN) == HIGH) {
    reply_pager_tick();
    delay(20);
  }
  return played > 0;
}

// ============================================================================
// 8. Wi-Fi + heartbeat
// ============================================================================
void on_wifi_event(WiFiEvent_t event, WiFiEventInfo_t info) {
  if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
    g_lastDisconnectReason = info.wifi_sta_disconnected.reason;
    Serial.printf("[WiFi] DISCONNECTED, reason=%d\n",
                  (int)g_lastDisconnectReason);
  }
}

static String normalize_ssid(String s) {
  s.replace("\xE2\x80\x99", "'");
  s.replace("\xE2\x80\x98", "'");
  s.trim();
  s.toLowerCase();
  return s;
}

static void scan_pick_ssid() {
  int n = WiFi.scanNetworks();
  for (int i = 0; i < n; i++) {
    if (normalize_ssid(WiFi.SSID(i)) == normalize_ssid(WIFI_SSID)) {
      g_ssid = WiFi.SSID(i);
      Serial.printf("[WiFi] Found '%s' (%d dBm)\n", g_ssid.c_str(),
                    WiFi.RSSI(i));
      break;
    }
  }
  WiFi.scanDelete();
}

// Blocks until Wi-Fi is connected. Nothing else runs meanwhile.
void wifi_block_until_connected() {
  if (wifi_ok()) return;
  audio_speaker_silence();
  uint32_t attempt = 0;
  while (!wifi_ok()) {
    attempt++;
    char sub[32];
    snprintf(sub, sizeof(sub), "Try #%u", (unsigned)attempt);
    display_show_status("Connecting WiFi...", sub);
    Serial.printf("[WiFi] Attempt #%u to join '%s' (last reason=%d)\n",
                  (unsigned)attempt, g_ssid.c_str(),
                  (int)g_lastDisconnectReason);
    WiFi.disconnect(false, false);
    delay(300);
    scan_pick_ssid();
    WiFi.begin(g_ssid.c_str(), WIFI_PASSWORD);
    uint32_t t0 = millis();
    while (!wifi_ok() && millis() - t0 < 10000) delay(250);
  }
  Serial.printf("[WiFi] Connected! IP: %s\n",
                WiFi.localIP().toString().c_str());
  display_show_status("WiFi Connected!", WiFi.localIP().toString().c_str());
  delay(1200);
  display_show_boot_hello();
}

void connect_wifi() {
  WiFi.onEvent(on_wifi_event);
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);
  WiFi.setTxPower(WIFI_POWER_11dBm); // lower current spikes
  wifi_block_until_connected();
}

void send_heartbeat() {
  WiFiClient c;
  if (!c.connect(BACKEND_HOST, BACKEND_PORT, 800)) {
    Serial.printf("[Heartbeat] FAILED: server %s:%d unreachable\n",
                  BACKEND_HOST, BACKEND_PORT);
    return;
  }
  String body = "ip=" + WiFi.localIP().toString() +
                "&rssi=" + String(WiFi.RSSI()) + "&state=ready";
  c.print("POST /api/esp32/heartbeat HTTP/1.1\r\n");
  c.printf("Host: %s:%d\r\n", BACKEND_HOST, BACKEND_PORT);
  c.print("Content-Type: application/x-www-form-urlencoded\r\n");
  c.printf("Content-Length: %u\r\n", (unsigned)body.length());
  c.print("Connection: close\r\n\r\n");
  c.print(body);
  c.flush();
  delay(20);
  c.stop();
}

// ============================================================================
// 9. setup() & loop()
// ============================================================================
void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("\n================ EVA (final) ================");

  pinMode(BTN_VOICE_PIN, INPUT_PULLUP);
  pinMode(BTN_VISION_PIN, INPUT_PULLUP);
  pinMode(STATUS_LED_PIN, OUTPUT);
  digitalWrite(STATUS_LED_PIN, LOW);

  display_init();
  audio_init();
  speaker_beep(880, 150); // you should hear a short beep at boot
  display_show_boot_hello("Starting camera...");
  g_cameraReady = camera_init();
  display_show_boot_hello("Connecting WiFi...");
  connect_wifi();

  Serial.printf("[Ready] GPIO%d = voice question | GPIO%d = camera question\n",
                BTN_VOICE_PIN, BTN_VISION_PIN);
  speaker_beep(1320, 120); // ready beep
}

void loop() {
  // Wi-Fi is mandatory
  if (!wifi_ok()) {
    wifi_block_until_connected();
    return;
  }

  // Heartbeat every 4 s -> dashboard shows "ESP32 ONLINE"
  if (millis() - g_lastHeartbeatMs >= 4000) {
    g_lastHeartbeatMs = millis();
    send_heartbeat();
  }

  // ---- Button 1: voice question ----
  if (digitalRead(BTN_VOICE_PIN) == LOW) {
    delay(30);
    if (digitalRead(BTN_VOICE_PIN) == LOW) {
      digitalWrite(STATUS_LED_PIN, HIGH);
      Serial.println("\n>>> VOICE QUESTION <<<");
      display_show_status("Listening...", "Speak now");
      speaker_beep(1000, 80);

      size_t wavLen = 0;
      uint8_t *wav = audio_record_wav_while_pressed(BTN_VOICE_PIN, &wavLen);
      if (wav) {
        backend_query(wav, wavLen, nullptr, 0, "voice");
        free(wav);
      } else if (wifi_ok()) {
        display_show_status("Mic Error!", "Hold button & speak");
      }
      digitalWrite(STATUS_LED_PIN, LOW);
      g_lastScreenActivityMs = millis();
    }
  }

  // ---- Button 2: camera + voice question ----
  if (digitalRead(BTN_VISION_PIN) == LOW) {
    delay(30);
    if (digitalRead(BTN_VISION_PIN) == LOW) {
      digitalWrite(STATUS_LED_PIN, HIGH);
      Serial.println("\n>>> CAMERA QUESTION <<<");

      // 5 s LIVE preview on the web dashboard -> photo -> shown on dashboard
      camera_fb_t *fb = nullptr;
      JpegOut jpg = {nullptr, 0, nullptr};
      if (g_cameraReady) {
        fb = camera_preview_and_capture(jpg);
        if (jpg.len > 0) {
          display_show_status("Photo taken!", "Now ask your question");
        } else {
          Serial.println("[Camera] Capture failed");
          display_show_status("Camera Error!", "Asking without photo");
        }
      } else {
        for (int sec = 5; sec >= 1 && wifi_ok(); --sec) {
          char line[24];
          snprintf(line, sizeof(line), "Photo in %d...", sec);
          display_show_status("Camera Mode", line);
          delay(1000);
        }
        display_show_status("No Camera!", "Asking without photo");
      }
      delay(800);
      speaker_beep(1000, 80);
      display_show_status("Listening...", "Ask about the photo");

      size_t wavLen = 0;
      uint8_t *wav = audio_record_wav_while_pressed(BTN_VISION_PIN, &wavLen);
      if (wav) {
        backend_query(wav, wavLen, jpg.buf, jpg.len, "vision");
        free(wav);
      } else if (wifi_ok()) {
        display_show_status("Mic Error!", "Hold button & speak");
      }

      if (jpg.owned) free(jpg.owned);
      if (fb) esp_camera_fb_return(fb);
      digitalWrite(STATUS_LED_PIN, LOW);
      g_lastScreenActivityMs = millis();
    }
  }

  // Back to "Hello EVA" after 5 s with no button press
  if (!g_onHomeScreen &&
      millis() - g_lastScreenActivityMs >= HOME_SCREEN_IDLE_MS)
    display_show_boot_hello();

  delay(15);
}
