#include <Arduino.h>
// =====================================================================
//  Smart Soil Health Node - field node, final firmware
//  CQI + thermal soil-compaction sensing, BECS research project
//
//  Every WAKE_INTERVAL_MIN (30 min):
//    wake -> supply check -> energy mode (FULL / NORMAL / SURVIVAL / OFF)
//    -> sensor rail on -> read all sensors + self-checks
//       (tilt from vertical, alignment since install, shock, leak,
//        humidity trend, open / short sensors, heater resistance)
//    -> once a day before sunrise: 10 s baseline, 8 s heat pulse, needle
//       NTC logged at 5 Hz for 90 s -> dTm, C, bulk density
//    -> one LoRa packet (id, readings, dTm, supply, fault flags), wait for
//       the ACK (time + command), retry up to 3 times
//    -> run the command, send the raw-signal packet (+ calibration packet)
//    -> sensor rail off, ADXL345 armed for a 2 g shock wake, deep sleep
//
//  Hazards (leak, fallen / tilted, moved since install, head humidity):
//  a change is sent at once as an 'A' packet, not at the next reading.
//    asleep: short wake every HAZARD_CHECK_MIN to read only those sensors
//            (no packet unless a hazard was raised or cleared)
//    live mode: checked every second, packet straight away
//
//  Energy modes (PWR_IN = supercapacitor stack, thresholds in protocol.h):
//    FULL > 3.9 V      everything, live mode / Wi-Fi allowed
//    NORMAL 3.5-3.9 V  all readings + daily heat pulse, no live mode
//    SURVIVAL 3.2-3.5  no heat pulse, no pH, one packet every 4th interval
//    OFF < 3.2 V       no sensors, no radio, sleep 2 h
//
//  Live mode (calibration from the gateway web UI):
//    the node stays awake with the sensor rail on and sends data + raw
//    packets every LIVE_PERIOD_S. Commands from the web UI are run at once
//    (capture dry/wet, pH buffers, EC standard, ...). Starts automatically
//    for LIVE_ON_BOOT_MIN after power-on / reset, or by command "L<min>".
//
//  On power-on / reset there is a 5 s serial console window
//  (press Enter) for bench work: read, hp, send, cal, id, zero, ...
//
//  PlatformIO: pio run -e node_main -t upload
//  Libraries: LoRa (Sandeep Mistry), Adafruit ADS1X15, Adafruit AHTX0,
//             Adafruit BMP280, OneWire, DallasTemperature.
// =====================================================================
#include <SPI.h>
#include <Wire.h>
#include <LoRa.h>
#include <Adafruit_ADS1X15.h>
#include <Adafruit_AHTX0.h>
#include <Adafruit_BMP280.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include <sys/time.h>
#include "esp_sleep.h"
#include "esp_task_wdt.h"
#include <WiFi.h>
#include <WebServer.h>

#include "config.h"
#include "protocol.h"
#include "calib.h"
#include "adxl345.h"
#include "heatpulse_math.h"
#include "webui.h"

// ---------------- devices ----------------
Adafruit_ADS1115 ads1, ads2;
Adafruit_AHTX0 aht;
Adafruit_BMP280 bmp;
ADXL345Lite adxl;
OneWire oneWire(PIN_ONEWIRE);
DallasTemperature ds18(&oneWire);
NodeCal cal;

bool ads1Ok = false, ads2Ok = false, ahtOk = false, bmpOk = false, adxlOk = false, loraOk = false;

// ---------------- state kept through deep sleep ----------------
RTC_DATA_ATTR uint32_t rtcSeq = 0;
RTC_DATA_ATTR uint32_t rtcTimerWakes = 0;
RTC_DATA_ATTR bool     rtcTimeValid = false;
RTC_DATA_ATTR int32_t  rtcLastPulseDay = -1;
RTC_DATA_ATTR time_t   rtcNextWake = 0;
RTC_DATA_ATTR bool     rtcPulseRequested = false;
RTC_DATA_ATTR bool     rtcShockArmed = true;
RTC_DATA_ATTR uint16_t rtcIntervalMin = 0;
RTC_DATA_ATTR uint16_t rtcLastCmdId = 0;                 // last command id run (runs each id once)
RTC_DATA_ATTR char     rtcResult[SMS_RESULT_MAX + 1] = "";
RTC_DATA_ATTR float    rtcPhPo[3] = {NAN, NAN, NAN};      // Po captured at pH 4.01 / 7.00 / 10.01
RTC_DATA_ATTR float    rtcThIdx[TH_MAX_PTS];              // bucket test: M2 index (%)
RTC_DATA_ATTR float    rtcThVal[TH_MAX_PTS];              //              theta (m3/m3)
RTC_DATA_ATTR uint8_t  rtcThN = 0;
RTC_DATA_ATTR time_t   rtcAlignDue = 0;                   // when to save the install baseline (0 = not pending)
RTC_DATA_ATTR int32_t  rtcRhDay = -1;                     // humidity trend: day of rtcRhMax[last]
RTC_DATA_ATTR float    rtcRhMax[RH_TREND_DAYS + 1];       //   daily max RH, oldest first
RTC_DATA_ATTR uint8_t  rtcRhN = 0;                        //   consecutive days stored
RTC_DATA_ATTR uint32_t rtcSurvivalWakes = 0;              // survival mode: wakes since the last packet
RTC_DATA_ATTR uint32_t rtcHazardSent = 0;                 // FL_HAZARD_MASK bits the gateway last ACKed
RTC_DATA_ATTR uint32_t rtcBaseFlags = 0;                  // non-hazard flags of the last full reading

// ---------------- this wake ----------------
float    fv[F_COUNT];
float    rv[RW_COUNT];                                    // raw signals for the R packet
uint32_t flags = 0;
float    gNow[3] = {NAN, NAN, NAN};
uint32_t sensorsOnMs = 0;
bool     sensorsAreOn = false;
float    vddMeasured = VDD_NOMINAL;
SmsEnergy emode = EM_FULL;                                // energy mode of this wake
static void feedWdt() { esp_task_wdt_reset(); }

// live mode / commands
bool     liveActive = false;      // inside liveLoop()
bool     wifiBlocked = false;     // last restart was a brown-out: no Wi-Fi access point this time
bool     liveWanted = false;      // enter liveLoop() before sleeping
uint32_t liveUntilMs = 0;
bool     calDirty = true;         // send the calibration packet
bool     rebootAfter = false;
enum LongJob { JOB_NONE, JOB_HP, JOB_AGAR };
LongJob  longJob = JOB_NONE;
String   ackCmd;                  // command text from the last ACK
uint16_t ackCmdId = 0;

static const float PH_BUF[3] = {4.01f, 7.00f, 10.01f};

// node web UI (own access point, live mode only)
WebServer web(80);
bool     webOn = false;
bool     sleepRequested = false;  // "Sleep now": page polling no longer keeps the node awake
String   webQ[4];                 // commands from the page, run between readings
int      webQn = 0;
float    snapF[F_COUNT], snapR[RW_COUNT];   // last complete reading (the page shows this)
uint32_t snapFlags = 0, snapMs = 0;
float    hpF[F_COUNT];            // last heat-pulse result
uint32_t hpMs = 0;
bool     lastAckOk = false;
int      lastAckRssi = 0;
uint32_t lastTxMs = 0;
const char* busyWhat = nullptr;   // long job running (shown on the page)
uint32_t busyStart = 0;

static void serviceWeb() { if (webOn) web.handleClient(); }

// seconds of live mode left (reported to the page and the gateway)
static long liveLeftS() {
  if (!liveActive) return 0;
  if (!DEEP_SLEEP_ENABLE) return 3600;                 // sleep disabled: always live
  long l = (long)((int32_t)(liveUntilMs - millis()) / 1000);
  return l < 0 ? 0 : l;
}
static bool liveContinues() { return !DEEP_SLEEP_ENABLE || (int32_t)(liveUntilMs - millis()) > 0; }

// =====================================================================
//  Small helpers
// =====================================================================
static time_t nowEpoch() { return time(nullptr); }

static float adsVolts(Adafruit_ADS1115& a, uint8_t ch, adsGain_t g, int n = 4) {
  a.setGain(g);
  long s = 0;
  for (int i = 0; i < n; i++) s += a.readADC_SingleEnded(ch);
  return a.computeVolts((int16_t)(s / n));
}

static uint16_t intervalMin() {
  return rtcIntervalMin ? rtcIntervalMin : WAKE_INTERVAL_MIN;
}

// reading interval: kept in flash (NVS smscal/interval) so a reset or power loss keeps it
static uint16_t loadIntervalMin() {
  Preferences p; p.begin("smscal", true);
  uint16_t m = p.getUShort("interval", 0);
  p.end();
  return (m >= 1 && m <= 240) ? m : 0;
}
static void setIntervalMin(uint16_t m) {
  rtcIntervalMin = m;
  Preferences p; p.begin("smscal", false); p.putUShort("interval", m); p.end();
  // apply now: the next reading comes one new interval from now, not at the old schedule
  time_t next = nowEpoch() + (time_t)m * 60;
  if (rtcNextWake == 0 || next < rtcNextWake) rtcNextWake = next;
}

static void sensorsOn() {
  if (sensorsAreOn) return;
  digitalWrite(PIN_SENS_EN, LOW);          // P-FET on -> 3V3_SW
  sensorsAreOn = true;
  sensorsOnMs = millis();
  delay(SENSOR_WARMUP_MS);
}

static void sensorsOff() {
  digitalWrite(PIN_HEAT_PWM, LOW);
  // do not back-power the switched rail through I/O pins
  pinMode(PIN_EC_A, INPUT);
  pinMode(PIN_EC_B, INPUT);
  pinMode(PIN_ONEWIRE, INPUT);
  digitalWrite(PIN_SENS_EN, HIGH);
  sensorsAreOn = false;
}

