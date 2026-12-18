#include <Arduino.h>
// =====================================================================
//  GATEWAY TEST 01 - 5 V supply sense + box-floor leak comb
//
//  J1 5 V -> F1 PTC -> 5V (D1 TVS, C1 470 uF) -> D2 1N5819 -> V5_MCU (SuperMini 5V)
//  5V -> LD1117V33 (U2) -> 3V3_RF for LoRa, W5500, microSD
//  VSENSE5 = 5V / 2 (R5/R6 10k 1%) -> GPIO1
//  LEAK: R7 1M pull-up to 3V3, comb (LC1 / J5) to GND -> GPIO0. Water = LOW.
//
//  Meter checks first: 5V on C1, 3V3_RF on C4/C6 (3.30 V), 3V3 on J4 pin 2.
//  Note: the C3 ADC reads up to ~2.5 V, so VSENSE5 shows at most ~5.0 V.
//  Results on Serial and on the OLED (J4).
// =====================================================================
#include "../oled_status.h"

#define PIN_LEAK 0
#define PIN_VSENSE5 1

void setup() {
  pinMode(7, OUTPUT); digitalWrite(7, HIGH);    // LoRa CS
  pinMode(10, OUTPUT); digitalWrite(10, HIGH);  // W5500 CS
  pinMode(21, OUTPUT); digitalWrite(21, HIGH);  // SD CS
  pinMode(20, OUTPUT); digitalWrite(20, LOW);   // buzzer off
  analogSetAttenuation(ADC_11db);
  Serial.begin(115200); delay(1500);
  Serial.println("\n=== GATEWAY TEST 01: 5 V sense + leak comb ===");
  oledBegin("T01 5V sense + leak");
}

void loop() {
  long mv = 0; for (int i = 0; i < 16; i++) mv += analogReadMilliVolts(PIN_VSENSE5);
  float v5 = mv / 16.0f * 2.0f / 1000.0f;
  int leakMv = analogReadMilliVolts(PIN_LEAK);
  bool water = leakMv < 1500;
  Serial.printf("5V rail %.2f V %s | LEAK pin %4d mV -> %s\n", v5, v5 < 4.6f ? "(LOW)" : "",
                leakMv, water ? "*** WATER ***" : "dry");

  oledSet(0, "5V rail   %.2f V", v5);
  oledSet(1, "%s", v5 < 4.6f ? "  ** 5V LOW **" : "  5V OK");
  oledSet(2, "LEAK pin  %4d mV", leakMv);
  oledSet(3, "%s", water ? "  *** WATER ***" : "  dry");
  oledSet(4, "uptime %lu s", millis() / 1000);
  oledShow();
  delay(1000);
}
