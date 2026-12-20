#include <Arduino.h>
// =====================================================================
//  Smart Soil Health Node - gateway (central device), final firmware
//  CQI + thermal soil-compaction sensing, BECS research project
//
//  - Decisions per node (decisions.h): Crop Quality Index, Soil Structure
//    Index, "Irrigate now" / "Keep machinery off" / "Compaction rising",
//    passive thermal diffusivity from the daily temperature wave
//  - Store-and-forward: cloud posts that fail go to an SD outbox and are
//    sent again when the internet is back; watchdog restarts on a hang
//
//  - LoRa RX (continuous mode, DIO0 polled) of node packets, ACK with
//    UTC time + queued command (heat pulse, interval, live mode, calibration)
//  - Node raw-signal (R) and calibration (K) packets -> web UI
//  - microSD log: /log/YYYYMMDD.csv (one file per local day) + /log/events.csv
//  - DS3231 RTC (UTC), set by NTP over Ethernet / Wi-Fi, or serial "settime"
//  - W5500 Ethernet (DHCP, static fallback): web UI + JSON API + optional cloud POST
//  - Wi-Fi AP: same web UI + SD file download
//  - OLED status pages, buzzer alarms
//  - Self-checks: box leak comb, box tilt (ADXL345), box humidity (AHT20),
//    5 V supply (VSENSE5), node offline / leak / fallen / shock
//
//  Web UI (webui.h): http://192.168.4.1 on the "SMS-Gateway" Wi-Fi, or the
//  Ethernet address shown on the OLED.
//    GET /                 page
//    GET /api/latest       everything as JSON
//    GET /api/cmd?node=N01&c=CAP%20m1_dry   queue a node command (see protocol.h)
//    GET /api/silence      silence the critical alarm
//    GET /api/zero         save the gateway box tilt reference
//    GET /api/farm?node=N01&crop=1&tex=2   crop profile and soil texture of a node
//
//  PlatformIO env: see platformio.ini USB CDC On Boot = Enabled.
//  Libraries: LoRa, U8g2, RTClib, Adafruit AHTX0, Adafruit BMP280,
//             Ethernet (Arduino, W5500), SD/WiFi/WebServer (ESP32 core).
// =====================================================================
#include <SPI.h>
#include <Wire.h>
#include <LoRa.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <WebServer.h>
#include <SD.h>
#include <Ethernet.h>
#include <EthernetUdp.h>
#include <U8g2lib.h>
#include <RTClib.h>
#include <Adafruit_AHTX0.h>
#include <Adafruit_BMP280.h>
#include <Preferences.h>
#include <functional>

#include "config.h"
#include "protocol.h"
#include "adxl345.h"
#include "webui.h"
#include "decisions.h"
#include "esp_task_wdt.h"

// EthernetServer::begin() does not override the ESP32 core's Server::begin(uint16_t)
class EthServer : public EthernetServer {
 public:
  explicit EthServer(uint16_t p) : EthernetServer(p) {}
  void begin(uint16_t port = 0) override { (void)port; EthernetServer::begin(); }
};

// ---------------- devices ----------------
#if OLED_FLIP
#define OLED_ROT U8G2_R2
#else
#define OLED_ROT U8G2_R0
#endif
#if OLED_SH1106
U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2(OLED_ROT, U8X8_PIN_NONE);
#else
U8G2_SSD1306_128X64_NONAME_F_HW_I2C u8g2(OLED_ROT, U8X8_PIN_NONE);
#endif
RTC_DS3231 rtc;
Adafruit_AHTX0 aht;
Adafruit_BMP280 bmp;
ADXL345Lite adxl;
WebServer web(80);
EthServer ethServer(80);
EthernetUDP ethUdp;

bool rtcOk = false, ahtOk = false, bmpOk = false, adxlOk = false, loraOk = false, sdOk = false;
bool ethHw = false, ethUp = false;
time_t softEpoch = 0; uint32_t softEpochMs = 0;     // fallback clock if the RTC is missing

// ---------------- data ----------------
struct NodeCmd { uint16_t id; String c; };

struct NodeState {
  bool     used;
  char     id[8];
  bool     hasSeq;
  uint32_t lastSeq, rxCount, missed;
  int      rssi;
  float    snr;
  time_t   lastRx;
  uint32_t flags;
  char     reason;
  float    f[F_COUNT];
  float    hp[F_COUNT];          // last heat-pulse fields (arrive once a day)
  time_t   hpTime;
  float    raw[RW_COUNT];        // last raw-signal packet
  time_t   rawTime;
  float    cal[CA_COUNT];        // last calibration packet
  time_t   calTime;
  NodeCmd  q[CMD_QUEUE_LEN];     // commands waiting for the node (q[0] goes in the next ACK)
  int      qn;
  uint16_t doneId;               // last command id the node reported as run
  String   result;               // its reply
  uint16_t intervalMin;
  uint32_t hpFlags;              // node flags when the heat pulse ran
  uint8_t  crop, tex;            // crop profile / soil texture (decisions.h)
  float    cqi, ssi, sub[5];     // latest indices (NAN = not available)
  float    rhoRise;              // g/cm3 density change since last month (NAN = not enough data)
  PassiveResult pas;             // passive diffusivity (daily wave)
  time_t   pasTime;
};
NodeState nodes[MAX_NODES];

// temperature pairs for the passive method, one buffer per node slot
struct PassBuf { uint16_t n; uint32_t t[PASSIVE_MAX_SAMPLES]; float a[PASSIVE_MAX_SAMPLES], b[PASSIVE_MAX_SAMPLES]; };
PassBuf pbuf[MAX_NODES];
uint16_t nextCmdId = 1;

struct Hist { time_t t; char node[8]; uint32_t seq; int rssi; float snr; uint32_t flags; char reason; String raw; };
Hist hist[HISTORY_LEN];
int histCount = 0;
uint32_t totalRx = 0, badRx = 0;

// gateway self-check
float boxRh = NAN, boxT = NAN, boxP = NAN, boxTilt = NAN, v5 = NAN;
bool boxLeak = false;
float leakMv = NAN;                     // box leak comb, mV (dry is high, water pulls it down)
int leakThMv = LEAK_THRESH_MV;          // below this = water. Set with /api/leakth or "leakth <mV>" (NVS gwcal/leak_mv)
float tiltRef[3]; bool tiltRefValid = false;

// alarms
struct Alarm { String key; String text; bool critical; };
#define MAX_ALARMS 40
Alarm alarms[MAX_ALARMS]; int alarmCount = 0;
String critSig, warnSig, silencedSig, lastWarnSig;
uint32_t lastCritBeep = 0;

// =====================================================================
//  Time
// =====================================================================
time_t utcNow() {
  if (rtcOk) return rtc.now().unixtime();
  return softEpoch + (millis() - softEpochMs) / 1000;
}
void setUtc(time_t t) {
  if (rtcOk) rtc.adjust(DateTime((uint32_t)t));
  softEpoch = t; softEpochMs = millis();
}
String fmtLocal(time_t utc, bool withDate = true) {
  DateTime d((uint32_t)(utc + TZ_OFFSET_MIN * 60));
  char b[24];
  if (withDate) snprintf(b, sizeof(b), "%04d-%02d-%02d %02d:%02d:%02d", d.year(), d.month(), d.day(), d.hour(), d.minute(), d.second());
  else snprintf(b, sizeof(b), "%02d:%02d:%02d", d.hour(), d.minute(), d.second());
  return b;
}
String fmtAge(time_t t) {
  if (t == 0) return "never";
  long s = (long)(utcNow() - t);
  if (s < 0) s = 0;
  if (s < 60) return String(s) + "s";
  if (s < 3600) return String(s / 60) + "m";
  if (s < 86400) return String(s / 3600) + "h" + String((s % 3600) / 60) + "m";
  return String(s / 86400) + "d";
}

// NTP over any UDP (EthernetUDP or WiFiUDP)
bool ntpSync(UDP& udp) {
  uint8_t pkt[48] = {0};
  pkt[0] = 0xE3; pkt[2] = 6; pkt[3] = 0xEC;
  udp.begin(2390);
  if (!udp.beginPacket(NTP_SERVER, 123)) { udp.stop(); return false; }
  udp.write(pkt, 48);
  udp.endPacket();
  uint32_t t0 = millis();
  while (millis() - t0 < 1500) {
    if (udp.parsePacket() >= 48) {
      udp.read(pkt, 48);
      uint32_t secs1900 = ((uint32_t)pkt[40] << 24) | ((uint32_t)pkt[41] << 16) | ((uint32_t)pkt[42] << 8) | pkt[43];
      udp.stop();
      if (secs1900 < 3900000000UL) return false;
      setUtc((time_t)(secs1900 - 2208988800UL));
      return true;
    }
    delay(10);
  }
  udp.stop();
  return false;
}

void tryNtp() {
  bool ok = false;
  if (ethUp) ok = ntpSync(ethUdp);
  if (!ok && WiFi.status() == WL_CONNECTED) { WiFiUDP w; ok = ntpSync(w); }
  Serial.printf("NTP %s -> %s\n", ok ? "OK" : "failed", fmtLocal(utcNow()).c_str());
}

// =====================================================================
//  Buzzer (non-blocking)
// =====================================================================
int beepsLeft = 0; bool buzOn = false; uint32_t buzT = 0;
void beep(int n) { if (n > beepsLeft) beepsLeft = n; }
void buzzerTask() {
  if (buzOn) {
    if (millis() - buzT >= 120) { digitalWrite(PIN_BUZ, LOW); buzOn = false; buzT = millis(); }
  } else if (beepsLeft > 0 && millis() - buzT >= 160) {
    digitalWrite(PIN_BUZ, HIGH); buzOn = true; buzT = millis(); beepsLeft--;
  }
}

// =====================================================================
//  SD logging
// =====================================================================
String fmtField(float v, int dec) { return (isnan(v) || isinf(v)) ? String("") : String(v, (unsigned int)dec); }

void logEvent(const String& level, const String& msg) {
  Serial.printf("[%s] %s\n", level.c_str(), msg.c_str());
  if (!sdOk) return;
  File f = SD.open("/log/events.csv", FILE_APPEND);
  if (!f) return;
  f.printf("%s,%s,%s\n", fmtLocal(utcNow()).c_str(), level.c_str(), msg.c_str());
  f.close();
}

