                        // ============================================================================
                        // ESP32-S3 Camera Test — results in Serial Monitor @ 115200
                        // ----------------------------------------------------------------------------
                        // Handles BOTH kinds of camera chips:
                        //   - OV2640 / OV3660 / OV5640 : camera makes JPEG itself (hardware JPEG)
                        //   - GC2145 (ribbon "RHYX M21-45") and similar: no JPEG inside the chip,
                        //     so we grab raw RGB565 frames and the ESP32 compresses them to JPEG.
                        // If the camera does not start, it runs diagnostics (XCLK clock, SDA/SCL line
                        // levels, I2C scan with chip ID registers).
                        //
                        // Arduino IDE settings:
                        //   Board : "ESP32S3 Dev Module"
                        //   PSRAM : "OPI PSRAM"
                        //
                        // Optional: joins Wi-Fi so you can SEE the picture in a browser:
                        //   http://<ESP32-IP>/         -> page with live photo (refreshes every 1 s)
                        //   http://<ESP32-IP>/capture  -> one JPEG
                        //
                        // Serial commands (type + Enter):  c = capture one photo
                        // ============================================================================

                        #include "esp_camera.h"
                        #include "img_converters.h"
                        #include <Arduino.h>
                        #include <WebServer.h>
                        #include <WiFi.h>
                        #include <Wire.h>
                        #include <driver/ledc.h>

                        // One JPEG image: either the camera's own buffer, or one we compressed.
                        // (Defined at the top so the Arduino IDE's auto-generated prototypes see it.)
                        struct JpegOut {
                          const uint8_t *buf;
                          size_t len;
                          uint8_t *owned; // free() if not null
                        };

                        // Raw-camera retry setting (also used by auto-generated prototypes)
                        struct RawTry {
                          framesize_t size;
                          int xclkMHz;
                        };

                        // ============================================================================
                        // CAMERA PINS — standard ESP32-S3 camera board (Freenove / ESP32-S3-EYE style)
                        // If your working project's config.h uses other numbers, copy them here.
                        // ============================================================================
                        #define CAM_PWDN -1
                        #define CAM_RESET -1
                        #define CAM_XCLK 15
                        #define CAM_SIOD 4 // camera I2C SDA
                        #define CAM_SIOC 5 // camera I2C SCL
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

                        #define CAM_VFLIP 0   // set 1 if the picture is upside down
                        #define CAM_HMIRROR 0 // set 1 if the picture is mirrored

                        // ---- Optional Wi-Fi viewer --------------------------------------------------
                        #define ENABLE_WIFI_VIEWER true
                        const char *WIFI_SSID = "Galaxy S25"; // ' or ’ both matched
                        const char *WIFI_PASSWORD = "09876543";

                        // ---- Sizes / quality ------------------------------------------------------
                        #define HW_JPEG_FRAMESIZE FRAMESIZE_VGA   // for OV2640-type cameras
                        #define HW_JPEG_QUALITY 12                // 10-63, lower = better
                        #define SOFT_FRAMESIZE FRAMESIZE_QVGA     // for GC2145-type (raw) cameras
                        #define SOFT_JPEG_QUALITY 80              // 0-100, higher = better

                        WebServer server(80);
                        static bool g_wifiOk = false;
                        static bool g_softJpeg = false; // true = ESP32 compresses (GC2145-type)

                        // ============================================================================
                        // Camera start
                        // ============================================================================
                        static camera_config_t base_config() {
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

                        // Raw RGB565 start at one fixed size; true only if complete frames arrive.
                        static bool raw_init(framesize_t size, int xclkMHz) {
                          camera_config_t c = base_config();
                          c.pixel_format = PIXFORMAT_RGB565;
                          c.frame_size = size;
                          c.xclk_freq_hz = xclkMHz * 1000000;
                          esp_err_t err = esp_camera_init(&c);
                          if (err != ESP_OK) {
                            Serial.printf("[CAM] raw %ux%u @ %d MHz: init failed 0x%x\n",
                                          resolution[size].width, resolution[size].height, xclkMHz,
                                          err);
                            return false;
                          }
                          int good = 0;
                          for (int i = 0; i < 3; i++) {
                            camera_fb_t *fb = esp_camera_fb_get();
                            if (fb) {
                              good++;
                              esp_camera_fb_return(fb);
                            }
                          }
                          Serial.printf("[CAM] raw %ux%u @ %d MHz: %d of 3 frames received\n",
                                        resolution[size].width, resolution[size].height, xclkMHz,
                                        good);
                          if (good < 2) {
                            esp_camera_deinit();
                            return false;
                          }
                          return true;
                        }

                        // ---- Diagnostics (only if the camera fails) --------------------------------
                        static int diag_read8(uint8_t addr, uint8_t reg) {
                          Wire.beginTransmission(addr);
                          Wire.write(reg);
                          if (Wire.endTransmission(true) != 0) return -1;
                          if (Wire.requestFrom(addr, (uint8_t)1) != 1) return -1;
                          return Wire.read();
                        }
                        static int diag_read16(uint8_t addr, uint16_t reg) {
                          Wire.beginTransmission(addr);
                          Wire.write(reg >> 8);
                          Wire.write(reg & 0xFF);
                          if (Wire.endTransmission(true) != 0) return -1;
                          if (Wire.requestFrom(addr, (uint8_t)1) != 1) return -1;
                          return Wire.read();
                        }

                        static void camera_diagnostics() {
                          Serial.println("\n[DIAG] --- camera diagnostics ---");

                          // 1. Feed the camera its 20 MHz clock (it won't answer without it)
                          ledc_timer_config_t t = {};
                          t.speed_mode = LEDC_LOW_SPEED_MODE;
                          t.duty_resolution = LEDC_TIMER_1_BIT;
                          t.timer_num = LEDC_TIMER_1;
                          t.freq_hz = 20000000;
                          t.clk_cfg = LEDC_AUTO_CLK;
                          ledc_channel_config_t ch = {};
                          ch.gpio_num = CAM_XCLK;
                          ch.speed_mode = LEDC_LOW_SPEED_MODE;
                          ch.channel = LEDC_CHANNEL_1;
                          ch.timer_sel = LEDC_TIMER_1;
                          ch.duty = 1;
                          bool clockOk =
                              ledc_timer_config(&t) == ESP_OK && ledc_channel_config(&ch) == ESP_OK;
                          Serial.printf("[DIAG] XCLK 20 MHz on GPIO %d: %s\n", CAM_XCLK,
                                        clockOk ? "running" : "FAILED");
                          delay(50);

                          // 2. Idle I2C lines must be HIGH
                          pinMode(CAM_SIOD, INPUT_PULLUP);
                          pinMode(CAM_SIOC, INPUT_PULLUP);
                          delay(2);
                          int sda = digitalRead(CAM_SIOD), scl = digitalRead(CAM_SIOC);
                          Serial.printf("[DIAG] SDA(GPIO %d)=%s  SCL(GPIO %d)=%s\n", CAM_SIOD,
                                        sda ? "HIGH" : "LOW", CAM_SIOC, scl ? "HIGH" : "LOW");
                          if (!sda || !scl)
                            Serial.printf("[DIAG] A camera line is STUCK LOW: reseat the ribbon, "
                                          "make sure nothing else is wired to GPIO %d/%d\n",
                                          CAM_SIOD, CAM_SIOC);

                          // 3. Scan the camera I2C bus and print chip ID registers
                          Wire.begin(CAM_SIOD, CAM_SIOC, 100000);
                          int found = 0;
                          for (uint8_t a = 0x08; a < 0x78; a++) {
                            Wire.beginTransmission(a);
                            if (Wire.endTransmission() != 0) continue;
                            found++;
                            Serial.printf("[DIAG] chip at 0x%02X: F0/F1=%02X %02X (GC2145=21 45)  "
                                          "0A/0B=%02X %02X (OV2640=26 42)  300A/300B=%02X %02X "
                                          "(OV5640=56 40)\n",
                                          a, diag_read8(a, 0xF0) & 0xFF, diag_read8(a, 0xF1) & 0xFF,
                                          diag_read8(a, 0x0A) & 0xFF, diag_read8(a, 0x0B) & 0xFF,
                                          diag_read16(a, 0x300A) & 0xFF,
                                          diag_read16(a, 0x300B) & 0xFF);
                          }
                          if (!found)
                            Serial.printf("[DIAG] NOTHING answers on SDA %d / SCL %d -> wrong pins "
                                          "in the CAMERA PINS block, or ribbon not connected.\n",
                                          CAM_SIOD, CAM_SIOC);
                          Wire.end();
                          ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1, 0);
                          Serial.println("[DIAG] --- end ---\n");
                        }

                        bool camera_begin() {
                          if (psramFound())
                            Serial.printf("[PSRAM] OK - %u KB free\n",
                                          (unsigned)(ESP.getFreePsram() / 1024));
                          else
                            Serial.println("[PSRAM] NOT FOUND -> set Tools > PSRAM to 'OPI PSRAM'");

                          // 1st try: camera makes JPEG itself
                          camera_config_t c = base_config();
                          c.pixel_format = PIXFORMAT_JPEG;
                          c.frame_size = HW_JPEG_FRAMESIZE;
                          esp_err_t err = esp_camera_init(&c);
                          Serial.printf("[CAM] Hardware-JPEG init: %s (0x%x)\n",
                                        err == ESP_OK ? "OK" : "failed", err);

                          sensor_t *s = (err == ESP_OK) ? esp_camera_sensor_get() : nullptr;
                          camera_sensor_info_t *info =
                              s ? esp_camera_sensor_get_info(&s->id) : nullptr;

                          // 2nd try: camera without JPEG (GC2145 etc.) -> raw RGB565 + soft JPEG
                          if (err != ESP_OK || (info && !info->support_jpeg)) {
                            if (err == ESP_OK) {
                              Serial.printf("[CAM] %s has no hardware JPEG -> using raw RGB565 + "
                                            "software JPEG\n",
                                            info ? info->name : "camera");
                              esp_camera_deinit();
                            }
                            static const RawTry tries[] = {
                                {SOFT_FRAMESIZE, 20}, {SOFT_FRAMESIZE, 10}, {FRAMESIZE_QQVGA, 5}};
                            bool ok = false;
                            for (const RawTry &t : tries) {
                              if (raw_init(t.size, t.xclkMHz)) {
                                ok = true;
                                break;
                              }
                            }
                            if (!ok) {
                              Serial.println("[CAM] FAILED: no complete frames at any size.");
                              camera_diagnostics();
                              return false;
                            }
                            g_softJpeg = true;
                            s = esp_camera_sensor_get();
                            info = esp_camera_sensor_get_info(&s->id);
                          }

                          s->set_vflip(s, CAM_VFLIP);
                          s->set_hmirror(s, CAM_HMIRROR);
                          Serial.printf("[CAM] READY: %s (PID 0x%04X), %s\n",
                                        info ? info->name : "unknown", s->id.PID,
                                        g_softJpeg ? "software JPEG" : "hardware JPEG");
                          return true;
                        }

                        // ============================================================================
                        // Capture -> JPEG (hardware or software)
                        // ============================================================================
                        static bool to_jpeg(camera_fb_t *fb, JpegOut &out) {
                          if (fb->format == PIXFORMAT_JPEG) {
                            out = {fb->buf, fb->len, nullptr};
                            return true;
                          }
                          uint8_t *jpg = nullptr;
                          size_t len = 0;
                          if (!frame2jpg(fb, SOFT_JPEG_QUALITY, &jpg, &len)) return false;
                          out = {jpg, len, jpg};
                          return true;
                        }

                        bool test_capture(int n) {
                          uint32_t t0 = millis();
                          camera_fb_t *fb = esp_camera_fb_get();
                          uint32_t tGrab = millis() - t0;
                          if (!fb) {
                            Serial.printf("  Photo %d: FAILED (no frame after %u ms)\n", n,
                                          (unsigned)tGrab);
                            return false;
                          }
                          JpegOut jpg;
                          bool ok = to_jpeg(fb, jpg);
                          uint32_t tTotal = millis() - t0;
                          bool valid = ok && jpg.len > 4 && jpg.buf[0] == 0xFF && jpg.buf[1] == 0xD8;
                          Serial.printf("  Photo %d: %ux%u, JPEG %u bytes, %u ms (%s) -> %s\n", n,
                                        fb->width, fb->height, ok ? (unsigned)jpg.len : 0,
                                        (unsigned)tTotal, g_softJpeg ? "soft" : "hw",
                                        valid ? "OK" : "BAD");
                          if (valid && jpg.len < 2000)
                            Serial.println("     >> Very small image: lens covered / very dark?");
                          if (ok && jpg.owned) free(jpg.owned);
                          esp_camera_fb_return(fb);
                          return valid;
                        }

                        // ============================================================================
                        // Optional Wi-Fi viewer
                        // ============================================================================
                        static String norm(String s) {
                          s.replace("\xE2\x80\x99", "'");
                          s.trim();
                          s.toLowerCase();
                          return s;
                        }

                        void handle_capture() {
                          camera_fb_t *fb = esp_camera_fb_get();
                          if (!fb) {
                            server.send(500, "text/plain", "Camera capture failed");
                            return;
                          }
                          JpegOut jpg;
                          if (!to_jpeg(fb, jpg)) {
                            esp_camera_fb_return(fb);
                            server.send(500, "text/plain", "JPEG conversion failed");
                            return;
                          }
                          server.sendHeader("Cache-Control", "no-store");
                          server.setContentLength(jpg.len);
                          server.send(200, "image/jpeg", "");
                          server.client().write(jpg.buf, jpg.len);
                          if (jpg.owned) free(jpg.owned);
                          esp_camera_fb_return(fb);
                        }

                        void wifi_start() {
                          WiFi.mode(WIFI_STA);
                          WiFi.setSleep(false);
                          String ssid = WIFI_SSID;
                          int n = WiFi.scanNetworks();
                          for (int i = 0; i < n; i++) {
                            if (norm(WiFi.SSID(i)) == norm(WIFI_SSID)) {
                              ssid = WiFi.SSID(i);
                              break;
                            }
                          }
                          WiFi.scanDelete();
                          Serial.printf("[WiFi] Connecting to '%s'", ssid.c_str());
                          WiFi.begin(ssid.c_str(), WIFI_PASSWORD);
                          uint32_t t0 = millis();
                          while (WiFi.status() != WL_CONNECTED && millis() - t0 < 15000) {
                            delay(500);
                            Serial.print(".");
                          }
                          Serial.println();
                          g_wifiOk = WiFi.status() == WL_CONNECTED;
                          if (!g_wifiOk) {
                            Serial.println("[WiFi] Not connected - viewer disabled.");
                            return;
                          }
                          server.on("/", []() {
                            server.send(200, "text/html",
                                        "<html><head><meta name=viewport "
                                        "content='width=device-width'><title>Camera Test</title>"
                                        "</head><body style='background:#111;color:#eee;"
                                        "font-family:sans-serif;text-align:center'>"
                                        "<h3>ESP32 Camera Test</h3>"
                                        "<img id=i style='max-width:100%' src='/capture'>"
                                        "<script>const i=document.getElementById('i');"
                                        "i.onload=i.onerror=()=>setTimeout(()=>{i.src='/capture?'+"
                                        "Date.now()},1000)</script></body></html>");
                          });
                          server.on("/capture", handle_capture);
                          server.begin();
                          Serial.printf("[WiFi] Open  http://%s/  in a browser on the same hotspot "
                                        "to SEE the camera.\n",
                                        WiFi.localIP().toString().c_str());
                        }

                        // ============================================================================
                        void setup() {
                          Serial.begin(115200);
                          delay(1000);
                          Serial.println("\n=========== ESP32-S3 CAMERA TEST ===========");
                          Serial.printf("Pins: XCLK=%d SDA=%d SCL=%d VSYNC=%d HREF=%d PCLK=%d\n",
                                        CAM_XCLK, CAM_SIOD, CAM_SIOC, CAM_VSYNC, CAM_HREF, CAM_PCLK);

                          if (!camera_begin()) {
                            Serial.println(">> CAMERA TEST FAILED. See diagnostics above.");
                            while (true) delay(1000);
                          }

                          Serial.println("\n[CAM] Taking 5 test photos...");
                          esp_camera_fb_return(esp_camera_fb_get()); // discard first (exposure)
                          int ok = 0;
                          for (int i = 1; i <= 5; i++) {
                            if (test_capture(i)) ok++;
                            delay(300);
                          }
                          Serial.printf("\n>> RESULT: %d/5 photos OK -> %s\n\n", ok,
                                        ok == 5  ? "CAMERA WORKS!"
                                        : ok > 0 ? "UNSTABLE (loose wire / power)"
                                                : "CAMERA FAILED");

                          if (ENABLE_WIFI_VIEWER) wifi_start();
                          Serial.println("Command: c = capture one photo");
                        }

                        void loop() {
                          if (g_wifiOk) server.handleClient();
                          while (Serial.available()) {
                            if (Serial.read() == 'c') test_capture(0);
                          }
                          delay(2);
                        }
