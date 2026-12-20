// =====================================================================
//  Smart Soil Health Node - gateway (central device) configuration, final firmware
//  Pin names and nets follow the SMS central device PCB wiring guide.
//  Board: ESP32-C3 SuperMini.  PlatformIO env: see platformio.ini
//  (USB CDC on boot: GPIO20 = buzzer, GPIO21 = SD CS).
// =====================================================================
#pragma once

// ---------------- ESP32-C3 GPIO (U1 socket) ----------------
#define PIN_LEAK       0    // box-floor leak comb: R7 1M pull-up, comb to GND -> LOW = water
#define PIN_VSENSE5    1    // 5 V rail / 2 (R5, R6 10k 1%)
#define PIN_ETH_INT    2    // W5500 INT (R1 10k pull-up, strapping pin) - not used, polled
#define PIN_LORA_DIO0  3
#define PIN_SCK        4
#define PIN_MISO       5
#define PIN_MOSI       6
#define PIN_LORA_NSS   7
#define PIN_LORA_RST   -1   // not connected
#define PIN_SDA        8
#define PIN_SCL        9
#define PIN_ETH_CS     10   // W5500 RST is an RC power-on reset (R2/C8), no GPIO
#define PIN_BUZ        20   // HIGH = buzzer on (S8050 Q1)
#define PIN_SD_CS      21

// ---------------- I2C addresses ----------------
#define ADDR_ADXL345   0x53
#define ADDR_BMP280_A  0x77
#define ADDR_BMP280_B  0x76
// DS3231 0x68 (+ AT24C32 EEPROM 0x57 on ZS-042), AHT20 0x38, OLED 0x3C

// ---------------- OLED ----------------
// Your bench receiver used a 1.3" SH1106. The PCB guide lists a 0.96" OLED,
// which is usually SSD1306. Pick the controller of the module you fit.
#define OLED_SH1106    1    // 1 = SH1106, 0 = SSD1306
#define OLED_FLIP      1    // 1 = rotate 180° (upside down), 0 = normal

// ---------------- LoRa (must match the nodes) ----------------
#define LORA_FREQ      433E6
#define LORA_SYNC      0x12
#define LORA_SF        9           // project design value; must match the nodes
#define LORA_BW        125E3
#define LORA_CR        5
#define LORA_TX_DBM    17
#define ACK_DELAY_MS   30

// ---------------- Networking ----------------
#define WIFI_AP_ENABLE   1
#define AP_SSID          "SMS-Gateway"
#define AP_PASS          "12345678"           // CHANGE before the field (min 8 characters)
#define WIFI_TX_POWER    WIFI_POWER_8_5dBm    // same as your working receiver (SuperMini antenna)
#if __has_include("secrets.h")
#include "secrets.h"
#endif
#ifndef WIFI_STA_SSID
#define WIFI_STA_SSID    ""                   // first default only: the router is set on the gateway page and kept in flash
#endif
#ifndef WIFI_STA_PASS
#define WIFI_STA_PASS    ""
#endif

#define ETH_ENABLE       1
#define ETH_DHCP_TIMEOUT_MS 6000
// static fallback when DHCP fails (cable straight to a laptop, etc.)
#define ETH_STATIC_IP    IPAddress(192, 168, 1, 250)
#define ETH_STATIC_DNS   IPAddress(8, 8, 8, 8)
#define ETH_STATIC_GW    IPAddress(192, 168, 1, 1)
#define ETH_STATIC_MASK  IPAddress(255, 255, 255, 0)

// Website upload: one JSON object per node packet, POST CLOUD_PATH.
// Leave CLOUD_HOST empty to disable (data is always kept on the SD card).
//  - Vercel (HTTPS):  CLOUD_HOST "<project>.vercel.app", CLOUD_PORT 443, CLOUD_TLS 1.
//    HTTPS goes over Wi-Fi only (the W5500 has no TLS), so set WIFI_STA_SSID/PASS.
//  - Local PC (HTTP): CLOUD_HOST "<PC IPv4>", CLOUD_PORT 3000, CLOUD_TLS 0 (Ethernet or Wi-Fi).
// CLOUD_KEY must match INGEST_KEY on the website ("" if the website has none).
// Put the real host, key, bypass secret and Wi-Fi password in src/secrets.h (not committed to git,
// see secrets.example.h); anything defined there overrides the defaults below.
#if __has_include("secrets.h")
#include "secrets.h"
#endif
#ifndef CLOUD_HOST
#define CLOUD_HOST       ""
#endif
#ifndef CLOUD_PORT
#define CLOUD_PORT       443
#endif
#ifndef CLOUD_TLS
#define CLOUD_TLS        1
#endif
#define CLOUD_PATH       "/api/sms/ingest"
#ifndef CLOUD_KEY
#define CLOUD_KEY        ""
#endif
// Vercel projects with Deployment Protection: the project's "Protection Bypass for Automation" secret ("" if none)
#ifndef CLOUD_BYPASS
#define CLOUD_BYPASS     ""
#endif
#define CLOUD_TIMEOUT_MS 10000                // TLS handshake + reply
#define GATEWAY_ID       "GW1"                // name of this gateway on the website (1-7 letters/digits)
#define GW_REPORT_MIN    10                   // gateway status report to the website (also with no node on)

#define NTP_SERVER       "pool.ntp.org"
#define TZ_OFFSET_MIN    330                  // Sri Lanka UTC+5:30 (display + file names)

// ---------------- Monitoring ----------------
#define MAX_NODES            8
#define HISTORY_LEN          30
#define NODE_INTERVAL_MIN    30               // expected node interval (for "offline")
#define NODE_OFFLINE_FACTOR  2.0f             // "no packet for 2 cycles" -> sensor fault alert
#define NODE_OFFLINE_GRACE_S 120              //   plus this margin
#define V5_LOW_WARN          4.60f
#define LEAK_THRESH_MV       1500             // PIN_LEAK below this = water
#define BOX_TILT_WARN_DEG    10.0f
#define BOX_RH_WARN          85.0f
#define CRIT_BEEP_PERIOD_MS  20000            // critical alarm: 3 beeps every 20 s until silenced

// ---------------- Web UI / node commands ----------------
#define CMD_QUEUE_LEN        6                // commands waiting per node
#define LIVE_STALE_S         30               // node counts as live only if heard within this time

// ---------------- Decisions (CQI, SSI, alerts) - see decisions.h ----------------
#define DEFAULT_CROP         4                // index in CROPS[]   (set per node on the web page)
#define DEFAULT_TEXTURE      1                // index in TEXTURES[] (set per node on the web page)
#define HP_MAX_AGE_H         48               // density older than this is not used in the SSI / CQI
#define DEPTH_T1_M           0.10f            // DS18B20 "t10" depth (passive diffusivity)
#define DEPTH_T2_M           0.20f            // DS18B20 "t20" depth
#define PASSIVE_SAMPLE_MIN   15               // keep one temperature pair per 15 min
#define PASSIVE_MAX_SAMPLES  200              // per node (> 48 h at 15 min)
#define PASSIVE_MIN_SPAN_H   20               // need this much of a day before fitting

// ---------------- Reliability ----------------
#define WDT_TIMEOUT_S        60               // a hung loop reboots the gateway
#define OUTBOX_PATH          "/outbox.jsonl"  // cloud posts that failed, sent again later (store-and-forward)
#define OUTBOX_FLUSH_N       3                // posts per retry round (keeps LoRa responsive)
#define OUTBOX_RETRY_MS      60000
#define OUTBOX_MAX_BYTES     4000000UL        // stop queueing above this (SD log still has everything)
