#include <Arduino.h>
// =====================================================================
//  NODE TEST 07 - EC rings (J11), bipolar excitation
//
//  GPIO2 EC_A -> R23 1k (0.1%) -> EC_RA = ring A (upper) -> soil -> ring B = EC_B GPIO21
//  EC_RA is read by ADS1115 #2 A2.
//    phase 1: A high, B low  -> V = Vdd * Rs/(R+Rs)
//    phase 2: A low,  B high -> V = Vdd * R/(R+Rs)
//  Equal time in both directions = no net DC, so the rings do not polarise.
//
//  Checks: rings in air -> "open"; a resistor across J11 (e.g. 1k, 4.7k)
//  must read back within ~2 %.
//  Calibration (NVS key ec_k, cell constant 1/cm):
//    put the probe in a standard solution (e.g. 1413 uS/cm at 25 C) and type
//      k 1413        (optionally first: t 24.6  = solution temperature)
// =====================================================================
#include <Wire.h>
#include <Adafruit_ADS1X15.h>
#include <Preferences.h>

#define PIN_SENS_EN 1
#define PIN_EC_A 2
#define PIN_EC_B 21
#define R_SER 1000.0f

Adafruit_ADS1115 ads;
float ecK = 1.0f, solT = 25.0f;

float rdRA(int n) { long s = 0; for (int i = 0; i < n; i++) s += ads.readADC_SingleEnded(2); return ads.computeVolts(s / n); }

float vdd() {
  pinMode(PIN_EC_B, INPUT); pinMode(PIN_EC_A, OUTPUT); digitalWrite(PIN_EC_A, HIGH); delay(2);
  float v = rdRA(4); pinMode(PIN_EC_A, INPUT); return v;
}

float measureRs(float vd, float& v1avg, float& v2avg) {
  pinMode(PIN_EC_A, OUTPUT); pinMode(PIN_EC_B, OUTPUT);
  double sg = 0, s1 = 0, s2 = 0; const int N = 8;
  for (int i = 0; i < N; i++) {
    digitalWrite(PIN_EC_A, HIGH); digitalWrite(PIN_EC_B, LOW); delayMicroseconds(300);
    float v1 = rdRA(1);
    digitalWrite(PIN_EC_A, LOW); digitalWrite(PIN_EC_B, HIGH); delayMicroseconds(300);
    float v2 = rdRA(1);
    digitalWrite(PIN_EC_B, LOW);
    double g1 = (vd - v1) / (R_SER * fmax(v1, 1e-4)), g2 = v2 / (R_SER * fmax(vd - v2, 1e-4));
    sg += 0.5 * (fmax(g1, 0) + fmax(g2, 0)); s1 += v1; s2 += v2;
  }
  pinMode(PIN_EC_A, INPUT); pinMode(PIN_EC_B, INPUT);
  v1avg = s1 / N; v2avg = s2 / N;
  double g = sg / N;
  return g < 1e-7 ? INFINITY : 1.0 / g;
}

void setup() {
  pinMode(10, OUTPUT); digitalWrite(10, LOW);
  pinMode(PIN_SENS_EN, OUTPUT); digitalWrite(PIN_SENS_EN, LOW);
  pinMode(PIN_EC_A, INPUT); pinMode(PIN_EC_B, INPUT);
  Serial.begin(115200); delay(1500);
  Serial.println("\n=== NODE TEST 07: EC rings ===");
  Wire.begin(8, 9);
  if (!ads.begin(0x49)) Serial.println("ADS1115 #2 (0x49) MISSING");
  ads.setGain(GAIN_ONE);
  ads.setDataRate(RATE_ADS1115_250SPS);
  Preferences p; p.begin("smscal", true); ecK = p.getFloat("ec_k", 1.0f); p.end();
  Serial.printf("Cell constant K = %.4f /cm\nCommands: k <uS/cm at 25C> | t <solution temp C>\n", ecK);
}

void loop() {
  float vd = vdd(), v1, v2;
  float rs = measureRs(vd, v1, v2);
  if (Serial.available()) {
    String c = Serial.readStringUntil('\n'); c.trim();
    if (c.startsWith("t ")) { solT = c.substring(2).toFloat(); Serial.printf("solution temp %.1f C\n", solT); }
    else if (c.startsWith("k ") && !isinf(rs)) {
      float ec25 = c.substring(2).toFloat();
      float ecT = ec25 * (1.0f + 0.02f * (solT - 25.0f));   // what the solution really conducts at solT
      ecK = ecT * rs / 1e6f;
      Preferences p; p.begin("smscal", false); p.putFloat("ec_k", ecK); p.end();
      Serial.printf("Saved K = %.4f /cm (Rs %.1f ohm)\n", ecK, rs);
    }
  }
  if (isinf(rs)) Serial.printf("Vdd %.3f  V1 %.4f  V2 %.4f  -> open (rings dry / in air)\n", vd, v1, v2);
  else {
    float ec = ecK / rs * 1e6f;
    Serial.printf("Vdd %.3f  V1 %.4f  V2 %.4f  Rs %9.1f ohm  EC %8.1f uS/cm  (EC25 %8.1f at %.1f C)\n",
                  vd, v1, v2, rs, ec, ec / (1.0f + 0.02f * (solT - 25.0f)), solT);
  }
  delay(1000);
}
