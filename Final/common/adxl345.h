// Minimal ADXL345 driver (I2C, SDO = GND -> 0x53). Shared by node and gateway.
#pragma once
#include <Wire.h>

class ADXL345Lite {
 public:
  bool begin(uint8_t addr = 0x53, TwoWire& w = Wire) {
    _a = addr; _w = &w;
    if (read8(0x00) != 0xE5) return false;     // DEVID
    write8(0x2D, 0x00);                         // standby
    write8(0x31, 0x09);                         // FULL_RES, +/-4 g, INT active HIGH
    write8(0x2C, 0x0A);                         // 100 Hz
    write8(0x2E, 0x00);                         // no interrupts yet
    write8(0x2D, 0x08);                         // measure
    delay(20);
    return true;
  }
  // average n samples, result in g
  bool readG(float g[3], int n = 16) {
    write8(0x2C, 0x0A);                         // 100 Hz while reading
    delay(15);
    long s[3] = {0, 0, 0};
    for (int i = 0; i < n; i++) {
      int16_t v[3];
      if (!readRaw(v)) return false;
      for (int k = 0; k < 3; k++) s[k] += v[k];
      delay(11);
    }
    for (int k = 0; k < 3; k++) g[k] = (s[k] / (float)n) * 0.0039f;
    return true;
  }
  bool readRaw(int16_t v[3]) {
    _w->beginTransmission(_a); _w->write(0x32);
    if (_w->endTransmission(false) != 0) return false;
    if (_w->requestFrom((int)_a, 6) != 6) return false;
    for (int k = 0; k < 3; k++) { uint8_t lo = _w->read(); uint8_t hi = _w->read(); v[k] = (int16_t)((hi << 8) | lo); }
    return true;
  }
  // Activity (shock / movement) interrupt on INT1, AC-coupled, all axes.
  // thresh: 62.5 mg per LSB. Leaves the chip in low-power 12.5 Hz for sleep.
  void enableActivityInt(uint8_t thresh) {
    write8(0x2E, 0x00);
    write8(0x24, thresh);                       // THRESH_ACT
    write8(0x27, 0xF0);                         // ACT ac-coupled, X Y Z
    write8(0x2F, 0x00);                         // all interrupts -> INT1
    write8(0x2C, 0x17);                         // low power, 12.5 Hz
    clearInt();
    write8(0x2E, 0x10);                         // enable Activity
  }
  void disableInts() { write8(0x2E, 0x00); clearInt(); }
  uint8_t clearInt() { return read8(0x30); }    // reading INT_SOURCE clears it

  // angle in degrees between two gravity vectors
  static float angleBetween(const float a[3], const float b[3]) {
    float dot = a[0]*b[0] + a[1]*b[1] + a[2]*b[2];
    float na = sqrtf(a[0]*a[0] + a[1]*a[1] + a[2]*a[2]);
    float nb = sqrtf(b[0]*b[0] + b[1]*b[1] + b[2]*b[2]);
    if (na < 0.1f || nb < 0.1f) return NAN;
    float c = dot / (na * nb);
    if (c > 1) c = 1; if (c < -1) c = -1;
    return acosf(c) * 57.29578f;
  }

  uint8_t read8(uint8_t r) {
    _w->beginTransmission(_a); _w->write(r);
    if (_w->endTransmission(false) != 0) return 0;
    if (_w->requestFrom((int)_a, 1) != 1) return 0;
    return _w->read();
  }
  void write8(uint8_t r, uint8_t v) { _w->beginTransmission(_a); _w->write(r); _w->write(v); _w->endTransmission(); }

 private:
  uint8_t _a = 0x53;
  TwoWire* _w = &Wire;
};
