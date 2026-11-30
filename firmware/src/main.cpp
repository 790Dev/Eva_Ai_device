#include "audio_hal.h"
#include "camera_hal.h"
#include "config.h"
#include "display_hal.h"
#include "net_client.h"
#include <Arduino.h>
#include <WiFi.h>

static bool g_cameraReady = false;

void connect_wifi() {
  display_show_status("Connecting WiFi...", WIFI_SSID);
  Serial.printf("[WiFi] Connecting to '%s'", WIFI_SSID);
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  while (WiFi.status() != WL_CONNECTED) {
    delay(400);
    Serial.print(".");
  }
  String ipStr = WiFi.localIP().toString();
  Serial.printf("\n[WiFi] Connected! IP: %s\n", ipStr.c_str());
  display_show_status("EVA Ready!", ("IP: " + ipStr).c_str());
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("\n=======================================================");
  Serial.println("  ESP32-S3 Voice & Vision Assistant (EVA)");
  Serial.println("  OLED: SDA=8, SCL=9 | Mic: 4,5,6 | Amp: 12,13,14");
  Serial.println("=======================================================");

  pinMode(BTN_VOICE_PIN, INPUT_PULLUP);
  pinMode(BTN_VISION_PIN, INPUT_PULLUP);
  pinMode(STATUS_LED_PIN, OUTPUT);
  digitalWrite(STATUS_LED_PIN, LOW);

  display_init();
  connect_wifi();
  g_cameraReady = camera_init();
  audio_init();

  Serial.println("\n[Ready] Hold BTN_VOICE_PIN (GPIO 1) for Voice-Only Query.");
  Serial.println(
      "[Ready] Hold BTN_VISION_PIN (GPIO 2) for Image + Voice + OCR Query.");
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) {
    connect_wifi();
  }

  // 1. Check Voice-Only Query Button (Mic -> STT -> Gemma-4 -> Speaker + OLED)
  if (digitalRead(BTN_VOICE_PIN) == LOW) {
    delay(30); // Debounce
    if (digitalRead(BTN_VOICE_PIN) == LOW) {
      digitalWrite(STATUS_LED_PIN, HIGH);
      display_show_status("Listening (Voice)...", "Hold button & speak");
      Serial.println("\n>>> [Mode A] VOICE-ONLY QUERY TRIGGERED <<<");

      size_t wavLen = 0;
      uint8_t *wavBuf = audio_record_wav_while_pressed(BTN_VOICE_PIN, &wavLen);
      if (wavBuf && wavLen > 0) {
        backend_send_query_and_play_response(wavBuf, wavLen, nullptr, 0,
                                             "voice");
        free(wavBuf);
      } else {
        display_show_status("EVA Ready!", "Recording too short");
      }

      digitalWrite(STATUS_LED_PIN, LOW);
      Serial.println("[Ready] Waiting for next query...");
    }
  }

  // 2. Check Image + Voice + OCR Query Button (Camera + Mic -> STT + OCR +
  // Gemma-4 -> Speaker + OLED)
  if (digitalRead(BTN_VISION_PIN) == LOW) {
    delay(30); // Debounce
    if (digitalRead(BTN_VISION_PIN) == LOW) {
      digitalWrite(STATUS_LED_PIN, HIGH);
      display_show_status("Snapping Photo...", "Hold button & speak");
      Serial.println("\n>>> [Mode B] IMAGE + VOICE + OCR QUERY TRIGGERED <<<");

      camera_fb_t *fb = nullptr;
      if (g_cameraReady) {
        fb = camera_capture_jpeg();
      }

      display_show_status("Listening (Vision)...", "Ask about the image");
      size_t wavLen = 0;
      uint8_t *wavBuf = audio_record_wav_while_pressed(BTN_VISION_PIN, &wavLen);
      if (wavBuf && wavLen > 0) {
        const uint8_t *jpgPtr = (fb != nullptr) ? fb->buf : nullptr;
        size_t jpgLen = (fb != nullptr) ? fb->len : 0;
        backend_send_query_and_play_response(wavBuf, wavLen, jpgPtr, jpgLen,
                                             "vision");
        free(wavBuf);
      } else {
        display_show_status("EVA Ready!", "Recording too short");
      }

      if (fb != nullptr) {
        camera_release_fb(fb);
      }

      digitalWrite(STATUS_LED_PIN, LOW);
      Serial.println("[Ready] Waiting for next query...");
    }
  }

  delay(15);
}
