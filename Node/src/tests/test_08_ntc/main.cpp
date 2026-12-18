#include <Arduino.h>
// =====================================================================
//  NODE TEST 08 - heat-pulse needle NTC (J9)
//
//  3V3_SW -> R25 10k 0.1% -> NTC node -> NTC (10k, beta 3950) -> GND
//  NTC node (C9 100 nF) -> ADS1115 #1 A0.  Supply read through EC_A (ring A
//  floats at 3V3 when EC_A is high and EC_B is an input), so the
//  divider is ratiometric.
//  Checks: ~1.65 V at 25 C. Open -> ~3.3 V, short -> ~0 V.
//  Compare with a DS18B20 or a thermometer in the same water cup.
//  Commands:  beta <value>   r0 <ohm>   (saved in NVS: ntc_beta, ntc_r0)
//             noise          100 fast readings -> std dev (heat pulse needs < 5 mK)
// =====================================================================
#include <Wire.h>
#include <Adafruit_ADS1X15.h>
#include <Preferences.h>

#define PIN_SENS_EN 1
Adafruit_ADS1115 a1, a2;
float beta = 3950, r0 = 10000;
bool ok2;

float rd(Adafruit_ADS1115& a, int ch, int n) { a.setGain(GAIN_ONE); long s = 0; for (int i = 0; i < n; i++) s += a.readADC_SingleEnded(ch); return a.computeVolts((float)s / n); }

float vdd() {
  if (!ok2) return 3.30f;
  pinMode(21, INPUT); pinMode(2, OUTPUT); digitalWrite(2, HIGH); delay(2);
  float v = rd(a2, 2, 4); pinMode(2, INPUT); return (v > 3.0f && v < 3.6f) ? v : 3.30f;
}

float tempC(float v, float vs, float* rOut) {
  if (v < 0.02f || v > vs - 0.02f) return NAN;
  float r = 10000.0f * v / (vs - v);
  if (rOut) *rOut = r;
  return 1.0f / (1.0f / 298.15f + logf(r / r0) / beta) - 273.15f;
}

void setup() {
  pinMode(10, OUTPUT); digitalWrite(10, LOW);
  pinMode(PIN_SENS_EN, OUTPUT); digitalWrite(PIN_SENS_EN, LOW);
  Serial.begin(115200); delay(1500);
  Serial.println("\n=== NODE TEST 08: needle NTC ===");
  Wire.begin(8, 9);
  if (!a1.begin(0x48)) Serial.println("ADS1115 #1 MISSING");
  ok2 = a2.begin(0x49);
  a1.setDataRate(RATE_ADS1115_250SPS);
  Preferences p; p.begin("smscal", true); beta = p.getFloat("ntc_beta", 3950); r0 = p.getFloat("ntc_r0", 10000); p.end();
  Serial.printf("beta %.0f  R0 %.0f\n", beta, r0);
}

void loop() {
  float vs = vdd();
  if (Serial.available()) {
    String c = Serial.readStringUntil('\n'); c.trim();
    Preferences p; p.begin("smscal", false);
    if (c.startsWith("beta ")) { beta = c.substring(5).toFloat(); p.putFloat("ntc_beta", beta); Serial.println("saved"); }
    else if (c.startsWith("r0 ")) { r0 = c.substring(3).toFloat(); p.putFloat("ntc_r0", r0); Serial.println("saved"); }
    else if (c == "noise") {
      double s = 0, ss = 0; const int N = 100;
      for (int i = 0; i < N; i++) { float t = tempC(rd(a1, 0, 4), vs, nullptr); s += t; ss += t * t; }
      double m = s / N; Serial.printf("mean %.4f C  std %.2f mK\n", m, sqrt(fmax(ss / N - m * m, 0)) * 1000);
    }
    p.end();
  }
  float v = rd(a1, 0, 8), r = NAN;
  float t = tempC(v, vs, &r);
  if (isnan(t)) Serial.printf("V %.4f (Vdd %.3f)  -> %s\n", v, vs, v < 0.02f ? "SHORT" : "OPEN (J9 not connected?)");
  else Serial.printf("V %.4f  Vdd %.3f  R %.0f ohm  T %.3f C\n", v, vs, r, t);
  delay(1000);
}