// 3V3 rail: drive EC_A high with EC_B floating -> ring A sits at VDD (no current path)
static float measureVdd() {
  if (!ads2Ok) return VDD_NOMINAL;
  pinMode(PIN_EC_B, INPUT);
  pinMode(PIN_EC_A, OUTPUT);
  digitalWrite(PIN_EC_A, HIGH);
  delay(2);
  float v = adsVolts(ads2, CH2_EC_RA, GAIN_ONE, 4);
  pinMode(PIN_EC_A, INPUT);
  rv[RW_VDD] = v;
  if (v < 3.0f || v > 3.6f) return VDD_NOMINAL;
  return v;
}

// rail on (and the pH board settled if needed), for commands that measure
static void railOn(bool needPh) {
  sensorsOn();
  if (needPh) while (millis() - sensorsOnMs < PH_WARMUP_MS) { serviceWeb(); delay(10); }
  vddMeasured = measureVdd();
}

static float ntcTempC(float v, float vs) {
  if (v < 0.02f || v > vs - 0.02f) return NAN;               // short / open
  float r = R_NTC_SERIES * v / (vs - v);
  float invT = 1.0f / 298.15f + logf(r / cal.ntcR0) / cal.ntcBeta;
  return 1.0f / invT - 273.15f;
}

static float readNtcC() {
  return ntcTempC(adsVolts(ads1, CH1_NTC, GAIN_ONE, 4), vddMeasured);
}

static float moistIndex(float v, float dry, float wet) {
  if (fabsf(dry - wet) < 0.05f) return NAN;
  float p = (dry - v) / (dry - wet) * 100.0f;
  return constrain(p, 0.0f, 100.0f);
}

// Bipolar EC measurement. Returns soil resistance between the rings (ohm),
// INFINITY if open (dry / in air), NAN on error.
static float measureEcOhms(float vdd) {
  if (!ads2Ok) return NAN;
  pinMode(PIN_EC_A, OUTPUT);
  pinMode(PIN_EC_B, OUTPUT);
  double sumG = 0; int n = 0;
  const int CYCLES = 8;
  for (int i = 0; i < CYCLES; i++) {
    // phase 1: A high, B low  -> V_RA = Vdd * Rs / (R + Rs)
    digitalWrite(PIN_EC_A, HIGH); digitalWrite(PIN_EC_B, LOW);
    delayMicroseconds(300);
    float v1 = adsVolts(ads2, CH2_EC_RA, GAIN_ONE, 1);
    // phase 2: A low, B high  -> V_RA = Vdd * R / (R + Rs)
    digitalWrite(PIN_EC_A, LOW); digitalWrite(PIN_EC_B, HIGH);
    delayMicroseconds(300);
    float v2 = adsVolts(ads2, CH2_EC_RA, GAIN_ONE, 1);
    digitalWrite(PIN_EC_B, LOW);
    // conductance G = 1/Rs from each phase (avoids divide-by-zero when open)
    double g1 = (vdd - v1) / (R_EC_SERIES * fmax(v1, 1e-4));
    double g2 = v2 / (R_EC_SERIES * fmax(vdd - v2, 1e-4));
    sumG += 0.5 * (fmax(g1, 0) + fmax(g2, 0));
    n++;
  }
  digitalWrite(PIN_EC_A, LOW); digitalWrite(PIN_EC_B, LOW);
  pinMode(PIN_EC_A, INPUT); pinMode(PIN_EC_B, INPUT);
  double g = sumG / n;
  if (g < 1e-7) return INFINITY;
  return (float)(1.0 / g);
}

static void clearReadings() {
  for (int i = 0; i < F_COUNT; i++) fv[i] = NAN;
  for (int i = 0; i < RW_COUNT; i++) rv[i] = NAN;
  flags = 0;
}

static bool romEqual(const uint8_t* a, const uint8_t* b) { return memcmp(a, b, 8) == 0; }
static bool dsValid(float t) { return !isnan(t) && t > -100 && t != 85.0f; }

// n-th space-separated word of s (0-based), "" if missing
static String word(const String& s, int n) {
  int start = 0;
  for (int i = 0; i < n; i++) { start = s.indexOf(' ', start); if (start < 0) return ""; start++; }
  int e = s.indexOf(' ', start);
  return e < 0 ? s.substring(start) : s.substring(start, e);
}

// =====================================================================
//  Sensor reading
// =====================================================================
static void readSupply() {
  if (!ads1Ok) flags |= FL_ADS1;
  if (!ads2Ok) flags |= FL_ADS2;
  if (!ads1Ok) { fv[F_VIN] = NAN; return; }
  float vs = adsVolts(ads1, CH1_VSENSE, GAIN_ONE, 4);
  rv[RW_VSENSE] = vs;
  fv[F_VIN] = vs * cal.vsScale;
  // The node cannot run below ~2.5 V, so a lower reading is not the real supply:
  // the PCB is powered some other way (ESP32 USB back-feeding 3V3, JP1 not on USB)
  // or the divider is broken. Treat it as "not measured" instead of sleeping on it.
  if (fv[F_VIN] < 2.5f) {
    static bool warned = false;
    if (!warned) {
      Serial.printf("!!! PWR_IN reads %.2f V while the node is running: supply not measured.\n"
                    "!!! Bench: put JP1 on 2-3 (USB) so PWR_IN gets USB power. Low-supply checks are off.\n", fv[F_VIN]);
      warned = true;
    }
    fv[F_VIN] = NAN;
  }
  emode = smsEnergyMode(fv[F_VIN]);
  rv[RW_EMODE] = emode;
  if (emode <= EM_SURVIVAL) flags |= FL_LOWPWR;
}

static void readTilt(int samples = 16) {
  if (!adxlOk) { flags |= FL_ADXL; return; }
  if (!adxl.readG(gNow, samples)) { flags |= FL_ADXL; return; }
  rv[RW_GX] = gNow[0]; rv[RW_GY] = gNow[1]; rv[RW_GZ] = gNow[2];
  // tilt from vertical: acos(|z| / |g|) (board flat in the head, z axis up the stake)
  float gm = sqrtf(gNow[0] * gNow[0] + gNow[1] * gNow[1] + gNow[2] * gNow[2]);
  if (gm < 0.5f || gm > 1.5f) { flags |= FL_ADXL; return; }   // not 1 g: moving or faulty
  float tilt = acosf(constrain(fabsf(gNow[2]) / gm, 0.0f, 1.0f)) * 57.29578f;
  fv[F_TILT] = tilt;
  if (tilt > TILT_FALLEN_DEG) flags |= FL_FALLEN;
  else if (tilt > TILT_WARN_DEG) flags |= FL_TILT;
  // alignment: change from the position saved 10 min after installation
  if (cal.tiltRefValid) {
    float al = ADXL345Lite::angleBetween(gNow, cal.tiltRef);
    fv[F_ALIGN] = al;
    if (al > ALIGN_CRIT_DEG) flags |= FL_MOVED;
    else if (al > ALIGN_WARN_DEG) flags |= FL_ALIGN;
  }
}

static bool saveBaseline(int samples) {
  float g[3];
  if (!adxlOk || !adxl.readG(g, samples)) return false;
  calPutFloat("tilt_x", g[0]); calPutFloat("tilt_y", g[1]); calPutFloat("tilt_z", g[2]);
  calLoad(cal); calDirty = true;
  rtcAlignDue = 0;
  return true;
}

// install baseline, automatically ALIGN_BASELINE_S after power-on (if none saved yet)
static void checkAutoBaseline() {
  if (!rtcAlignDue || cal.tiltRefValid || nowEpoch() < rtcAlignDue) return;
  if (flags & (FL_SHOCK | FL_FALLEN)) return;                   // not while it is being moved
  if (saveBaseline(32)) Serial.printf("Install alignment baseline saved (%.3f %.3f %.3f g)\n",
                                      cal.tiltRef[0], cal.tiltRef[1], cal.tiltRef[2]);
}

// seal check: daily max humidity inside the head rising day after day
static void rhTrend(float rh) {
  int32_t day = (int32_t)(nowEpoch() / 86400);
  if (day != rtcRhDay) {
    if (rtcRhDay < 0 || day != rtcRhDay + 1) rtcRhN = 0;        // first day, or a gap / clock jump
    if (rtcRhN == RH_TREND_DAYS + 1) {                          // drop the oldest day
      for (int i = 1; i <= RH_TREND_DAYS; i++) rtcRhMax[i - 1] = rtcRhMax[i];
      rtcRhN--;
    }
    rtcRhMax[rtcRhN++] = rh;
    rtcRhDay = day;
  } else if (rtcRhN && rh > rtcRhMax[rtcRhN - 1]) rtcRhMax[rtcRhN - 1] = rh;
  if (rtcRhN == RH_TREND_DAYS + 1 && rtcRhMax[rtcRhN - 1] > RH_TREND_MIN) {
    bool rising = true;
    for (int i = 1; i < rtcRhN; i++) if (rtcRhMax[i] - rtcRhMax[i - 1] < RH_TREND_STEP) rising = false;
    if (rising) flags |= FL_HUMID;
  }
}

static void readLeak() {
  if (!ads2Ok) return;
  float v = adsVolts(ads2, CH2_LEAK, GAIN_ONE, 2);
  rv[RW_LEAK_V] = v;
  if (v > cal.leakTh) flags |= FL_LEAK;
}

static void readEnv() {
  if (ahtOk) {
    sensors_event_t hum, temp;
    if (aht.getEvent(&hum, &temp)) {
      fv[F_RH_IN] = hum.relative_humidity;
      fv[F_T_IN] = temp.temperature;
      if (fv[F_RH_IN] > RH_WARN) flags |= FL_HUMID;
      rhTrend(fv[F_RH_IN]);
    } else flags |= FL_ENV;
  }
  if (bmpOk && bmp.takeForcedMeasurement()) {
    fv[F_P_HPA] = bmp.readPressure() / 100.0f;
    if (isnan(fv[F_T_IN])) fv[F_T_IN] = bmp.readTemperature();
  }
  if (!ahtOk || !bmpOk) flags |= FL_ENV;
}

