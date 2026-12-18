#include <Arduino.h>
// =====================================================================
//  GATEWAY TEST 06 - AHT20 + BMP280 (U6) - humidity inside the box
//  Board order VCC GND SCL SDA. Warning in gateway_main above 85 %RH.
//  Results on Serial and on the OLED (J4).
// =====================================================================
#include <Wire.h>
#include <Adafruit_AHTX0.h>
#include <Adafruit_BMP280.h>
#include "../oled_status.h"

#define RH_WARN 85.0f   // same as BOX_RH_WARN in gateway_main

Adafruit_AHTX0 aht;
Adafruit_BMP280 bmp;
bool ahtOk, bmpOk;

void setup() {
  pinMode(7, OUTPUT); digitalWrite(7, HIGH);
  pinMode(10, OUTPUT); digitalWrite(10, HIGH);
  pinMode(21, OUTPUT); digitalWrite(21, HIGH);
  pinMode(20, OUTPUT); digitalWrite(20, LOW);
  Serial.begin(115200); delay(1500);
  Serial.println("\n=== GATEWAY TEST 06: AHT20 + BMP280 ===");
  Wire.begin(8, 9);
  oledBegin("T06 AHT20 + BMP280");
  ahtOk = aht.begin();
  bmpOk = bmp.begin(0x77) || bmp.begin(0x76);
  Serial.printf("AHT20 %s, BMP280 %s\n", ahtOk ? "OK" : "MISSING", bmpOk ? "OK" : "MISSING");
  if (bmpOk) bmp.setSampling(Adafruit_BMP280::MODE_FORCED, Adafruit_BMP280::SAMPLING_X2,
                             Adafruit_BMP280::SAMPLING_X16, Adafruit_BMP280::FILTER_OFF);
}

void loop() {
  bool humid = false;
  if (ahtOk) {
    sensors_event_t h, t; aht.getEvent(&h, &t);
    Serial.printf("AHT20 %.2f C %.1f %%RH   ", t.temperature, h.relative_humidity);
    oledSet(0, "AHT20  %.2f C", t.temperature);
    oledSet(1, "       %.1f %%RH", h.relative_humidity);
    humid = h.relative_humidity > RH_WARN;
  } else { oledSet(0, "AHT20  MISSING"); oledSet(1, ""); }

  if (bmpOk && bmp.takeForcedMeasurement()) {
    float t = bmp.readTemperature(), p = bmp.readPressure() / 100.0f;
    Serial.printf("BMP280 %.2f C %.2f hPa", t, p);
    oledSet(2, "BMP280 %.2f C", t);
    oledSet(3, "       %.2f hPa", p);
  } else { oledSet(2, "%s", bmpOk ? "BMP280 READ FAIL" : "BMP280 MISSING"); oledSet(3, ""); }
  Serial.println();

  oledSet(4, "%s", humid ? "RH > 85%: WARNING" : "");
  oledShow();
  delay(2000);
}
