#include <Arduino.h>
// =====================================================================
//  NODE TEST 02 - I2C bus scan (SDA GPIO8, SCL GPIO9, 4.7k pull-ups R20/R21)
//
//  Expected on the node:
//    0x38 AHT20        (U9)
//    0x48 ADS1115 #1   (U6, ADDR -> GND)
//    0x49 ADS1115 #2   (U7, ADDR -> 3V3)
//    0x53 ADXL345      (U8, SDO -> GND)
//    0x76/0x77 BMP280  (U9)
//  All I2C parts sit on the always-on 3V3 rail, so the sensor switch
//  (SENS_EN) does not change the list. The scan repeats every 5 s.
// =====================================================================
#include <Wire.h>

#define PIN_SENS_EN 1
#define PIN_SDA 8
#define PIN_SCL 9

const char* name(uint8_t a) {
  switch (a) {
    case 0x38: return "AHT20";
    case 0x48: return "ADS1115 #1 (NTC, pH, VSENSE, SHUNT)";
    case 0x49: return "ADS1115 #2 (M1, M2, EC_RA, LEAK)";
    case 0x53: return "ADXL345";
    case 0x76: case 0x77: return "BMP280";
    default: return "unexpected";
  }
}

void setup() {
  pinMode(10, OUTPUT); digitalWrite(10, LOW);          // heater off
  pinMode(PIN_SENS_EN, OUTPUT); digitalWrite(PIN_SENS_EN, HIGH);
  Serial.begin(115200); delay(1500);
  Serial.println("\n=== NODE TEST 02: I2C scan ===");
  Wire.begin(PIN_SDA, PIN_SCL);
  Wire.setClock(100000);
}

void loop() {
  const uint8_t expected[] = {0x38, 0x48, 0x49, 0x53};
  bool found[128] = {false};
  int n = 0;
  for (uint8_t a = 1; a < 127; a++) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) { found[a] = true; n++; Serial.printf("  0x%02X  %s\n", a, name(a)); }
  }
  for (uint8_t a : expected) if (!found[a]) Serial.printf("  MISSING 0x%02X %s\n", a, name(a));
  if (!found[0x76] && !found[0x77]) Serial.println("  MISSING BMP280 (0x76/0x77)");
  Serial.printf("%d device(s)\n\n", n);
  delay(5000);
}
