#include <Arduino.h>
// =====================================================================
//  GATEWAY TEST 11 - shared SPI bus: Ra-02 + W5500 + microSD together
//
//  All three share SCK 4 / MISO 5 / MOSI 6 with CS 7 / 10 / 21.
//  A device with a floating CS or a module that does not release MISO
//  breaks the others, so this test keeps all three busy at once:
//    - LoRa in continuous RX; every packet is appended to /log/busTest.csv
//    - every 5 s: W5500 register read (link status) + SD append
//  It counts errors per device. Run it with test_14_lora_tx on a node
//  for 10+ minutes: all counters except "rx" should stay at 0.
//  Results on Serial and on the OLED (J4).
// =====================================================================
#include <SPI.h>
#include <LoRa.h>
#include <SD.h>
#include <Ethernet.h>
#include "esp_mac.h"
#include "../oled_status.h"

#define CS_LORA 7
#define CS_ETH 10
#define CS_SD 21
#define DIO0 3

bool loraOk, sdOk, ethOk;
uint32_t rx = 0, crcErr = 0, sdErr = 0, ethErr = 0, sdWrites = 0;
int lastRssi = 0;

bool sdAppend(const String& line) {
  File f = SD.open("/log/busTest.csv", FILE_APPEND);
  if (!f) { sdErr++; return false; }
  f.println(line); f.close(); sdWrites++;
  return true;
}

void showCounters() {
  oledSet(2, "rx %lu crc %lu", (unsigned long)rx, (unsigned long)crcErr);
  if (rx) oledSet(2, "rx %lu crc %lu %ddBm", (unsigned long)rx, (unsigned long)crcErr, lastRssi);
  oledSet(3, sdOk ? "SD wr %lu err %lu" : "SD -", (unsigned long)sdWrites, (unsigned long)sdErr);
  if (ethOk) oledSet(4, "ETH err %lu link %s", (unsigned long)ethErr, Ethernet.linkStatus() == LinkON ? "ON" : "off");
  else       oledSet(4, "ETH -");
  oledShow();
}

void setup() {
  pinMode(CS_LORA, OUTPUT); digitalWrite(CS_LORA, HIGH);
  pinMode(CS_ETH, OUTPUT);  digitalWrite(CS_ETH, HIGH);
  pinMode(CS_SD, OUTPUT);   digitalWrite(CS_SD, HIGH);
  pinMode(20, OUTPUT); digitalWrite(20, LOW);
  pinMode(DIO0, INPUT);
  Serial.begin(115200); delay(1500);
  Serial.println("\n=== GATEWAY TEST 11: shared SPI bus ===");
  oledBegin("T11 SPI bus (all 3)");
  SPI.begin(4, 5, 6);

  LoRa.setPins(CS_LORA, -1, DIO0);
  loraOk = LoRa.begin(433E6);
  if (loraOk) { LoRa.setSyncWord(0x12); LoRa.setSpreadingFactor(7); LoRa.setSignalBandwidth(125E3); LoRa.setCodingRate4(5); LoRa.receive(); }

  sdOk = SD.begin(CS_SD, SPI, 4000000);
  if (sdOk && !SD.exists("/log")) SD.mkdir("/log");

  uint8_t mac[6]; esp_read_mac(mac, ESP_MAC_ETH); mac[0] = (mac[0] | 0x02) & 0xFE;
  Ethernet.init(CS_ETH);
  Ethernet.begin(mac, IPAddress(192, 168, 1, 250));
  ethOk = Ethernet.hardwareStatus() == EthernetW5500;

  Serial.printf("LoRa %s | SD %s | W5500 %s\n", loraOk ? "OK" : "FAIL", sdOk ? "OK" : "FAIL", ethOk ? "OK" : "FAIL");
  oledSet(0, "LoRa %s SD %s ETH %s", loraOk ? "OK" : "NO", sdOk ? "OK" : "NO", ethOk ? "OK" : "NO");
  // LoRa still answering after the other two initialised? (version register 0x12)
  if (loraOk) { digitalWrite(CS_LORA, LOW); SPI.beginTransaction(SPISettings(1000000, MSBFIRST, SPI_MODE0));
                SPI.transfer(0x42); uint8_t v = SPI.transfer(0); SPI.endTransaction(); digitalWrite(CS_LORA, HIGH);
                Serial.printf("SX1278 version 0x%02X (expect 0x12)\n", v); LoRa.receive();
                oledSet(1, "SX1278 ver 0x%02X %s", v, v == 0x12 ? "OK" : "BAD"); }
  else oledSet(1, "SX1278 not found");
  showCounters();
}

void loop() {
  if (loraOk && digitalRead(DIO0)) {
    int n = LoRa.parsePacket();
    if (n > 0) {
      String s; while (LoRa.available()) s += (char)LoRa.read();
      rx++; lastRssi = LoRa.packetRssi();
      Serial.printf("RX %s (RSSI %d)\n", s.c_str(), lastRssi);
      if (sdOk) sdAppend(String(millis()) + "," + s);
    } else crcErr++;
    LoRa.receive();
    showCounters();
  }
  static uint32_t t = 0;
  if (millis() - t > 5000) {
    t = millis();
    if (ethOk && Ethernet.hardwareStatus() != EthernetW5500) ethErr++;
    if (sdOk) sdAppend(String(millis()) + ",tick");
    Serial.printf("rx %lu | crc %lu | sd writes %lu err %lu | eth err %lu | link %s\n", (unsigned long)rx, (unsigned long)crcErr,
                  (unsigned long)sdWrites, (unsigned long)sdErr, (unsigned long)ethErr,
                  ethOk ? (Ethernet.linkStatus() == LinkON ? "ON" : "off") : "-");
    showCounters();
  }
}
