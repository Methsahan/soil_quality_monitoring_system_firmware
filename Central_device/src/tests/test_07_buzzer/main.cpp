#include <Arduino.h>
// =====================================================================
//  GATEWAY TEST 07 - active buzzer (BZ1) via S8050 (Q1)
//  BUZ GPIO20 -> R8 1k -> Q1 base (R9 10k pull-down); buzzer between 5V and
//  the collector, D3 1N4148 across it. HIGH = sound.
//  Plays: 1 beep (warning), 3 beeps (critical), then a 1 s tone, repeating.
//  Watch the BZ1 polarity (+ to 5V) and Q1 orientation (E-B-C).
//  The OLED (J4) marks the pattern that is playing now.
// =====================================================================
#include "../oled_status.h"

#define PIN_BUZ 20

void beeps(int n, int onMs, int offMs) { for (int i = 0; i < n; i++) { digitalWrite(PIN_BUZ, HIGH); delay(onMs); digitalWrite(PIN_BUZ, LOW); delay(offMs); } }

uint32_t cycle = 0;
void show(int step) {
  oledSet(0, "%s 1 beep  (warning)", step == 0 ? ">" : " ");
  oledSet(1, "%s 3 beeps (critical)", step == 1 ? ">" : " ");
  oledSet(2, "%s 1 s tone", step == 2 ? ">" : " ");
  oledSet(3, "");
  oledSet(4, "cycle %lu", (unsigned long)cycle);
  oledShow();
}

void setup() {
  pinMode(7, OUTPUT); digitalWrite(7, HIGH);
  pinMode(10, OUTPUT); digitalWrite(10, HIGH);
  pinMode(21, OUTPUT); digitalWrite(21, HIGH);
  pinMode(PIN_BUZ, OUTPUT); digitalWrite(PIN_BUZ, LOW);
  Serial.begin(115200); delay(1500);
  Serial.println("\n=== GATEWAY TEST 07: buzzer ===");
  oledBegin("T07 Buzzer");
}

void loop() {
  cycle++;
  Serial.println("warning: 1 beep");   show(0); beeps(1, 120, 1500);
  Serial.println("critical: 3 beeps"); show(1); beeps(3, 120, 160); delay(1500);
  Serial.println("1 s tone");          show(2); beeps(1, 1000, 3000);
}
