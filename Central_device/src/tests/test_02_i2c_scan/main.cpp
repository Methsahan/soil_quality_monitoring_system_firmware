#include <Arduino.h>
// =====================================================================
//  GATEWAY TEST 02 - I2C scan (SDA GPIO8, SCL GPIO9, R3/R4 4.7k pull-ups)
//  Expected: 0x38 AHT20, 0x3C OLED, 0x53 ADXL345, 0x57 AT24C32 (ZS-042),
//            0x68 DS3231, 0x76/0x77 BMP280
//  Results on Serial and on the OLED (J4) - if the OLED itself is missing,
//  use Serial.
// =====================================================================
#include <Wire.h>
#include "../oled_status.h"

const char* name(uint8_t a) {
  switch (a) {
    case 0x38: return "AHT20";
    case 0x3C: case 0x3D: return "OLED";
    case 0x53: return "ADXL345";
    case 0x57: return "AT24C32 EEPROM (on the DS3231 board)";
    case 0x68: return "DS3231 RTC";
    case 0x76: case 0x77: return "BMP280";
    default: return "unexpected";
  }
}

void setup() {
  pinMode(7, OUTPUT); digitalWrite(7, HIGH);
  pinMode(10, OUTPUT); digitalWrite(10, HIGH);
  pinMode(21, OUTPUT); digitalWrite(21, HIGH);
  pinMode(20, OUTPUT); digitalWrite(20, LOW);
  Serial.begin(115200); delay(1500);
  Serial.println("\n=== GATEWAY TEST 02: I2C scan ===");
  Wire.begin(8, 9);
  oledBegin("T02 I2C scan");
}

void loop() {
  Wire.setClock(100000);
  bool f[128] = {false}; int n = 0;
  char hex[2][OLED_COLS + 1] = {"", ""};
  for (uint8_t a = 1; a < 127; a++) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) {
      f[a] = true;
      if (n < 14) { char* r = hex[n / 7]; snprintf(r + strlen(r), sizeof(hex[0]) - strlen(r), "%02X ", a); }
      n++;
      Serial.printf("  0x%02X %s\n", a, name(a));
    }
  }
  char miss[OLED_COLS + 1] = "";
  auto check = [&](bool found, const char* serialName, const char* shortName) {
    if (found) return;
    Serial.printf("  MISSING %s\n", serialName);
    strncat(miss, shortName, sizeof(miss) - strlen(miss) - 1);
  };
  check(f[0x38], "AHT20", "AHT ");
  check(f[0x3C] || f[0x3D], "OLED", "OLED ");
  check(f[0x53], "ADXL345", "ADXL ");
  check(f[0x68], "DS3231", "RTC ");
  check(f[0x76] || f[0x77], "BMP280", "BMP ");
  Serial.printf("%d device(s)\n\n", n);

  oledSet(0, "%d device(s) found", n);
  oledSet(1, "%s", hex[0]);
  oledSet(2, "%s", hex[1]);
  oledSet(3, "%s", miss[0] ? "MISSING:" : "All expected found");
  oledSet(4, "%s", miss);
  oledShow();
  delay(5000);
}
