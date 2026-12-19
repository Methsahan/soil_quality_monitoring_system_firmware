// =====================================================================
//  Calibration values kept in NVS (namespace "smscal").
//  The test sketches in Node/tests write these keys, node_main reads them.
//  Flashing a new sketch keeps NVS (unless "Erase All Flash" is enabled).
// =====================================================================
#pragma once
#include <Preferences.h>

struct NodeCal {
  char     nodeId[8];
  float    vsScale;      // PWR_IN = VSENSE * vsScale     (key vs_scale)
  float    phV7;         // Po volts at pH 7              (ph_v7)
  float    phSlope;      // Po volts per pH unit (+ = V falls as pH rises) (ph_slope)
  float    m1Dry, m1Wet; // moisture sensor volts in air / in water (m1_dry, m1_wet)
  float    m2Dry, m2Wet; // (m2_dry, m2_wet)
  float    thA, thB;     // theta = thA * (M2 index / 100) + thB   (th_a, th_b)
  float    ecK;          // EC cell constant, 1/cm      (ec_k)
  float    ntcBeta;      // (ntc_beta)
  float    ntcR0;        // ohm at 25 degC              (ntc_r0)
  float    hpR;          // needle spacing r, m         (hp_r)
  float    hpLen;        // heated needle length, m     (hp_len)
  float    hpCs;         // soil solids heat capacity, MJ/m3K per g/cm3 (hp_cs)
  float    leakTh;       // leak comb volts above this = water (leak_th)
  float    tiltRef[3];   // gravity vector at install   (tilt_x/y/z)
  bool     tiltRefValid;
  uint8_t  ds10[8];      // DS18B20 ROM at 10 cm        (ds_10)
  uint8_t  ds20[8];      // DS18B20 ROM at 20 cm        (ds_20)
  bool     dsAssigned;
};

static void calDefaults(NodeCal& c) {
  memset(&c, 0, sizeof(c));
  strlcpy(c.nodeId, DEFAULT_NODE_ID, sizeof(c.nodeId));
  c.vsScale = VSENSE_DIVIDER;
  c.phV7 = 2.50f;  c.phSlope = 0.177f;          // PH-4502C typical
  c.m1Dry = 2.30f; c.m1Wet = 1.00f;             // capacitive v2.0 at 3.3 V, typical
  c.m2Dry = 2.30f; c.m2Wet = 1.00f;
  c.thA = 0.50f;   c.thB = 0.0f;                // placeholder until the bucket calibration
  c.ecK = 1.0f;
  c.ntcBeta = 3950.0f; c.ntcR0 = 10000.0f;
  c.hpR = 0.006f;  c.hpLen = 0.035f; c.hpCs = 0.80f;
  c.leakTh = LEAK_THRESH_V;
}

static void calLoad(NodeCal& c) {
  calDefaults(c);
  Preferences p;
  if (!p.begin("smscal", true)) return;          // namespace not created yet -> defaults
  if (p.isKey("node_id")) p.getString("node_id", c.nodeId, sizeof(c.nodeId));
  c.vsScale = p.getFloat("vs_scale", c.vsScale);
  c.phV7    = p.getFloat("ph_v7", c.phV7);
  c.phSlope = p.getFloat("ph_slope", c.phSlope);
  c.m1Dry   = p.getFloat("m1_dry", c.m1Dry);
  c.m1Wet   = p.getFloat("m1_wet", c.m1Wet);
  c.m2Dry   = p.getFloat("m2_dry", c.m2Dry);
  c.m2Wet   = p.getFloat("m2_wet", c.m2Wet);
  c.thA     = p.getFloat("th_a", c.thA);
  c.thB     = p.getFloat("th_b", c.thB);
  c.ecK     = p.getFloat("ec_k", c.ecK);
  c.ntcBeta = p.getFloat("ntc_beta", c.ntcBeta);
  c.ntcR0   = p.getFloat("ntc_r0", c.ntcR0);
  c.hpR     = p.getFloat("hp_r", c.hpR);
  c.hpLen   = p.getFloat("hp_len", c.hpLen);
  c.hpCs    = p.getFloat("hp_cs", c.hpCs);
  c.leakTh  = p.getFloat("leak_th", c.leakTh);
  if (p.isKey("tilt_x")) {
    c.tiltRef[0] = p.getFloat("tilt_x", 0);
    c.tiltRef[1] = p.getFloat("tilt_y", 0);
    c.tiltRef[2] = p.getFloat("tilt_z", 0);
    c.tiltRefValid = true;
  }
  if (p.getBytesLength("ds_10") == 8 && p.getBytesLength("ds_20") == 8) {
    p.getBytes("ds_10", c.ds10, 8);
    p.getBytes("ds_20", c.ds20, 8);
    c.dsAssigned = true;
  }
  p.end();
}

static void calPutFloat(const char* key, float v) {
  Preferences p; p.begin("smscal", false); p.putFloat(key, v); p.end();
}
static void calPutString(const char* key, const char* v) {
  Preferences p; p.begin("smscal", false); p.putString(key, v); p.end();
}

static void calPrint(const NodeCal& c) {
  Serial.printf("node_id=%s vs_scale=%.4f\n", c.nodeId, c.vsScale);
  Serial.printf("pH: v7=%.4f slope=%.4f V/pH\n", c.phV7, c.phSlope);
  Serial.printf("M1 dry=%.3f wet=%.3f | M2 dry=%.3f wet=%.3f | theta=%.3f*idx+%.3f\n",
                c.m1Dry, c.m1Wet, c.m2Dry, c.m2Wet, c.thA, c.thB);
  Serial.printf("EC K=%.4f /cm | NTC beta=%.0f R0=%.0f\n", c.ecK, c.ntcBeta, c.ntcR0);
  Serial.printf("HP r=%.5f m len=%.4f m cs=%.3f | leak above %.3f V\n", c.hpR, c.hpLen, c.hpCs, c.leakTh);
  Serial.printf("tilt ref %s (%.3f %.3f %.3f) | DS18B20 order %s\n",
                c.tiltRefValid ? "set" : "NOT SET", c.tiltRef[0], c.tiltRef[1], c.tiltRef[2],
                c.dsAssigned ? "assigned" : "NOT assigned (bus order used)");
}