void logPacket(const NodeState& n, int rssi, float snr) {
  if (!sdOk) return;
  DateTime d((uint32_t)(utcNow() + TZ_OFFSET_MIN * 60));
  char path[24];
  snprintf(path, sizeof(path), "/log/%04d%02d%02d.csv", d.year(), d.month(), d.day());
  bool isNew = !SD.exists(path);
  File f = SD.open(path, FILE_APPEND);
  if (!f) { sdOk = false; logEvent("WARN", "SD write failed"); return; }
  if (isNew) {
    f.print("local_time,utc,node,seq,reason,flags,rssi,snr");
    for (int i = 0; i < F_COUNT; i++) { f.print(','); f.print(SMS_FIELD_NAMES[i]); }
    f.print(",cqi,ssi,alpha_passive");
    f.println();
  }
  f.printf("%s,%lu,%s,%lu,%c,%lX,%d,%.1f", fmtLocal(utcNow()).c_str(), (unsigned long)utcNow(), n.id,
           (unsigned long)n.lastSeq, n.reason, (unsigned long)n.flags, rssi, snr);
  for (int i = 0; i < F_COUNT; i++) { f.print(','); f.print(fmtField(n.f[i], SMS_FIELD_DEC[i])); }
  f.printf(",%s,%s,%s", fmtField(n.cqi, 1).c_str(), fmtField(n.ssi, 3).c_str(), fmtField(n.pas.ok ? n.pas.alpha : NAN, 3).c_str());
  f.println();
  f.close();
}

// =====================================================================
//  JSON helpers
// =====================================================================
String jnum(float v, int dec) { return (isnan(v) || isinf(v)) ? String("null") : String(v, (unsigned int)dec); }
String jstr(const String& in) {
  String o = "\"";
  for (unsigned i = 0; i < in.length(); i++) {
    char c = in[i];
    if (c == '"' || c == '\\') { o += '\\'; o += c; }
    else if ((uint8_t)c < 0x20) o += ' ';
    else o += c;
  }
  return o + "\"";
}

// one node, flat (cloud upload, serial "nodes")
String nodeJson(const NodeState& n) {
  String s = "{\"id\":\"" + String(n.id) + "\",\"seq\":" + n.lastSeq + ",\"rx\":" + n.rxCount +
             ",\"missed\":" + n.missed + ",\"rssi\":" + n.rssi + ",\"snr\":" + String(n.snr, 1) +
             ",\"last_rx\":" + (unsigned long)n.lastRx + ",\"reason\":\"" + n.reason +
             "\",\"flags\":" + n.flags;
  for (int i = 0; i < F_COUNT; i++) {
    float v = (i >= F_HP_DT && i <= F_HP_Q) ? n.hp[i] : n.f[i];
    s += ",\"" + String(SMS_FIELD_NAMES[i]) + "\":" + jnum(v, SMS_FIELD_DEC[i]);
  }
  s += ",\"hp_time\":" + String((unsigned long)n.hpTime);
  s += ",\"emode\":" + jnum(n.raw[RW_EMODE], 0) + ",\"crop\":" + jstr(CROPS[n.crop].name) + ",\"texture\":" + jstr(TEXTURES[n.tex].name);
  s += ",\"cqi\":" + jnum(n.cqi, 1) + ",\"ssi\":" + jnum(n.ssi, 3) + ",\"rho_rise\":" + jnum(n.rhoRise, 3);
  for (int i = 0; i < 5; i++) s += ",\"s_" + String(CQI_SUB_NAMES[i]) + "\":" + jnum(n.sub[i], 3);
  s += ",\"alpha_passive\":" + jnum(n.pas.ok ? n.pas.alpha : NAN, 4) + ",\"lag_h\":" + jnum(n.pas.ok ? n.pas.lagH : NAN, 2);
  s += ",\"interval\":" + String(n.intervalMin);
  // this node's current alerts, exactly as shown on the OLED / gateway page (k = stable key)
  s += ",\"alerts\":[";
  String pre = String(n.id) + ":";
  bool first = true;
  for (int i = 0; i < alarmCount; i++) {
    if (!alarms[i].key.startsWith(pre)) continue;
    if (!first) s += ',';
    first = false;
    String t = alarms[i].text;
    if (t.startsWith(String(n.id) + ": ")) t = t.substring(strlen(n.id) + 2);
    s += "{\"k\":" + jstr(alarms[i].key.substring(pre.length())) + ",\"t\":" + jstr(t) + ",\"c\":" + (alarms[i].critical ? "true" : "false") + "}";
  }
  s += "]}";
  return s;
}

// HTTPS needs Wi-Fi (the W5500 Ethernet stack has no TLS); plain HTTP uses Ethernet first.
bool cloudOnline() {
  if (strlen(CLOUD_HOST) == 0) return false;
  return CLOUD_TLS ? WiFi.status() == WL_CONNECTED : (ethUp || WiFi.status() == WL_CONNECTED);
}

// website upload status (gateway page + serial)
int cloudLastCode = 0;          // last HTTP status, 0 = could not connect
time_t cloudLastOk = 0;         // UTC of the last delivered post
uint32_t cloudSent = 0, cloudFailed = 0;

// true = done with this post (delivered, or refused for good); false = keep it and retry later
bool cloudPost(const String& json) {
  Client* c = nullptr;
  EthernetClient ec; WiFiClient wc; WiFiClientSecure sc;
  if (CLOUD_TLS) {
    if (WiFi.status() != WL_CONNECTED) return false;
    sc.setInsecure();             // encrypted; the server certificate is not checked (no CA bundle on the gateway)
    sc.setHandshakeTimeout(CLOUD_TIMEOUT_MS / 1000);
    c = &sc;
  } else if (ethUp) c = &ec;
  else if (WiFi.status() == WL_CONNECTED) c = &wc;
  else return false;
  c->setTimeout(CLOUD_TIMEOUT_MS);
  esp_task_wdt_reset();
  if (!c->connect(CLOUD_HOST, CLOUD_PORT)) {
    Serial.println("cloud: connect failed");
    cloudLastCode = 0; cloudFailed++;
    return false;
  }
  c->printf("POST %s HTTP/1.1\r\nHost: %s\r\nContent-Type: application/json\r\nContent-Length: %u\r\n",
            CLOUD_PATH, CLOUD_HOST, json.length());
  if (strlen(CLOUD_KEY)) c->printf("X-API-Key: %s\r\n", CLOUD_KEY);
  if (strlen(CLOUD_BYPASS)) c->printf("x-vercel-protection-bypass: %s\r\n", CLOUD_BYPASS);
  c->print("User-Agent: sms-gateway\r\nConnection: close\r\n\r\n");
  c->print(json);
  uint32_t t0 = millis();
  while (!c->available() && c->connected() && millis() - t0 < CLOUD_TIMEOUT_MS) delay(5);
  String status = c->readStringUntil('\n');
  status.trim();
  Serial.printf("cloud: %s\n", status.length() ? status.c_str() : "no reply");
  c->stop();
  esp_task_wdt_reset();
  int sp = status.indexOf(' ');
  int code = sp > 0 ? status.substring(sp + 1).toInt() : 0;
  cloudLastCode = code;
  bool ok = code >= 200 && code < 300;
  if (ok) { cloudSent++; cloudLastOk = utcNow(); return true; }
  cloudFailed++;
  if (code == 401) Serial.println("cloud: rejected, CLOUD_KEY does not match the website's INGEST_KEY");
  // 400/413/422: the website will never accept this post, drop it instead of retrying forever
  return code == 400 || code == 413 || code == 422;
}

size_t outboxBytes() {
  if (!sdOk || !SD.exists(OUTBOX_PATH)) return 0;
  File f = SD.open(OUTBOX_PATH, FILE_READ);
  size_t n = f ? f.size() : 0;
  if (f) f.close();
  return n;
}

// ---------------- store-and-forward outbox (SD) ----------------
void outboxAdd(const String& json) {
  if (!sdOk) return;
  File f = SD.open(OUTBOX_PATH, FILE_APPEND);
  if (!f) return;
  if (f.size() < OUTBOX_MAX_BYTES) f.println(json);
  f.close();
}

void loraPoll();
// send up to OUTBOX_FLUSH_N queued posts; keep the rest (in order)
void outboxFlush() {
  if (!sdOk || !cloudOnline() || !SD.exists(OUTBOX_PATH)) return;
  File in = SD.open(OUTBOX_PATH, FILE_READ);
  if (!in) return;
  File out = SD.open("/outbox.tmp", FILE_WRITE);
  if (!out) { in.close(); return; }
  int sent = 0; bool failed = false; size_t kept = 0;
  while (in.available()) {
    String line = in.readStringUntil('\n'); line.trim();
    if (!line.length()) continue;
    if (!failed && sent < OUTBOX_FLUSH_N) {
      esp_task_wdt_reset();
      if (cloudPost(line)) { sent++; loraPoll(); continue; }
      failed = true;
    }
    out.println(line); kept++;
  }
  in.close(); out.close();
  SD.remove(OUTBOX_PATH);
  if (kept) SD.rename("/outbox.tmp", OUTBOX_PATH); else SD.remove("/outbox.tmp");
  if (sent) logEvent("INFO", "outbox: sent " + String(sent) + ", left " + String(kept));
}

