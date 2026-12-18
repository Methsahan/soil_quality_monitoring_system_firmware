#include <Arduino.h>
// =====================================================================
//  GATEWAY TEST 10 - LoRa Ra-02 receiver (U3, bottom side) + OLED + Wi-Fi page
//
//  Your working receiver sketch on the gateway PCB. Changes from the
//  breadboard version:
//    - W5500 CS (GPIO10) and SD CS (GPIO21) are driven HIGH first: they
//      share SCK/MISO/MOSI with the Ra-02 on this board
//    - buzzer pin (GPIO20) held LOW
//  Pair with Node/tests/test_14_lora_tx (format NODE1|SEQ|UPTIME|NOTE).
//  Packets from node_main (D|...) also show up here as raw text.
// =====================================================================
#include <SPI.h>
#include <LoRa.h>
#include <WiFi.h>
#include <WebServer.h>
#include <Wire.h>
#include <U8g2lib.h>

#define LORA_SCK   4
#define LORA_MISO  5
#define LORA_MOSI  6
#define LORA_SS    7
#define LORA_RST   -1
#define LORA_DIO0  3
#define LORA_FREQ  433E6
#define PIN_ETH_CS 10
#define PIN_SD_CS  21
#define PIN_BUZ    20
#define OLED_SDA   8
#define OLED_SCL   9

U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE);   // SSD1306: U8G2_SSD1306_128X64_NONAME_F_HW_I2C

const char* AP_SSID = "LoRa-Receiver-Test";
const char* AP_PASS = "12345678";
WebServer server(80);

uint32_t totalReceived = 0, missedPackets = 0, lastSeq = 0;
bool hasLastSeq = false, loraReady = false;
int latestRssi = 0; float latestSnr = 0;
String latestPayload = "Waiting for packets...";
unsigned long lastRxMillis = 0, lastOledMs = 0;

String age(unsigned long ms) {
  if (!ms) return "never";
  unsigned long s = (millis() - ms) / 1000;
  return s < 60 ? String(s) + "s" : String(s / 60) + "m" + String(s % 60) + "s";
}

// ---- LoRa start-up diagnosis ------------------------------------------
// 3V3_RF (LoRa, W5500, SD) comes from the LD1117 on the J1 5 V jack side of
// D2. USB alone powers the ESP32 + OLED but NOT the radio.
#define PIN_VSENSE5 1
float v5Rail = 0;
uint8_t loraVer = 0;

float read5V() {
  long mv = 0; for (int i = 0; i < 8; i++) mv += analogReadMilliVolts(PIN_VSENSE5);
  return mv / 8.0f * 2.0f / 1000.0f;
}

uint8_t readLoraVersion() {                     // SX1278 RegVersion (0x42) should read 0x12
  SPI.beginTransaction(SPISettings(1000000, MSBFIRST, SPI_MODE0));
  digitalWrite(LORA_SS, LOW);
  SPI.transfer(0x42); uint8_t v = SPI.transfer(0);
  digitalWrite(LORA_SS, HIGH);
  SPI.endTransaction();
  return v;
}

bool startLora() {
  v5Rail = read5V();
  if (!LoRa.begin(LORA_FREQ)) {
    loraVer = readLoraVersion();
    Serial.printf("LoRa.begin() failed: version 0x%02X (expect 0x12), 5V jack rail %.2f V\n", loraVer, v5Rail);
    if (v5Rail < 4.0f) Serial.println("  -> no 5 V on J1: USB alone does not power 3V3_RF (LoRa/W5500/SD). Plug in the 5 V adapter.");
    else if (loraVer == 0x00 || loraVer == 0xFF) Serial.println("  -> no reply: check U3 soldering (bottom side), 3V3_RF on C4/C6, MISO/SCK/NSS");
    else Serial.println("  -> wrong reply: another SPI device is driving MISO (W5500/SD CS high?)");
    return false;
  }
  LoRa.setSyncWord(0x12);
  LoRa.setSpreadingFactor(7);
  LoRa.setSignalBandwidth(125E3);
  LoRa.setCodingRate4(5);
  Serial.println("LoRa receiver initialized.");
  return true;
}

void drawLoraFail() {
  char b[24];
  u8g2.drawStr(0, 10, "LoRa Init FAILED!");
  snprintf(b, sizeof(b), "ver 0x%02X  5V %.2fV", loraVer, v5Rail);
  u8g2.drawStr(0, 22, b);
  if (v5Rail < 4.0f) { u8g2.drawStr(0, 35, "No 5V on J1 jack!"); u8g2.drawStr(0, 48, "USB can't power radio"); }
  else if (loraVer == 0x00 || loraVer == 0xFF) { u8g2.drawStr(0, 35, "No reply from Ra-02"); u8g2.drawStr(0, 48, "check U3, 3V3_RF"); }
  else { u8g2.drawStr(0, 35, "Bad reply: SPI bus"); u8g2.drawStr(0, 48, "conflict (W5500/SD?)"); }
  u8g2.drawStr(0, 61, "retrying every 3 s");
}

