#include <Arduino.h>
// =====================================================================
//  NODE TEST 09 - heater needle switch (J10, Q4 AO3400A, R19 0.1R shunt)
//
//  PWR_IN -> heater (J10) -> HEAT_SW -> Q4 drain; Q4 source -> SHUNT -> R19 -> GND
//  HEAT_PWM GPIO10 -> R17 100R -> gate (R18 100k pull-down = OFF at reset)
//  Current = V(SHUNT) / 0.1 ohm (ADS1115 #1 A3, +/-0.256 V range)
//
//  Commands
//    check        150 ms pulse -> heater resistance (expect ~7.8 ohm)
//    on <ms>      heater on for <ms> (max 10000), prints I, V, P every 100 ms
//  With 7.8 ohm: ~0.42 A at 3.3 V, ~0.54 A at 4.2 V, ~0.64 A on USB 5 V.
//  Use a dummy 8-10 ohm 5 W resistor before connecting the real needle.
// =====================================================================
#include <Wire.h>
#include <Adafruit_ADS1X15.h>
#include <Preferences.h>

#define PIN_HEAT 10
Adafruit_ADS1115 ads;
float vsScale = 2.0f;

float rd(int ch, adsGain_t g, int n) { ads.setGain(g); long s = 0; for (int i = 0; i < n; i++) s += ads.readADC_SingleEnded(ch); return ads.computeVolts(s / n); }

void report(float& R) {
  float vsh = rd(3, GAIN_SIXTEEN, 2);
  float vin = rd(2, GAIN_ONE, 1) * vsScale;
  float i = vsh / 0.1f;
  R = i > 0.03f ? (vin - vsh) / i : INFINITY;
  Serial.printf("I %.3f A  Vin %.3f V  Rheater %.2f ohm  P %.2f W\n", i, vin, R, (vin - vsh) * i);
}

void setup() {
  pinMode(PIN_HEAT, OUTPUT); digitalWrite(PIN_HEAT, LOW);
  pinMode(1, OUTPUT); digitalWrite(1, HIGH);
  Serial.begin(115200); delay(1500);
  Serial.println("\n=== NODE TEST 09: heater switch ===");
  Wire.begin(8, 9);
  if (!ads.begin(0x48)) Serial.println("ADS1115 #1 MISSING");
  ads.setDataRate(RATE_ADS1115_860SPS);
  Preferences p; p.begin("smscal", true); vsScale = p.getFloat("vs_scale", 2.0f); p.end();
  Serial.printf("Idle shunt: %.2f mV (should be ~0)\nCommands: check | on <ms>\n", rd(3, GAIN_SIXTEEN, 8) * 1000);
}

void loop() {
  if (!Serial.available()) { delay(10); return; }
  String c = Serial.readStringUntil('\n'); c.trim();
  float R;
  if (c == "check") {
    digitalWrite(PIN_HEAT, HIGH); delay(150);
    report(R);
    digitalWrite(PIN_HEAT, LOW);
    if (isinf(R) || R > 20) Serial.println("-> OPEN: heater not connected or Q4 not switching");
    else if (R < 3) Serial.println("-> SHORT / too low");
    else Serial.println("-> OK");
  } else if (c.startsWith("on ")) {
    int ms = constrain(c.substring(3).toInt(), 0, 10000);
    uint32_t t0 = millis();
    digitalWrite(PIN_HEAT, HIGH);
    while (millis() - t0 < (uint32_t)ms) { report(R); delay(90); }
    digitalWrite(PIN_HEAT, LOW);
    Serial.println("heater OFF");
  }
}
