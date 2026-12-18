#include <Arduino.h>
// =====================================================================
//  NODE TEST 14 - LoRa Ra-02 transmitter (U2, bottom side)
//
//  Your working link-test sketch, on the node PCB pins:
//    SCK 4, MISO 5, MOSI 6, NSS 7, DIO0 3, RST not connected (-1)
//  Pair it with Central_device/tests/test_11_lora_rx (or your original
//  receiver). Format: NODE1|SEQ|UPTIME_SEC|NOTE every 3 s.
//  Also prints PWR_IN so you can see the supply dip during TX
//  (MCP1700 is 250 mA max; the Ra-02 draws ~120 mA at 17 dBm).
// =====================================================================
#include <SPI.h>
#include <LoRa.h>
#include <Wire.h>
#include <Adafruit_ADS1X15.h>

#define LORA_SCK   4
#define LORA_MISO  5
#define LORA_MOSI  6
#define LORA_SS    7
#define LORA_RST   -1
#define LORA_DIO0  3
#define LORA_FREQ  433E6

const unsigned long SEND_INTERVAL_MS = 3000;
unsigned long lastSendMs = 0;
uint32_t seqNum = 0;
Adafruit_ADS1115 ads;
bool adsOk;

void setup() {
  pinMode(10, OUTPUT); digitalWrite(10, LOW);   // heater off
  pinMode(1, OUTPUT); digitalWrite(1, HIGH);    // sensor rail off
  Serial.begin(115200);
  delay(1500);
  Serial.println("\n=== NODE TEST 14: LoRa TX ===");
  Wire.begin(8, 9);
  adsOk = ads.begin(0x48);

  SPI.begin(LORA_SCK, LORA_MISO, LORA_MOSI, LORA_SS);
  delay(100);
  LoRa.setPins(LORA_SS, LORA_RST, LORA_DIO0);
  if (!LoRa.begin(LORA_FREQ)) {
    Serial.println("ERROR: LoRa.begin() failed! Check U2 soldering (bottom side), 3V3 and SPI.");
    while (true) delay(1000);
  }
  LoRa.setSyncWord(0x12);
  LoRa.setSpreadingFactor(7);
  LoRa.setSignalBandwidth(125E3);
  LoRa.setCodingRate4(5);
  LoRa.setTxPower(17, PA_OUTPUT_PA_BOOST_PIN);
  Serial.println("Transmitter ready. Sending every 3 s...");
}

void loop() {
  unsigned long now = millis();
  if (now - lastSendMs >= SEND_INTERVAL_MS) {
    lastSendMs = now;
    seqNum++;
    String message = "NODE1|" + String(seqNum) + "|" + String(now / 1000) + "|PCB link test";
    LoRa.beginPacket();
    LoRa.print(message);
    LoRa.endPacket();
    float vin = NAN;
    if (adsOk) { ads.setGain(GAIN_ONE); vin = ads.computeVolts(ads.readADC_SingleEnded(2)) * 2.0f; }
    Serial.printf("TX #%lu -> %s   (PWR_IN %.2f V)\n", (unsigned long)seqNum, message.c_str(), vin);
  }
}
