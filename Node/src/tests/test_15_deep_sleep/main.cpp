#include <Arduino.h>
// =====================================================================
//  NODE TEST 15 - deep sleep current + wake sources
//
//  Puts everything in its lowest-power state and sleeps 30 s:
//    sensor rail off (SENS_EN high-Z, R16 holds the P-FET off)
//    heater gate low (R18), LoRa in sleep, ADS1115 idle (single-shot)
//    ADXL345 low-power 12.5 Hz with the activity interrupt -> GPIO0 wake
//  Wakes on the timer or when you tap/move the board, prints the cause,
//  stays awake 5 s, then sleeps again.
//
//  Measuring: remove the JP2 cap and put a meter (uA range) across JP2 1-2.
//  Run from the supercaps / a bench supply on J1/J2 with JP1 on 1-2:
//  with USB plugged in, the SuperMini's own regulator and USB stay powered.
//  Expect roughly tens of uA; the SuperMini power LED alone draws ~1 mA
//  (remove it or its resistor for the field build).
// =====================================================================
#include <SPI.h>
#include <LoRa.h>
#include <Wire.h>
#include "adxl345.h"
#include "esp_sleep.h"

#define SLEEP_S 30
ADXL345Lite adxl;
RTC_DATA_ATTR uint32_t bootCount = 0;

void setup() {
  pinMode(10, OUTPUT); digitalWrite(10, LOW);
  pinMode(1, OUTPUT); digitalWrite(1, HIGH);
  pinMode(2, INPUT); pinMode(21, INPUT); pinMode(20, INPUT);
  Serial.begin(115200); delay(1500);
  bootCount++;
  esp_sleep_wakeup_cause_t c = esp_sleep_get_wakeup_cause();
  Serial.printf("\n=== NODE TEST 15: deep sleep === boot %lu, wake cause: %s\n", (unsigned long)bootCount,
                c == ESP_SLEEP_WAKEUP_TIMER ? "TIMER" : c == ESP_SLEEP_WAKEUP_GPIO ? "GPIO0 (ADXL345 shock)" : "power-on/reset");

  Wire.begin(8, 9);
  bool ax = adxl.begin(0x53);
  if (ax && c == ESP_SLEEP_WAKEUP_GPIO) Serial.printf("INT_SOURCE 0x%02X\n", adxl.clearInt());

  SPI.begin(4, 5, 6, 7);
  LoRa.setPins(7, -1, 3);
  if (LoRa.begin(433E6)) LoRa.sleep(); else Serial.println("LoRa not found (sleep current will be higher)");

  Serial.println("Awake 5 s (measure active current now)...");
  delay(5000);

  if (ax) {
    adxl.enableActivityInt(24);
    esp_deep_sleep_enable_gpio_wakeup(BIT(0), ESP_GPIO_WAKEUP_GPIO_HIGH);
  } else Serial.println("ADXL345 missing: timer wake only");
  pinMode(1, INPUT);                              // let R16 hold the rail off
  esp_sleep_enable_timer_wakeup((uint64_t)SLEEP_S * 1000000ULL);
  Serial.printf("Deep sleep %d s - measure sleep current now\n", SLEEP_S);
  Serial.flush();
  esp_deep_sleep_start();
}

void loop() {}
