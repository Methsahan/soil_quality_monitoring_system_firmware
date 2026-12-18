#include <Arduino.h>
// =====================================================================
//  NODE TEST 11 - ADXL345 tilt + shock interrupt (U8, INT1 -> GPIO0)
//
//  Prints the gravity vector, the tilt from the saved install position,
//  and "SHOCK" whenever INT1 (activity, 1.5 g) goes high.
//  Commands
//    zero        stand the node as installed, then save this as 0 deg
//                (NVS tilt_x/y/z, used by node_main)
//    th <lsb>    activity threshold, 62.5 mg per LSB (default 24 = 1.5 g)
//  Test plan: protractor jig at 0, 5, 10, 20, 45 deg -> within +/-2 deg.
// =====================================================================
#include <Wire.h>
#include <Preferences.h>
#include "adxl345.h"

#define PIN_INT 0
ADXL345Lite adxl;
float ref[3]; bool hasRef = false;
uint8_t th = 24;

void setup() {
  pinMode(10, OUTPUT); digitalWrite(10, LOW);
  pinMode(PIN_INT, INPUT);
  Serial.begin(115200); delay(1500);
  Serial.println("\n=== NODE TEST 11: ADXL345 ===");
  Wire.begin(8, 9);
  if (!adxl.begin(0x53)) { Serial.println("ADXL345 not found at 0x53 (DEVID != 0xE5)"); while (1) delay(1000); }
  Preferences p; p.begin("smscal", true);
  if (p.isKey("tilt_x")) { ref[0] = p.getFloat("tilt_x"); ref[1] = p.getFloat("tilt_y"); ref[2] = p.getFloat("tilt_z"); hasRef = true; }
  p.end();
  adxl.enableActivityInt(th);
  Serial.println("Commands: zero | th <lsb>");
}

void loop() {
  if (Serial.available()) {
    String c = Serial.readStringUntil('\n'); c.trim();
    if (c == "zero") {
      float g[3];
      if (adxl.readG(g, 32)) {
        Preferences p; p.begin("smscal", false);
        p.putFloat("tilt_x", g[0]); p.putFloat("tilt_y", g[1]); p.putFloat("tilt_z", g[2]); p.end();
        memcpy(ref, g, sizeof(ref)); hasRef = true;
        Serial.println("Reference saved");
      }
      adxl.enableActivityInt(th);
    } else if (c.startsWith("th ")) { th = c.substring(3).toInt(); adxl.enableActivityInt(th); Serial.printf("threshold %u (%.2f g)\n", th, th * 0.0625f); }
  }
  if (digitalRead(PIN_INT)) {
    uint8_t src = adxl.clearInt();
    Serial.printf(">>> SHOCK / MOVE  (INT_SOURCE 0x%02X)\n", src);
  }
  static uint32_t last = 0;
  if (millis() - last > 500) {
    last = millis();
    float g[3];
    if (adxl.readG(g, 8)) {
      float mag = sqrtf(g[0]*g[0] + g[1]*g[1] + g[2]*g[2]);
      Serial.printf("g  x %+.3f  y %+.3f  z %+.3f  |g| %.3f", g[0], g[1], g[2], mag);
      if (hasRef) {
        float t = ADXL345Lite::angleBetween(g, ref);
        Serial.printf("  tilt %.1f deg %s", t, t > 45 ? "FALLEN" : (t > 10 ? "WARN" : "ok"));
      } else Serial.print("  (no reference: type zero)");
      Serial.println();
    }
    // readG() runs the chip at 100 Hz; the activity interrupt stays enabled
  }
}
