// ============================================================================
// MAX98357A Speaker Test (ESP32-S3) — results in Serial Monitor @ 115200
// ----------------------------------------------------------------------------
// Wiring (NEW pins - do not clash with the camera, which uses
//         4,5,6,7,8,9,10,11,12,13,15,16,17,18):
//   MAX98357A BCLK -> GPIO 41
//   MAX98357A LRC  -> GPIO 42
//   MAX98357A DIN  -> GPIO 40
//   MAX98357A VIN  -> 5V   (3.3V works too, but quieter)
//   MAX98357A GND  -> GND
//   MAX98357A SD   -> leave unconnected (or to VIN) = amplifier ON
//   MAX98357A GAIN -> leave unconnected (9 dB)
//   Speaker + / -  -> the two speaker terminals on the amp
//
// What it does (repeats forever):
//   1. Beep at 440 Hz
//   2. Beep at 880 Hz
//   3. Beep at 1760 Hz
//   4. Rising sweep 200 Hz -> 3000 Hz
//   5. Short melody
//   6. 2 s of silence
//
// Serial commands (type in Serial Monitor and press Enter):
//   +  = louder        -  = quieter
//   p  = pause/resume  b  = single beep
// ============================================================================

#include <Arduino.h>
#include <driver/i2s.h>
#include <math.h>

#define SPK_BCLK 41
#define SPK_LRC 42
#define SPK_DIN 40

#define I2S_PORT I2S_NUM_1
#define SAMPLE_RATE 16000

static int g_volume = 8000; // amplitude (max 32767)
static bool g_paused = false;

bool speaker_init() {
  i2s_config_t cfg = {};
  cfg.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX);
  cfg.sample_rate = SAMPLE_RATE;
  cfg.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  cfg.channel_format = I2S_CHANNEL_FMT_ONLY_LEFT; // same as EVA sketch
  cfg.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  cfg.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
  cfg.dma_buf_count = 8;
  cfg.dma_buf_len = 256;
  cfg.use_apll = false;
  cfg.tx_desc_auto_clear = true; // output silence when no data
  cfg.fixed_mclk = 0;

  i2s_pin_config_t pins = {};
  pins.mck_io_num = I2S_PIN_NO_CHANGE;
  pins.bck_io_num = SPK_BCLK;
  pins.ws_io_num = SPK_LRC;
  pins.data_out_num = SPK_DIN;
  pins.data_in_num = I2S_PIN_NO_CHANGE;

  esp_err_t e = i2s_driver_install(I2S_PORT, &cfg, 0, NULL);
  if (e != ESP_OK) {
    Serial.printf("[SPK] i2s_driver_install FAILED: 0x%x\n", e);
    return false;
  }
  e = i2s_set_pin(I2S_PORT, &pins);
  if (e != ESP_OK) {
    Serial.printf("[SPK] i2s_set_pin FAILED: 0x%x\n", e);
    return false;
  }
  i2s_zero_dma_buffer(I2S_PORT);
  return true;
}

// Writes samples to the amp and reports problems
static size_t g_totalWritten = 0;
static uint32_t g_writeErrors = 0;

void write_samples(const int16_t *buf, size_t count) {
  size_t written = 0;
  esp_err_t e = i2s_write(I2S_PORT, buf, count * sizeof(int16_t), &written,
                          pdMS_TO_TICKS(500));
  if (e != ESP_OK || written != count * sizeof(int16_t)) {
    g_writeErrors++;
  }
  g_totalWritten += written;
}

// Plays a sine tone (with short fade in/out to avoid clicks)
void play_tone(float freq, uint32_t ms) {
  static int16_t buf[256];
  const uint32_t total = (uint32_t)SAMPLE_RATE * ms / 1000;
  const uint32_t fade = SAMPLE_RATE / 100; // 10 ms
  float phase = 0, step = 2.0f * PI * freq / SAMPLE_RATE;
  uint32_t n = 0;
  while (n < total) {
    size_t cnt = min((uint32_t)256, total - n);
    for (size_t i = 0; i < cnt; i++, n++) {
      float env = 1.0f;
      if (n < fade) env = (float)n / fade;
      else if (n > total - fade) env = (float)(total - n) / fade;
      buf[i] = (int16_t)(g_volume * env * sinf(phase));
      phase += step;
      if (phase > 2.0f * PI) phase -= 2.0f * PI;
    }
    write_samples(buf, cnt);
  }
}

