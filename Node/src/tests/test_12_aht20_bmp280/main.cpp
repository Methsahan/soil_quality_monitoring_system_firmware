#include <Arduino.h>
// =====================================================================
//  NODE TEST 12 - AHT20 + BMP280 combo board (U9) - humidity inside the head
//
//  Board order VCC GND SCL SDA - check your module's print before plugging in.
//  AHT20 0x38, BMP280 0x77 (or 0x76).
//  Test plan: sealed box with a wet towel -> warning (RH > 85 %) before 90 %.
// =====================================================================
#include <Wire.h>
#include <Adafruit_AHTX0.h>
#include <Adafruit_BMP280.h>

Adafruit_AHTX0 aht;
Adafruit_BMP280 bmp;
bool ahtOk, bmpOk;

void setup() {
  pinMode(10, OUTPUT); digitalWrite(10, LOW);
  Serial.begin(115200); delay(1500);
  Serial.println("\n=== NODE TEST 12: AHT20 + BMP280 ===");
  Wire.begin(8, 9);
  ahtOk = aht.begin();
  bmpOk = bmp.begin(0x77);
  if (!bmpOk) bmpOk = bmp.begin(0x76);
  Serial.printf("AHT20 %s, BMP280 %s\n", ahtOk ? "OK" : "MISSING", bmpOk ? "OK" : "MISSING");
  if (bmpOk) bmp.setSampling(Adafruit_BMP280::MODE_FORCED, Adafruit_BMP280::SAMPLING_X2,
                             Adafruit_BMP280::SAMPLING_X16, Adafruit_BMP280::FILTER_OFF);
}

void loop() {
  if (ahtOk) {
    sensors_event_t h, t;
    aht.getEvent(&h, &t);
    Serial.printf("AHT20  %.2f C  %.1f %%RH %s   ", t.temperature, h.relative_humidity, h.relative_humidity > 85 ? "HUMID WARNING" : "");
  }
  if (bmpOk && bmp.takeForcedMeasurement())
    Serial.printf("BMP280  %.2f C  %.2f hPa", bmp.readTemperature(), bmp.readPressure() / 100.0f);
  Serial.println();
  delay(2000);
}