// full sensor read; leaves the sensor rail ON (caller decides on heat pulse)
static void readAllSensors(bool lowPower) {
  sensorsOn();
  vddMeasured = measureVdd();

  // DS18B20: start conversion, collect later (750 ms at 12 bit)
  ds18.begin();
  ds18.setWaitForConversion(false);
  ds18.setResolution(12);
  ds18.requestTemperatures();
  uint32_t dsStart = millis();

  if (ads2Ok) {
    float v1 = adsVolts(ads2, CH2_M1, GAIN_ONE, 8);
    float v2 = adsVolts(ads2, CH2_M2, GAIN_ONE, 8);
    rv[RW_M1V] = v1; rv[RW_M2V] = v2;
    if (v1 < 0.3f || v1 > 3.0f) flags |= FL_M1; else fv[F_M1] = moistIndex(v1, cal.m1Dry, cal.m1Wet);
    if (v2 < 0.3f || v2 > 3.0f) flags |= FL_M2; else fv[F_M2] = moistIndex(v2, cal.m2Dry, cal.m2Wet);
    if (!isnan(fv[F_M2])) fv[F_THETA] = cal.thA * fv[F_M2] / 100.0f + cal.thB;
  }
  if (ads1Ok) {
    float v = adsVolts(ads1, CH1_NTC, GAIN_ONE, 4);
    rv[RW_NTC_V] = v;
    if (v > 0.02f && v < vddMeasured - 0.02f) rv[RW_NTC_R] = R_NTC_SERIES * v / (vddMeasured - v);
    fv[F_TNTC] = ntcTempC(v, vddMeasured);
    if (isnan(fv[F_TNTC])) flags |= FL_NTC;
  }
  readLeak();
  readEnv();
  readTilt();
  checkAutoBaseline();

  // DS18B20 results, by bus index (shown in the web UI to assign the depths)
  while (millis() - dsStart < 760) { serviceWeb(); delay(5); }
  int count = ds18.getDeviceCount();
  rv[RW_DS_N] = count;
  rv[RW_DS_I10] = -1; rv[RW_DS_I20] = -1;
  float t10 = NAN, t20 = NAN;
  for (int i = 0; i < count && i < 2; i++) {
    DeviceAddress ad;
    if (!ds18.getAddress(ad, i)) continue;
    float t = ds18.getTempC(ad);
    if (dsValid(t)) rv[RW_DS0 + i] = t;
    if (cal.dsAssigned) {
      if (romEqual(ad, cal.ds10)) { t10 = t; rv[RW_DS_I10] = i; }
      if (romEqual(ad, cal.ds20)) { t20 = t; rv[RW_DS_I20] = i; }
    } else {
      if (i == 0) t10 = t; else t20 = t;          // bus order until assigned
    }
  }
  if (dsValid(t10)) fv[F_T10] = t10; else flags |= FL_DS1;
  if (dsValid(t20)) fv[F_T20] = t20; else flags |= FL_DS2;

  // EC (temperature compensated to 25 degC, 2 %/degC)
  float rs = measureEcOhms(vddMeasured);
  rv[RW_EC_RS] = isinf(rs) ? -1.0f : rs;
  if (isnan(rs) || rs < 10.0f) flags |= FL_EC;
  else {
    float ec = isinf(rs) ? 0.0f : cal.ecK / rs * 1e6f;     // uS/cm
    float tc = !isnan(fv[F_T20]) ? fv[F_T20] : (!isnan(fv[F_T10]) ? fv[F_T10] : 25.0f);
    fv[F_EC] = ec / (1.0f + 0.02f * (tc - 25.0f));
  }

  // pH: the MT3608 + pH amplifier need a few seconds after 3V3_SW comes on
  if (!lowPower && ads1Ok) {
    while (millis() - sensorsOnMs < PH_WARMUP_MS) { serviceWeb(); delay(10); }
    float po = adsVolts(ads1, CH1_PH, GAIN_ONE, 8) * PH_DIVIDER;
    rv[RW_PO] = po;
    if (po < 0.2f || po > 4.9f) flags |= FL_PH;
    else fv[F_PH] = 7.0f + (cal.phV7 - po) / cal.phSlope;
  }
}

// =====================================================================
//  Heat pulse
// =====================================================================
#define HP_N ((HP_BASELINE_S + HP_LOG_S) * HP_RATE_HZ)
static float hpT[HP_N];

// Returns heater resistance (ohm); 0 if open, NAN if ADC missing
static float heaterCheck(float* vinOut = nullptr) {
  if (!ads1Ok) return NAN;
  digitalWrite(PIN_HEAT_PWM, HIGH);
  delay(150);
  float vsh = adsVolts(ads1, CH1_SHUNT, GAIN_SIXTEEN, 4);
  float vin = adsVolts(ads1, CH1_VSENSE, GAIN_ONE, 2) * cal.vsScale;
  digitalWrite(PIN_HEAT_PWM, LOW);
  if (vinOut) *vinOut = vin;
  float i = vsh / R_SHUNT;
  if (i < 0.03f) return 0.0f;
  return (vin - vsh) / i;
}

// Full pulse. Requires the sensor rail on. verbose = print the curve (CSV).
static bool runHeatPulse(float theta, bool verbose) {
  float rH = heaterCheck();
  fv[F_HEATER_R] = rH;
  if (isnan(rH) || rH < HP_R_SHORT_OHM || rH > HP_R_OPEN_OHM) {
    flags |= FL_HEATER;
    if (verbose) Serial.printf("Heater fault: R = %.2f ohm\n", rH);
    return false;
  }
  if (rH < HP_R_OK_MIN || rH > HP_R_OK_MAX) flags |= FL_HEATER_W;   // drifting: warn, still pulse
  if (isnan(readNtcC())) { flags |= FL_NTC; return false; }

  const int nBase = HP_BASELINE_S * HP_RATE_HZ;
  const uint32_t periodUs = 1000000UL / HP_RATE_HZ;
  double pSum = 0; int pN = 0;
  bool heating = false;
  uint32_t tNext = micros();
  if (verbose) Serial.println("t_s,T_C,I_A,Vin_V");

  for (int i = 0; i < HP_N; i++) {
    while ((int32_t)(micros() - tNext) < 0) { }
    if ((i & 31) == 0) feedWdt();
    tNext += periodUs;
    float t = (i - nBase) / (float)HP_RATE_HZ;
    if (i == nBase) { digitalWrite(PIN_HEAT_PWM, HIGH); heating = true; }
    if (heating && t >= HP_HEAT_S) { digitalWrite(PIN_HEAT_PWM, LOW); heating = false; }

    hpT[i] = readNtcC();
    float I = NAN, vin = NAN;
    if (heating) {
      float vsh = adsVolts(ads1, CH1_SHUNT, GAIN_SIXTEEN, 2);
      vin = adsVolts(ads1, CH1_VSENSE, GAIN_ONE, 1) * cal.vsScale;
      I = vsh / R_SHUNT;
      pSum += (vin - vsh) * I; pN++;
    }
    if (verbose) Serial.printf("%.1f,%.4f,%.3f,%.3f\n", t, hpT[i], I, vin);
    // keep the web page alive only when there is plenty of time before the next sample
    if (webOn && (int32_t)(tNext - micros()) > 120000) web.handleClient();
  }
  digitalWrite(PIN_HEAT_PWM, LOW);

  // fill single NTC dropouts so the fit is not broken
  for (int i = 1; i < HP_N; i++) if (isnan(hpT[i])) hpT[i] = hpT[i - 1];
  if (isnan(hpT[0])) { flags |= FL_NTC; return false; }

  float P = pN ? pSum / pN : 0;
  float q = P / cal.hpLen;
  HPAnalysis r = hpAnalyse(hpT, HP_N, nBase, HP_RATE_HZ, q, HP_HEAT_S, cal.hpR, theta, cal.hpCs);
  fv[F_HP_Q] = q;
  if (verbose) {
    Serial.printf("P=%.3f W q'=%.1f W/m dTm=%.4f K tm=%.1f s\n", P, q, r.dTm, r.tm);
    Serial.printf("C simple=%.3f  C finite=%.3f MJ/m3K  alpha=%.4f mm2/s  rho=%.3f g/cm3 (theta=%.3f)\n",
                  r.Cs, r.Cf, r.alpha, r.rho, theta);
  }
  if (!r.ok) { flags |= FL_HEATER; return false; }
  // peak time check: too early, or still rising at the end of the log -> probe damaged / not in soil
  if (r.tm < HP_TM_MIN_S || r.tm > HP_LOG_S - 3) {
    if (verbose) Serial.printf("Peak time %.1f s implausible: density not trusted\n", r.tm);
    fv[F_HP_DT] = r.dTm; fv[F_HP_TM] = r.tm;
    flags |= FL_HEATER;
    return false;
  }
  fv[F_HP_DT] = r.dTm;
  fv[F_HP_TM] = r.tm;
  fv[F_HP_C] = r.C;
  fv[F_HP_ALPHA] = r.alpha;
  fv[F_HP_RHO] = r.rho;
  flags |= FL_HP_DONE;
  return true;
}

static bool heatPulseDue() {
  if (rtcPulseRequested) return true;
  if (rtcTimeValid) {
    time_t lt = nowEpoch() + TZ_OFFSET_MIN * 60;
    int32_t day = lt / 86400;
    int minOfDay = (lt % 86400) / 60;
    int target = HEATPULSE_LOCAL_HOUR * 60 + HEATPULSE_LOCAL_MIN;
    return day != rtcLastPulseDay && minOfDay >= target && minOfDay < target + 180;
  }
  return rtcTimerWakes > 0 && (rtcTimerWakes % WAKES_PER_PULSE_NO_TIME) == 0;
}

static void markPulseDone() {
  rtcPulseRequested = false;
  time_t lt = nowEpoch() + TZ_OFFSET_MIN * 60;
  rtcLastPulseDay = lt / 86400;
}

// =====================================================================
//  LoRa
// =====================================================================
static bool loraInit() {
  SPI.begin(PIN_SCK, PIN_MISO, PIN_MOSI, PIN_LORA_NSS);
  LoRa.setPins(PIN_LORA_NSS, PIN_LORA_RST, PIN_LORA_DIO0);
  if (!LoRa.begin(LORA_FREQ)) return false;
  LoRa.setSyncWord(LORA_SYNC);
  LoRa.setSpreadingFactor(LORA_SF);
  LoRa.setSignalBandwidth(LORA_BW);
  LoRa.setCodingRate4(LORA_CR);
  LoRa.setTxPower(LORA_TX_DBM, PA_OUTPUT_PA_BOOST_PIN);
  LoRa.enableCrc();
  return true;
}

