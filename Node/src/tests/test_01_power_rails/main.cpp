#include <Arduino.h>
// =====================================================================
//  NODE TEST 01 - power rails, sensor switch and supply sense
//
//  Checks:  PWR_IN through VSENSE (R1/R2 1M:1M -> ADS1115 #1 A2)
//           3V3 rail (measured through the EC_A pin, see note)
//           SENS_EN -> AO3401A -> 3V3_SW toggles every 5 s
//           SHUNT (R19 0.1R, ADS #1 A3) reads ~0 with the heater off
//
//  Before power-up: JP1 cap on 2-3 (USB) for the bench, JP2 cap ON.
//  Measure 3V3_SW with a meter on J3 pin 1: it must follow "SENS ON/OFF".
//
//  Serial commands:
//    vin <volts>   meter reading of PWR_IN (C1 / JP1 pin 2) -> saves vs_scale
//    on / off      hold the sensor rail on / off (stops the auto toggle)
//    auto          go back to toggling
//  PlatformIO: pio run -e t01_power_rails -t upload
// =====================================================================
#include <Wire.h>
#include <Adafruit_ADS1X15.h>
#include <Preferences.h>

#define PIN_SENS_EN  1
#define PIN_EC_A     2
#define PIN_EC_B     21
#define PIN_HEAT_PWM 10
#define PIN_SDA      8
#define PIN_SCL      9

Adafruit_ADS1115 ads1, ads2;
bool ok1, ok2;
float vsScale = 2.0f;
bool autoToggle = true, sensOn = false;
uint32_t lastToggle = 0;

float rd(Adafruit_ADS1115& a, int ch, adsGain_t g) {
  a.setGain(g); long s = 0;
  for (int i = 0; i < 8; i++) s += a.readADC_SingleEnded(ch);
  return a.computeVolts(s / 8);
}

void setSens(bool on) { sensOn = on; digitalWrite(PIN_SENS_EN, on ? LOW : HIGH); }

void setup() {
  pinMode(PIN_HEAT_PWM, OUTPUT); digitalWrite(PIN_HEAT_PWM, LOW);
  pinMode(PIN_SENS_EN, OUTPUT); setSens(false);
  pinMode(PIN_EC_A, INPUT); pinMode(PIN_EC_B, INPUT);
  Serial.begin(115200); delay(1500);
  Serial.println("\n=== NODE TEST 01: power rails ===");
  Wire.begin(PIN_SDA, PIN_SCL);
  ok1 = ads1.begin(0x48); ok2 = ads2.begin(0x49);
  Serial.printf("ADS1115 #1 (0x48): %s   #2 (0x49): %s\n", ok1 ? "OK" : "MISSING", ok2 ? "OK" : "MISSING");
  Preferences p; p.begin("smscal", true); vsScale = p.getFloat("vs_scale", 2.0f); p.end();
  Serial.printf("vs_scale = %.4f\n", vsScale);
}

void loop() {
  if (Serial.available()) {
    String c = Serial.readStringUntil('\n'); c.trim();
    if (c.startsWith("vin ") && ok1) {
      float meter = c.substring(4).toFloat();
      float vs = rd(ads1, 2, GAIN_ONE);
      if (meter > 2 && vs > 0.5) {
        vsScale = meter / vs;
        Preferences p; p.begin("smscal", false); p.putFloat("vs_scale", vsScale); p.end();
        Serial.printf("Saved vs_scale = %.4f (VSENSE %.4f V)\n", vsScale, vs);
      }
    } else if (c == "on") { autoToggle = false; setSens(true); }
    else if (c == "off") { autoToggle = false; setSens(false); }
    else if (c == "auto") autoToggle = true;
  }
  if (autoToggle && millis() - lastToggle > 5000) { lastToggle = millis(); setSens(!sensOn); }

  float vsense = ok1 ? rd(ads1, 2, GAIN_ONE) : NAN;
  float vsh = ok1 ? rd(ads1, 3, GAIN_SIXTEEN) : NAN;
  // 3V3 check: EC_A high, EC_B floating -> ring A = 3V3 (read on ADS #2 A2)
  float v33 = NAN;
  if (ok2) {
    pinMode(PIN_EC_A, OUTPUT); digitalWrite(PIN_EC_A, HIGH); delay(2);
    v33 = rd(ads2, 2, GAIN_ONE);
    pinMode(PIN_EC_A, INPUT);
  }
  Serial.printf("SENS %-3s | PWR_IN %.3f V (VSENSE %.4f) | 3V3 %.3f V | shunt %.2f mV (%.0f mA)\n",
                sensOn ? "ON" : "OFF", vsense * vsScale, vsense, v33, vsh * 1000, vsh / 0.1f * 1000);
  delay(1000);
}
