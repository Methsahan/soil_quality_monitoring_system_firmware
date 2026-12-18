#include <Arduino.h>
// =====================================================================
//  NODE TEST 03 - both ADS1115 ADCs, all 8 channels
//
//  ADS1115 #1 (0x48): A0 NTC   A1 PH_ADC   A2 VSENSE   A3 SHUNT
//  ADS1115 #2 (0x49): A0 M1    A1 M2       A2 EC_RA    A3 LEAK_SNS
//
//  The sensor rail (3V3_SW) is switched ON so every input has a source.
//  What to expect with nothing plugged into the J connectors:
//    NTC  ~3.3 V (open)          PH_ADC ~0 V (R27 pull-down)
//    VSENSE = PWR_IN / 2         SHUNT ~0 mV
//    M1/M2 floating              EC_RA ~3.3 V (R24 pull-up via R23)
//    LEAK ~0 V (R28 1M pull-down)
// =====================================================================
#include <Wire.h>
#include <Adafruit_ADS1X15.h>

#define PIN_SENS_EN 1
#define PIN_SDA 8
#define PIN_SCL 9

Adafruit_ADS1115 a1, a2;
bool ok1, ok2;

float rd(Adafruit_ADS1115& a, int ch, adsGain_t g) {
  a.setGain(g); long s = 0;
  for (int i = 0; i < 4; i++) s += a.readADC_SingleEnded(ch);
  return a.computeVolts(s / 4);
}

void setup() {
  pinMode(10, OUTPUT); digitalWrite(10, LOW);
  pinMode(PIN_SENS_EN, OUTPUT); digitalWrite(PIN_SENS_EN, LOW);   // sensor rail ON
  pinMode(2, INPUT); pinMode(21, INPUT);
  Serial.begin(115200); delay(1500);
  Serial.println("\n=== NODE TEST 03: ADS1115 x2 ===");
  Wire.begin(PIN_SDA, PIN_SCL);
  ok1 = a1.begin(0x48); ok2 = a2.begin(0x49);
  Serial.printf("#1 0x48 %s, #2 0x49 %s\n", ok1 ? "OK" : "MISSING", ok2 ? "OK" : "MISSING");
  Serial.println("NTC     PH_ADC  VSENSE  SHUNTmV | M1      M2      EC_RA   LEAK");
}

void loop() {
  if (ok1) Serial.printf("%.4f  %.4f  %.4f  %7.3f | ", rd(a1, 0, GAIN_ONE), rd(a1, 1, GAIN_ONE),
                         rd(a1, 2, GAIN_ONE), rd(a1, 3, GAIN_SIXTEEN) * 1000);
  else Serial.print("-- ADS #1 missing --            | ");
  if (ok2) Serial.printf("%.4f  %.4f  %.4f  %.4f\n", rd(a2, 0, GAIN_ONE), rd(a2, 1, GAIN_ONE),
                         rd(a2, 2, GAIN_ONE), rd(a2, 3, GAIN_ONE));
  else Serial.println("-- ADS #2 missing --");
  delay(1000);
}
