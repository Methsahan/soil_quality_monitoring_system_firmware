#include <Arduino.h>
// =====================================================================
//  NODE TEST 10 - full heat pulse + agar calibration of needle spacing r
//
//  Sequence: 10 s baseline, heater ON 8 s, log needle NTC at 5 Hz to 90 s.
//  Prints the curve as CSV (paste into Excel / Python), then the analysis:
//  dTm, tm, C (simple and finite-pulse), alpha, rho_b.
//
//  Commands
//    pulse          run one pulse in soil (uses theta below)
//    agar           run one pulse in agar-gelled water (C = 4.18 MJ/m3K)
//                   and save the corrected spacing r (NVS hp_r)
//    theta <x>      water content for the density result (m3/m3)
//    r <m>  len <m>  cs <x>   set and save spacing, heated length, solids heat cap.
//  Leave >= 15 min between pulses so the soil returns to baseline.
//  Needs: J9 NTC, J10 heater, both checked with tests 08 and 09.
// =====================================================================
#include <Wire.h>
#include <Adafruit_ADS1X15.h>
#include <Preferences.h>
#include "heatpulse_math.h"

#define PIN_SENS_EN 1
#define PIN_HEAT 10
#define BASE_S 10
#define HEAT_S 8
#define LOG_S 90
#define RATE 5
#define N ((BASE_S + LOG_S) * RATE)

Adafruit_ADS1115 a1, a2;
float T[N];
float vsScale = 2.0f, beta = 3950, r0 = 10000, hpR = 0.006f, hpLen = 0.035f, hpCs = 0.8f, theta = 0.25f;
float vs = 3.3f;

float rd(Adafruit_ADS1115& a, int ch, adsGain_t g, int n) { a.setGain(g); long s = 0; for (int i = 0; i < n; i++) s += a.readADC_SingleEnded(ch); return a.computeVolts((float)s / n); }
float ntc() {
  float v = rd(a1, 0, GAIN_ONE, 4);
  if (v < 0.02f || v > vs - 0.02f) return NAN;
  float r = 10000.0f * v / (vs - v);
  return 1.0f / (1.0f / 298.15f + logf(r / r0) / beta) - 273.15f;
}
void saveF(const char* k, float v) { Preferences p; p.begin("smscal", false); p.putFloat(k, v); p.end(); Serial.printf("saved %s = %.5f\n", k, v); }

HPAnalysis pulse() {
  HPAnalysis res; memset(&res, 0, sizeof(res));
  digitalWrite(PIN_SENS_EN, LOW); delay(500);
  pinMode(21, INPUT); pinMode(2, OUTPUT); digitalWrite(2, HIGH); delay(2);
  float v = rd(a2, 2, GAIN_ONE, 4); pinMode(2, INPUT);
  vs = (v > 3.0f && v < 3.6f) ? v : 3.3f;
  if (isnan(ntc())) { Serial.println("NTC open/short - abort"); return res; }

  double pSum = 0; int pN = 0; bool heating = false;
  uint32_t next = micros();
  Serial.println("t_s,T_C,I_A,Vin_V");
  for (int i = 0; i < N; i++) {
    while ((int32_t)(micros() - next) < 0) {}
    next += 1000000UL / RATE;
    float t = (i - BASE_S * RATE) / (float)RATE;
    if (i == BASE_S * RATE) { digitalWrite(PIN_HEAT, HIGH); heating = true; }
    if (heating && t >= HEAT_S) { digitalWrite(PIN_HEAT, LOW); heating = false; }
    T[i] = ntc();
    float I = NAN, vin = NAN;
    if (heating) {
      float vsh = rd(a1, 3, GAIN_SIXTEEN, 2);
      vin = rd(a1, 2, GAIN_ONE, 1) * vsScale;
      I = vsh / 0.1f; pSum += (vin - vsh) * I; pN++;
    }
    Serial.printf("%.1f,%.4f,%.3f,%.3f\n", t, T[i], I, vin);
  }
  digitalWrite(PIN_HEAT, LOW);
  for (int i = 1; i < N; i++) if (isnan(T[i])) T[i] = T[i - 1];
  float P = pN ? pSum / pN : 0, q = P / hpLen;
  res = hpAnalyse(T, N, BASE_S * RATE, RATE, q, HEAT_S, hpR, theta, hpCs);
  Serial.printf("\nP %.3f W  q' %.1f W/m  (len %.4f m, r %.5f m)\n", P, q, hpLen, hpR);
  Serial.printf("dTm %.4f K  tm %.1f s\n", res.dTm, res.tm);
  Serial.printf("C simple %.3f  C finite %.3f MJ/m3K  alpha %.4f mm2/s\n", res.Cs, res.Cf, res.alpha);
  Serial.printf("rho_b %.3f g/cm3  (theta %.3f, cs %.2f)\n", res.rho, theta, hpCs);
  if (!res.ok) Serial.println("No usable peak: check heater current and NTC position");
  return res;
}

void setup() {
  pinMode(PIN_HEAT, OUTPUT); digitalWrite(PIN_HEAT, LOW);
  pinMode(PIN_SENS_EN, OUTPUT); digitalWrite(PIN_SENS_EN, HIGH);
  Serial.begin(115200); delay(1500);
  Serial.println("\n=== NODE TEST 10: heat pulse ===");
  Wire.begin(8, 9); Wire.setClock(400000);
  if (!a1.begin(0x48)) Serial.println("ADS1115 #1 MISSING");
  if (!a2.begin(0x49)) Serial.println("ADS1115 #2 MISSING");
  a1.setDataRate(RATE_ADS1115_250SPS); a2.setDataRate(RATE_ADS1115_250SPS);
  Preferences p; p.begin("smscal", true);
  vsScale = p.getFloat("vs_scale", 2.0f); beta = p.getFloat("ntc_beta", 3950); r0 = p.getFloat("ntc_r0", 10000);
  hpR = p.getFloat("hp_r", 0.006f); hpLen = p.getFloat("hp_len", 0.035f); hpCs = p.getFloat("hp_cs", 0.8f);
  p.end();
  Serial.printf("r %.5f m  len %.4f m  cs %.2f  theta %.3f\nCommands: pulse | agar | theta <x> | r <m> | len <m> | cs <x>\n", hpR, hpLen, hpCs, theta);
}

void loop() {
  if (!Serial.available()) { delay(10); return; }
  String c = Serial.readStringUntil('\n'); c.trim();
  if (c == "pulse") pulse();
  else if (c == "agar") {
    float saveTheta = theta; theta = 1.0f;
    HPAnalysis r = pulse();
    theta = saveTheta;
    if (r.ok && r.C > 0) {
      float newR = hpR * sqrtf(r.C / 4.18f);       // C ~ 1/r^2 in both models
      Serial.printf("Measured C %.3f in agar -> r = %.5f m (was %.5f)\n", r.C, newR, hpR);
      if (newR > 0.003f && newR < 0.012f) { hpR = newR; saveF("hp_r", hpR); }
      else Serial.println("r out of the 3-12 mm range: not saved");
    }
  }
  else if (c.startsWith("theta ")) { theta = c.substring(6).toFloat(); Serial.printf("theta %.3f\n", theta); }
  else if (c.startsWith("r ")) { hpR = c.substring(2).toFloat(); saveF("hp_r", hpR); }
  else if (c.startsWith("len ")) { hpLen = c.substring(4).toFloat(); saveF("hp_len", hpLen); }
  else if (c.startsWith("cs ")) { hpCs = c.substring(3).toFloat(); saveF("hp_cs", hpCs); }
}