static void appendNum(String& s, float v, int dec) {
  if (!isnan(v) && !isinf(v)) s += String(v, (unsigned int)dec);
}

static String buildPacket(char reason) {
  String s;
  s.reserve(180);
  s += "D|"; s += cal.nodeId; s += '|'; s += rtcSeq; s += '|'; s += reason; s += '|';
  s += String(flags, HEX); s += '|';
  for (int i = 0; i < F_COUNT; i++) {
    appendNum(s, fv[i], SMS_FIELD_DEC[i]);
    if (i < F_COUNT - 1) s += ',';
  }
  return s;
}

static String buildRaw() {
  rv[RW_LIVE_S] = liveLeftS();
  rv[RW_INTERVAL] = intervalMin();
  rv[RW_EMODE] = emode;
  String s;
  s.reserve(220);
  s += "R|"; s += cal.nodeId; s += '|'; s += rtcSeq; s += '|'; s += rtcLastCmdId; s += '|';
  s += rtcResult; s += '|';
  for (int i = 0; i < RW_COUNT; i++) {
    appendNum(s, rv[i], SMS_RAW_DEC[i]);
    if (i < RW_COUNT - 1) s += ',';
  }
  return s;
}

static float calValue(int i) {
  switch (i) {
    case CA_VS_SCALE: return cal.vsScale;
    case CA_PH_V7:    return cal.phV7;
    case CA_PH_SLOPE: return cal.phSlope;
    case CA_M1_DRY:   return cal.m1Dry;
    case CA_M1_WET:   return cal.m1Wet;
    case CA_M2_DRY:   return cal.m2Dry;
    case CA_M2_WET:   return cal.m2Wet;
    case CA_TH_A:     return cal.thA;
    case CA_TH_B:     return cal.thB;
    case CA_EC_K:     return cal.ecK;
    case CA_NTC_BETA: return cal.ntcBeta;
    case CA_NTC_R0:   return cal.ntcR0;
    case CA_HP_R:     return cal.hpR;
    case CA_HP_LEN:   return cal.hpLen;
    case CA_HP_CS:    return cal.hpCs;
    case CA_LEAK_TH:  return cal.leakTh;
    case CA_TILT_REF: return cal.tiltRefValid ? 1 : 0;
    case CA_DS_SET:   return cal.dsAssigned ? 1 : 0;
    case CA_PH4:      return rtcPhPo[0];
    case CA_PH7:      return rtcPhPo[1];
    case CA_PH10:     return rtcPhPo[2];
    case CA_TH_N:     return rtcThN;
  }
  return NAN;
}

static String buildCal() {
  String s;
  s.reserve(200);
  s += "K|"; s += cal.nodeId; s += '|'; s += rtcSeq; s += '|';
  for (int i = 0; i < CA_COUNT; i++) {
    appendNum(s, calValue(i), SMS_CAL_DEC[i]);
    if (i < CA_COUNT - 1) s += ',';
  }
  return s;
}

static void applyTime(time_t epoch) {
  if (epoch < 1700000000) return;                    // ignore nonsense
  time_t old = nowEpoch();
  struct timeval tv = { epoch, 0 };
  settimeofday(&tv, nullptr);
  long delta = (long)(epoch - old);
  if (rtcNextWake) rtcNextWake += delta;             // keep the schedule in step
  if (rtcAlignDue) rtcAlignDue += delta;
  rtcTimeValid = true;
}

// Send with ACK + retries. Returns true when the gateway ACKed.
// The command from the ACK is left in ackCmd / ackCmdId (run it with processAck()).
static bool sendPacket(const String& msg) {
  ackCmd = ""; ackCmdId = 0;
  if (!loraOk) return false;
  for (int attempt = 1; attempt <= TX_RETRIES; attempt++) {
    // print first: nothing may run between the end of TX and listening for the
    // ACK (the gateway answers ~30 ms after the packet)
    Serial.printf("TX (%d/%d, %u B): %s\n", attempt, TX_RETRIES, msg.length(), msg.c_str());
    LoRa.beginPacket();
    LoRa.print(msg);
    LoRa.endPacket();                                // blocking until sent
    uint32_t t0 = millis();
    while (millis() - t0 < ACK_TIMEOUT_MS) {
      int n = LoRa.parsePacket();
      if (n > 0) {
        String s;
        while (LoRa.available()) s += (char)LoRa.read();
        // A|node|seq|epoch|cmd
        int p1 = s.indexOf('|'), p2 = s.indexOf('|', p1 + 1), p3 = s.indexOf('|', p2 + 1), p4 = s.indexOf('|', p3 + 1);
        if (s.startsWith("A|") && p4 > 0 && s.substring(p1 + 1, p2) == cal.nodeId &&
            (uint32_t)s.substring(p2 + 1, p3).toInt() == rtcSeq) {
          time_t ep = (time_t)strtoul(s.substring(p3 + 1, p4).c_str(), nullptr, 10);
          String cmd = s.substring(p4 + 1);
          Serial.printf("ACK  RSSI %d  time %lu  cmd %s\n", LoRa.packetRssi(), (unsigned long)ep, cmd.c_str());
          lastAckOk = true; lastAckRssi = LoRa.packetRssi(); lastTxMs = millis();
          applyTime(ep);
          if (cmd != "-") {
            int colon = cmd.indexOf(':');
            if (colon > 0 && isDigit(cmd[0])) { ackCmdId = (uint16_t)cmd.substring(0, colon).toInt(); ackCmd = cmd.substring(colon + 1); }
            else ackCmd = cmd;                       // old style, no id
            ackCmd.trim();
          }
          return true;
        }
      }
      serviceWeb();
      delay(2);
    }
    uint32_t tb = millis(), back = random(150, 600);
    while (millis() - tb < back) { serviceWeb(); delay(5); }
  }
  Serial.println("No ACK");
  lastAckOk = false; lastTxMs = millis();
  return false;
}

static bool hazardChanged() { return (flags & FL_HAZARD_MASK) != rtcHazardSent; }
static bool lastSentFull = false;                    // last data packet carried a full reading

// data packet from the current readings. Remembers which hazards the gateway
// has (only once ACKed, so an unsent hazard change is tried again).
static bool sendData(char reason) {
  bool full = reason != 'S' && reason != 'A';         // all sensors read in this packet
  lastSentFull = full;
  if (full) rtcBaseFlags = flags & ~(FL_HAZARD_MASK | FL_HP_DONE | FL_SHOCK);
  bool acked = sendPacket(buildPacket(reason));
  if (acked) {
    // a shock wake does not read the humidity: keep what the gateway has for it
    uint32_t fresh = reason == 'S' ? (FL_HAZARD_MASK & ~FL_HUMID) : FL_HAZARD_MASK;
    rtcHazardSent = (rtcHazardSent & ~fresh) | (flags & fresh);
  }
  return acked;
}

// packet without ACK (raw / calibration), sent right after the data packet
static void sendNoAck(const String& msg) {
  if (!loraOk) return;
  delay(80);                                         // gateway back in RX after its ACK
  LoRa.beginPacket();
  LoRa.print(msg);
  LoRa.endPacket();
  Serial.printf("TX (%u B): %s\n", msg.length(), msg.c_str());
}

static void sendRaw() { sendNoAck(buildRaw()); }
static void sendCal() { sendNoAck(buildCal()); calDirty = false; }

static void setResult(const char* fmt, ...) {
  char b[96];
  va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof(b), fmt, ap); va_end(ap);
  for (char* p = b; *p; p++) if (*p == '|') *p = '/';
  strlcpy(rtcResult, b, sizeof(rtcResult));
  Serial.printf("RESULT %s\n", rtcResult);
}

// =====================================================================
//  Commands (from the gateway web UI, delivered in the ACK)
// =====================================================================
static void saveCal(const char* key, float v) { calPutFloat(key, v); calLoad(cal); calDirty = true; }

// pH: fit v7 / slope through the captured buffer points (Po = v7 - slope * (pH - 7))
static void phSolve() {
  int n = 0; double sx = 0, sy = 0, sxx = 0, sxy = 0;
  for (int i = 0; i < 3; i++) if (!isnan(rtcPhPo[i])) {
    double x = PH_BUF[i], y = rtcPhPo[i];
    sx += x; sy += y; sxx += x * x; sxy += x * y; n++;
  }
  float v7 = cal.phV7, slope = cal.phSlope;
  if (n == 1) {                                      // one point: offset only, keep the slope
    for (int i = 0; i < 3; i++) if (!isnan(rtcPhPo[i])) v7 = rtcPhPo[i] + slope * (PH_BUF[i] - 7.0f);
  } else {
    double m = (n * sxy - sx * sy) / (n * sxx - sx * sx);
    double a = (sy - m * sx) / n;
    slope = -m; v7 = a + 7.0 * m;
  }
  if (slope < 0.05f || slope > 0.35f) {
    setResult("slope %.3f V/pH out of range, not saved (wrong buffer?)", slope);
    return;
  }
  calPutFloat("ph_v7", v7); saveCal("ph_slope", slope);
  setResult("pH %d pt: v7 %.4f V slope %.4f%s", n, v7, slope, (n > 1 && (slope < 0.10f || slope > 0.25f)) ? " CHECK PROBE" : "");
}

