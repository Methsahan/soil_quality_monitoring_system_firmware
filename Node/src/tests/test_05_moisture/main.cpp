#include <Arduino.h>
// =====================================================================
//  NODE TEST 05 - capacitive moisture sensors (J5 M1 10 cm, J6 M2 25 cm)
//
//  AOUT -> ADS1115 #2 A0 (M1) / A1 (M2). Sensors run from 3V3_SW.
//  Re-pin the sensor cable by NAME: board order is 3V3_SW, GND, AOUT.
//
//  Calibration (saved in NVS "smscal", used by node_main):
//    d1 / d2    sensor 1 / 2 in dry air  -> m1_dry / m2_dry
//    w1 / w2    sensor 1 / 2 in water up to the line -> m1_wet / m2_wet
//    th <a> <b> volumetric water content from the bucket test:
//               theta = a * (M2 index / 100) + b      (m3/m3)
//  Index: 0 % = dry air, 100 % = water.
// =====================================================================
#include <Wire.h>
#include <Adafruit_ADS1X15.h>
#include <Preferences.h>

#define PIN_SENS_EN 1
Adafruit_ADS1115 ads;
float dry[2], wet[2], thA, thB;

float rd(int ch) { ads.setGain(GAIN_ONE); long s = 0; for (int i = 0; i < 16; i++) s += ads.readADC_SingleEnded(ch); return ads.computeVolts(s / 16); }

void load() {
  Preferences p; p.begin("smscal", true);
  dry[0] = p.getFloat("m1_dry", 2.30f); wet[0] = p.getFloat("m1_wet", 1.00f);
  dry[1] = p.getFloat("m2_dry", 2.30f); wet[1] = p.getFloat("m2_wet", 1.00f);
  thA = p.getFloat("th_a", 0.50f); thB = p.getFloat("th_b", 0.0f);
  p.end();
}
void save(const char* k, float v) { Preferences p; p.begin("smscal", false); p.putFloat(k, v); p.end(); load(); Serial.printf("Saved %s = %.4f\n", k, v); }

void setup() {
  pinMode(10, OUTPUT); digitalWrite(10, LOW);
  pinMode(PIN_SENS_EN, OUTPUT); digitalWrite(PIN_SENS_EN, LOW);
  Serial.begin(115200); delay(1500);
  Serial.println("\n=== NODE TEST 05: moisture sensors ===");
  Wire.begin(8, 9);
  if (!ads.begin(0x49)) Serial.println("ADS1115 #2 (0x49) MISSING");
  load();
  Serial.println("Commands: d1 w1 d2 w2 | th <a> <b>");
}

void loop() {
  if (Serial.available()) {
    String c = Serial.readStringUntil('\n'); c.trim();
    if (c == "d1") save("m1_dry", rd(0));
    else if (c == "w1") save("m1_wet", rd(0));
    else if (c == "d2") save("m2_dry", rd(1));
    else if (c == "w2") save("m2_wet", rd(1));
    else if (c.startsWith("th ")) {
      float a, b;
      if (sscanf(c.c_str() + 3, "%f %f", &a, &b) == 2) { save("th_a", a); save("th_b", b); }
    }
  }
  for (int s = 0; s < 2; s++) {
    float v = rd(s);
    float idx = (dry[s] - v) / (dry[s] - wet[s]) * 100.0f;
    const char* st = (v < 0.3f || v > 3.0f) ? "  (out of range: check cable)" : "";
    Serial.printf("M%d %.4f V  index %5.1f %%%s   ", s + 1, v, constrain(idx, 0.0f, 100.0f), st);
    if (s == 1) Serial.printf("theta %.3f", thA * constrain(idx, 0.0f, 100.0f) / 100.0f + thB);
  }
  Serial.println();
  delay(1000);
}
