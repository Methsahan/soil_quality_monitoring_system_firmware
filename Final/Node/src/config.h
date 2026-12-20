// =====================================================================
//  Smart Soil Health Node - field node configuration (final firmware)
//  Pin names and nets follow soil_node_new.eprj / SMS PCB wiring guide.
//  Board: ESP32-C3 SuperMini.  PlatformIO env: see platformio.ini
//  (USB CDC on boot: GPIO20/21 are used by the PCB, not UART0).
// =====================================================================
#pragma once

// ---------------- Node identity / schedule ----------------
#define DEFAULT_NODE_ID        "N01"     // override with serial cmd "id N02" (stored in NVS)
#define WAKE_INTERVAL_MIN      30        // normal reading interval
#define HEATPULSE_LOCAL_HOUR   4         // daily heat pulse, before sunrise (local time)
#define HEATPULSE_LOCAL_MIN    30
#define TZ_OFFSET_MIN          330       // Sri Lanka = UTC+5:30 (used only for the pulse hour)
#define WAKES_PER_PULSE_NO_TIME 48       // if no time from gateway yet: one pulse every 48 wakes
#define SHOCK_EVENT_HOLDOFF_S  300       // do not send more than one shock event per 5 min
#define HAZARD_CHECK_MIN       5         // between readings: short wake to check leak / tilt / humidity,
                                         // packet only if a hazard changed. 0 = off (next reading only)

// ---------------- Live / calibration mode ----------------
// The node stays awake, reads every LIVE_PERIOD_S and takes commands from the
// gateway web UI at once (calibration). Started by the web UI ("L<min>") and
// automatically after power-on / reset.
#define DEEP_SLEEP_ENABLE      1         // 1 = field (deep sleep between readings). 0 = bench: always awake
#define LIVE_FAST_MS           1000      // live mode: quick sensors re-read this often for the web page
#define LIVE_ON_BOOT_MIN       10        // 0 = no live mode after power-on
#define LIVE_PERIOD_S          5
#define LIVE_MAX_MIN           60
#define CAL_EVERY_N            12        // calibration packet every N data packets (also on change)
#define TH_MAX_PTS             6         // bucket-test points kept

// ---------------- Node web UI (own Wi-Fi access point, only in live mode) ----------------
// Join Wi-Fi "SMS-<node id>" and open http://192.168.4.1
// While the page is open the node stays awake (no deep sleep); "Sleep now" ends it.
#define NODE_WIFI_ENABLE       1
#define NODE_AP_PASS           "12345678"          // min 8 characters. CHANGE before the field
#define NODE_AP_CHANNEL        6                   // gateway AP uses channel 1
#define NODE_WIFI_TX_POWER     WIFI_POWER_8_5dBm   // low power is plenty for the bench
#define WEB_KEEPAWAKE_S        60                  // page polled -> live mode lasts at least this long

// ---------------- ESP32-C3 GPIO (U1 socket) ----------------
#define PIN_SENS_EN    1    // LOW = sensor rail 3V3_SW ON (AO3401A P-FET, R16 pull-up = OFF)
#define PIN_ADXL_INT   0    // ADXL345 INT1 -> deep-sleep wake (active HIGH)
#define PIN_EC_A       2    // EC excitation A, via R23 1k to ring A (R24 100k pull-up, strapping pin)
#define PIN_EC_B       21   // EC excitation B, direct to ring B
#define PIN_LORA_DIO0  3
#define PIN_SCK        4
#define PIN_MISO       5
#define PIN_MOSI       6
#define PIN_LORA_NSS   7
#define PIN_LORA_RST   -1   // Ra-02 RESET not connected on the PCB
#define PIN_SDA        8
#define PIN_SCL        9
#define PIN_HEAT_PWM   10   // HIGH = heater ON (AO3400A, R18 100k pull-down = OFF)
#define PIN_ONEWIRE    20   // both DS18B20 (4.7k pull-up to 3V3_SW)

// ---------------- I2C addresses ----------------
#define ADDR_ADS1      0x48 // U6: A0 NTC, A1 PH_ADC, A2 VSENSE, A3 SHUNT
#define ADDR_ADS2      0x49 // U7: A0 M1, A1 M2, A2 EC_RA, A3 LEAK_SNS
#define ADDR_ADXL345   0x53 // SDO tied to GND
#define ADDR_AHT20     0x38
#define ADDR_BMP280_A  0x77 // AHT20+BMP280 combo boards are usually 0x77
#define ADDR_BMP280_B  0x76

