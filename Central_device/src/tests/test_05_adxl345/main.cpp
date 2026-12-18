#include <Arduino.h>
// =====================================================================
//  GATEWAY TEST 05 - ADXL345 (U5) box tilt
//  INT1 is not wired on the gateway; tilt is polled.
//  Command: zero  -> save the mounted position (NVS "gwcal", used by gateway_main)
//  Results on Serial and on the OLED (J4).
// =====================================================================
#include <Wire.h>
#include <Preferences.h>
#include "adxl345.h"
#include "../oled_status.h"

#define TILT_WARN_DEG 10.0f   // same as BOX_TILT_WARN_DEG in gateway_main

ADXL345Lite adxl;
float ref[3]; bool hasRef = false;

void setup() {
  pinMode(7, OUTPUT); digitalWrite(7, HIGH);
  pinMode(10, OUTPUT); digitalWrite(10, HIGH);
  pinMode(21, OUTPUT); digitalWrite(21, HIGH);
  pinMode(20, OUTPUT); digitalWrite(20, LOW);
  Serial.begin(115200); delay(1500);
  Serial.println("\n=== GATEWAY TEST 05: ADXL345 ===");
  Wire.begin(8, 9);
  oledBegin("T05 ADXL345 tilt");
  if (!adxl.begin(0x53)) {
    Serial.println("ADXL345 not found at 0x53");
    oledLog("ADXL345 NOT FOUND"); oledLog("at 0x53: check U5"); oledLog("CS->3V3, SDO->GND");
    while (1) delay(1000);
  }
  Preferences p; p.begin("gwcal", true);
  if (p.isKey("tilt_x")) { ref[0] = p.getFloat("tilt_x"); ref[1] = p.getFloat("tilt_y"); ref[2] = p.getFloat("tilt_z"); hasRef = true; }
  p.end();
}

void loop() {
  if (Serial.available()) {
    String c = Serial.readStringUntil('\n'); c.trim();
    float g[3];
    if (c == "zero" && adxl.readG(g, 32)) {
      Preferences p; p.begin("gwcal", false);
      p.putFloat("tilt_x", g[0]); p.putFloat("tilt_y", g[1]); p.putFloat("tilt_z", g[2]); p.end();
      memcpy(ref, g, sizeof(ref)); hasRef = true; Serial.println("reference saved");
    }
  }
  float g[3];
  if (adxl.readG(g, 16)) {
    Serial.printf("x %+.3f y %+.3f z %+.3f g", g[0], g[1], g[2]);
    float tilt = hasRef ? ADXL345Lite::angleBetween(g, ref) : 0;
    if (hasRef) Serial.printf("  tilt %.1f deg", tilt);
    Serial.println();
    oledSet(0, "x  %+.3f g", g[0]);
    oledSet(1, "y  %+.3f g", g[1]);
    oledSet(2, "z  %+.3f g", g[2]);
    if (hasRef) oledSet(3, "tilt %.1f deg", tilt);
    else        oledSet(3, "no ref: send 'zero'");
    oledSet(4, "%s", hasRef && tilt > TILT_WARN_DEG ? "TILT > 10 deg: WARN" : "");
  } else {
    oledSet(0, "READ FAILED"); oledSet(1, ""); oledSet(2, ""); oledSet(3, ""); oledSet(4, "");
  }
  oledShow();
  delay(500);
}