// bucket test: least squares theta = a * (idx / 100) + b
static void thSolve() {
  if (rtcThN < 2) { setResult("point 1: M2 %.1f%% = theta %.3f, add more", rtcThIdx[0], rtcThVal[0]); return; }
  double sx = 0, sy = 0, sxx = 0, sxy = 0, lo = 1e9, hi = -1e9;
  for (int i = 0; i < rtcThN; i++) {
    double x = rtcThIdx[i] / 100.0, y = rtcThVal[i];
    sx += x; sy += y; sxx += x * x; sxy += x * y;
    lo = fmin(lo, rtcThIdx[i]); hi = fmax(hi, rtcThIdx[i]);
  }
  if (hi - lo < 5) { setResult("M2 index range %.1f%% too small: add water", hi - lo); return; }
  int n = rtcThN;
  double a = (n * sxy - sx * sy) / (n * sxx - sx * sx);
  double b = (sy - a * sx) / n;
  calPutFloat("th_a", a); saveCal("th_b", b);
  setResult("%d pts: theta = %.4f*idx + %.4f", n, a, b);
}

// Runs one command, leaves the reply in rtcResult.
static void execCommand(const String& c) {
  String op = word(c, 0), a1 = word(c, 1), a2 = word(c, 2);
  op.toUpperCase();
  bool digitsAfter = op.length() > 1 && isDigit(op[1]);

  if (op == "HP") {
    if (liveActive) { longJob = JOB_HP; setResult("heat pulse running, ~100 s"); }
    else { rtcPulseRequested = true; setResult("heat pulse at next wake"); }
  }
  else if (op == "AGAR") {
    if (!liveActive) setResult("start live mode first");
    else { longJob = JOB_AGAR; setResult("agar pulse running, ~100 s"); }
  }
  else if (op == "ID") {
    bool ok = a1.length() >= 1 && a1.length() <= 7;
    for (unsigned i = 0; i < a1.length(); i++) if (!isAlphaNumeric(a1[i])) ok = false;
    if (!ok) { setResult("id: 1-7 letters/digits"); return; }
    calPutString("node_id", a1.c_str()); calLoad(cal); calDirty = true;
    setResult("node id is now %s", cal.nodeId);
  }
  else if (op[0] == 'I' && digitsAfter) {
    int m = op.substring(1).toInt();
    if (m < 1 || m > 240) { setResult("interval must be 1-240 min"); return; }
    setIntervalMin(m);
    setResult("interval %d min", m);
  }
  else if (op[0] == 'L' && digitsAfter) {
    int m = op.substring(1).toInt();
    if (m <= 0 && !DEEP_SLEEP_ENABLE) { setResult("sleep is off (DEEP_SLEEP_ENABLE 0 in config.h)"); return; }
    if (m <= 0) { liveUntilMs = millis(); liveWanted = false; sleepRequested = true; setResult("live mode off, going to sleep"); return; }
    if (emode != EM_FULL) { setResult("live mode needs FULL energy (supply %.2f V)", fv[F_VIN]); return; }
    if (m > LIVE_MAX_MIN) m = LIVE_MAX_MIN;
    liveUntilMs = millis() + (uint32_t)m * 60000UL;
    sleepRequested = false;
    liveWanted = true;
    setResult("live mode %d min", m);
  }
  else if (op == "R") { rebootAfter = true; setResult("rebooting"); }
  else if (op == "K") { calDirty = true; setResult("calibration sent"); }
  else if (op == "Z") {
    if (!saveBaseline(32)) { setResult("ADXL345 not responding"); return; }
    setResult("install baseline saved (%.2f %.2f %.2f g)", cal.tiltRef[0], cal.tiltRef[1], cal.tiltRef[2]);
  }
  else if (op == "CAP") {
    if (a1 != "m1_dry" && a1 != "m1_wet" && a1 != "m2_dry" && a1 != "m2_wet") { setResult("CAP m1_dry|m1_wet|m2_dry|m2_wet"); return; }
    if (!ads2Ok) { setResult("ADS1115 #2 missing"); return; }
    railOn(false);
    bool s1 = a1[1] == '1';
    float v = adsVolts(ads2, s1 ? CH2_M1 : CH2_M2, GAIN_ONE, 32);
    if (v < 0.3f || v > 3.0f) { setResult("M%c %.3f V out of range, not saved", a1[1], v); return; }
    saveCal(a1.c_str(), v);
    float dry = s1 ? cal.m1Dry : cal.m2Dry, wet = s1 ? cal.m1Wet : cal.m2Wet;
    setResult("%s = %.4f V saved%s", a1.c_str(), v, (dry - wet) < 0.3f ? " (dry-wet gap small!)" : "");
  }
  else if (op == "PH") {
    if (!a1.length()) { setResult("PH 4.01|7.00|10.01"); return; }
    float x = a1.toFloat();
    int k = x < 5.5f ? 0 : (x < 8.5f ? 1 : 2);
    if (!ads1Ok) { setResult("ADS1115 #1 missing"); return; }
    railOn(true);
    float po = adsVolts(ads1, CH1_PH, GAIN_ONE, 32) * PH_DIVIDER;
    if (po < 0.2f || po > 4.9f) { setResult("pH board no signal (Po %.3f V)", po); return; }
    rtcPhPo[k] = po;
    calDirty = true;
    phSolve();
  }
  else if (op == "PHCLR") {
    rtcPhPo[0] = rtcPhPo[1] = rtcPhPo[2] = NAN; calDirty = true;
    setResult("pH points cleared");
  }
  else if (op == "EC") {
    float ec25 = a1.toFloat(), solT = a2.length() ? a2.toFloat() : 25.0f;
    if (ec25 <= 0 || solT < 0 || solT > 50) { setResult("EC <uS/cm at 25C> <solution temp C>"); return; }
    railOn(false);
    float rs = measureEcOhms(vddMeasured);
    if (isnan(rs)) { setResult("ADS1115 #2 missing"); return; }
    if (isinf(rs)) { setResult("rings open: probe not in solution?"); return; }
    float ecT = ec25 * (1.0f + 0.02f * (solT - 25.0f));
    float k = ecT * rs / 1e6f;
    if (k < 0.01f || k > 50.0f) { setResult("K %.4f /cm out of range, not saved", k); return; }
    saveCal("ec_k", k);
    setResult("ec_k = %.4f /cm saved (Rs %.1f ohm)", k, rs);
  }
  else if (op == "VIN") {
    float meter = a1.toFloat();
    if (meter < 2.0f || meter > 15.0f) { setResult("VIN <meter volts>"); return; }
    if (!ads1Ok) { setResult("ADS1115 #1 missing"); return; }
    float vs = adsVolts(ads1, CH1_VSENSE, GAIN_ONE, 16);
    if (vs < 0.5f) { setResult("VSENSE %.3f V too low", vs); return; }
    float sc = meter / vs;
    if (sc < 1.5f || sc > 2.5f) { setResult("scale %.4f out of range, not saved", sc); return; }
    saveCal("vs_scale", sc);
    setResult("vs_scale = %.4f saved", sc);
  }
  else if (op == "DS10" || op == "DS20") {
    railOn(false);
    ds18.begin();
    DeviceAddress a;
    int idx = a1.toInt();
    if (!a1.length() || !ds18.getAddress(a, idx)) { setResult("no DS18B20 at index %s", a1.c_str()); return; }
    Preferences p; p.begin("smscal", false); p.putBytes(op == "DS10" ? "ds_10" : "ds_20", a, 8); p.end();
    calLoad(cal); calDirty = true;
    if (cal.dsAssigned && romEqual(cal.ds10, cal.ds20)) setResult("index %d saved, but 10 and 20 cm are the same probe!", idx);
    else setResult("index %d = %s cm%s", idx, op == "DS10" ? "10" : "20", cal.dsAssigned ? "" : " (assign the other one)");
  }
  else if (op == "THP") {
    float th = a1.toFloat();
    if (!a1.length() || th < 0 || th > 0.7f) { setResult("THP <theta 0-0.7 m3/m3>"); return; }
    if (!ads2Ok) { setResult("ADS1115 #2 missing"); return; }
    railOn(false);
    float v = adsVolts(ads2, CH2_M2, GAIN_ONE, 32);
    float idx = moistIndex(v, cal.m2Dry, cal.m2Wet);
    if (v < 0.3f || v > 3.0f || isnan(idx)) { setResult("M2 not reading (%.3f V)", v); return; }
    if (rtcThN >= TH_MAX_PTS) {                       // keep the newest points
      for (int i = 1; i < TH_MAX_PTS; i++) { rtcThIdx[i - 1] = rtcThIdx[i]; rtcThVal[i - 1] = rtcThVal[i]; }
      rtcThN = TH_MAX_PTS - 1;
    }
    rtcThIdx[rtcThN] = idx; rtcThVal[rtcThN] = th; rtcThN++;
    calDirty = true;
    thSolve();
  }
  else if (op == "THCLR") { rtcThN = 0; calDirty = true; setResult("bucket points cleared"); }
  else if (op == "SET") {
    int k = -1;
    for (int i = 0; i < CA_EDITABLE; i++) if (a1 == SMS_CAL_NAMES[i]) k = i;
    if (k < 0 || !a2.length()) { setResult("SET <key> <value>"); return; }
    float v = a2.toFloat();
    if (k != CA_TH_A && k != CA_TH_B && v <= 0) { setResult("%s must be > 0", a1.c_str()); return; }
    if (k == CA_LEAK_TH && v >= 3.2f) { setResult("leak_th must be below 3.2 V"); return; }
    saveCal(SMS_CAL_NAMES[k], v);
    setResult("%s = %.5g saved", SMS_CAL_NAMES[k], v);
  }
  else setResult("unknown command: %s", op.c_str());
}

// run the command from the last ACK once. Returns true if the ACK carried a command.
static bool processAck() {
  if (!ackCmd.length()) return false;
  if (ackCmdId && ackCmdId == rtcLastCmdId) { ackCmd = ""; return true; }   // already done (gateway missed the reply)
  Serial.printf("CMD #%u: %s\n", ackCmdId, ackCmd.c_str());
  String c = ackCmd;
  ackCmd = "";
  rtcLastCmdId = ackCmdId;
  execCommand(c);
  return true;
}

