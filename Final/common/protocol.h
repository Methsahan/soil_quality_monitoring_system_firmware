// =====================================================================
//  SMS LoRa protocol  (shared by Node and Central_device)
//
//  Data packet (node -> gateway), plain text, LoRa CRC on:
//    D|<node>|<seq>|<reason>|<flags hex>|f0,f1,f2,...,f19
//    reason: B = boot, T = timer, S = shock wake, H = heat-pulse result,
//            L = live mode (node awake, one packet every few seconds)
//            A = hazard change (a FL_HAZARD_MASK flag was raised or cleared),
//                sent at once. From deep sleep only supply, tilt, align and
//                head climate are filled in; other fields are empty.
//    empty field = not measured / sensor fault (left out of the indices)
//
//  Radio: 433 MHz, SF9, BW 125 kHz, CR 4/5, sync 0x12, CRC on (both sides).
//
//  ACK (gateway -> node):
//    A|<node>|<seq>|<unix time UTC>|<cmd>
//    cmd: "-" none, or "<id>:<command>" (id 1..65535). The node runs each
//    id once (a repeated ACK does not run it again) and reports the id and
//    its reply in the next raw packet. Commands:
//      HP                heat pulse (now in live mode, else at next wake)
//      I<min>            reading interval 1..240 min
//      L<min>            live mode for <min> (0 = stop)
//      Z                 save the install alignment baseline now (also automatic 10 min after power-on)
//      R                 reboot          K   send calibration packet now
//      ID <name>         new node id (1-7 letters/digits)
//      CAP <key>         capture moisture output: m1_dry m1_wet m2_dry m2_wet
//      PH <buffer>       capture pH buffer point 4.01 / 7.00 / 10.01, PHCLR clears
//      EC <uS25> <degC>  cell constant from a standard solution
//      VIN <volts>       supply divider from a multimeter reading
//      DS10 <i> / DS20 <i>  DS18B20 bus index i is the 10 / 20 cm probe
//      THP <theta>       bucket-test point (theta vs M2 index), THCLR clears
//      AGAR              heat pulse in agar -> needle spacing r
//      SET <key> <val>   any value of SMS_CAL_NAMES[0 .. CA_EDITABLE-1]
//
//  Raw packet (node -> gateway, right after each data packet, no ACK):
//    R|<node>|<seq>|<last cmd id>|<reply text>|r0,r1,...   (SmsRaw order)
//  Calibration packet (node -> gateway, on boot, after a change and
//  every few packets, no ACK):
//    K|<node>|<seq>|c0,c1,...                               (SmsCal order)
// =====================================================================
#pragma once
#include <math.h>

#define SMS_PROTO_VERSION 3
#define SMS_RESULT_MAX    48       // max length of the command reply text

enum SmsField {
  F_VIN = 0,   // V      supply (PWR_IN)
  F_T10,       // degC   DS18B20 10 cm
  F_T20,       // degC   DS18B20 20 cm
  F_TNTC,      // degC   needle NTC (~30 cm)
  F_M1,        // %      moisture index 10 cm (0 = air, 100 = water)
  F_M2,        // %      moisture index 25 cm
  F_THETA,     // m3/m3  volumetric water content at the density probe (from M2)
  F_PH,        // pH
  F_EC,        // uS/cm  bulk EC at 25 degC
  F_RH_IN,     // %      humidity inside the head
  F_T_IN,      // degC   temperature inside the head
  F_P_HPA,     // hPa    air pressure
  F_TILT,      // deg    tilt from vertical, acos(|z| / |g|)
  F_HP_DT,     // K      heat pulse max temperature rise
  F_HP_TM,     // s      time of max rise (from pulse start)
  F_HP_C,      // MJ/m3K volumetric heat capacity
  F_HP_ALPHA,  // mm2/s  thermal diffusivity
  F_HP_RHO,    // g/cm3  bulk density
  F_HP_Q,      // W/m    heater power per metre
  F_HEATER_R,  // ohm    heater resistance check
  F_ALIGN,     // deg    alignment change since installation (baseline 10 min after install)
  F_COUNT
};