// Posts wait in RAM and go out when the radio has been quiet for a while, so a
// slow internet connection never blocks the node's raw / calibration packets.
#define CLOUD_Q_LEN 4
String cloudQ[CLOUD_Q_LEN]; int cloudQn = 0;
int cloudQSlot[CLOUD_Q_LEN]; uint32_t cloudQSeq[CLOUD_Q_LEN];   // node slot / packet seq of each post (-1 = not a node post)
uint32_t lastLoraRxMs = 0;
void cloudSend(const String& json, int slot = -1, uint32_t seq = 0) {
  if (strlen(CLOUD_HOST) == 0) return;                 // no cloud configured: SD log only
  if (cloudQn < CLOUD_Q_LEN) { cloudQSlot[cloudQn] = slot; cloudQSeq[cloudQn] = seq; cloudQ[cloudQn++] = json; }
  else outboxAdd(json);
}
// the raw packet (energy mode, interval) arrives right after the data packet: put it
// into the post of that packet if the post is still waiting in RAM
void cloudRefresh(const NodeState& n, uint32_t seq) {
  int slot = &n - nodes;
  for (int i = 0; i < cloudQn; i++)
    if (cloudQSlot[i] == slot && cloudQSeq[i] == seq && n.lastSeq == seq) cloudQ[i] = nodeJson(n);
}
bool radioQuiet() { return millis() - lastLoraRxMs > 3000; }
void cloudTask() {
  if (!cloudQn || !radioQuiet()) return;
  String j = cloudQ[0];
  for (int i = 1; i < cloudQn; i++) { cloudQ[i - 1] = cloudQ[i]; cloudQSlot[i - 1] = cloudQSlot[i]; cloudQSeq[i - 1] = cloudQSeq[i]; }
  cloudQ[--cloudQn] = "";
  bool backlog = sdOk && SD.exists(OUTBOX_PATH);       // keep the order: behind a backlog, queue
  if (backlog || !cloudOnline() || !cloudPost(j)) outboxAdd(j);
}

// =====================================================================
//  LoRa
// =====================================================================
bool loraInit() {
  LoRa.setPins(PIN_LORA_NSS, PIN_LORA_RST, PIN_LORA_DIO0);
  if (!LoRa.begin(LORA_FREQ)) return false;
  LoRa.setSyncWord(LORA_SYNC);
  LoRa.setSpreadingFactor(LORA_SF);
  LoRa.setSignalBandwidth(LORA_BW);
  LoRa.setCodingRate4(LORA_CR);
  LoRa.setTxPower(LORA_TX_DBM, PA_OUTPUT_PA_BOOST_PIN);
  LoRa.enableCrc();
  LoRa.receive();                     // continuous RX, DIO0 = RxDone
  return true;
}

// ---------------- per-node farm settings and density history (NVS) ----------------
void farmLoad(NodeState& n) {
  Preferences p; p.begin("gwfarm", true);
  uint16_t v = p.getUShort(n.id, 0xFFFF);
  p.end();
  n.crop = (v != 0xFFFF && (v >> 8) < CROP_COUNT) ? (v >> 8) : DEFAULT_CROP;
  n.tex = (v != 0xFFFF && (v & 0xFF) < TEXTURE_COUNT) ? (v & 0xFF) : DEFAULT_TEXTURE;
}
void farmSave(const NodeState& n) {
  Preferences p; p.begin("gwfarm", false);
  p.putUShort(n.id, (uint16_t)((n.crop << 8) | n.tex));
  p.end();
}

// daily bulk density, 32-day ring per node
struct RhoHist { int32_t day[32]; float rho[32]; };
int32_t localDay() { return (int32_t)((utcNow() + TZ_OFFSET_MIN * 60) / 86400); }
bool rhoLoad(const char* id, RhoHist& h) {
  Preferences p; p.begin("gwrho", true);
  bool ok = p.getBytes(id, &h, sizeof(h)) == sizeof(h);
  p.end();
  if (!ok) for (int i = 0; i < 32; i++) { h.day[i] = -1; h.rho[i] = NAN; }
  return ok;
}
void rhoAdd(const char* id, float rho) {
  RhoHist h; rhoLoad(id, h);
  int32_t d = localDay();
  h.day[d % 32] = d; h.rho[d % 32] = rho;
  Preferences p; p.begin("gwrho", false); p.putBytes(id, &h, sizeof(h)); p.end();
}
// mean of the last 7 days minus the mean 25-31 days ago (needs 2 values in each)
float rhoMonthRise(const char* id) {
  RhoHist h;
  if (!rhoLoad(id, h)) return NAN;
  int32_t d = localDay();
  double sN = 0, sO = 0; int nN = 0, nO = 0;
  for (int i = 0; i < 32; i++) {
    if (h.day[i] < 0 || isnan(h.rho[i])) continue;
    int32_t age = d - h.day[i];
    if (age >= 0 && age <= 6) { sN += h.rho[i]; nN++; }
    else if (age >= 25 && age <= 31) { sO += h.rho[i]; nO++; }
  }
  return (nN >= 2 && nO >= 2) ? (float)(sN / nN - sO / nO) : NAN;
}

NodeState* findNode(const String& id, bool create) {
  for (auto& n : nodes) if (n.used && id == n.id) return &n;
  if (!create || id.length() == 0 || id.length() > 7) return nullptr;
  for (auto& n : nodes) if (!n.used) {
    n = NodeState();
    n.used = true;
    strlcpy(n.id, id.c_str(), sizeof(n.id));
    for (int i = 0; i < F_COUNT; i++) { n.f[i] = NAN; n.hp[i] = NAN; }
    for (int i = 0; i < RW_COUNT; i++) n.raw[i] = NAN;
    for (int i = 0; i < CA_COUNT; i++) n.cal[i] = NAN;
    n.intervalMin = NODE_INTERVAL_MIN;
    n.cqi = n.ssi = n.rhoRise = NAN;
    for (int i = 0; i < 5; i++) n.sub[i] = NAN;
    n.pas.ok = false;
    pbuf[&n - nodes].n = 0;
    farmLoad(n);
    n.rhoRise = rhoMonthRise(n.id);
    return &n;
  }
  return nullptr;
}

void addHistory(const char* node, uint32_t seq, int rssi, float snr, uint32_t flags, char reason, const String& raw) {
  for (int i = min(histCount, HISTORY_LEN - 1); i > 0; i--) hist[i] = hist[i - 1];
  hist[0].t = utcNow(); strlcpy(hist[0].node, node, sizeof(hist[0].node));
  hist[0].seq = seq; hist[0].rssi = rssi; hist[0].snr = snr; hist[0].flags = flags; hist[0].reason = reason;
  hist[0].raw = raw;
  if (histCount < HISTORY_LEN) histCount++;
}

// seconds of live mode left (0 = node is in its normal sleep cycle)
long liveLeft(const NodeState& n) {
  if (!n.rawTime || isnan(n.raw[RW_LIVE_S]) || n.raw[RW_LIVE_S] <= 0) return 0;
  long since = (long)(utcNow() - n.rawTime);
  if (since > LIVE_STALE_S) return 0;
  long left = (long)n.raw[RW_LIVE_S] - since;
  return left > 0 ? left : 0;
}

// expected time between packets (survival mode sends every 4th interval, off mode every 2 h)
long expectedGapS(const NodeState& n) {
  long g = (long)n.intervalMin * 60;
  float em = n.raw[RW_EMODE];
  if (!isnan(em) && (int)em == EM_SURVIVAL) g *= 4;
  if (!isnan(em) && (int)em == EM_OFF) g = 120L * 60;
  return g;
}
bool nodeOffline(const NodeState& n, time_t now) {
  return n.lastRx && (long)(now - n.lastRx) > (long)(expectedGapS(n) * NODE_OFFLINE_FACTOR) + NODE_OFFLINE_GRACE_S;
}

// bulk density usable for the indices: recent, and not taken during a fault
float densityNow(const NodeState& n) {
  if (!n.hpTime || (long)(utcNow() - n.hpTime) > HP_MAX_AGE_H * 3600L) return NAN;
  if (n.hpFlags & (FL_HEATER | FL_NTC | FL_M2 | FL_LEAK | FL_FALLEN | FL_MOVED | FL_ALIGN)) return NAN;
  if (n.flags & (FL_FALLEN | FL_MOVED)) return NAN;                  // probe disturbed since
  return n.hp[F_HP_RHO];
}

// readings taken during a fault are left out of the CQI
void computeDecisions(NodeState& n) {
  const CropProfile& cp = CROPS[n.crop];
  n.ssi = ssiScore(densityNow(n), TEXTURES[n.tex]);
  if (n.flags & FL_CRITICAL_MASK) { n.cqi = NAN; for (int i = 0; i < 5; i++) n.sub[i] = NAN; return; }
  float theta = (n.flags & FL_M2) ? NAN : n.f[F_THETA];
  float ph = (n.flags & FL_PH) ? NAN : n.f[F_PH];
  float ec = (n.flags & FL_EC) ? NAN : n.f[F_EC];
  float t = (!(n.flags & FL_DS2) && !isnan(n.f[F_T20])) ? n.f[F_T20] : ((n.flags & FL_DS1) ? NAN : n.f[F_T10]);
  CqiResult r = cqiCompute(cp, theta, ph, ec, t, n.ssi);
  n.cqi = r.cqi;
  for (int i = 0; i < 5; i++) n.sub[i] = r.sub[i];
}

// one temperature pair per PASSIVE_SAMPLE_MIN, refit when a day is covered
void passiveAdd(NodeState& n) {
  if (n.flags & (FL_DS1 | FL_DS2)) return;
  float a = n.f[F_T10], b = n.f[F_T20];
  if (isnan(a) || isnan(b)) return;
  PassBuf& p = pbuf[&n - nodes];
  uint32_t now = utcNow();
  if (p.n && (now < p.t[p.n - 1] || now - p.t[p.n - 1] > 6 * 3600UL)) p.n = 0;   // clock jump or long gap: start again
  if (p.n && now - p.t[p.n - 1] < PASSIVE_SAMPLE_MIN * 60UL) return;
  if (p.n == PASSIVE_MAX_SAMPLES) {
    memmove(p.t, p.t + 1, (p.n - 1) * sizeof(p.t[0]));
    memmove(p.a, p.a + 1, (p.n - 1) * sizeof(p.a[0]));
    memmove(p.b, p.b + 1, (p.n - 1) * sizeof(p.b[0]));
    p.n--;
  }
  p.t[p.n] = now; p.a[p.n] = a; p.b[p.n] = b; p.n++;
  if (p.n >= 24 && p.t[p.n - 1] - p.t[0] >= PASSIVE_MIN_SPAN_H * 3600UL) {
    static float tH[PASSIVE_MAX_SAMPLES];
    for (int i = 0; i < p.n; i++) tH[i] = (p.t[i] - p.t[0]) / 3600.0f;
    n.pas = passiveAlpha(tH, p.a, p.b, p.n, DEPTH_T2_M - DEPTH_T1_M);
    n.pasTime = now;
  }
}

