// ============================================================================
// INMP441 Microphone Test (ESP32-S3) — results in Serial Monitor @ 115200
// ----------------------------------------------------------------------------
// Wiring (same as main EVA sketch):
//   INMP441 SCK -> GPIO 4
//   INMP441 WS  -> GPIO 5
//   INMP441 SD  -> GPIO 6
//   INMP441 VDD -> 3.3V   (NOT 5V)
//   INMP441 GND -> GND
//   INMP441 L/R -> GND    (= LEFT channel)
//
// What you will see:
//   - A live level bar for LEFT and RIGHT channels (~10 times per second)
//   - Every 2 s an automatic diagnosis (OK / no data / wrong channel / etc.)
// Talk, clap or blow on the mic: the bar should jump up.
// Tip: Tools -> Serial Plotter also works (prints "L:<dB> R:<dB>" lines).
// ============================================================================

#include <Arduino.h>
#include <driver/i2s.h>
#include <math.h>

#define MIC_SCK 4
#define MIC_WS 5
#define MIC_SD 6

#define I2S_PORT I2S_NUM_0
#define SAMPLE_RATE 16000
#define FRAMES_PER_READ 256 // 256 stereo frames = 16 ms

static int32_t g_buf[FRAMES_PER_READ * 2]; // L,R,L,R,...

// Window statistics (~100 ms)
struct ChanStats {
  double sumSq = 0;
  int32_t peak = 0;
  int32_t minV = INT32_MAX;
  int32_t maxV = INT32_MIN;
  uint32_t count = 0;
  uint32_t zeros = 0;
  void reset() { *this = ChanStats(); }
  void add(int32_t v) {
    sumSq += (double)v * v;
    int32_t a = abs(v);
    if (a > peak) peak = a;
    if (v < minV) minV = v;
    if (v > maxV) maxV = v;
    if (v == 0) zeros++;
    count++;
  }
  double rms() const { return count ? sqrt(sumSq / count) : 0; }
  // dBFS relative to 24-bit full scale
  double dbfs() const {
    double r = rms();
    return r < 1 ? -120.0 : 20.0 * log10(r / 8388608.0);
  }
};

static ChanStats L, R;          // current ~100 ms window
static double g_diagMaxL = -120, g_diagMaxR = -120, g_diagMinL = 0,
              g_diagMinR = 0;   // over 2 s
static uint32_t g_diagZeroL = 0, g_diagZeroR = 0, g_diagCount = 0;
static bool g_diagAllSameL = true, g_diagAllSameR = true;
static int32_t g_firstL = 0, g_firstR = 0;
static bool g_haveFirst = false;

static uint32_t g_lastPrint = 0, g_lastDiag = 0;
static uint32_t g_totalReads = 0, g_readErrors = 0;

bool mic_init() {
  i2s_config_t cfg = {};
  cfg.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX);
  cfg.sample_rate = SAMPLE_RATE;
  cfg.bits_per_sample = I2S_BITS_PER_SAMPLE_32BIT; // INMP441 = 24-bit in 32
  cfg.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT; // read BOTH channels
  cfg.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  cfg.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
  cfg.dma_buf_count = 8;
  cfg.dma_buf_len = 256;
  cfg.use_apll = false;
  cfg.tx_desc_auto_clear = false;
  cfg.fixed_mclk = 0;

  i2s_pin_config_t pins = {};
  pins.mck_io_num = I2S_PIN_NO_CHANGE;
  pins.bck_io_num = MIC_SCK;
  pins.ws_io_num = MIC_WS;
  pins.data_out_num = I2S_PIN_NO_CHANGE;
  pins.data_in_num = MIC_SD;

  esp_err_t e = i2s_driver_install(I2S_PORT, &cfg, 0, NULL);
  if (e != ESP_OK) {
    Serial.printf("[MIC] i2s_driver_install FAILED: 0x%x\n", e);
    return false;
  }
  e = i2s_set_pin(I2S_PORT, &pins);
  if (e != ESP_OK) {
    Serial.printf("[MIC] i2s_set_pin FAILED: 0x%x\n", e);
    return false;
  }
  i2s_zero_dma_buffer(I2S_PORT);
  return true;
}

// Text bar: -90 dB .. -20 dB mapped to 0..30 chars
String level_bar(double db) {
  const int W = 30;
  int n = (int)((db + 90.0) / 70.0 * W);
  n = constrain(n, 0, W);
  String s = "|";
  for (int i = 0; i < W; i++) s += (i < n) ? '#' : ' ';
  s += "|";
  return s;
}