// raw packet (+ calibration packet) after a data packet. The raw packet tells the
// gateway the command is done; if it got one, ask at once for the next queued
// command (outside live mode it would otherwise wait a whole interval each).
static void afterData(bool acked) {
  bool hadCmd = acked && processAck();
  for (int i = 0; ; i++) {
    sendRaw();
    if (calDirty || rtcSeq % CAL_EVERY_N == 0) sendCal();
    if (rebootAfter) { Serial.println("Reboot requested by gateway"); Serial.flush(); delay(100); ESP.restart(); }
    if (!hadCmd || liveActive || !lastSentFull || i >= CMD_FOLLOWUP_MAX) break;
    delay(150);                                      // gateway handles the raw / cal packets
    rtcSeq++;
    hadCmd = sendPacket(buildPacket('L')) && processAck();   // 'L': not logged or uploaded by the gateway
  }
}

// =====================================================================
//  Node web UI (own Wi-Fi access point while in live mode)
// =====================================================================
// copy the finished reading for the page (fv / rv are cleared at the start of each reading)
static void snapshot() {
  memcpy(snapF, fv, sizeof(snapF));
  memcpy(snapR, rv, sizeof(snapR));
  snapFlags = flags; snapMs = millis();
  if (flags & FL_HP_DONE) { memcpy(hpF, fv, sizeof(hpF)); hpMs = millis(); }
}

static String jnum(float v, int dec) { return (isnan(v) || isinf(v)) ? String("null") : String(v, (unsigned int)dec); }
static String jstr(const String& in) {
  String o = "\"";
  for (unsigned i = 0; i < in.length(); i++) {
    char c = in[i];
    if (c == '"' || c == '\\') { o += '\\'; o += c; }
    else if ((uint8_t)c < 0x20) o += ' ';
    else o += c;
  }
  return o + "\"";
}
static String flagText(uint32_t f) {
  String s;
  for (int i = 0; i < SMS_FLAG_COUNT; i++) if (f & (1UL << i)) { if (s.length()) s += ' '; s += SMS_FLAG_NAMES[i]; }
  return s.length() ? s : String("ok");
}
static String jbool(bool b) { return b ? "true" : "false"; }

static String stateJson() {
  uint32_t now = millis();
  String s;
  s.reserve(3000);
  s += "{\"id\":" + jstr(cal.nodeId);
  if (rtcTimeValid) {
    time_t lt = nowEpoch() + TZ_OFFSET_MIN * 60; struct tm t; gmtime_r(&lt, &t);
    char b[24]; strftime(b, sizeof(b), "%Y-%m-%d %H:%M:%S", &t);
    s += ",\"now\":" + jstr(b);
  } else s += ",\"now\":null";
  long live = liveLeftS();
  s += ",\"nosleep\":" + jbool(!DEEP_SLEEP_ENABLE);
  s += ",\"emode\":" + jstr(SMS_EM_NAMES[emode]);
  s += ",\"live\":" + String(live) + ",\"interval\":" + intervalMin() + ",\"seq\":" + rtcSeq;
  s += ",\"age\":" + (snapMs ? String((now - snapMs) / 1000) : String("null"));
  s += ",\"flags\":" + String(snapFlags) + ",\"ftext\":" + jstr(flagText(snapFlags & ~FL_HP_DONE));
  s += ",\"bad\":" + jbool(snapFlags & (FL_CRITICAL_MASK | FL_WARNING_MASK));
  s += ",\"busy\":" + (busyWhat ? jstr(String(busyWhat) + ", " + String((now - busyStart) / 1000) + " s") : String("null"));
  s += ",\"f\":{";
  for (int i = 0; i < F_COUNT; i++) {
    float v = (i >= F_HP_DT && i <= F_HEATER_R) ? hpF[i] : snapF[i];   // F_ALIGN comes from the latest reading
    if (i == F_HEATER_R && !isnan(snapF[i])) v = snapF[i];
    if (i) s += ',';
    s += "\"" + String(SMS_FIELD_NAMES[i]) + "\":" + jnum(v, SMS_FIELD_DEC[i]);
  }
  s += "},\"hp_age\":" + (hpMs ? String((now - hpMs) / 1000) : String("null"));
  s += ",\"raw\":{";
  for (int i = 0; i < RW_COUNT; i++) {
    float v = snapR[i];
    if (i == RW_LIVE_S) v = live; else if (i == RW_INTERVAL) v = intervalMin();
    if (i) s += ',';
    s += "\"" + String(SMS_RAW_NAMES[i]) + "\":" + jnum(v, SMS_RAW_DEC[i]);
  }
  s += "},\"cal\":{";
  for (int i = 0; i < CA_COUNT; i++) { if (i) s += ','; s += "\"" + String(SMS_CAL_NAMES[i]) + "\":" + jnum(calValue(i), SMS_CAL_DEC[i]); }
  s += "},\"q\":[";
  for (int i = 0; i < webQn; i++) { if (i) s += ','; s += "{\"c\":" + jstr(webQ[i]) + "}"; }
  s += "],\"result\":" + jstr(rtcResult);
  s += ",\"lora\":{\"ok\":" + jbool(loraOk) + ",\"ack\":" + jbool(lastAckOk) + ",\"rssi\":" + String(lastAckRssi);
  s += ",\"age\":" + (lastTxMs ? String((now - lastTxMs) / 1000) : String("null")) + "}";
  s += ",\"dev\":{\"ads1\":" + jbool(ads1Ok) + ",\"ads2\":" + jbool(ads2Ok) + ",\"aht\":" + jbool(ahtOk) +
       ",\"bmp\":" + jbool(bmpOk) + ",\"adxl\":" + jbool(adxlOk) + ",\"lora\":" + jbool(loraOk) + "}}";
  return s;
}

// page open -> do not end live mode (unless "Sleep now" was pressed)
static void keepAwake() {
  if (liveActive && !sleepRequested && (int32_t)(liveUntilMs - millis()) < WEB_KEEPAWAKE_S * 1000L)
    liveUntilMs = millis() + WEB_KEEPAWAKE_S * 1000UL;
}

static void webStart() {
  if (!NODE_WIFI_ENABLE || webOn) return;
  if (wifiBlocked) { Serial.println("Web UI off: last restart was a brown-out (supply too weak for Wi-Fi)"); return; }
  static bool routes = false;
  String ssid = String("SMS-") + cal.nodeId;
  WiFi.mode(WIFI_AP);
  WiFi.setTxPower(NODE_WIFI_TX_POWER);               // low power before the AP starts: smaller current spike
  WiFi.softAP(ssid.c_str(), NODE_AP_PASS, NODE_AP_CHANNEL, 0, 2);
  WiFi.setTxPower(NODE_WIFI_TX_POWER);
  if (!routes) {
    routes = true;
    web.on("/", HTTP_GET, [] { web.send_P(200, "text/html", NODE_PAGE); });
    web.on("/api/state", HTTP_GET, [] {
      keepAwake();
      web.sendHeader("Cache-Control", "no-store");
      web.send(200, "application/json", stateJson());
    });
    web.on("/api/cmd", HTTP_GET, [] {
      String c = web.arg("c"); c.trim();
      String err;
      if (c.length() == 0 || c.length() > 40) err = "invalid command";
      else if (webQn >= 4) err = "node busy, try again";
      else webQ[webQn++] = c;
      web.send(200, "application/json", err.length() ? "{\"ok\":false,\"err\":" + jstr(err) + "}" : String("{\"ok\":true}"));
    });
    web.onNotFound([] { web.send(404, "text/plain", "not found"); });
  }
  web.begin();
  webOn = true;
  Serial.printf("Web UI: join Wi-Fi \"%s\" (password %s), open http://%s\n", ssid.c_str(), NODE_AP_PASS,
                WiFi.softAPIP().toString().c_str());
}

static void webStop() {
  if (!webOn) return;
  web.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_OFF);
  webOn = false;
}

// run the commands from the page (between readings, never in the middle of one)
static void runWebCmds() {
  while (webQn > 0) {
    String c = webQ[0];
    for (int i = 1; i < webQn; i++) webQ[i - 1] = webQ[i];
    webQn--;
    Serial.printf("WEB CMD: %s\n", c.c_str());
    execCommand(c);
    if (rebootAfter) { serviceWeb(); delay(300); Serial.flush(); ESP.restart(); }
  }
}

// =====================================================================
//  Live mode
// =====================================================================
static void runLongJob() {
  LongJob job = longJob;
  longJob = JOB_NONE;
  busyWhat = job == JOB_HP ? "heat pulse running" : "agar calibration running";
  busyStart = millis();
  clearReadings();
  readSupply();
  if (emode < EM_NORMAL) { busyWhat = nullptr; setResult("supply %.2f V too low for heat pulse", fv[F_VIN]); sendRaw(); return; }
  readAllSensors(false);
  if (job == JOB_HP) {
    bool ok = runHeatPulse(fv[F_THETA], false);
    markPulseDone();
    busyWhat = nullptr;
    snapshot();
    if (ok) setResult("heat pulse: rho %.3f g/cm3, C %.3f", fv[F_HP_RHO], fv[F_HP_C]);
    else setResult("heat pulse failed (heater %.1f ohm)", fv[F_HEATER_R]);
    if (!rtcTimeValid) flags |= FL_NOTIME;
    rtcSeq++;
    afterData(sendData('H'));
  } else {
    bool ok = runHeatPulse(1.0f, false);
    busyWhat = nullptr;
    flags &= ~FL_HP_DONE;                                       // agar result is not soil data
    snapshot();
    if (!ok || !(fv[F_HP_C] > 0)) setResult("agar pulse failed (heater %.1f ohm)", fv[F_HEATER_R]);
    else {
      float newR = cal.hpR * sqrtf(fv[F_HP_C] / 4.18f);       // C ~ 1/r^2
      if (newR > 0.003f && newR < 0.012f) { saveCal("hp_r", newR); setResult("agar C %.3f: hp_r = %.5f m saved", fv[F_HP_C], newR); }
      else setResult("agar C %.3f: r %.5f m out of 3-12 mm, not saved", fv[F_HP_C], newR);
    }
    sendRaw();
  }
}