// split "a,b,,c" into out[count] (empty -> NAN)
void parseCsv(const String& csv, float* out, int count) {
  int start = 0;
  for (int i = 0; i < count; i++) {
    int c = csv.indexOf(',', start);
    String tok = (start > (int)csv.length()) ? String("") : (c < 0 ? csv.substring(start) : csv.substring(start, c));
    out[i] = tok.length() ? tok.toFloat() : NAN;
    start = (c < 0) ? csv.length() + 1 : c + 1;
  }
}

// positions of the first k '|' in s; false if fewer
bool splitPipes(const String& s, int* p, int k) {
  int from = 0;
  for (int i = 0; i < k; i++) { p[i] = s.indexOf('|', from); if (p[i] < 0) return false; from = p[i] + 1; }
  return true;
}

// ---------------- command queue ----------------
// characters a command may contain, and the commands the node understands
bool validCmd(const String& c) {
  if (c.length() == 0 || c.length() > 40) return false;
  for (unsigned i = 0; i < c.length(); i++) {
    char ch = c[i];
    if (!isAlphaNumeric(ch) && ch != ' ' && ch != '.' && ch != '_' && ch != '-') return false;
  }
  int sp = c.indexOf(' ');
  String op = sp < 0 ? c : c.substring(0, sp);
  if ((op[0] == 'I' || op[0] == 'L') && op.length() > 1 && op.length() <= 4) {
    for (unsigned i = 1; i < op.length(); i++) if (!isDigit(op[i])) return false;
    return true;
  }
  static const char* const ok[] = {"HP", "Z", "R", "K", "AGAR", "PHCLR", "THCLR", "CAP", "PH", "EC", "VIN",
                                   "DS10", "DS20", "SET", "THP", "ID"};
  for (auto o : ok) if (op == o) return true;
  return false;
}

String queueCmd(NodeState& n, const String& c) {
  for (int i = 0; i < n.qn; i++) if (n.q[i].c == c) return "";      // already waiting
  if (n.qn >= CMD_QUEUE_LEN) return "queue full, wait for the node";
  n.q[n.qn].id = nextCmdId; n.q[n.qn].c = c; n.qn++;
  if (++nextCmdId == 0) nextCmdId = 1;
  logEvent("INFO", "queued " + c + " for " + n.id);
  return "";
}

void popCmd(NodeState& n) {
  if (!n.qn) return;
  for (int i = 1; i < n.qn; i++) n.q[i - 1] = n.q[i];
  n.qn--;
  n.q[n.qn].c = "";
}

// ---------------- packets ----------------
void sendAck(NodeState& n, uint32_t seq) {
  String cmd = n.qn ? String(n.q[0].id) + ":" + n.q[0].c : String("-");
  String a = "A|" + String(n.id) + "|" + String(seq) + "|" + String((unsigned long)utcNow()) + "|" + cmd;
  delay(ACK_DELAY_MS);                // node switches from TX to RX
  LoRa.beginPacket();
  LoRa.print(a);
  LoRa.endPacket();
  LoRa.receive();
  Serial.printf("ACK -> %s\n", a.c_str());
}

// D|node|seq|reason|flags|csv
void evaluateAlarms();
String flagText(uint32_t f);
void handleData(const String& s, int rssi, float snr) {
  int p[5];
  splitPipes(s, p, 5);
  String id = s.substring(p[0] + 1, p[1]);
  uint32_t seq = strtoul(s.substring(p[1] + 1, p[2]).c_str(), nullptr, 10);
  char reason = s.charAt(p[2] + 1);
  uint32_t flags = strtoul(s.substring(p[3] + 1, p[4]).c_str(), nullptr, 16);
  String csv = s.substring(p[4] + 1);

  NodeState* np = findNode(id, true);
  if (!np) { badRx++; Serial.println("Node table full"); return; }
  NodeState& n = *np;

  bool duplicate = n.hasSeq && seq == n.lastSeq;
  sendAck(n, seq);                                    // ACK first: the node is waiting
  if (duplicate) { Serial.printf("Duplicate %s #%lu (ACK resent)\n", n.id, (unsigned long)seq); return; }

  if (n.hasSeq) {
    if (seq > n.lastSeq + 1) n.missed += seq - n.lastSeq - 1;
    else if (seq < n.lastSeq) logEvent("INFO", String(n.id) + " restarted (seq " + seq + ")");
  }
  n.hasSeq = true; n.lastSeq = seq; n.rxCount++;
  n.rssi = rssi; n.snr = snr; n.lastRx = utcNow(); n.flags = flags; n.reason = reason;

  float vals[F_COUNT];
  parseCsv(csv, vals, F_COUNT);
  if (reason == 'S') {
    // shock event: only supply, tilt, alignment and leak are fresh, keep the rest
    for (int i = 0; i < F_COUNT; i++) if (!isnan(vals[i])) n.f[i] = vals[i];
    logEvent("WARN", String(n.id) + " was hit or moved (tilt " + fmtField(vals[F_TILT], 1) + " deg)");
    beep(2);
  } else if (reason == 'A') {
    // hazard change: from deep sleep only some fields are filled, keep the rest
    for (int i = 0; i < F_COUNT; i++) if (!isnan(vals[i])) n.f[i] = vals[i];
    logEvent("INFO", String(n.id) + " hazard change: " + flagText(flags & FL_HAZARD_MASK));
  } else {
    for (int i = 0; i < F_COUNT; i++) n.f[i] = vals[i];
  }
  if (flags & FL_HP_DONE) {
    for (int i = F_HP_DT; i <= F_HP_Q; i++) n.hp[i] = vals[i];
    n.hp[F_HEATER_R] = vals[F_HEATER_R];
    n.hpTime = utcNow();
    n.hpFlags = flags;
    float rho = densityNow(n);
    if (!isnan(rho) && reason != 'L') { rhoAdd(n.id, rho); n.rhoRise = rhoMonthRise(n.id); }
  }
  if (reason != 'S' && reason != 'A') passiveAdd(n);
  computeDecisions(n);
  Serial.printf("RX %s #%lu %c flags %lX RSSI %d SNR %.1f\n", n.id, (unsigned long)seq, reason, (unsigned long)flags, rssi, snr);

  if (reason == 'L') return;                          // live mode: web UI only, not logged
  addHistory(n.id, seq, rssi, snr, flags, reason, s);
  logPacket(n, rssi, snr);
  evaluateAlarms();                                   // alerts in the cloud post match this packet
  cloudSend(nodeJson(n), &n - nodes, seq);
}

// R|node|seq|doneId|result|csv
void handleRaw(const String& s) {
  int p[5];
  if (!splitPipes(s, p, 5)) { badRx++; return; }
  NodeState* np = findNode(s.substring(p[0] + 1, p[1]), true);
  if (!np) return;
  NodeState& n = *np;
  uint16_t done = (uint16_t)s.substring(p[2] + 1, p[3]).toInt();
  String result = s.substring(p[3] + 1, p[4]);
  parseCsv(s.substring(p[4] + 1), n.raw, RW_COUNT);
  n.rawTime = utcNow();
  if (!isnan(n.raw[RW_INTERVAL]) && n.raw[RW_INTERVAL] >= 1) n.intervalMin = (uint16_t)n.raw[RW_INTERVAL];
  if (done && (done != n.doneId || result != n.result)) logEvent("INFO", String(n.id) + " cmd #" + done + ": " + result);
  n.doneId = done; n.result = result;
  // the command is done: take it off the queue (any node: an ID change renames the sender)
  if (done) for (auto& m : nodes) if (m.used && m.qn && m.q[0].id == done) popCmd(m);
  cloudRefresh(n, strtoul(s.substring(p[1] + 1, p[2]).c_str(), nullptr, 10));
  Serial.printf("RAW %s live %s s, cmd #%u %s\n", n.id, fmtField(n.raw[RW_LIVE_S], 0).c_str(), done, result.c_str());
}

// K|node|seq|csv
void handleCal(const String& s) {
  int p[3];
  if (!splitPipes(s, p, 3)) { badRx++; return; }
  NodeState* np = findNode(s.substring(p[0] + 1, p[1]), true);
  if (!np) return;
  parseCsv(s.substring(p[2] + 1), np->cal, CA_COUNT);
  np->calTime = utcNow();
  Serial.printf("CAL %s\n", np->id);
}

void handlePacket(const String& s, int rssi, float snr) {
  totalRx++;
  int p[5];
  if (s.startsWith("D|") && splitPipes(s, p, 5)) handleData(s, rssi, snr);
  else if (s.startsWith("R|")) handleRaw(s);
  else if (s.startsWith("K|")) handleCal(s);
  else {
    // not an SMS packet (e.g. the link-test transmitter) - show it, do not log
    int q = s.indexOf('|');
    String who = q > 0 ? s.substring(0, q) : String("?");
    addHistory(who.c_str(), 0, rssi, snr, 0, '?', s);
    Serial.printf("RX other: %s (RSSI %d)\n", s.c_str(), rssi);
  }
}

void loraPoll() {
  if (!loraOk || digitalRead(PIN_LORA_DIO0) == LOW) return;
  int size = LoRa.parsePacket();
  if (size > 0) {
    String s; s.reserve(size);
    while (LoRa.available()) s += (char)LoRa.read();
    int rssi = LoRa.packetRssi(); float snr = LoRa.packetSnr();
    LoRa.receive();
    lastLoraRxMs = millis();
    handlePacket(s, rssi, snr);
  } else {
    badRx++;                          // CRC error
    LoRa.receive();
  }
}

// =====================================================================
//  Self-checks and alarms
// =====================================================================
// box leak threshold (mV), kept through power loss
bool setLeakTh(int mv) {
  if (mv < 100 || mv > 3000) return false;
  leakThMv = mv;
  Preferences p; p.begin("gwcal", false); p.putInt("leak_mv", mv); p.end();
  boxLeak = leakMv < leakThMv;
  logEvent("INFO", "box leak threshold " + String(mv) + " mV");
  return true;
}

