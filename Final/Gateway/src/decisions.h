// =====================================================================
//  From data to decisions (pure maths, no hardware)
//
//  Crop Quality Index     CQI = 100 * sum(w_i * s_i) / sum(w_i)
//    s_i (0..1) compares a reading with the selected crop's ideal band:
//    1 inside the band, falling linearly to 0 at `tol` outside it.
//    Readings flagged as faulty are left out (their weight too).
//
//  Soil Structure Index   SSI = (rho_limit - rho_b) / (rho_limit - rho_ideal), clipped 0..1
//    rho limits from USDA-NRCS root-restricting bulk density by texture.
//
//  Farmer alerts
//    Irrigate now          theta below the crop's band
//    Keep machinery off    theta above the soil's trafficable limit
//    Compaction rising     rho_b near the texture limit, or up since last month
//
//  Passive thermal diffusivity (daily soil-temperature wave)
//    A 24 h sine (+ linear drift) is fitted to the 10 cm and 20 cm series.
//    Phase lag dt between the depths gives  alpha = dz^2 / (2 * w * dt^2),
//    w = 2 pi / 86400 s.
//
//  The crop bands, weights and trafficable limits below are STARTING
//  VALUES for the prototype: replace them with the agronomy team's
//  thresholds (one table, nothing else to change).
// =====================================================================
#pragma once
#include <math.h>
#include <string.h>

// ---------------- crop profiles ----------------
// weights: theta, pH, EC, temperature, soil structure (SSI)
struct CropProfile {
  const char* name;
  float thLo, thHi;      // m3/m3 volumetric water content band
  float phLo, phHi;
  float ecMax;           // uS/cm bulk EC at 25 degC (above = salt / fertiliser build-up)
  float tLo, tHi;        // degC root-zone temperature
  float w[5];
};
static const CropProfile CROPS[] = {
  {"Paddy (rice)",       0.35f, 0.55f, 5.5f, 6.5f, 2000, 20, 35, {0.25f, 0.20f, 0.15f, 0.10f, 0.30f}},
  {"Maize",              0.20f, 0.35f, 5.8f, 7.0f, 1700, 18, 32, {0.25f, 0.20f, 0.15f, 0.10f, 0.30f}},
  {"Tomato",             0.22f, 0.35f, 6.0f, 6.8f, 2500, 18, 30, {0.25f, 0.20f, 0.15f, 0.10f, 0.30f}},
  {"Chilli",             0.20f, 0.32f, 6.0f, 7.0f, 1500, 20, 30, {0.25f, 0.20f, 0.15f, 0.10f, 0.30f}},
  {"Vegetables (general)", 0.20f, 0.35f, 6.0f, 7.0f, 2000, 18, 30, {0.25f, 0.20f, 0.15f, 0.10f, 0.30f}},
};
static const int CROP_COUNT = sizeof(CROPS) / sizeof(CROPS[0]);

// tolerances: how far outside the band a sub-score reaches 0
#define TOL_THETA   0.10f
#define TOL_PH      1.0f
#define TOL_EC_FRAC 0.5f     // fraction of ecMax
#define TOL_T       8.0f

// ---------------- soil texture ----------------
struct SoilTexture {
  const char* name;
  float rhoIdeal;        // g/cm3 below this: ideal for roots
  float rhoLimit;        // g/cm3 above this: root-restricting (USDA-NRCS)
  float thTraffic;       // m3/m3 above this: too wet to drive on (compaction risk)
};
static const SoilTexture TEXTURES[] = {
  {"Sandy (clay < 20 %)",   1.60f, 1.80f, 0.15f},
  {"Silty (clay 20-35 %)",  1.40f, 1.65f, 0.28f},
  {"Clayey (clay > 35 %)",  1.10f, 1.47f, 0.36f},
};
static const int TEXTURE_COUNT = sizeof(TEXTURES) / sizeof(TEXTURES[0]);

#define COMPACT_NEAR      0.05f   // g/cm3 below the limit counts as "near"
#define COMPACT_MONTH_UP  0.05f   // g/cm3 rise since last month counts as "rising"

static inline float clip01(float x) { return x < 0 ? 0 : (x > 1 ? 1 : x); }

// 1 inside [lo, hi], linear to 0 at tol outside
static inline float bandScore(float v, float lo, float hi, float tol) {
  if (isnan(v)) return NAN;
  if (v >= lo && v <= hi) return 1.0f;
  float d = v < lo ? lo - v : v - hi;
  return clip01(1.0f - d / tol);
}

static inline float ssiScore(float rho, const SoilTexture& tx) {
  if (isnan(rho)) return NAN;
  return clip01((tx.rhoLimit - rho) / (tx.rhoLimit - tx.rhoIdeal));
}