static const char* const SMS_FIELD_NAMES[F_COUNT] = {
  "vin", "t10", "t20", "tntc", "m1", "m2", "theta", "ph", "ec",
  "rh_in", "t_in", "p_hpa", "tilt", "hp_dT", "hp_tm", "hp_C",
  "hp_alpha", "hp_rho", "hp_q", "heater_r", "align"
};
static const uint8_t SMS_FIELD_DEC[F_COUNT] = {
  3, 2, 2, 2, 1, 1, 3, 2, 0, 1, 1, 1, 1, 3, 1, 3, 3, 3, 1, 2, 1
};

// Flag bits (hex in the packet)
#define FL_LEAK        (1UL << 0)   // water inside the head        CRITICAL
#define FL_FALLEN      (1UL << 1)   // tilt > 45 deg                CRITICAL
#define FL_TILT        (1UL << 2)   // tilt > 10 deg                warning
#define FL_SHOCK       (1UL << 3)   // hit / moved (ADXL345 wake)   warning
#define FL_HUMID       (1UL << 4)   // RH inside head high          warning
#define FL_LOWPWR      (1UL << 5)   // survival energy mode: heat pulse / pH skipped, fewer packets
#define FL_HEATER      (1UL << 6)   // heater open / short          density paused
#define FL_NTC         (1UL << 7)   // needle NTC open / short
#define FL_DS1         (1UL << 8)   // DS18B20 10 cm missing
#define FL_DS2         (1UL << 9)   // DS18B20 20 cm missing
#define FL_M1          (1UL << 10)  // moisture 1 out of range
#define FL_M2          (1UL << 11)  // moisture 2 out of range
#define FL_PH          (1UL << 12)  // pH board not responding
#define FL_EC          (1UL << 13)  // EC reading invalid
#define FL_ADS1        (1UL << 14)  // ADS1115 0x48 missing
#define FL_ADS2        (1UL << 15)  // ADS1115 0x49 missing
#define FL_ADXL        (1UL << 16)  // ADXL345 missing
#define FL_ENV         (1UL << 17)  // AHT20 / BMP280 missing
#define FL_HP_DONE     (1UL << 18)  // this packet carries heat-pulse results
#define FL_NOTIME      (1UL << 19)  // node has no time sync yet
#define FL_ALIGN       (1UL << 20)  // alignment changed > 5 deg since install   warning
#define FL_MOVED       (1UL << 21)  // alignment changed > 15 deg since install  CRITICAL
#define FL_HEATER_W    (1UL << 22)  // heater resistance outside 7.5-8.0 ohm     warning
#define SMS_FLAG_COUNT 23
static const char* const SMS_FLAG_NAMES[SMS_FLAG_COUNT] = {
  "LEAK", "FALLEN", "TILT", "SHOCK", "HUMID", "LOWPWR", "HEATER", "NTC", "T10", "T20",
  "M1", "M2", "PH", "EC", "ADS1", "ADS2", "ADXL", "ENV", "HP", "NOTIME", "ALIGN", "MOVED", "HEATER_R"
};

// ---------------- energy modes (supply = supercapacitor stack) ----------------
// FULL > 3.9 V: everything, live mode / Wi-Fi allowed
// NORMAL 3.5-3.9 V: all readings and the daily heat pulse, no live mode
// SURVIVAL 3.2-3.5 V: no heat pulse, no pH, packets every 4th interval
// OFF < 3.2 V: no sensors, no radio, sleep until the supply recovers
enum SmsEnergy { EM_OFF = 0, EM_SURVIVAL, EM_NORMAL, EM_FULL };
#define EM_FULL_V      3.90f
#define EM_NORMAL_V    3.50f
#define EM_SURVIVAL_V  3.20f
static const char* const SMS_EM_NAMES[4] = {"OFF", "SURVIVAL", "NORMAL", "FULL"};
static inline SmsEnergy smsEnergyMode(float vin) {
  if (isnan(vin)) return EM_FULL;                    // not measured (USB bench): assume full
  if (vin >= EM_FULL_V) return EM_FULL;
  if (vin >= EM_NORMAL_V) return EM_NORMAL;
  if (vin >= EM_SURVIVAL_V) return EM_SURVIVAL;
  return EM_OFF;
}