void readBox(bool slow) {
  long lm = 0; for (int i = 0; i < 8; i++) lm += analogReadMilliVolts(PIN_LEAK);
  leakMv = lm / 8.0f;
  boxLeak = leakMv < leakThMv;
  long mv = 0; for (int i = 0; i < 8; i++) mv += analogReadMilliVolts(PIN_VSENSE5);
  v5 = mv / 8.0f * 2.0f / 1000.0f;   // note: C3 ADC tops out near 2.5 V (= 5.0 V here)
  if (!slow) return;
  if (ahtOk) { sensors_event_t h, t; if (aht.getEvent(&h, &t)) { boxRh = h.relative_humidity; boxT = t.temperature; } }
  if (bmpOk && bmp.takeForcedMeasurement()) boxP = bmp.readPressure() / 100.0f;
  if (adxlOk) {
    float g[3];
    if (adxl.readG(g, 16)) {
      if (tiltRefValid) boxTilt = ADXL345Lite::angleBetween(g, tiltRef);
      else { float best = 180; for (int k = 0; k < 3; k++) { float ax[3] = {0, 0, 0}; ax[k] = 1; float a = ADXL345Lite::angleBetween(g, ax); best = min(best, min(a, 180.0f - a)); } boxTilt = best; }
    }
  }
}

// key: stable id (no live numbers) so the buzzer/log only react to new alarms
void addAlarm(const String& key, const String& t, bool crit) { if (alarmCount < MAX_ALARMS) { alarms[alarmCount].key = key; alarms[alarmCount].text = t; alarms[alarmCount].critical = crit; alarmCount++; } }

void evaluateAlarms() {
  alarmCount = 0;
  if (boxLeak) addAlarm("GW:LEAK", "Gateway: water in the box", true);
  if (!isnan(boxTilt) && boxTilt > BOX_TILT_WARN_DEG) addAlarm("GW:TILT", "Gateway: box tilted " + String(boxTilt, 0) + " deg", false);
  if (!isnan(boxRh) && boxRh > BOX_RH_WARN) addAlarm("GW:RH", "Gateway: box humidity " + String(boxRh, 0) + "%", false);
  if (!isnan(v5) && v5 < V5_LOW_WARN) addAlarm("GW:V5", "Gateway: 5 V supply low " + String(v5, 2) + " V", false);
  if (!sdOk) addAlarm("GW:SD", "Gateway: SD card not working", false);
  if (!loraOk) addAlarm("GW:LORA", "Gateway: LoRa radio not found", true);
  for (auto& n : nodes) {
    if (!n.used) continue;
    String id = n.id;
    if (n.flags & FL_LEAK) addAlarm(id + ":LEAK", id + ": water inside the head", true);
    if (n.flags & FL_FALLEN) addAlarm(id + ":FALLEN", id + ": knocked over (" + fmtField(n.f[F_TILT], 0) + " deg)", true);
    else if (n.flags & FL_TILT) addAlarm(id + ":TILT", id + ": leaning " + fmtField(n.f[F_TILT], 0) + " deg, straighten it", false);
    if (n.flags & FL_MOVED) addAlarm(id + ":MOVED", id + ": moved " + fmtField(n.f[F_ALIGN], 0) + " deg from its install position", true);
    else if (n.flags & FL_ALIGN) addAlarm(id + ":ALIGN", id + ": alignment changed " + fmtField(n.f[F_ALIGN], 0) + " deg since install", false);
    if (n.flags & FL_HUMID) addAlarm(id + ":HUMID", id + ": humidity rising in head, check the O-ring", false);
    if (n.flags & FL_HEATER) addAlarm(id + ":HEATER", id + ": heat-pulse probe damaged, density readings paused", false);
    else if (n.flags & FL_HEATER_W) addAlarm(id + ":HEATERW", id + ": heater " + fmtField(n.f[F_HEATER_R], 2) + " ohm (expected 7.5-8.0), check the probe", false);
    if (n.flags & FL_LOWPWR) addAlarm(id + ":LOWPWR", id + ": survival mode, supply " + fmtField(n.f[F_VIN], 2) + " V: check the solar panel", false);
    // farmer decisions (only from data that passed the self-checks)
    if (!(n.flags & FL_CRITICAL_MASK) && !nodeOffline(n, utcNow())) {
      const CropProfile& cp = CROPS[n.crop];
      const SoilTexture& tx = TEXTURES[n.tex];
      float th = (n.flags & FL_M2) ? NAN : n.f[F_THETA];
      if (!isnan(th) && th < cp.thLo) addAlarm(id + ":IRR", id + ": Irrigate now (water " + String(th, 2) + ", " + cp.name + " needs " + String(cp.thLo, 2) + "-" + String(cp.thHi, 2) + " m3/m3)", false);
      if (!isnan(th) && th > tx.thTraffic) addAlarm(id + ":TRAFFIC", id + ": Keep machinery off today, soil too wet (" + String(th, 2) + " m3/m3)", false);
      float rho = densityNow(n);
      if (!isnan(rho) && rho >= tx.rhoLimit - COMPACT_NEAR)
        addAlarm(id + ":COMPACT", id + ": Compaction near the limit (" + String(rho, 2) + " of " + String(tx.rhoLimit, 2) + " g/cm3): plan ripping", false);
      else if (!isnan(n.rhoRise) && n.rhoRise >= COMPACT_MONTH_UP)
        addAlarm(id + ":COMPACT", id + ": Compaction rising (+" + String(n.rhoRise, 2) + " g/cm3 since last month): plan ripping", false);
    }
    uint32_t sensorBits = n.flags & (FL_NTC | FL_DS1 | FL_DS2 | FL_M1 | FL_M2 | FL_PH | FL_EC | FL_ADS1 | FL_ADS2 | FL_ADXL | FL_ENV);
    if (sensorBits) {
      String s = id + ": sensor fault";
      const char* nm[] = {"NTC", "T10", "T20", "M1", "M2", "pH", "EC", "ADS1", "ADS2", "ADXL", "ENV"};
      const uint32_t bits[] = {FL_NTC, FL_DS1, FL_DS2, FL_M1, FL_M2, FL_PH, FL_EC, FL_ADS1, FL_ADS2, FL_ADXL, FL_ENV};
      for (int k = 0; k < 11; k++) if (sensorBits & bits[k]) { s += ' '; s += nm[k]; }
      addAlarm(id + ":SENS" + String(sensorBits, HEX), s, false);
    }
    if (nodeOffline(n, utcNow())) addAlarm(id + ":OFFLINE", id + ": no packet for 2 cycles (" + fmtAge(n.lastRx) + "): sensor fault?", false);
  }
  String c, w;
  for (int i = 0; i < alarmCount; i++) (alarms[i].critical ? c : w) += alarms[i].key + ";";
  if (c != critSig) { if (c.length()) logEvent("CRIT", c); critSig = c; lastCritBeep = 0; }
  if (w != warnSig) {
    // beep once when a warning appears that was not there before
    int from = 0; bool fresh = false;
    while (from < (int)w.length()) { int e = w.indexOf(";", from); String k = w.substring(from, e + 1); if (warnSig.indexOf(k) < 0) fresh = true; from = e + 1; }
    if (fresh) { logEvent("WARN", w); beep(1); }
    warnSig = w;
  }
  if (critSig.length() && critSig != silencedSig && millis() - lastCritBeep > CRIT_BEEP_PERIOD_MS) { beep(3); lastCritBeep = millis(); }
}

void silenceAlarms() { silencedSig = critSig; beepsLeft = 0; logEvent("INFO", "alarm silenced"); }

bool zeroBoxTilt() {
  float g[3];
  if (adxlOk && adxl.readG(g, 32)) {
    Preferences p; p.begin("gwcal", false);
    p.putFloat("tilt_x", g[0]); p.putFloat("tilt_y", g[1]); p.putFloat("tilt_z", g[2]); p.end();
    memcpy(tiltRef, g, sizeof(tiltRef)); tiltRefValid = true;
    logEvent("INFO", "gateway tilt reference saved");
    return true;
  }
  return false;
}

// =====================================================================
//  OLED
// =====================================================================
int oledPage = 0;
void oledLine(int row, const String& s) { u8g2.drawStr(0, 10 + row * 13, s.substring(0, 21).c_str()); }

void updateOled() {
  int used = 0; for (auto& n : nodes) if (n.used) used++;
  int pages = 1 + used + (alarmCount ? 1 : 0);
  oledPage = (oledPage + 1) % pages;
  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_6x10_tf);
  if (oledPage == 0) {
    oledLine(0, fmtLocal(utcNow()).substring(5) + (rtcOk ? "" : " !RTC"));
    oledLine(1, "Nodes " + String(used) + "  RX " + String(totalRx));
    if (histCount) oledLine(2, String(hist[0].node) + " " + hist[0].rssi + "dBm " + fmtAge(hist[0].t));
    else oledLine(2, loraOk ? "Waiting for nodes" : "LoRa FAILED");
    oledLine(3, ethUp ? ("E " + Ethernet.localIP().toString()) : String(ethHw ? "E no link" : "E no W5500"));
    oledLine(4, "W " + WiFi.softAPIP().toString() + (sdOk ? " SD" : " noSD") + (alarmCount ? " !" : ""));
  } else if (oledPage <= used) {
    int k = 0; NodeState* np = nullptr;
    for (auto& n : nodes) if (n.used && ++k == oledPage) { np = &n; break; }
    if (np) {
      NodeState& n = *np;
      oledLine(0, String(n.id) + (liveLeft(n) ? " LIVE " : " #") + n.lastSeq + " " + n.rssi + "dBm " + fmtAge(n.lastRx));
      oledLine(1, "T " + fmtField(n.f[F_T10], 1) + "/" + fmtField(n.f[F_T20], 1) + "/" + fmtField(n.f[F_TNTC], 1));
      oledLine(2, "M " + fmtField(n.f[F_M1], 0) + "/" + fmtField(n.f[F_M2], 0) + "% pH " + fmtField(n.f[F_PH], 1));
      oledLine(3, "EC " + fmtField(n.f[F_EC], 0) + " V " + fmtField(n.f[F_VIN], 2));
      oledLine(4, "CQI " + fmtField(n.cqi, 0) + " rho " + fmtField(n.hp[F_HP_RHO], 2) + (n.flags & (FL_CRITICAL_MASK | FL_WARNING_MASK) ? " !" : ""));
    }
  } else {
    oledLine(0, critSig.length() ? "*** ALARM ***" : "Warnings");
    for (int i = 0; i < alarmCount && i < 4; i++) oledLine(i + 1, alarms[i].text);
  }
  u8g2.sendBuffer();
}

