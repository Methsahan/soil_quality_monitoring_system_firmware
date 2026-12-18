#include <Arduino.h>
// =====================================================================
//  GATEWAY TEST 03 - OLED on J4 (GND VCC SCL SDA)
//  Some OLED modules swap GND and VCC: check the labels before plugging in.
//  OLED_SH1106 = 1 for a 1.3" SH1106 (your bench receiver), 0 for a 0.96" SSD1306.
//  If the picture is shifted by 2 pixels / has a noise column, flip the setting.
// =====================================================================
#include <Wire.h>
#include <U8g2lib.h>

#define OLED_SH1106 1

#if OLED_SH1106
U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE);
#else
U8G2_SSD1306_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE);
#endif

void setup() {
  pinMode(7, OUTPUT); digitalWrite(7, HIGH);
  pinMode(10, OUTPUT); digitalWrite(10, HIGH);
  pinMode(21, OUTPUT); digitalWrite(21, HIGH);
  pinMode(20, OUTPUT); digitalWrite(20, LOW);
  Serial.begin(115200); delay(1500);
  Serial.println("\n=== GATEWAY TEST 03: OLED ===");
  Wire.begin(8, 9);
  u8g2.begin();
}

void loop() {
  static int frame = 0;
  u8g2.clearBuffer();
  u8g2.drawFrame(0, 0, 128, 64);                  // the border must be complete on all 4 sides
  u8g2.setFont(u8g2_font_6x10_tf);
  u8g2.drawStr(4, 14, "SMS gateway OLED test");
  u8g2.drawStr(4, 28, OLED_SH1106 ? "driver: SH1106" : "driver: SSD1306");
  char b[24]; snprintf(b, sizeof(b), "frame %d", frame++);
  u8g2.drawStr(4, 42, b);
  u8g2.drawBox(4 + (frame % 100), 50, 20, 8);     // moving block
  u8g2.sendBuffer();
  delay(100);
}