// Quick re-read between full readings, so the web page updates every second.
// Starts from the last full reading (DS18B20 and EC are kept from it) and
// refreshes the fast analog / I2C sensors.
static void readQuick() {
  memcpy(fv, snapF, sizeof(fv));
  memcpy(rv, snapR, sizeof(rv));
  // hazards are re-evaluated every quick read (they are sent at once when they change)
  uint32_t prevHaz = snapFlags & FL_HAZARD_MASK;
  flags = snapFlags & ~(FL_HP_DONE | FL_HAZARD_MASK | FL_ADXL);
  readSupply();
  if (ads2Ok) {
    float v1 = adsVolts(ads2, CH2_M1, GAIN_ONE, 4);
    float v2 = adsVolts(ads2, CH2_M2, GAIN_ONE, 4);
    rv[RW_M1V] = v1; rv[RW_M2V] = v2;
    fv[F_M1] = (v1 < 0.3f || v1 > 3.0f) ? NAN : moistIndex(v1, cal.m1Dry, cal.m1Wet);
    fv[F_M2] = (v2 < 0.3f || v2 > 3.0f) ? NAN : moistIndex(v2, cal.m2Dry, cal.m2Wet);
    fv[F_THETA] = isnan(fv[F_M2]) ? NAN : cal.thA * fv[F_M2] / 100.0f + cal.thB;
    rv[RW_LEAK_V] = adsVolts(ads2, CH2_LEAK, GAIN_ONE, 2);
    if (rv[RW_LEAK_V] > cal.leakTh) flags |= FL_LEAK;
  } else flags |= prevHaz & FL_LEAK;
  serviceWeb();
  if (ads1Ok) {
    float v = adsVolts(ads1, CH1_NTC, GAIN_ONE, 4);
    rv[RW_NTC_V] = v;
    rv[RW_NTC_R] = (v > 0.02f && v < vddMeasured - 0.02f) ? R_NTC_SERIES * v / (vddMeasured - v) : NAN;
    fv[F_TNTC] = ntcTempC(v, vddMeasured);
    bool lowPower = emode <= EM_SURVIVAL;
    if (!lowPower && millis() - sensorsOnMs >= PH_WARMUP_MS) {
      float po = adsVolts(ads1, CH1_PH, GAIN_ONE, 4) * PH_DIVIDER;
      rv[RW_PO] = po;
      fv[F_PH] = (po < 0.2f || po > 4.9f) ? NAN : 7.0f + (cal.phV7 - po) / cal.phSlope;
    }
  }
  serviceWeb();
  readTilt(6);
  // being moved (not 1 g) or no ADXL: keep the last tilt / alignment state
  if (flags & FL_ADXL) flags |= prevHaz & (FL_TILT | FL_FALLEN | FL_ALIGN | FL_MOVED);
  serviceWeb();
  readEnv();
  if (!ahtOk) flags |= prevHaz & FL_HUMID;
  // page data (the slow sensors' values and fault flags stay from the last full reading)
  memcpy(snapF, fv, sizeof(snapF));
  memcpy(snapR, rv, sizeof(snapR));
  snapFlags = flags;
  snapMs = millis();
}

static void liveLoop() {
  liveActive = true;
  calDirty = true;
  if (DEEP_SLEEP_ENABLE) Serial.printf("Live mode: %ld s\n", liveLeftS());
  else Serial.println("Live mode: deep sleep is OFF (DEEP_SLEEP_ENABLE 0), staying awake");
  sensorsOn();
  webStart();
  uint32_t hazardTried = rtcHazardSent;               // hazard state of the last packet sent
  while (liveContinues()) {
    feedWdt();
    uint32_t t0 = millis();
    clearReadings();
    readSupply();
    if (DEEP_SLEEP_ENABLE && emode != EM_FULL) { Serial.printf("Supply %.2f V (%s): leaving live mode\n", fv[F_VIN], SMS_EM_NAMES[emode]); break; }
    bool lowPower = emode <= EM_SURVIVAL;
    readAllSensors(lowPower);
    if (!rtcTimeValid) flags |= FL_NOTIME;
    snapshot();
    rtcSeq++;
    bool hazard = hazardChanged();
    if (hazard) Serial.printf("Hazard change 0x%05lX -> 0x%05lX: sending now\n",
                              (unsigned long)rtcHazardSent, (unsigned long)(flags & FL_HAZARD_MASK));
    hazardTried = flags & FL_HAZARD_MASK;
    afterData(sendData(hazard ? 'A' : 'L'));          // 'A' is logged and alarmed by the gateway, 'L' is not
    if (longJob != JOB_NONE) runLongJob();
    uint32_t tq = millis();
    while (millis() - t0 < LIVE_PERIOD_S * 1000UL && liveContinues()) {
      feedWdt();
      serviceWeb();
      runWebCmds();
      if (longJob != JOB_NONE) runLongJob();
      if (millis() - tq >= LIVE_FAST_MS) {
        tq = millis(); readQuick();
        // hazard changed since the last packet: full reading and packet now, not at the period end
        // (not again for a state already tried and not ACKed: that waits for the normal period)
        if (hazardChanged() && (flags & FL_HAZARD_MASK) != hazardTried) break;
      }
      if (Serial.available()) {
        String c = Serial.readStringUntil('\n'); c.trim();
        if (c == "stop") { liveUntilMs = millis(); sleepRequested = true; }
        else if (c.length()) { execCommand(c); }     // same commands as the web UI, from USB
      }
      delay(10);
    }
  }
  // let the page see "going to sleep" before the access point goes away
  uint32_t tEnd = millis();
  while (webOn && millis() - tEnd < 1500) { serviceWeb(); delay(10); }
  webStop();
  liveActive = false;
  liveWanted = false;
  Serial.println("Live mode ended");
}

// =====================================================================
//  Sleep
// =====================================================================
static void goToSleep(uint32_t seconds, bool armShock) {
  if (!DEEP_SLEEP_ENABLE) {
    // bench: never sleep, stay in live mode (readings + web UI + LoRa packets)
    Serial.printf("Deep sleep is OFF: staying awake instead of sleeping %lu s\n", (unsigned long)seconds);
    while (true) { liveLoop(); delay(500); }
  }
  sensorsOff();
  if (loraOk) LoRa.sleep();
  if (adxlOk) {
    if (armShock) adxl.enableActivityInt(ADXL_ACT_THRESH);
    else adxl.disableInts();
  }
  if (armShock && adxlOk) esp_deep_sleep_enable_gpio_wakeup(BIT(PIN_ADXL_INT), ESP_GPIO_WAKEUP_GPIO_HIGH);
  // wake in between for a hazard check (not in OFF mode: the supercaps need every bit of charge)
  if (HAZARD_CHECK_MIN > 0 && emode != EM_OFF && seconds > HAZARD_CHECK_MIN * 60UL) seconds = HAZARD_CHECK_MIN * 60UL;
  if (seconds < 10) seconds = 10;
  esp_sleep_enable_timer_wakeup((uint64_t)seconds * 1000000ULL);
  Serial.printf("Sleep %lu s (shock wake %s)\n", (unsigned long)seconds, armShock ? "on" : "off");
  Serial.flush();
  esp_deep_sleep_start();
}

static uint32_t secondsToNextWake() {
  time_t now = nowEpoch();
  long s = (long)(rtcNextWake - now);
  return s > 0 ? (uint32_t)s : 10;
}

static void scheduleNextWake() {
  time_t now = nowEpoch();
  if (rtcNextWake == 0) rtcNextWake = now;
  while (rtcNextWake <= now + 5) rtcNextWake += intervalMin() * 60;
}

// Timer wake between readings: check only the hazard sensors (leak, tilt /
// alignment, head humidity). A packet goes out only when a hazard was raised
// or cleared since the gateway last heard; then straight back to sleep.
static void hazardCheck() {
  readSupply();
  if (emode != EM_OFF) {
    readTilt();
    readEnv();
    if (ads2Ok) { sensorsOn(); readLeak(); sensorsOff(); }
    if (hazardChanged()) {
      Serial.printf("Hazard change 0x%05lX -> 0x%05lX: sending now\n",
                    (unsigned long)rtcHazardSent, (unsigned long)(flags & FL_HAZARD_MASK));
      flags |= rtcBaseFlags;                         // keep the sensor-fault flags of the last full reading
      if (!rtcTimeValid) flags |= FL_NOTIME;
      rtcSeq++;
      afterData(sendData('A'));
    }
  }
  goToSleep(secondsToNextWake(), rtcShockArmed);     // shock wake stays as the last reading left it
}

// =====================================================================
//  Bench console (only after power-on / reset)
// =====================================================================
static void printReadings() {
  for (int i = 0; i < F_COUNT; i++) Serial.printf("  %-9s %s\n", SMS_FIELD_NAMES[i],
                                                 isnan(fv[i]) ? "-" : String(fv[i], (unsigned int)SMS_FIELD_DEC[i]).c_str());
  Serial.printf("  flags 0x%05lX  vdd %.3f V\n", (unsigned long)flags, vddMeasured);
  Serial.print("  raw:");
  for (int i = 0; i < RW_COUNT; i++) if (!isnan(rv[i])) Serial.printf(" %s=%s", SMS_RAW_NAMES[i], String(rv[i], (unsigned int)SMS_RAW_DEC[i]).c_str());
  Serial.println();
}