// Frequency sweep from f1 to f2
void play_sweep(float f1, float f2, uint32_t ms) {
  static int16_t buf[256];
  const uint32_t total = (uint32_t)SAMPLE_RATE * ms / 1000;
  float phase = 0;
  uint32_t n = 0;
  while (n < total) {
    size_t cnt = min((uint32_t)256, total - n);
    for (size_t i = 0; i < cnt; i++, n++) {
      float f = f1 + (f2 - f1) * ((float)n / total);
      buf[i] = (int16_t)(g_volume * sinf(phase));
      phase += 2.0f * PI * f / SAMPLE_RATE;
      if (phase > 2.0f * PI) phase -= 2.0f * PI;
    }
    write_samples(buf, cnt);
  }
}

void play_silence(uint32_t ms) {
  static int16_t buf[256] = {0};
  uint32_t total = (uint32_t)SAMPLE_RATE * ms / 1000;
  while (total > 0) {
    size_t cnt = min((uint32_t)256, total);
    write_samples(buf, cnt);
    total -= cnt;
  }
}

void play_melody() {
  const float notes[] = {523.25f, 587.33f, 659.25f, 698.46f,
                         783.99f, 880.00f, 987.77f, 1046.5f}; // C5..C6
  for (float f : notes) {
    play_tone(f, 150);
    play_silence(30);
  }
}

void handle_serial() {
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '+') {
      g_volume = min(g_volume + 3000, 30000);
      Serial.printf("[SPK] Volume: %d\n", g_volume);
    } else if (c == '-') {
      g_volume = max(g_volume - 3000, 1000);
      Serial.printf("[SPK] Volume: %d\n", g_volume);
    } else if (c == 'p') {
      g_paused = !g_paused;
      Serial.println(g_paused ? "[SPK] Paused" : "[SPK] Resumed");
    } else if (c == 'b') {
      Serial.println("[SPK] Beep!");
      play_tone(1000, 300);
    }
  }
}

void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("\n=========== MAX98357A SPEAKER TEST ===========");
  Serial.printf("BCLK=GPIO%d  LRC=GPIO%d  DIN=GPIO%d  VIN=5V  GND=GND\n",
                SPK_BCLK, SPK_LRC, SPK_DIN);
  Serial.println("Commands: + louder | - quieter | p pause | b beep");

  if (!speaker_init()) {
    Serial.println("[SPK] Init FAILED - stopping.");
    while (true) delay(1000);
  }
  Serial.println("[SPK] I2S started at 16 kHz, 16-bit.\n");
}

void loop() {
  handle_serial();
  if (g_paused) {
    play_silence(50);
    return;
  }

  g_totalWritten = 0;
  g_writeErrors = 0;

  Serial.println("[SPK] 1) Beep 440 Hz (low)");
  play_tone(440, 500);
  play_silence(200);
  handle_serial();

  Serial.println("[SPK] 2) Beep 880 Hz (medium)");
  play_tone(880, 500);
  play_silence(200);
  handle_serial();

  Serial.println("[SPK] 3) Beep 1760 Hz (high)");
  play_tone(1760, 500);
  play_silence(200);
  handle_serial();

  Serial.println("[SPK] 4) Sweep 200 -> 3000 Hz");
  play_sweep(200, 3000, 1500);
  play_silence(200);
  handle_serial();

  Serial.println("[SPK] 5) Melody");
  play_melody();

  Serial.printf("[SPK] Cycle done: %u bytes sent to amp, %u write errors\n",
                (unsigned)g_totalWritten, (unsigned)g_writeErrors);
  if (g_writeErrors > 0) {
    Serial.println("   >> I2S write errors: driver problem (check pins / "
                   "other code using I2S_NUM_1).");
  } else {
    Serial.println("   >> ESP32 is sending audio OK. If you hear NOTHING:");
    Serial.printf("      - Check DIN=GPIO%d, BCLK=GPIO%d, LRC=GPIO%d (not "
                  "swapped)\n",
                  SPK_DIN, SPK_BCLK, SPK_LRC);
    Serial.println("      - VIN to 5V and GND connected (common GND!)");
    Serial.println("      - SD pin must NOT be connected to GND (that mutes "
                   "the amp)");
    Serial.println("      - Speaker wires on the amp's + / - screw terminal");
  }
  Serial.println("[SPK] Waiting 2 s...\n");
  play_silence(2000);
}
