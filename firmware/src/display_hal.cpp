#include "display_hal.h"
#include "config.h"
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

static Adafruit_SSD1306 oled(OLED_WIDTH, OLED_HEIGHT, &Wire, -1);
static bool g_oledReady = false;

bool display_init() {
    // Initialize I2C on exact user-specified pins: SDA = GPIO 8, SCL = GPIO 9
    Wire.begin(OLED_SDA_PIN, OLED_SCL_PIN);

    if (!oled.begin(SSD1306_SWITCHCAPVCC, OLED_I2C_ADDR)) {
        Serial.println("[OLED] SSD1306 allocation/init failed on SDA=8, SCL=9!");
        g_oledReady = false;
        return false;
    }

    g_oledReady = true;
    oled.clearDisplay();
    oled.setTextColor(SSD1306_WHITE);
    oled.setTextSize(1);
    oled.setCursor(0, 0);
    oled.println("EVA AI Assistant");
    oled.println("----------------");
    oled.println("OLED: GPIO 8/9 OK");
    oled.println("Mic : GPIO 4/5/6");
    oled.println("Amp : GPIO 12/13/14");
    oled.display();

    Serial.println("[OLED] Initialized on SDA=GPIO8, SCL=GPIO9.");
    return true;
}

void display_show_status(const char* title, const char* subtitle) {
    if (!g_oledReady) return;
    oled.clearDisplay();
    oled.setTextColor(SSD1306_WHITE);
    oled.setTextSize(1);
    oled.setCursor(0, 0);
    oled.println("EVA AI Assistant");
    oled.println("--------------------");
    oled.setCursor(0, 22);
    oled.println(title);
    if (subtitle && strlen(subtitle) > 0) {
        oled.setCursor(0, 38);
        oled.println(subtitle);
    }
    oled.display();
}

void display_show_conversation(const String& query, const String& reply) {
    if (!g_oledReady) return;
    oled.clearDisplay();
    oled.setTextColor(SSD1306_WHITE);
    oled.setTextSize(1);
    oled.setCursor(0, 0);

    String qShort = query;
    if (qShort.length() > 38) {
        qShort = qShort.substring(0, 38) + "..";
    }
    oled.print("Q: ");
    oled.println(qShort);
    oled.println("--------------------");

    String rShort = reply;
    if (rShort.length() > 100) {
        rShort = rShort.substring(0, 100) + "..";
    }
    oled.print("A: ");
    oled.println(rShort);
    oled.display();
}