struct CqiResult {
  float sub[5];          // theta, pH, EC, temperature, SSI (NAN = left out)
  float cqi;             // 0..100, NAN if too little valid data
};
static const char* const CQI_SUB_NAMES[5] = {"theta", "ph", "ec", "temp", "ssi"};

// any NAN input is left out; CQI needs at least half of the total weight
static CqiResult cqiCompute(const CropProfile& cp, float theta, float ph, float ec, float t, float ssi) {
  CqiResult r;
  r.sub[0] = bandScore(theta, cp.thLo, cp.thHi, TOL_THETA);
  r.sub[1] = bandScore(ph, cp.phLo, cp.phHi, TOL_PH);
  r.sub[2] = isnan(ec) ? NAN : (ec <= cp.ecMax ? 1.0f : clip01(1.0f - (ec - cp.ecMax) / (cp.ecMax * TOL_EC_FRAC)));
  r.sub[3] = bandScore(t, cp.tLo, cp.tHi, TOL_T);
  r.sub[4] = ssi;
  float sw = 0, sws = 0, wAll = 0;
  for (int i = 0; i < 5; i++) {
    wAll += cp.w[i];
    if (isnan(r.sub[i])) continue;
    sw += cp.w[i]; sws += cp.w[i] * r.sub[i];
  }
  r.cqi = (sw >= 0.5f * wAll) ? 100.0f * sws / sw : NAN;
  return r;
}

// ---------------- passive diffusivity ----------------
// least squares T(t) = a + b*t + c*cos(wt) + d*sin(wt); returns false if singular
static bool fitDaily(const float* tH, const float* T, int n, double out[4]) {
  const double w = 2 * M_PI / 24.0;                       // per hour
  double M[4][5] = {{0}};
  int used = 0;
  for (int i = 0; i < n; i++) {
    if (isnan(T[i])) continue;
    double x[4] = {1.0, tH[i], cos(w * tH[i]), sin(w * tH[i])};
    for (int r = 0; r < 4; r++) { for (int c = 0; c < 4; c++) M[r][c] += x[r] * x[c]; M[r][4] += x[r] * T[i]; }
    used++;
  }
  if (used < 8) return false;
  for (int col = 0; col < 4; col++) {                     // Gauss-Jordan with partial pivoting
    int piv = col;
    for (int r = col + 1; r < 4; r++) if (fabs(M[r][col]) > fabs(M[piv][col])) piv = r;
    if (fabs(M[piv][col]) < 1e-12) return false;
    if (piv != col) for (int c = 0; c < 5; c++) { double tmp = M[col][c]; M[col][c] = M[piv][c]; M[piv][c] = tmp; }
    for (int r = 0; r < 4; r++) if (r != col) {
      double f = M[r][col] / M[col][col];
      for (int c = col; c < 5; c++) M[r][c] -= f * M[col][c];
    }
  }
  for (int r = 0; r < 4; r++) out[r] = M[r][4] / M[r][r];
  return true;
}

struct PassiveResult {
  bool  ok;
  float amp1, amp2;      // degC daily amplitude at the two depths
  float lagH;            // h, peak delay from depth 1 to depth 2
  float alpha;           // mm2/s from the phase lag
  float alphaAmp;        // mm2/s from the amplitude ratio (for comparison)
};

// tH: sample times in hours (any origin), T1/T2: temperatures (NAN allowed), dz in m
static PassiveResult passiveAlpha(const float* tH, const float* T1, const float* T2, int n, float dz) {
  PassiveResult r; memset(&r, 0, sizeof(r)); r.ok = false;
  r.amp1 = r.amp2 = r.lagH = r.alpha = r.alphaAmp = NAN;
  double p1[4], p2[4];
  if (!fitDaily(tH, T1, n, p1) || !fitDaily(tH, T2, n, p2)) return r;
  r.amp1 = sqrt(p1[2] * p1[2] + p1[3] * p1[3]);
  r.amp2 = sqrt(p2[2] * p2[2] + p2[3] * p2[3]);
  if (r.amp1 < 0.3f || r.amp2 < 0.05f || r.amp2 >= r.amp1) return r;   // no usable daily wave
  double ph1 = atan2(p1[3], p1[2]), ph2 = atan2(p2[3], p2[2]);         // peak at t = phase / w
  double d = ph2 - ph1;
  while (d <= 0) d += 2 * M_PI;
  while (d > 2 * M_PI) d -= 2 * M_PI;
  if (d > M_PI) return r;                                  // deeper peak "earlier": not a damped wave
  const double wS = 2 * M_PI / 86400.0;
  double dt = d / wS;                                      // s
  r.lagH = dt / 3600.0;
  r.alpha = dz * dz / (2 * wS * dt * dt) * 1e6;
  double lr = log((double)r.amp1 / r.amp2);
  r.alphaAmp = wS * dz * dz / (2 * lr * lr) * 1e6;
  r.ok = true;
  return r;
}