void updateOled() {
  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_6x10_tf);
  if (!loraReady) { drawLoraFail(); u8g2.sendBuffer(); return; }
  u8g2.drawStr(0, 10, ("RX:" + String(totalReceived) + " Miss:" + String(missedPackets)).c_str());
  u8g2.drawStr(0, 22, lastRxMillis ? ("RSSI:" + String(latestRssi) + " SNR:" + String(latestSnr, 1)).c_str() : "RSSI:-- SNR:--");
  u8g2.drawStr(0, 35, latestPayload.substring(0, 21).c_str());
  u8g2.drawStr(0, 48, ("Last RX: " + age(lastRxMillis)).c_str());
  u8g2.drawStr(0, 61, ("IP: " + WiFi.softAPIP().toString()).c_str());
  u8g2.sendBuffer();
}

void handleRoot() {
  String h = "<html><head><meta http-equiv='refresh' content='2'><meta name='viewport' content='width=device-width'></head>"
             "<body style='font-family:sans-serif;background:#0f172a;color:#e2e8f0'><h2>Gateway PCB LoRa RX test</h2>";
  h += "<p>Received " + String(totalReceived) + " | missed " + String(missedPackets) + " | RSSI " + String(latestRssi) +
       " dBm | SNR " + String(latestSnr, 1) + " dB | last " + age(lastRxMillis) + "</p><pre>" + latestPayload + "</pre></body></html>";
  server.send(200, "text/html", h);
}

void setup() {
  pinMode(PIN_ETH_CS, OUTPUT); digitalWrite(PIN_ETH_CS, HIGH);
  pinMode(PIN_SD_CS, OUTPUT);  digitalWrite(PIN_SD_CS, HIGH);
  pinMode(PIN_BUZ, OUTPUT);    digitalWrite(PIN_BUZ, LOW);
  Serial.begin(115200);
  delay(1500);
  Serial.println("\n=== GATEWAY TEST 10: LoRa RX ===");

  pinMode(LORA_SS, OUTPUT);    digitalWrite(LORA_SS, HIGH);
  analogSetAttenuation(ADC_11db);
  Wire.begin(OLED_SDA, OLED_SCL);
  u8g2.begin();

  SPI.begin(LORA_SCK, LORA_MISO, LORA_MOSI, LORA_SS);
  delay(100);
  LoRa.setPins(LORA_SS, LORA_RST, LORA_DIO0);
  for (int i = 0; i < 5 && !loraReady; i++) {   // give 3V3_RF / the SX1278 time after power-on
    loraReady = startLora();
    if (!loraReady) { updateOled(); delay(300); }
  }

  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID, AP_PASS, 1, 0, 4);
  WiFi.setTxPower(WIFI_POWER_8_5dBm);
  server.on("/", handleRoot);
  server.begin();
  Serial.printf("AP %s  http://%s/\n", AP_SSID, WiFi.softAPIP().toString().c_str());
  updateOled();
}

void loop() {
  server.handleClient();
  static unsigned long lastRetry = 0;
  if (!loraReady && millis() - lastRetry >= 3000) {   // e.g. 5 V adapter plugged in after USB
    lastRetry = millis();
    loraReady = startLora();
    updateOled();
  }
  if (loraReady) {
    int size = LoRa.parsePacket();
    if (size > 0) {
      String in;
      while (LoRa.available()) in += (char)LoRa.read();
      latestRssi = LoRa.packetRssi();
      latestSnr = LoRa.packetSnr();
      latestPayload = in;
      lastRxMillis = millis();
      totalReceived++;
      // NODE1|SEQ|... -> count gaps in the sequence
      int p1 = in.indexOf('|'), p2 = in.indexOf('|', p1 + 1);
      if (p1 > 0 && p2 > p1 && !in.startsWith("D|")) {
        uint32_t seq = in.substring(p1 + 1, p2).toInt();
        if (hasLastSeq && seq > lastSeq + 1) missedPackets += seq - lastSeq - 1;
        lastSeq = seq; hasLastSeq = true;
      }
      Serial.printf("RX: \"%s\" | RSSI %d dBm | SNR %.1f\n", in.c_str(), latestRssi, latestSnr);
      updateOled(); lastOledMs = millis();
    }
  }
  if (millis() - lastOledMs >= 1000) { lastOledMs = millis(); updateOled(); }
}
