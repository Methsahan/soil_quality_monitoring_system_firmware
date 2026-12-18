#pragma once
// =====================================================================
//  Shared OLED status screen for the gateway test sketches.
//  J4 OLED on I2C (SDA GPIO8, SCL GPIO9), address 0x3C or 0x3D.
//  Layout: inverted title bar + 5 text rows of 21 characters.
//
//    oledBegin("T01 5V + leak");      // call once in setup()
//    oledSet(row, fmt, ...);          // fill row 0..4 (no redraw)
//    oledShow();                      // redraw
//    oledLog(fmt, ...);               // next free row (scrolls when full) + redraw
//
//  If no OLED answers, every call is skipped and the test runs on Serial only.
//  OLED_SH1106 1 = 1.3" SH1106, 0 = 0.96" SSD1306 (same setting as test_03).
// =====================================================================
#include <Arduino.h>
#include <Wire.h>
#include <U8g2lib.h>
#include <stdarg.h>

#ifndef OLED_SH1106
#define OLED_SH1106 1
#endif

#if OLED_SH1106
static U8G2_SH1106_128X64_NONAME_F_HW_I2C oled(U8G2_R0, U8X8_PIN_NONE);
#else
static U8G2_SSD1306_128X64_NONAME_F_HW_I2C oled(U8G2_R0, U8X8_PIN_NONE);
#endif

#define OLED_ROWS 5
#define OLED_COLS 21
static bool oledOk = false;
static char oledTitleText[OLED_COLS + 1] = "";
static char oledRows[OLED_ROWS][OLED_COLS + 1];

static void oledShow() {
  if (!oledOk) return;
  oled.clearBuffer();
  oled.setFont(u8g2_font_6x10_tf);
  oled.drawBox(0, 0, 128, 11);
  oled.setDrawColor(0); oled.drawStr(1, 9, oledTitleText); oled.setDrawColor(1);
  for (int i = 0; i < OLED_ROWS; i++) oled.drawStr(0, 22 + i * 10, oledRows[i]);
  oled.sendBuffer();
}

static void oledClear() { memset(oledRows, 0, sizeof(oledRows)); }

static void oledSet(int row, const char* fmt, ...) {
  if (row < 0 || row >= OLED_ROWS) return;
  va_list ap; va_start(ap, fmt);
  vsnprintf(oledRows[row], sizeof(oledRows[row]), fmt, ap);
  va_end(ap);
}

static void oledLog(const char* fmt, ...) {
  int row = 0;
  while (row < OLED_ROWS && oledRows[row][0]) row++;
  if (row == OLED_ROWS) {                                   // full: scroll up one row
    memmove(oledRows[0], oledRows[1], sizeof(oledRows[0]) * (OLED_ROWS - 1));
    row = OLED_ROWS - 1;
  }
  va_list ap; va_start(ap, fmt);
  vsnprintf(oledRows[row], sizeof(oledRows[row]), fmt, ap);
  va_end(ap);
  oledShow();
}

static bool oledBegin(const char* title) {
  Wire.begin(8, 9);
  uint8_t addr = 0;
  for (uint8_t a : {0x3C, 0x3D}) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) { addr = a; break; }
  }
  if (!addr) { Serial.println("OLED not found at 0x3C/0x3D - results on Serial only"); return false; }
  oled.setI2CAddress(addr << 1);
  oled.begin();
  oledOk = true;
  snprintf(oledTitleText, sizeof(oledTitleText), "%s", title);
  oledClear();
  oledShow();
  return true;
}
