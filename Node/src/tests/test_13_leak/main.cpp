#include <Arduino.h>
// =====================================================================
//  NODE TEST 13 - leak comb (LC1 copper comb on the PCB + optional J12 in the tray)
//
//  Comb track 1 = 3V3_SW, track 2 = LEAK_SNS (R28 1M pull-down) -> ADS1115 #2 A3
//  Dry: ~0 V. Water bridging the comb: voltage rises (tap water ~1-3 V).
//  Test plan: drip water on the comb -> "LEAK".  Dry it before the next test.
//  Command: th <volts>  to try another threshold (node_main uses LEAK_THRESH_V).
// =====================================================================
#include <Wire.h>
#include <Adafruit_ADS1X15.h>

Adafruit_ADS1115 ads;
float th = 0.30f;

void setup() {
  pinMode(10, OUTPUT); digitalWrite(10, LOW);
  pinMode(1, OUTPUT); digitalWrite(1, LOW);   // 3V3_SW on (comb supply)
  Serial.begin(115200); delay(1500);
  Serial.println("\n=== NODE TEST 13: leak comb ===");
  Wire.begin(8, 9);
  if (!ads.begin(0x49)) Serial.println("ADS1115 #2 MISSING");
  ads.setGain(GAIN_ONE);
}

void loop() {
  if (Serial.available()) { String c = Serial.readStringUntil('\n'); c.trim(); if (c.startsWith("th ")) th = c.substring(3).toFloat(); }
  long s = 0; for (int i = 0; i < 4; i++) s += ads.readADC_SingleEnded(3);
  float v = ads.computeVolts(s / 4);
  float rWater = v > 0.01f ? 1e6f * (3.3f - v) / v : INFINITY;   // comb resistance estimate
  Serial.printf("LEAK_SNS %.4f V  comb ~%.0f kohm  -> %s\n", v, rWater / 1000, v > th ? "*** LEAK ***" : "dry");
  delay(500);
}