// =====================================================================
//  Web UI data and API (shared by the Wi-Fi WebServer and the W5500 server)
// =====================================================================
String flagText(uint32_t f) {
  String s;
  for (int i = 0; i < SMS_FLAG_COUNT; i++) if (f & (1UL << i)) { if (s.length()) s += ' '; s += SMS_FLAG_NAMES[i]; }
  return s.length() ? s : String("ok");
}

String uiNodeJson(const NodeState& n, time_t now) {
  String s;
  s.reserve(1800);
  bool offline = nodeOffline(n, now);
  s += "{\"id\":" + jstr(n.id) + ",\"seq\":" + n.lastSeq + ",\"rx\":" + n.rxCount + ",\"missed\":" + n.missed;
  s += ",\"rssi\":" + String(n.rssi) + ",\"snr\":" + jnum(n.snr, 1);
  s += ",\"age\":" + String(n.lastRx ? (long)(now - n.lastRx) : -1L);
  s += ",\"reason\":\"" + String(n.reason ? n.reason : '-') + "\",\"flags\":" + n.flags;
  s += ",\"ftext\":" + jstr(flagText(n.flags & ~(FL_HP_DONE))) + ",\"bad\":" + ((n.flags & (FL_CRITICAL_MASK | FL_WARNING_MASK)) ? "true" : "false");
  s += ",\"offline\":" + String(offline ? "true" : "false") + ",\"interval\":" + n.intervalMin;
  s += ",\"live\":" + String(liveLeft(n));
  s += ",\"f\":{";
  for (int i = 0; i < F_COUNT; i++) {
    float v = (i >= F_HP_DT && i <= F_HEATER_R) ? n.hp[i] : n.f[i];
    if (i == F_HEATER_R && !isnan(n.f[i])) v = n.f[i];       // newest heater check
    if (i) s += ',';
    s += "\"" + String(SMS_FIELD_NAMES[i]) + "\":" + jnum(v, SMS_FIELD_DEC[i]);
  }
  s += "},\"hp_age\":" + (n.hpTime ? String((long)(now - n.hpTime)) : String("null"));
  s += ",\"raw\":";
  if (n.rawTime) {
    s += '{';
    for (int i = 0; i < RW_COUNT; i++) { if (i) s += ','; s += "\"" + String(SMS_RAW_NAMES[i]) + "\":" + jnum(n.raw[i], SMS_RAW_DEC[i]); }
    s += "},\"raw_age\":" + String((long)(now - n.rawTime));
  } else s += "null,\"raw_age\":null";
  s += ",\"cal\":";
  if (n.calTime) {
    s += '{';
    for (int i = 0; i < CA_COUNT; i++) { if (i) s += ','; s += "\"" + String(SMS_CAL_NAMES[i]) + "\":" + jnum(n.cal[i], SMS_CAL_DEC[i]); }
    s += '}';
  } else s += "null";
  s += ",\"q\":[";
  for (int i = 0; i < n.qn; i++) { if (i) s += ','; s += "{\"id\":" + String(n.q[i].id) + ",\"c\":" + jstr(n.q[i].c) + "}"; }
  s += "],\"done\":" + String(n.doneId) + ",\"result\":" + jstr(n.result);
  s += ",\"crop\":" + String(n.crop) + ",\"tex\":" + String(n.tex);
  s += ",\"cqi\":" + jnum(n.cqi, 1) + ",\"ssi\":" + jnum(n.ssi, 3) + ",\"rho_rise\":" + jnum(n.rhoRise, 3) + ",\"sub\":{";
  for (int i = 0; i < 5; i++) { if (i) s += ','; s += "\"" + String(CQI_SUB_NAMES[i]) + "\":" + jnum(n.sub[i], 2); }
  const PassBuf& pb = pbuf[&n - nodes];
  float span = pb.n > 1 ? (pb.t[pb.n - 1] - pb.t[0]) / 3600.0f : 0;
  s += "},\"pas\":{\"ok\":" + String(n.pas.ok ? "true" : "false") + ",\"n\":" + String(pb.n) + ",\"span_h\":" + jnum(span, 1);
  s += ",\"amp1\":" + jnum(n.pas.amp1, 2) + ",\"amp2\":" + jnum(n.pas.amp2, 2) + ",\"lag_h\":" + jnum(n.pas.lagH, 2);
  s += ",\"alpha\":" + jnum(n.pas.alpha, 3) + ",\"alpha_amp\":" + jnum(n.pas.alphaAmp, 3) + "}}";
  return s;
}

// =====================================================================
//  Router Wi-Fi (station): name and password are set on this gateway's own
//  web page and kept in flash (NVS "gwwifi"). secrets.h only gives the first default.
// =====================================================================
String staSsid, staPass;

void wifiLoad() {
  Preferences p; p.begin("gwwifi", true);
  if (p.isKey("ssid")) { staSsid = p.getString("ssid", ""); staPass = p.getString("pass", ""); }
  else { staSsid = WIFI_STA_SSID; staPass = WIFI_STA_PASS; }
  p.end();
}
void wifiSave() {
  Preferences p; p.begin("gwwifi", false);
  p.putString("ssid", staSsid); p.putString("pass", staPass);
  p.end();
}
void wifiApply() {                    // (re)join the router; the gateway's own access point stays up
  WiFi.disconnect(false, false);
  if (staSsid.length()) WiFi.begin(staSsid.c_str(), staPass.c_str());
}
const char* wifiState() {
  if (!staSsid.length()) return "off";
  switch (WiFi.status()) {
    case WL_CONNECTED:     return "connected";
    case WL_NO_SSID_AVAIL: return "not found";
    case WL_CONNECT_FAILED: return "failed";
    default:               return "connecting";
  }
}
String wifiJson() {
  String s = "{\"ssid\":" + jstr(staSsid) + ",\"state\":\"" + wifiState() + "\"";
  if (WiFi.status() == WL_CONNECTED) s += ",\"ip\":" + jstr(WiFi.localIP().toString()) + ",\"rssi\":" + String(WiFi.RSSI());
  return s + "}";
}
// networks in range; the scan runs in the background, the page asks again until it is done
String wifiScanJson() {
  int n = WiFi.scanComplete();
  if (n == WIFI_SCAN_RUNNING) return "{\"busy\":true}";
  if (n < 0) { WiFi.scanNetworks(true, false); return "{\"busy\":true}"; }
  String s = "{\"busy\":false,\"nets\":[";
  int added = 0;
  for (int i = 0; i < n && added < 20; i++) {          // sorted strongest first; keep one entry per name
    String id = WiFi.SSID(i);
    if (!id.length()) continue;
    bool dup = false;
    for (int j = 0; j < i && !dup; j++) dup = WiFi.SSID(j) == id;
    if (dup) continue;
    if (added++) s += ',';
    s += "{\"ssid\":" + jstr(id) + ",\"rssi\":" + String(WiFi.RSSI(i)) + ",\"open\":" + (WiFi.encryptionType(i) == WIFI_AUTH_OPEN ? "true" : "false") + "}";
  }
  WiFi.scanDelete();
  return s + "]}";
}
// log the connection and set the clock as soon as the router connection comes up
void wifiTask() {
  static bool was = false;
  bool up = WiFi.status() == WL_CONNECTED;
  if (up && !was) { logEvent("INFO", "Wi-Fi connected to " + staSsid + ", " + WiFi.localIP().toString()); tryNtp(); }
  else if (!up && was) logEvent("WARN", "Wi-Fi connection to " + staSsid + " lost");
  was = up;
}

// Gateway status report for the website ({"kind":"gateway"}): sent every GW_REPORT_MIN minutes,
// so the website knows the gateway is alive even when no node is on. Not queued on the SD card:
// an old status is of no use, the next report replaces it.
String gatewayJson() {
  int heard = 0;
  for (auto& n : nodes) if (n.used) heard++;
  String s = "{\"kind\":\"gateway\",\"id\":\"" GATEWAY_ID "\",\"fw\":\"final\",\"report_min\":" + String(GW_REPORT_MIN);
  s += ",\"uptime_s\":" + String((unsigned long)(millis() / 1000));
  s += ",\"v5\":" + jnum(v5, 2) + ",\"rh\":" + jnum(boxRh, 1) + ",\"t\":" + jnum(boxT, 1) + ",\"p_hpa\":" + jnum(boxP, 1) + ",\"tilt\":" + jnum(boxTilt, 1);
  s += ",\"leak\":" + String(boxLeak ? "true" : "false") + ",\"leak_mv\":" + jnum(leakMv, 0) + ",\"leak_th\":" + String(leakThMv) + ",\"lora\":" + (loraOk ? "true" : "false") + ",\"sd\":" + (sdOk ? "true" : "false") + ",\"rtc\":" + (rtcOk ? "true" : "false");
  s += ",\"eth\":" + jstr(ethUp ? Ethernet.localIP().toString() : String(""));
  if (WiFi.status() == WL_CONNECTED) s += ",\"wifi_ssid\":" + jstr(staSsid) + ",\"wifi_rssi\":" + String(WiFi.RSSI());
  s += ",\"rx\":" + String(totalRx) + ",\"bad\":" + String(badRx) + ",\"nodes\":" + String(heard) + ",\"outbox\":" + String((unsigned long)outboxBytes());
  s += ",\"alerts\":[";                 // the gateway's own alarms ("GW:..."), without the prefix
  bool first = true;
  for (int i = 0; i < alarmCount; i++) {
    if (!alarms[i].key.startsWith("GW:")) continue;
    if (!first) s += ',';
    first = false;
    String t = alarms[i].text;
    if (t.startsWith("Gateway: ")) t = t.substring(9);
    s += "{\"k\":" + jstr(alarms[i].key.substring(3)) + ",\"t\":" + jstr(t) + ",\"c\":" + (alarms[i].critical ? "true" : "false") + "}";
  }
  return s + "]}";
}

// first report soon after the internet comes up, then every GW_REPORT_MIN
void gatewayReportTask() {
  static uint32_t last = 0;
  static bool sentOnce = false;
  if (!cloudOnline() || !radioQuiet() || cloudQn) return;            // node data first
  uint32_t period = (uint32_t)GW_REPORT_MIN * 60000UL;
  if (sentOnce && millis() - last < period) return;
  if (!sentOnce && millis() - last < 15000 && last) return;          // retry the first one every 15 s
  last = millis();
  evaluateAlarms();
  if (cloudPost(gatewayJson())) sentOnce = true;
}