void print_diagnosis() {
  Serial.println("\n------------------- DIAGNOSIS (last 2 s) -------------------");
  Serial.printf("I2S reads: %u, errors: %u\n", (unsigned)g_totalReads,
                (unsigned)g_readErrors);
  Serial.printf("LEFT : quiet %.1f dB, loudest %.1f dB, zero samples %u%%\n",
                g_diagMinL, g_diagMaxL,
                g_diagCount ? (unsigned)(100 * g_diagZeroL / g_diagCount) : 0);
  Serial.printf("RIGHT: quiet %.1f dB, loudest %.1f dB, zero samples %u%%\n",
                g_diagMinR, g_diagMaxR,
                g_diagCount ? (unsigned)(100 * g_diagZeroR / g_diagCount) : 0);

  bool deadL = g_diagAllSameL || g_diagMaxL < -100;
  bool deadR = g_diagAllSameR || g_diagMaxR < -100;

  if (g_totalReads == 0 || g_readErrors == g_totalReads) {
    Serial.println(">> FAIL: I2S not delivering data. Check SCK=GPIO4, WS=GPIO5.");
  } else if (deadL && deadR) {
    Serial.println(">> FAIL: NO SIGNAL on either channel (all zeros / stuck).");
    Serial.println("   - Check SD -> GPIO 6 wire");
    Serial.println("   - Check VDD -> 3.3V and GND");
    Serial.println("   - Check SCK -> GPIO 4 and WS -> GPIO 5 (not swapped)");
    Serial.println("   - Mic may be damaged (INMP441 is sensitive to 5V)");
  } else if (!deadL && deadR) {
    Serial.println(">> OK: Mic is on the LEFT channel (L/R -> GND). "
                   "Matches the EVA sketch.");
  } else if (deadL && !deadR) {
    Serial.println(">> WARNING: Mic is on the RIGHT channel (L/R pin is "
                   "HIGH/floating).");
    Serial.println("   Connect INMP441 L/R pin to GND, or the EVA sketch "
                   "will record silence.");
  } else {
    Serial.println(">> OK: Signal on both channels (L/R pin may be floating; "
                   "tie it to GND).");
  }

  double loud = max(g_diagMaxL, g_diagMaxR);
  if (!(deadL && deadR)) {
    if (loud - max(g_diagMinL, g_diagMinR) < 6)
      Serial.println("   Tip: level barely changes. Speak/clap close to the "
                     "mic hole to confirm it reacts.");
    else
      Serial.println("   Mic REACTS to sound. 👍");
  }
  Serial.println("-------------------------------------------------------------\n");

  // reset 2 s stats
  g_diagMaxL = g_diagMaxR = -120;
  g_diagMinL = g_diagMinR = 0;
  g_diagZeroL = g_diagZeroR = g_diagCount = 0;
  g_diagAllSameL = g_diagAllSameR = true;
  g_haveFirst = false;
  g_totalReads = g_readErrors = 0;
}

void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("\n=========== INMP441 MIC TEST ===========");
  Serial.println("SCK=GPIO4  WS=GPIO5  SD=GPIO6  L/R=GND  VDD=3.3V");
  if (!mic_init()) {
    Serial.println("[MIC] Init failed - stopping.");
    while (true) delay(1000);
  }
  Serial.println("[MIC] I2S started. Talk / clap near the mic...\n");
  delay(300); // let the mic settle (INMP441 needs ~85 ms after clock start)
  g_lastPrint = g_lastDiag = millis();
}

void loop() {
  size_t bytesRead = 0;
  esp_err_t e = i2s_read(I2S_PORT, g_buf, sizeof(g_buf), &bytesRead,
                         pdMS_TO_TICKS(200));
  g_totalReads++;
  if (e != ESP_OK || bytesRead == 0) {
    g_readErrors++;
  } else {
    size_t samples = bytesRead / sizeof(int32_t);
    for (size_t i = 0; i + 1 < samples; i += 2) {
      // 24-bit data is left-aligned in 32-bit slot -> shift down
      int32_t r = g_buf[i] >> 8;     // slot 0
      int32_t l = g_buf[i + 1] >> 8; // slot 1
      // Note: on ESP32 the legacy driver puts RIGHT in slot 0, LEFT in slot 1
      L.add(l);
      R.add(r);
      if (!g_haveFirst) {
        g_firstL = l;
        g_firstR = r;
        g_haveFirst = true;
      } else {
        if (l != g_firstL) g_diagAllSameL = false;
        if (r != g_firstR) g_diagAllSameR = false;
      }
      if (l == 0) g_diagZeroL++;
      if (r == 0) g_diagZeroR++;
      g_diagCount++;
    }
  }

  uint32_t now = millis();
  if (now - g_lastPrint >= 100) {
    g_lastPrint = now;
    double dl = L.dbfs(), dr = R.dbfs();
    if (dl > g_diagMaxL) g_diagMaxL = dl;
    if (dr > g_diagMaxR) g_diagMaxR = dr;
    if (g_diagMinL == 0 || dl < g_diagMinL) g_diagMinL = dl;
    if (g_diagMinR == 0 || dr < g_diagMinR) g_diagMinR = dr;

    Serial.printf("L:%6.1f R:%6.1f   LEFT %s pk %7ld   RIGHT %s pk %7ld\n",
                  dl, dr, level_bar(dl).c_str(), (long)L.peak,
                  level_bar(dr).c_str(), (long)R.peak);
    L.reset();
    R.reset();
  }

  if (now - g_lastDiag >= 2000) {
    g_lastDiag = now;
    print_diagnosis();
  }
}