static void console() {
  Serial.println("\nConsole. Commands: read | hp | send | cal | id <N02> | zero | interval <min> | ds | run\n"
                 "  or any web-UI command, e.g. CAP m1_dry, PH 7.00, EC 1413 25, SET th_a 0.5");
  while (true) {
    feedWdt();
    if (!Serial.available()) { delay(10); continue; }
    String c = Serial.readStringUntil('\n'); c.trim();
    if (c == "read") { clearReadings(); readSupply(); readAllSensors(false); sensorsOff(); printReadings(); }
    else if (c == "hp") {
      clearReadings(); readSupply(); readAllSensors(false);
      runHeatPulse(fv[F_THETA], true); sensorsOff(); printReadings();
    }
    else if (c == "send") {
      clearReadings(); readSupply(); readAllSensors(false); sensorsOff();
      rtcSeq++; afterData(sendData('B'));
    }
    else if (c == "cal") calPrint(cal);
    else if (c.startsWith("id ")) { String id = c.substring(3); id.trim(); calPutString("node_id", id.c_str()); calLoad(cal); Serial.printf("node id = %s\n", cal.nodeId); }
    else if (c == "zero") { execCommand("Z"); }
    else if (c.startsWith("interval ")) {
      int m = c.substring(9).toInt();
      if (m >= 1 && m <= 240) setIntervalMin(m);
      Serial.printf("interval %u min (saved)\n", intervalMin());
    }
    else if (c == "ds") {
      sensorsOn(); ds18.begin(); DeviceAddress a;
      for (int i = 0; i < ds18.getDeviceCount(); i++) if (ds18.getAddress(a, i)) {
        Serial.printf("  #%d ", i); for (int k = 0; k < 8; k++) Serial.printf("%02X", a[k]);
        Serial.printf("%s%s\n", romEqual(a, cal.ds10) ? "  (10 cm)" : "", romEqual(a, cal.ds20) ? "  (20 cm)" : "");
      }
      sensorsOff();
    }
    else if (c == "run") return;
    else if (c.length()) { execCommand(c); sensorsOff(); }
  }
}

// =====================================================================
//  Main cycle
// =====================================================================
void setup() {
  // safe pin states first
  pinMode(PIN_HEAT_PWM, OUTPUT); digitalWrite(PIN_HEAT_PWM, LOW);
  pinMode(PIN_SENS_EN, OUTPUT);  digitalWrite(PIN_SENS_EN, HIGH);
  pinMode(PIN_EC_A, INPUT); pinMode(PIN_EC_B, INPUT);
  pinMode(PIN_ADXL_INT, INPUT);

  Serial.begin(115200);
  // never wait on USB serial: with the cable in but no monitor reading, each print
  // would block up to 2 s (and the node would miss the gateway's ACK)
  Serial.setTxTimeoutMs(0);
  esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
  bool coldBoot = (cause != ESP_SLEEP_WAKEUP_TIMER && cause != ESP_SLEEP_WAKEUP_GPIO);
  if (coldBoot) {
    // wait for a serial monitor (up to 3 s) so the start-up lines are not lost
    uint32_t tw = millis();
    while (!Serial && millis() - tw < 3000) delay(10);
    delay(300);
  }
  Serial.printf("\nboot: wake cause %d, reset reason %d\n", (int)cause, (int)esp_reset_reason());

  calLoad(cal);
  if (!rtcIntervalMin) rtcIntervalMin = loadIntervalMin();   // after power-on / reset
  {
    // an abnormal restart is reported to the gateway (shown as the node's reply);
    // after a brown-out the Wi-Fi access point stays off (its current spike caused it)
    esp_reset_reason_t rr = esp_reset_reason();
    const char* why = rr == ESP_RST_BROWNOUT ? "brown-out (supply too weak)" : rr == ESP_RST_PANIC ? "crash" :
                      (rr == ESP_RST_INT_WDT || rr == ESP_RST_TASK_WDT || rr == ESP_RST_WDT) ? "watchdog" : nullptr;
    if (why) { setResult("restarted: %s", why); Serial.printf("!!! Restarted by %s\n", why); }
    wifiBlocked = rr == ESP_RST_BROWNOUT;
  }
  clearReadings();
  for (int i = 0; i < F_COUNT; i++) { snapF[i] = NAN; hpF[i] = NAN; }
  for (int i = 0; i < RW_COUNT; i++) snapR[i] = NAN;
  calDirty = coldBoot;                               // gateway learns the calibration after a reset

  // hardware start-up under a 5 s watchdog: a hang reboots with a backtrace
  // (the step printed last is the one that hung)
  enableLoopWDT();
  auto step = [](const char* s) { Serial.printf("boot: %s\n", s); Serial.flush(); feedLoopWDT(); };
  step("I2C");
  Wire.begin(PIN_SDA, PIN_SCL);
  Wire.setClock(400000);
  Wire.setTimeOut(50);
  step("ADS1115 x2");
  ads1Ok = ads1.begin(ADDR_ADS1);
  ads2Ok = ads2.begin(ADDR_ADS2);
  if (ads1Ok) ads1.setDataRate(RATE_ADS1115_250SPS);
  if (ads2Ok) ads2.setDataRate(RATE_ADS1115_250SPS);
  step("AHT20");
  ahtOk = aht.begin();
  step("BMP280");
  bmpOk = bmp.begin(ADDR_BMP280_A) || bmp.begin(ADDR_BMP280_B);
  if (bmpOk) bmp.setSampling(Adafruit_BMP280::MODE_FORCED, Adafruit_BMP280::SAMPLING_X2,
                             Adafruit_BMP280::SAMPLING_X16, Adafruit_BMP280::FILTER_OFF);
  step("ADXL345");
  adxlOk = adxl.begin(ADDR_ADXL345);
  uint8_t adxlSrc = adxlOk ? adxl.clearInt() : 0;
  step("LoRa");
  loraOk = loraInit();
  step("done");
  disableLoopWDT();
  // whole wake cycle under a watchdog: a hang anywhere reboots the node
  esp_task_wdt_init(WDT_TIMEOUT_S, true);
  esp_task_wdt_add(NULL);
  randomSeed(esp_random());

  Serial.printf("\n=== SMS node %s  wake=%d  ADS1:%d ADS2:%d AHT:%d BMP:%d ADXL:%d LoRa:%d ===\n",
                cal.nodeId, (int)cause, ads1Ok, ads2Ok, ahtOk, bmpOk, adxlOk, loraOk);
  if (!ads1Ok && !ads2Ok && !ahtOk && !bmpOk && !adxlOk && !loraOk)
    Serial.println("!!! No I2C device and no LoRa radio answered: the node PCB has no 3V3, or the\n"
                   "!!! ESP32 board is not seated in its socket. Bench: JP1 on 2-3 (USB), JP2 on.");

  if (coldBoot) {
    Serial.println("Press Enter within 5 s for the console...");
    uint32_t t0 = millis();
    while (millis() - t0 < 5000) { if (Serial.available()) { while (Serial.available()) Serial.read(); console(); break; } delay(10); }
    rtcNextWake = nowEpoch() + intervalMin() * 60;
    rtcSurvivalWakes = 0;
    // install baseline 10 min after power-on, unless one is saved (re-take it with "Z" after moving the node)
    rtcAlignDue = cal.tiltRefValid ? 0 : nowEpoch() + ALIGN_BASELINE_S;
    if (LIVE_ON_BOOT_MIN > 0) { liveUntilMs = millis() + LIVE_ON_BOOT_MIN * 60000UL; liveWanted = true; }
  }

  // ---------------- shock wake: quick event packet, no full read ----------------
  if (cause == ESP_SLEEP_WAKEUP_GPIO) {
    Serial.printf("Shock wake (INT_SOURCE 0x%02X)\n", adxlSrc);
    flags |= FL_SHOCK;
    if (!rtcTimeValid) flags |= FL_NOTIME;
    readSupply();
    if (emode == EM_OFF) { rtcShockArmed = false; goToSleep(secondsToNextWake(), false); }
    readTilt();
    if (ads2Ok) { sensorsOn(); readLeak(); sensorsOff(); }
    // the gateway replaces its flags with this packet's: keep the sensor faults of the
    // last full reading and the humidity flag (not read on a shock wake)
    flags |= rtcBaseFlags | (rtcHazardSent & FL_HUMID);
    rtcSeq++;
    afterData(sendData('S'));
    if (liveWanted && emode == EM_FULL) { liveLoop(); scheduleNextWake(); }
    rtcShockArmed = false;                            // re-armed at the next scheduled wake
    goToSleep(secondsToNextWake(), false);
  }

  // ---------------- hazard check between readings ----------------
  if (cause == ESP_SLEEP_WAKEUP_TIMER && nowEpoch() + 5 < rtcNextWake) hazardCheck();   // does not return

  // ---------------- scheduled / boot reading ----------------
  if (cause == ESP_SLEEP_WAKEUP_TIMER) rtcTimerWakes++;
  rtcShockArmed = true;
  readSupply();
  float vin = fv[F_VIN];
  Serial.printf("Supply %s V -> energy mode %s\n", isnan(vin) ? "not measured" : String(vin, 2).c_str(), SMS_EM_NAMES[emode]);

  if (emode == EM_OFF) {
    // no sensors, no radio: wait for the panel to recharge the supercaps
    rtcNextWake = nowEpoch() + OFF_SLEEP_MIN * 60;
    goToSleep(secondsToNextWake(), false);
  }
  if (emode == EM_SURVIVAL && !coldBoot) {
    // fewer packets: one reading every SURVIVAL_INTERVAL_FACTOR intervals
    if (++rtcSurvivalWakes < SURVIVAL_INTERVAL_FACTOR) {
      Serial.printf("Survival mode: skipping this reading (%lu/%d)\n", (unsigned long)rtcSurvivalWakes, SURVIVAL_INTERVAL_FACTOR);
      scheduleNextWake();
      goToSleep(secondsToNextWake(), true);
    }
  }
  rtcSurvivalWakes = 0;
  bool lowPower = emode <= EM_SURVIVAL;

  readAllSensors(lowPower);

  if (heatPulseDue()) {
    if (emode < EM_NORMAL) {
      Serial.println("Heat pulse due but survival mode: postponed");
    } else {
      Serial.println("Heat pulse...");
      runHeatPulse(fv[F_THETA], false);
      markPulseDone();
    }
  }
  sensorsOff();

  if (!rtcTimeValid) flags |= FL_NOTIME;
  snapshot();                                        // first values for the node web page
  rtcSeq++;
  printReadings();
  afterData(sendData(coldBoot ? 'B' : 'T'));

  // live mode (after power-on, or asked for by the web UI) - not on a weak supply
  if (liveWanted) {
    if (emode != EM_FULL) Serial.printf("Energy mode %s: live mode skipped\n", SMS_EM_NAMES[emode]);
    else liveLoop();
  }

  // next scheduled wake (catch up if we overran)
  scheduleNextWake();
  goToSleep(secondsToNextWake(), rtcShockArmed);
}

void loop() {
  // never reached: every path ends in deep sleep
}