String uiJson(bool files) {
  time_t now = utcNow();
  String s;
  s.reserve(12000);
  s += "{\"now\":" + jstr(fmtLocal(now)) + ",\"gw\":{";
  s += "\"v5\":" + jnum(v5, 2) + ",\"rh\":" + jnum(boxRh, 1) + ",\"t\":" + jnum(boxT, 1) + ",\"p\":" + jnum(boxP, 1);
  s += ",\"tilt\":" + jnum(boxTilt, 1) + ",\"tiltref\":" + (tiltRefValid ? "true" : "false");
  s += ",\"leak\":" + String(boxLeak ? "true" : "false") + ",\"leak_mv\":" + jnum(leakMv, 0) + ",\"leak_th\":" + String(leakThMv) + ",\"sd\":" + (sdOk ? "true" : "false");
  s += ",\"lora\":" + String(loraOk ? "true" : "false") + ",\"rtc\":" + (rtcOk ? "true" : "false");
  s += ",\"eth\":" + jstr(ethUp ? Ethernet.localIP().toString() : String(""));
  s += ",\"ap\":" + jstr(WiFi.softAPIP().toString());
  s += ",\"rx\":" + String(totalRx) + ",\"bad\":" + String(badRx) + ",\"files\":" + (files && sdOk ? "true" : "false");
  s += ",\"cloud\":{\"host\":" + jstr(CLOUD_HOST) + ",\"online\":" + (cloudOnline() ? "true" : "false") + ",\"code\":" + String(cloudLastCode);
  s += ",\"last_ok\":" + jstr(cloudLastOk ? fmtLocal(cloudLastOk) : String("")) + ",\"sent\":" + String(cloudSent) + ",\"failed\":" + String(cloudFailed);
  s += ",\"queued\":" + String(cloudQn) + ",\"outbox\":" + String((unsigned long)outboxBytes()) + "}";
  s += ",\"wifi\":" + wifiJson() + "}";
  s += ",\"nodes\":[";
  bool first = true;
  for (auto& n : nodes) if (n.used) { if (!first) s += ','; s += uiNodeJson(n, now); first = false; }
  s += "],\"crops\":[";
  for (int i = 0; i < CROP_COUNT; i++) { if (i) s += ','; s += jstr(CROPS[i].name); }
  s += "],\"textures\":[";
  for (int i = 0; i < TEXTURE_COUNT; i++) { if (i) s += ','; s += jstr(TEXTURES[i].name); }
  s += "],\"alarms\":[";
  for (int i = 0; i < alarmCount; i++) { if (i) s += ','; s += "{\"t\":" + jstr(alarms[i].text) + ",\"c\":" + (alarms[i].critical ? "true" : "false") + "}"; }
  s += "],\"crit\":" + String(critSig.length() ? "true" : "false");
  s += ",\"silenced\":" + String(critSig.length() && critSig == silencedSig ? "true" : "false");
  s += ",\"hist\":[";
  for (int i = 0; i < histCount; i++) {
    if (i) s += ',';
    s += "{\"t\":" + jstr(fmtLocal(hist[i].t, false)) + ",\"n\":" + jstr(hist[i].node) + ",\"s\":" + hist[i].seq;
    s += ",\"r\":\"" + String(hist[i].reason) + "\",\"rssi\":" + hist[i].rssi + ",\"snr\":" + jnum(hist[i].snr, 1);
    s += ",\"f\":" + jstr(flagText(hist[i].flags)) + ",\"raw\":" + jstr(hist[i].raw) + "}";
  }
  s += "]}";
  return s;
}

// /api/... routes. Returns false if the path is not an API route.
bool apiRoute(const String& path, std::function<String(const char*)> arg, bool files, String& body) {
  if (path == "/api/latest") { body = uiJson(files); return true; }
  if (path == "/api/silence") { silenceAlarms(); body = "{\"ok\":true}"; return true; }
  if (path == "/api/zero") { body = zeroBoxTilt() ? "{\"ok\":true}" : "{\"ok\":false}"; return true; }
  if (path == "/api/leakth") {          // ?mv=..  box leak comb: below this = water
    body = setLeakTh(arg("mv").toInt()) ? "{\"ok\":true}" : "{\"ok\":false,\"err\":\"threshold must be 100-3000 mV\"}";
    return true;
  }
  if (path == "/api/farm") {
    NodeState* n = findNode(arg("node"), false);
    int c = arg("crop").toInt(), t = arg("tex").toInt();
    if (!n || c < 0 || c >= CROP_COUNT || t < 0 || t >= TEXTURE_COUNT) { body = "{\"ok\":false,\"err\":\"invalid\"}"; return true; }
    n->crop = c; n->tex = t; farmSave(*n); computeDecisions(*n);
    logEvent("INFO", String(n->id) + ": crop " + CROPS[c].name + ", soil " + TEXTURES[t].name);
    body = "{\"ok\":true}";
    return true;
  }
  if (path == "/api/wifi") {          // ?ssid=..&pass=..  or  ?forget=1
    if (arg("forget") == "1") { staSsid = ""; staPass = ""; }
    else {
      String ssid = arg("ssid"), pass = arg("pass");
      if (ssid.length() < 1 || ssid.length() > 32) { body = "{\"ok\":false,\"err\":\"network name must be 1-32 characters\"}"; return true; }
      if (!pass.length() && ssid == staSsid) pass = staPass;                 // empty = keep the saved password
      if (pass.length() && (pass.length() < 8 || pass.length() > 63)) { body = "{\"ok\":false,\"err\":\"password must be 8-63 characters\"}"; return true; }
      staSsid = ssid; staPass = pass;
    }
    wifiSave();
    wifiApply();
    logEvent("INFO", staSsid.length() ? "Wi-Fi: joining " + staSsid : String("Wi-Fi: router connection removed"));
    body = "{\"ok\":true}";
    return true;
  }
  if (path == "/api/wifiscan") { body = wifiScanJson(); return true; }
  if (path == "/api/cmd") {
    NodeState* n = findNode(arg("node"), false);
    String c = arg("c"); c.trim();
    String err;
    if (!n) err = "unknown node";
    else if (c == "CLRQ") { n->qn = 0; logEvent("INFO", String("queue cleared for ") + n->id); }
    else if (!validCmd(c)) err = "invalid command";
    else err = queueCmd(*n, c);
    body = err.length() ? "{\"ok\":false,\"err\":" + jstr(err) + "}" : String("{\"ok\":true}");
    return true;
  }
  return false;
}

// ---- Wi-Fi WebServer ----
void webSetup() {
  web.on("/", HTTP_GET, [] { web.send_P(200, "text/html", WEB_PAGE); });
  web.on("/files", HTTP_GET, [] {
    String h = "<html><body style='font-family:sans-serif'><h3>SD /log</h3><ul>";
    if (sdOk) { File d = SD.open("/log"); File f; while (d && (f = d.openNextFile())) { h += "<li><a href='/download?f=/log/" + String(f.name()) + "'>" + f.name() + "</a> " + f.size() + " B</li>"; f.close(); } }
    web.send(200, "text/html", h + "</ul><a href='/'>back</a></body></html>");
  });
  web.on("/download", HTTP_GET, [] {
    String f = web.arg("f");
    if (!sdOk || !f.startsWith("/log/") || f.indexOf("..") >= 0 || !SD.exists(f)) { web.send(404, "text/plain", "not found"); return; }
    File file = SD.open(f);
    web.sendHeader("Content-Disposition", "attachment; filename=" + f.substring(5));
    web.streamFile(file, "text/csv");
    file.close();
  });
  web.onNotFound([] {
    String body;
    if (apiRoute(web.uri(), [](const char* k) { return web.arg(k); }, true, body)) {
      web.sendHeader("Cache-Control", "no-store");
      web.send(200, "application/json", body);
    } else web.send(404, "text/plain", "not found");
  });
  web.begin();
}

// ---- W5500 server (minimal HTTP/1.0) ----
String urlDecode(const String& s) {
  String o;
  for (unsigned i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '+') o += ' ';
    else if (c == '%' && i + 2 < s.length()) { o += (char)strtol(s.substring(i + 1, i + 3).c_str(), nullptr, 16); i += 2; }
    else o += c;
  }
  return o;
}

String queryArg(const String& q, const char* key) {
  String k = String(key) + "=";
  int i = 0;
  while (true) {
    i = q.indexOf(k, i);
    if (i < 0) return "";
    if (i == 0 || q.charAt(i - 1) == '&') break;
    i += k.length();
  }
  int e = q.indexOf('&', i);
  return urlDecode(q.substring(i + k.length(), e < 0 ? q.length() : e));
}

void ethWrite(EthernetClient& c, const char* data, size_t len) {
  for (size_t i = 0; i < len; i += 1024) c.write((const uint8_t*)data + i, min((size_t)1024, len - i));
}

void ethPoll() {
  if (!ethUp) return;
  EthernetClient c = ethServer.available();
  if (!c) return;
  c.setTimeout(1000);
  String line = c.readStringUntil('\n');                 // GET /path?query HTTP/1.1
  while (c.connected()) { String hdr = c.readStringUntil('\n'); if (hdr.length() <= 1) break; }
  int s1 = line.indexOf(' '), s2 = line.indexOf(' ', s1 + 1);
  String url = (s1 > 0 && s2 > s1) ? line.substring(s1 + 1, s2) : String("/");
  int qm = url.indexOf('?');
  String path = qm < 0 ? url : url.substring(0, qm), query = qm < 0 ? String("") : url.substring(qm + 1);
  if (path == "/") {
    size_t len = strlen_P(WEB_PAGE);
    c.printf("HTTP/1.0 200 OK\r\nContent-Type: text/html\r\nContent-Length: %u\r\nConnection: close\r\n\r\n", len);
    ethWrite(c, WEB_PAGE, len);
  } else {
    String body;
    if (apiRoute(path, [&](const char* k) { return queryArg(query, k); }, false, body)) {
      c.printf("HTTP/1.0 200 OK\r\nContent-Type: application/json\r\nCache-Control: no-store\r\nContent-Length: %u\r\nConnection: close\r\n\r\n", body.length());
      ethWrite(c, body.c_str(), body.length());
    } else c.print("HTTP/1.0 404 Not Found\r\nContent-Type: text/plain\r\nContent-Length: 9\r\nConnection: close\r\n\r\nnot found");
  }
  c.stop();
}

