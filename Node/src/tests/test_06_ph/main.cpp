#include <Arduino.h>
// =====================================================================
//  NODE TEST 06 - pH board (PH-4502C type) + MT3608 boost
//
//  Chain: 3V3_SW -> J8 MT3608 (set to 5.0 V FIRST, with a meter)
//         -> 5V_PH -> J7 pH board V+ ; Po -> R26 10k / R27 20k -> PH_ADC
//         -> ADS1115 #1 A1.   Po = PH_ADC * 1.5
//
//  Steps
//   1. Unplug J7. Run this sketch, measure J8 pin 3 (5V_PH): adjust the
//      MT3608 pot to 5.00 V. Then plug J7.
//   2. Short the BNC (or probe in pH 7 buffer): Po should be ~2.5 V.
//      Turn the pH board's offset pot until Po = 2.50 V if you like.
//   3. Calibration (saved in NVS "smscal" as ph_v7 / ph_slope):
//        rinse, probe in buffer, wait for a steady reading, then type
//        7   (pH 7.00 buffer)   4  (pH 4.01)   10  (pH 10.01)
//      Two buffers are enough. Type  save  to store, show  to list.
//  Readings settle ~3 s after the rail turns on; node_main waits for this.
// =====================================================================
#include <Wire.h>
#include <Adafruit_ADS1X15.h>
#include <Preferences.h>

#define PIN_SENS_EN 1
Adafruit_ADS1115 ads;
float v7 = 2.5f, slope = 0.177f;
float cal4 = NAN, cal7 = NAN, cal10 = NAN;

float readPo() { ads.setGain(GAIN_ONE); long s = 0; for (int i = 0; i < 32; i++) s += ads.readADC_SingleEnded(1); return ads.computeVolts(s / 32) * 1.5f; }

void setup() {
  pinMode(10, OUTPUT); digitalWrite(10, LOW);
  pinMode(PIN_SENS_EN, OUTPUT); digitalWrite(PIN_SENS_EN, LOW);
  Serial.begin(115200); delay(1500);
  Serial.println("\n=== NODE TEST 06: pH ===");
  Wire.begin(8, 9);
  if (!ads.begin(0x48)) Serial.println("ADS1115 #1 (0x48) MISSING");
  Preferences p; p.begin("smscal", true); v7 = p.getFloat("ph_v7", 2.5f); slope = p.getFloat("ph_slope", 0.177f); p.end();
  Serial.printf("Stored: v7 = %.4f V, slope = %.4f V/pH\n", v7, slope);
  Serial.println("Commands: 7 | 4 | 10 | save | show");
}

void computeCal() {
  if (!isnan(cal7) && !isnan(cal4)) { v7 = cal7; slope = (cal4 - cal7) / 3.0f; }
  else if (!isnan(cal7) && !isnan(cal10)) { v7 = cal7; slope = (cal7 - cal10) / 3.0f; }
  else if (!isnan(cal4) && !isnan(cal10)) { slope = (cal4 - cal10) / 6.0f; v7 = cal4 - 3.0f * slope; }
  else if (!isnan(cal7)) v7 = cal7;                   // one-point: offset only
}

void loop() {
  if (Serial.available()) {
    String c = Serial.readStringUntil('\n'); c.trim();
    float po = readPo();
    if (c == "7") { cal7 = po; computeCal(); Serial.printf("pH 7 point: %.4f V\n", po); }
    else if (c == "4") { cal4 = po; computeCal(); Serial.printf("pH 4 point: %.4f V\n", po); }
    else if (c == "10") { cal10 = po; computeCal(); Serial.printf("pH 10 point: %.4f V\n", po); }
    else if (c == "save") {
      if (slope < 0.10f || slope > 0.25f) Serial.println("WARNING: slope outside 0.10-0.25 V/pH: old probe or wrong buffer?");
      Preferences p; p.begin("smscal", false); p.putFloat("ph_v7", v7); p.putFloat("ph_slope", slope); p.end();
      Serial.printf("Saved v7 = %.4f V, slope = %.4f V/pH\n", v7, slope);
    } else if (c == "show") Serial.printf("v7 = %.4f slope = %.4f  points: 4=%.4f 7=%.4f 10=%.4f\n", v7, slope, cal4, cal7, cal10);
  }
  float po = readPo();
  float ph = 7.0f + (v7 - po) / slope;
  Serial.printf("Po %.4f V  ->  pH %.2f %s\n", po, ph, po < 0.2f ? "(no signal: J7/J8 or MT3608 not at 5 V?)" : "");
  delay(1000);
}
