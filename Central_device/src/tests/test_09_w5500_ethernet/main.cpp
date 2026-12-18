#include <Arduino.h>
// =====================================================================
//  GATEWAY TEST 09 - W5500 Ethernet (J2: 3V3 G SCK MISO MOSI CS INT RST)
//
//  CS GPIO10, INT GPIO2 (not needed), RST = RC power-on reset on the PCB.
//  Steps: chip detect -> link -> DHCP (static 192.168.1.250 fallback)
//  -> DNS + HTTP GET to example.com -> tiny web page on port 80.
//  Open http://<IP on the OLED>/ from a PC on the same network.
//  Library: Arduino "Ethernet" (2.x). Results on Serial and on the OLED (J4).
// =====================================================================
#include <SPI.h>
#include <Ethernet.h>
#include "esp_mac.h"
#include "../oled_status.h"

#define PIN_ETH_CS 10

class EthServer : public EthernetServer {          // ESP32 core needs begin(uint16_t)
 public:
  explicit EthServer(uint16_t p) : EthernetServer(p) {}
  void begin(uint16_t port = 0) override { (void)port; EthernetServer::begin(); }
};
EthServer server(80);
uint8_t mac[6];
IPAddress staticIp(192, 168, 1, 250);
bool webOn = false;
uint32_t hits = 0;

void setup() {
  pinMode(7, OUTPUT); digitalWrite(7, HIGH);
  pinMode(PIN_ETH_CS, OUTPUT); digitalWrite(PIN_ETH_CS, HIGH);
  pinMode(21, OUTPUT); digitalWrite(21, HIGH);
  pinMode(20, OUTPUT); digitalWrite(20, LOW);
  Serial.begin(115200); delay(1500);
  Serial.println("\n=== GATEWAY TEST 09: W5500 ===");
  oledBegin("T09 W5500 Ethernet");
  SPI.begin(4, 5, 6);
  esp_read_mac(mac, ESP_MAC_ETH);
  mac[0] = (mac[0] | 0x02) & 0xFE;
  Serial.printf("MAC %02X:%02X:%02X:%02X:%02X:%02X\n", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

  Ethernet.init(PIN_ETH_CS);
  Ethernet.begin(mac, staticIp);
  switch (Ethernet.hardwareStatus()) {
    case EthernetW5500: Serial.println("W5500 found"); oledLog("W5500 found"); break;
    case EthernetNoHardware:
      Serial.println("No Ethernet chip: check J2 wiring, 3V3_RF, CS on GPIO10");
      oledLog("NO W5500 CHIP"); oledLog("check J2 by name,"); oledLog("3V3_RF, CS GPIO10");
      return;
    default: Serial.println("Other WIZnet chip found"); oledLog("Other WIZnet chip"); break;
  }
  oledLog("Waiting for link...");
  uint32_t t0 = millis();
  while (Ethernet.linkStatus() != LinkON && millis() - t0 < 5000) delay(100);
  if (Ethernet.linkStatus() != LinkON) {
    Serial.println("No link: plug in the cable (router / switch / PC)");
    oledSet(1, "NO LINK: plug cable"); oledShow();
    return;
  }
  oledSet(1, "Link ON, DHCP..."); oledShow();
  Serial.println("Link ON, DHCP...");
  bool dhcp = Ethernet.begin(mac, 8000, 2000);
  if (!dhcp) Ethernet.begin(mac, staticIp);
  String ip = Ethernet.localIP().toString();
  Serial.printf("%s %s\n", dhcp ? "DHCP IP" : "DHCP failed, static IP", ip.c_str());
  Serial.print("Gateway "); Serial.print(Ethernet.gatewayIP()); Serial.print("  DNS "); Serial.println(Ethernet.dnsServerIP());
  oledLog("%s %s", dhcp ? "DHCP" : "Static", ip.c_str());

  EthernetClient c;
  if (c.connect("example.com", 80)) {
    c.print("HEAD / HTTP/1.1\r\nHost: example.com\r\nConnection: close\r\n\r\n");
    t0 = millis(); while (!c.available() && millis() - t0 < 3000) delay(10);
    String st = c.readStringUntil('\n'); st.trim();
    Serial.println("Internet: " + st);
    if (st.startsWith("HTTP")) oledLog("Internet: %s", st.substring(9).c_str());
    else oledLog("Internet: no reply");
    c.stop();
  } else { Serial.println("Internet: connect to example.com failed (no internet / DNS)"); oledLog("Internet: FAIL"); }
  server.begin();
  webOn = true;
  Serial.println("Web test page on port 80");
  oledSet(4, "Web :80  hits 0"); oledShow();
}

void loop() {
  EthernetClient c = server.available();
  if (!c) { Ethernet.maintain(); return; }
  c.setTimeout(500);
  while (c.connected()) { String l = c.readStringUntil('\n'); if (l.length() <= 1) break; }
  c.printf("HTTP/1.0 200 OK\r\nContent-Type: text/html\r\nConnection: close\r\n\r\n"
           "<h2>SMS gateway W5500 OK</h2><p>uptime %lu s</p>", millis() / 1000);
  c.stop();
  if (webOn) { hits++; oledSet(4, "Web :80  hits %lu", (unsigned long)hits); oledShow(); }
}