// =====================================================================
//  Ethernet
// =====================================================================
uint8_t mac[6];
void ethStart() {
  if (!ETH_ENABLE) return;
  esp_read_mac(mac, ESP_MAC_ETH);
  mac[0] = (mac[0] | 0x02) & 0xFE;                          // locally administered
  Ethernet.init(PIN_ETH_CS);
  Ethernet.begin(mac, ETH_STATIC_IP, ETH_STATIC_DNS, ETH_STATIC_GW, ETH_STATIC_MASK);   // quick chip init
  ethHw = Ethernet.hardwareStatus() == EthernetW5500;
  if (!ethHw) { Serial.println("W5500 not found"); return; }
  if (Ethernet.linkStatus() != LinkON) { Serial.println("Ethernet: no cable / link"); ethUp = false; return; }
  if (Ethernet.begin(mac, ETH_DHCP_TIMEOUT_MS, 2000)) Serial.printf("Ethernet DHCP: %s\n", Ethernet.localIP().toString().c_str());
  else { Ethernet.begin(mac, ETH_STATIC_IP, ETH_STATIC_DNS, ETH_STATIC_GW, ETH_STATIC_MASK); Serial.printf("Ethernet static: %s\n", Ethernet.localIP().toString().c_str()); }
  ethServer.begin();
  ethUp = true;
}

void ethTask() {
  static uint32_t last = 0;
  if (!ethHw || millis() - last < 5000) return;
  last = millis();
  bool link = Ethernet.linkStatus() == LinkON;
  if (link && !ethUp) { ethStart(); if (ethUp) { logEvent("INFO", "Ethernet up " + Ethernet.localIP().toString()); tryNtp(); } }
  else if (!link && ethUp) { ethUp = false; logEvent("WARN", "Ethernet link lost"); }
  if (ethUp) Ethernet.maintain();
}

// =====================================================================
//  Serial console
// =====================================================================
void serialTask() {
  if (!Serial.available()) return;
  String c = Serial.readStringUntil('\n'); c.trim();
  if (c == "help") Serial.println("time | settime YYYY-MM-DD HH:MM:SS (local) | ntp | nodes | cmd <node> <command> | silence | zero | json | reboot");
  else if (c == "time") Serial.println(fmtLocal(utcNow()));
  else if (c.startsWith("settime ")) {
    int Y, M, D, h, m, s;
    if (sscanf(c.c_str() + 8, "%d-%d-%d %d:%d:%d", &Y, &M, &D, &h, &m, &s) == 6) {
      setUtc(DateTime(Y, M, D, h, m, s).unixtime() - TZ_OFFSET_MIN * 60);
      Serial.println("RTC set: " + fmtLocal(utcNow()));
    }
  }
  else if (c == "ntp") tryNtp();
  else if (c == "nodes") { for (auto& n : nodes) if (n.used) Serial.println(nodeJson(n)); }
  else if (c == "gwjson") Serial.println(gatewayJson());
  else if (c.startsWith("cmd ")) {
    int sp = c.indexOf(' ', 4);
    if (sp > 0) {
      String body;
      String node = c.substring(4, sp), cc = c.substring(sp + 1);
      apiRoute("/api/cmd", [&](const char* k) { return String(k) == "node" ? node : cc; }, false, body);
      Serial.println(body);
    }
  }
  else if (c == "silence") silenceAlarms();
  else if (c == "zero") zeroBoxTilt();
  else if (c == "leak") Serial.printf("box leak comb %.0f mV, water below %d mV -> %s\n", leakMv, leakThMv, boxLeak ? "WATER" : "dry");
  else if (c.startsWith("leakth ")) Serial.println(setLeakTh(c.substring(7).toInt()) ? "saved" : "threshold must be 100-3000 mV");
  else if (c == "json") Serial.println(uiJson(false));
  else if (c == "reboot") { Serial.println("rebooting"); Serial.flush(); delay(100); ESP.restart(); }
}

// =====================================================================
//  Setup / loop
// =====================================================================
void setup() {
  // all SPI chip selects high before anything touches the bus
  pinMode(PIN_LORA_NSS, OUTPUT); digitalWrite(PIN_LORA_NSS, HIGH);
  pinMode(PIN_ETH_CS, OUTPUT);   digitalWrite(PIN_ETH_CS, HIGH);
  pinMode(PIN_SD_CS, OUTPUT);    digitalWrite(PIN_SD_CS, HIGH);
  pinMode(PIN_BUZ, OUTPUT);      digitalWrite(PIN_BUZ, LOW);
  pinMode(PIN_LORA_DIO0, INPUT);
  analogSetAttenuation(ADC_11db);

  Serial.begin(115200);
  Serial.setTxTimeoutMs(0);           // never wait on USB serial (cable in, no monitor): the loop must stay free for ACKs
  delay(1500);
  Serial.println("\n=== Soil Health gateway (final firmware) ===");
  // command ids start at a random point, so a node never mistakes a new
  // command for one it already ran before the gateway restarted
  nextCmdId = 1 + (esp_random() % 60000);

  Wire.begin(PIN_SDA, PIN_SCL);
  Wire.setClock(400000);
  u8g2.begin();
  u8g2.clearBuffer(); u8g2.setFont(u8g2_font_6x10_tf); u8g2.drawStr(0, 12, "SMS gateway starting"); u8g2.sendBuffer();

  rtcOk = rtc.begin();
  if (rtcOk && rtc.lostPower()) {
    // compile time is local time on the PC
    rtc.adjust(DateTime(DateTime(F(__DATE__), F(__TIME__)).unixtime() - TZ_OFFSET_MIN * 60));
    Serial.println("RTC lost power: set from compile time (use NTP or settime)");
  }
  if (!rtcOk) { softEpoch = DateTime(F(__DATE__), F(__TIME__)).unixtime() - TZ_OFFSET_MIN * 60; softEpochMs = millis(); }
  ahtOk = aht.begin();
  bmpOk = bmp.begin(ADDR_BMP280_A) || bmp.begin(ADDR_BMP280_B);
  if (bmpOk) bmp.setSampling(Adafruit_BMP280::MODE_FORCED, Adafruit_BMP280::SAMPLING_X2, Adafruit_BMP280::SAMPLING_X16, Adafruit_BMP280::FILTER_OFF);
  adxlOk = adxl.begin(ADDR_ADXL345);
  Preferences p; p.begin("gwcal", true);
  if (p.isKey("tilt_x")) { tiltRef[0] = p.getFloat("tilt_x"); tiltRef[1] = p.getFloat("tilt_y"); tiltRef[2] = p.getFloat("tilt_z"); tiltRefValid = true; }
  leakThMv = p.getInt("leak_mv", LEAK_THRESH_MV);
  p.end();

  SPI.begin(PIN_SCK, PIN_MISO, PIN_MOSI);
  loraOk = loraInit();
  sdOk = SD.begin(PIN_SD_CS, SPI, 4000000);
  if (sdOk && !SD.exists("/log")) SD.mkdir("/log");
  ethStart();

#if WIFI_AP_ENABLE
  WiFi.persistent(false);             // router settings live in "gwwifi", not in the Wi-Fi driver's own store
  WiFi.mode(WIFI_AP_STA);             // own access point (this page) + router connection (set on this page)
  WiFi.softAP(AP_SSID, AP_PASS, 1, 0, 4);
  WiFi.setTxPower(WIFI_TX_POWER);
  WiFi.setAutoReconnect(true);
  wifiLoad();
  wifiApply();
  Serial.println(staSsid.length() ? "Wi-Fi: joining " + staSsid : String("Wi-Fi: no router set (gateway page > Internet Wi-Fi)"));
  webSetup();
#endif

  Serial.printf("RTC:%d AHT:%d BMP:%d ADXL:%d LoRa:%d SD:%d W5500:%d ETH:%d AP:%s\n", rtcOk, ahtOk, bmpOk, adxlOk, loraOk, sdOk,
                ethHw, ethUp, WiFi.softAPIP().toString().c_str());
  if (ethUp) tryNtp();
  logEvent("INFO", String("gateway start, LoRa ") + (loraOk ? "ok" : "FAIL") + ", SD " + (sdOk ? "ok" : "FAIL"));
  readBox(true);
  beep(1);
  esp_task_wdt_init(WDT_TIMEOUT_S, true);               // a hung loop reboots the gateway
  esp_task_wdt_add(NULL);
}

void loop() {
  esp_task_wdt_reset();
  loraPoll();
  web.handleClient();
  loraPoll();                         // again: a node may be waiting for its ACK
  ethPoll();
  ethTask();
  wifiTask();
  gatewayReportTask();
  buzzerTask();
  serialTask();

  static uint32_t tFast = 0, tSlow = 0, tOled = 0, tNtp = 0, tSdRetry = 0, tLoraRetry = 0, tOutbox = 0;
  uint32_t now = millis();
  if (now - tFast >= 2000) { tFast = now; readBox(false); evaluateAlarms(); }
  if (now - tSlow >= 30000) { tSlow = now; readBox(true); }
  if (now - tOled >= 4000) { tOled = now; updateOled(); }
  if (now - tNtp >= 86400000UL) { tNtp = now; tryNtp(); }
  if (!loraOk && now - tLoraRetry >= 10000) {                 // 3V3_RF came up late (J1 5 V connected after boot)?
    tLoraRetry = now;
    loraOk = loraInit();
    if (loraOk) { Serial.println("LoRa radio found (retry)"); logEvent("INFO", "LoRa radio found after start"); updateOled(); }
  }
  cloudTask();
  if (now - tOutbox >= OUTBOX_RETRY_MS && radioQuiet()) { tOutbox = now; outboxFlush(); }
  if (!sdOk && now - tSdRetry >= 60000) {                     // card re-inserted?
    tSdRetry = now; SD.end();
    sdOk = SD.begin(PIN_SD_CS, SPI, 4000000);
    if (sdOk && !SD.exists("/log")) SD.mkdir("/log");
  }
}