// ADS1115 channel map
#define CH1_NTC     0
#define CH1_PH      1
#define CH1_VSENSE  2
#define CH1_SHUNT   3
#define CH2_M1      0
#define CH2_M2      1
#define CH2_EC_RA   2
#define CH2_LEAK    3

// ---------------- Analog front-end values (from the PCB) ----------------
#define VSENSE_DIVIDER   2.0f    // R1 1M / R2 1M  -> VSENSE = PWR_IN / 2 (trim with vs_scale cal)
#define PH_DIVIDER       1.5f    // R26 10k / R27 20k -> PH_ADC = Po * 2/3
#define R_NTC_SERIES     10000.0f// R25 10k 0.1% from 3V3_SW to NTC
#define R_EC_SERIES      1000.0f // R23 1k 0.1%
#define R_SHUNT          0.1f    // R19 0.1R 1%
#define VDD_NOMINAL      3.30f   // MCP1700-3302

// ---------------- LoRa (must match the gateway) ----------------
#define LORA_FREQ        433E6
#define LORA_SYNC        0x12
#define LORA_SF          9         // project design value (range through crops)
#define LORA_BW          125E3
#define LORA_CR          5
#define LORA_TX_DBM      17
#define ACK_TIMEOUT_MS   1500      // SF9: the ACK itself is ~0.2 s on air
#define TX_RETRIES       3
#define CMD_FOLLOWUP_MAX 6         // after a command in the ACK: ask again at once for up to this many more

// ---------------- Power management (PWR_IN = supercap stack or USB) ----------------
// Energy modes from PWR_IN: thresholds EM_FULL_V / EM_NORMAL_V / EM_SURVIVAL_V in protocol.h
#define SURVIVAL_INTERVAL_FACTOR 4  // survival mode: one reading + packet every 4th interval
#define OFF_SLEEP_MIN    120     // off mode (< 3.2 V): sleep this long, no sensors, no radio

// ---------------- Self-check thresholds ----------------
#define TILT_WARN_DEG    10.0f   // tilt from vertical: warning
#define TILT_FALLEN_DEG  45.0f   //                      critical (knocked over)
#define ALIGN_WARN_DEG   5.0f    // change since install: warning
#define ALIGN_CRIT_DEG   15.0f   //                       critical
#define ALIGN_BASELINE_S 600     // install baseline saved automatically 10 min after power-on
#define RH_WARN          85.0f   // humidity inside the head: warning at once (test: before 90 %)
#define RH_TREND_DAYS    3       // seal failing: daily max RH rose on this many days in a row
#define RH_TREND_STEP    1.0f    //   by at least this much each day (%RH)
#define RH_TREND_MIN     60.0f   //   and the latest daily max is above this
#define LEAK_THRESH_V    0.30f   // LEAK_SNS above this (1M pull-down) = water on the comb
#define ADXL_ACT_THRESH  32      // shock wake: 62.5 mg/LSB -> 2.0 g (AC coupled)

// ---------------- Sensor timing ----------------
#define SENSOR_WARMUP_MS 300     // 3V3_SW on -> moisture sensors / DS18B20 ready
#define PH_WARMUP_MS     3000    // MT3608 + pH amplifier settling

// ---------------- Heat pulse ----------------
#define HP_BASELINE_S    10      // NTC baseline before the pulse
#define HP_HEAT_S        8       // heating time t0
#define HP_LOG_S         90      // logging time after the pulse starts
#define HP_RATE_HZ       5
#define HP_R_OPEN_OHM    20.0f   // heater fault (open / short): pulse disabled
#define HP_R_SHORT_OHM   3.0f
#define HP_R_OK_MIN      7.5f    // heater outside 7.5-8.0 ohm: warning, pulse still runs
#define HP_R_OK_MAX      8.0f
#define HP_TM_MIN_S      9.0f    // peak earlier than this / at the end of the log:
                                 //   needles bent or not in soil -> density not trusted

// ---------------- Watchdog ----------------
#define WDT_TIMEOUT_S    180     // a hung wake cycle reboots the node (heat pulse takes ~100 s)
