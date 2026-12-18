#include <Arduino.h>
// =====================================================================
//  GATEWAY TEST 04 - DS3231 RTC (U4, ZS-042 board, 6-pin side)
//
//  The gateway keeps UTC in the RTC; it shows local time (UTC+5:30).
//  Commands:  settime YYYY-MM-DD HH:MM:SS   (local time)
//  Check: power off for a minute (coin cell fitted) -> time still right.
//  ZS-042 note: its charging circuit (diode + 200R) is meant for an LIR2032.
//  With a normal CR2032, remove that diode or resistor.
//  Results on Serial and on the OLED (J4).
// =====================================================================
#include <Wire.h>
#include <RTClib.h>
#include "../oled_status.h"

#define TZ_OFFSET_MIN 330
RTC_DS3231 rtc;
bool lost = false;

void setup() {
  pinMode(7, OUTPUT); digitalWrite(7, HIGH);
  pinMode(10, OUTPUT); digitalWrite(10, HIGH);
  pinMode(21, OUTPUT); digitalWrite(21, HIGH);
  pinMode(20, OUTPUT); digitalWrite(20, LOW);
  Serial.begin(115200); delay(1500);
  Serial.println("\n=== GATEWAY TEST 04: DS3231 ===");
  Wire.begin(8, 9);
  oledBegin("T04 DS3231 RTC");
  if (!rtc.begin()) {
    Serial.println("DS3231 not found at 0x68");
    oledLog("DS3231 NOT FOUND"); oledLog("at 0x68: check U4"); oledLog("6-pin side, by name");
    while (1) delay(1000);
  }
  lost = rtc.lostPower();
  if (lost) Serial.println("RTC lost power (no / flat coin cell) - set the time with settime");
}

void loop() {
  if (Serial.available()) {
    String c = Serial.readStringUntil('\n'); c.trim();
    int Y, M, D, h, m, s;
    if (c.startsWith("settime ") && sscanf(c.c_str() + 8, "%d-%d-%d %d:%d:%d", &Y, &M, &D, &h, &m, &s) == 6) {
      rtc.adjust(DateTime(DateTime(Y, M, D, h, m, s).unixtime() - TZ_OFFSET_MIN * 60));
      lost = false;
      Serial.println("set");
    }
  }
  DateTime u = rtc.now();
  DateTime l(u.unixtime() + TZ_OFFSET_MIN * 60);
  float temp = rtc.getTemperature();
  Serial.printf("UTC %04d-%02d-%02d %02d:%02d:%02d | local %02d:%02d:%02d | unix %lu | chip temp %.2f C\n",
                u.year(), u.month(), u.day(), u.hour(), u.minute(), u.second(), l.hour(), l.minute(), l.second(),
                (unsigned long)u.unixtime(), temp);

  oledSet(0, "Date  %04d-%02d-%02d", l.year(), l.month(), l.day());
  oledSet(1, "Local %02d:%02d:%02d", l.hour(), l.minute(), l.second());
  oledSet(2, "UTC   %02d:%02d:%02d", u.hour(), u.minute(), u.second());
  oledSet(3, "Chip temp %.2f C", temp);
  oledSet(4, "%s", lost ? "LOST POWER: settime" : "Time kept (cell OK)");
  oledShow();
  delay(1000);
}
