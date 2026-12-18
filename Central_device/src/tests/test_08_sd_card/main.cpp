#include <Arduino.h>
// =====================================================================
//  GATEWAY TEST 08 - microSD module (J3: 3V3 CS MOSI SCK MISO GND)
//
//  3.3 V module without regulator/level shifter, powered from 3V3_RF.
//  SPI shared with LoRa (CS GPIO7) and W5500 (CS GPIO10) - both held high.
//  SD CS = GPIO21. Card: FAT32, 32 GB or less.
//  Writes /log/sdtest.csv, reads it back, lists /log, and times the write.
//  Results on Serial and on the OLED (J4).
// =====================================================================
#include <SPI.h>
#include <SD.h>
#include "../oled_status.h"

#define PIN_SD_CS 21

void setup() {
  pinMode(7, OUTPUT); digitalWrite(7, HIGH);
  pinMode(10, OUTPUT); digitalWrite(10, HIGH);
  pinMode(PIN_SD_CS, OUTPUT); digitalWrite(PIN_SD_CS, HIGH);
  pinMode(20, OUTPUT); digitalWrite(20, LOW);
  Serial.begin(115200); delay(1500);
  Serial.println("\n=== GATEWAY TEST 08: microSD ===");
  oledBegin("T08 microSD");
  SPI.begin(4, 5, 6);
  if (!SD.begin(PIN_SD_CS, SPI, 4000000)) {
    Serial.println("SD.begin failed: card inserted? FAT32? J3 order by name?");
    oledLog("SD.begin FAILED"); oledLog("card in? FAT32?"); oledLog("J3 wired by name?");
    return;
  }
  const char* types[] = {"none", "MMC", "SD", "SDHC", "unknown"};
  const char* type = types[min((int)SD.cardType(), 4)];
  Serial.printf("Card %s, %llu MB, used %llu MB\n", type, SD.cardSize() >> 20, SD.usedBytes() >> 20);
  oledLog("Card %s %llu MB", type, SD.cardSize() >> 20);
  if (!SD.exists("/log")) SD.mkdir("/log");

  uint32_t t0 = millis();
  File f = SD.open("/log/sdtest.csv", FILE_APPEND);
  if (!f) { Serial.println("open for write failed"); oledLog("OPEN WRITE FAILED"); return; }
  for (int i = 0; i < 100; i++) f.printf("%lu,line %d,1.234,5.678\n", (unsigned long)millis(), i);
  f.close();
  uint32_t ms = millis() - t0;
  Serial.printf("100 lines appended in %lu ms\n", (unsigned long)ms);
  oledLog("Write 100 ln %lu ms", (unsigned long)ms);

  f = SD.open("/log/sdtest.csv");
  size_t size = f.size();
  String first = f.readStringUntil('\n');
  f.close();
  Serial.printf("File size %u B, first line: %s\n", size, first.c_str());
  bool readOk = first.length() > 0;
  oledLog(readOk ? "Read back OK %u B" : "READ BACK FAILED", size);

  int files = 0;
  File d = SD.open("/log");
  for (File e = d.openNextFile(); e; e = d.openNextFile()) { Serial.printf("  /log/%s  %u B\n", e.name(), e.size()); e.close(); files++; }
  oledLog("/log: %d file(s)", files);
  Serial.println("SD test done");
  oledLog(readOk ? "SD TEST PASS" : "SD TEST FAIL");
}

void loop() {}