// ---------------- raw signals (R packet) ----------------
enum SmsRaw {
  RW_VSENSE = 0, // V      supply divider at the ADC
  RW_VDD,        // V      3V3 rail
  RW_M1V,        // V      moisture sensor 1 output
  RW_M2V,        // V      moisture sensor 2 output
  RW_PO,         // V      pH board output Po
  RW_EC_RS,      // ohm    resistance between the EC rings (-1 = open)
  RW_NTC_V,      // V      needle NTC divider
  RW_NTC_R,      // ohm    needle NTC resistance
  RW_LEAK_V,     // V      leak comb
  RW_GX, RW_GY, RW_GZ,   // g  gravity vector
  RW_DS_N,       //        DS18B20 found on the bus
  RW_DS0, RW_DS1,        // degC  DS18B20 by bus index
  RW_DS_I10,     //        bus index of the 10 cm probe (-1 = not assigned)
  RW_DS_I20,     //        bus index of the 20 cm probe
  RW_LIVE_S,     // s      live mode time left (0 = normal sleep cycle)
  RW_INTERVAL,   // min    reading interval
  RW_EMODE,      //        energy mode (SmsEnergy)
  RW_COUNT
};
static const char* const SMS_RAW_NAMES[RW_COUNT] = {
  "vsense", "vdd", "m1_v", "m2_v", "ph_po", "ec_rs", "ntc_v", "ntc_r", "leak_v",
  "gx", "gy", "gz", "ds_n", "ds0", "ds1", "ds_i10", "ds_i20", "live_s", "interval", "emode"
};
static const uint8_t SMS_RAW_DEC[RW_COUNT] = {
  4, 3, 4, 4, 4, 1, 4, 0, 3, 3, 3, 3, 0, 2, 2, 0, 0, 0, 0, 0
};

// ---------------- calibration values (K packet) ----------------
// The first CA_EDITABLE names are also the NVS keys (namespace "smscal").
enum SmsCal {
  CA_VS_SCALE = 0, CA_PH_V7, CA_PH_SLOPE, CA_M1_DRY, CA_M1_WET, CA_M2_DRY, CA_M2_WET,
  CA_TH_A, CA_TH_B, CA_EC_K, CA_NTC_BETA, CA_NTC_R0, CA_HP_R, CA_HP_LEN, CA_HP_CS,
  CA_LEAK_TH,    // V      leak comb: LEAK_SNS above this = water in the head
  CA_TILT_REF,   // 1 = install alignment baseline saved
  CA_DS_SET,     // 1 = both DS18B20 assigned
  CA_PH4, CA_PH7, CA_PH10,   // Po captured in the buffers (this session)
  CA_TH_N,       // bucket-test points captured
  CA_COUNT
};
#define CA_EDITABLE CA_TILT_REF
static const char* const SMS_CAL_NAMES[CA_COUNT] = {
  "vs_scale", "ph_v7", "ph_slope", "m1_dry", "m1_wet", "m2_dry", "m2_wet",
  "th_a", "th_b", "ec_k", "ntc_beta", "ntc_r0", "hp_r", "hp_len", "hp_cs", "leak_th",
  "tilt_ref", "ds_set", "ph4", "ph7", "ph10", "th_n"
};
static const uint8_t SMS_CAL_DEC[CA_COUNT] = {
  4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 0, 0, 5, 4, 3, 3, 0, 0, 4, 4, 4, 0
};

#define FL_CRITICAL_MASK (FL_LEAK | FL_FALLEN | FL_MOVED)
#define FL_WARNING_MASK  (FL_TILT | FL_SHOCK | FL_HUMID | FL_LOWPWR | FL_HEATER | FL_NTC | \
                          FL_DS1 | FL_DS2 | FL_M1 | FL_M2 | FL_PH | FL_EC | FL_ADS1 | FL_ADS2 | \
                          FL_ADXL | FL_ENV | FL_ALIGN | FL_HEATER_W)
// hazards: a change in any of these is sent at once (reason 'A'), not at the next reading
#define FL_HAZARD_MASK   (FL_LEAK | FL_FALLEN | FL_MOVED | FL_TILT | FL_ALIGN | FL_HUMID)
