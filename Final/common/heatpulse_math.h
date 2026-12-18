// =====================================================================
//  Dual-probe heat-pulse analysis (pure maths, no hardware).
//
//  Input: needle-NTC temperatures sampled at HP_RATE_HZ, starting
//  HP_BASELINE_S before the heater switches on (t = 0).
//
//  Outputs
//   dTm   max temperature rise above the (drift-corrected) baseline, K
//   tm    time of the max rise, s from heater on
//   Cs    heat capacity, simple formula from the project plan:
//            C = q' * t0 / (e * pi * r^2 * dTm)
//   Cf    heat capacity, finite-pulse model (Kluitenberg et al. 1993):
//            alpha = r^2/4 * (1/(tm-t0) - 1/tm) / ln(tm/(tm-t0))
//            C = q' / (4 pi alpha dTm) * [E1(r^2/(4 alpha tm)) - E1(r^2/(4 alpha (tm-t0)))]
//   rho   bulk density  rho_b = (C - 4.18 * theta) / cs      (g/cm3)
//
//  Agar calibration (C known = 4.18 MJ/m3K): C ~ 1/r^2 in both models,
//  so r_true = r_used * sqrt(C_measured / 4.18).
// =====================================================================
#pragma once
#include <math.h>

// Exponential integral E1(x), x > 0
static double expintE1(double x) {
  if (x <= 0) return NAN;
  if (x <= 1.0) {
    const double gamma = 0.5772156649015329;
    double sum = 0, term = 1;
    for (int k = 1; k < 40; k++) {
      term *= -x / k;                      // (-x)^k / k!
      sum += -term / k;                    // (-1)^(k+1) x^k / (k k!)
    }
    return -gamma - log(x) + sum;
  }
  // Abramowitz & Stegun 5.1.56, relative error < 5e-5
  double num = x * x + 2.334733 * x + 0.250621;
  double den = x * x + 3.330657 * x + 1.681534;
  return exp(-x) / x * (num / den);
}

struct HPAnalysis {
  bool  ok;
  float dTm, tm;         // K, s
  float Cs, Cf;          // MJ/m3K (simple, finite pulse)
  float alpha;           // mm2/s (finite pulse model)
  float C;               // value used for density (Cf if valid, else Cs)
  float rho;             // g/cm3
};

// T: samples, n: count, nBase: number of baseline samples, rate: Hz
// q: heater power per metre (W/m), t0: heating time (s), r: spacing (m)
static HPAnalysis hpAnalyse(const float* T, int n, int nBase, float rate,
                            float q, float t0, float r, float theta, float cs) {
  HPAnalysis a; memset(&a, 0, sizeof(a)); a.ok = false;
  a.alpha = a.Cs = a.Cf = a.C = a.rho = a.dTm = a.tm = NAN;
  if (n <= nBase + 10 || nBase < 5) return a;

  // 1) linear baseline fit (removes slow soil-temperature drift)
  double st = 0, sT = 0, stt = 0, stT = 0;
  for (int i = 0; i < nBase; i++) {
    double t = (i - nBase) / rate;
    st += t; sT += T[i]; stt += t * t; stT += t * T[i];
  }
  double den = nBase * stt - st * st;
  double b = (fabs(den) > 1e-9) ? (nBase * stT - st * sT) / den : 0;
  double a0 = (sT - b * st) / nBase;

  // 2) rise above baseline, 5-point moving average, find the peak
  int startI = nBase + (int)(t0 * rate * 0.5f);
  float best = -1e9; int bi = -1;
  for (int i = startI; i < n - 2; i++) {
    double s = 0;
    for (int k = -2; k <= 2; k++) {
      double t = (i + k - nBase) / rate;
      s += T[i + k] - (a0 + b * t);
    }
    float d = s / 5.0;
    if (d > best) { best = d; bi = i; }
  }
  if (bi < 0 || best < 0.05f) return a;    // no usable rise (heater or NTC problem)

  // parabolic refinement of the peak time
  float tm = (bi - nBase) / rate;
  if (bi > startI && bi < n - 3) {
    auto dAt = [&](int i) { double t = (i - nBase) / rate; return T[i] - (a0 + b * t); };
    double y1 = dAt(bi - 1), y2 = dAt(bi), y3 = dAt(bi + 1);
    double d2 = y1 - 2 * y2 + y3;
    if (fabs(d2) > 1e-9) tm += (0.5 * (y1 - y3) / d2) / rate;
  }
  a.dTm = best;
  a.tm = tm;

  // 3) simple formula (project plan)
  a.Cs = q * t0 / (M_E * M_PI * r * r * a.dTm) / 1e6;

  // 4) finite-pulse model
  if (tm > t0 + 0.5f) {
    double f = (1.0 / (tm - t0) - 1.0 / tm) / log(tm / (tm - t0));
    double alpha = r * r / 4.0 * f;
    double x1 = 1.0 / (f * tm), x2 = 1.0 / (f * (tm - t0));
    double C = q / (4 * M_PI * alpha * a.dTm) * (expintE1(x1) - expintE1(x2));
    a.alpha = alpha * 1e6;
    a.Cf = C / 1e6;
  }
  a.C = isnan(a.Cf) ? a.Cs : a.Cf;
  if (!isnan(theta) && cs > 0) a.rho = (a.C - 4.18f * theta) / cs;
  a.ok = true;
  return a;
}
