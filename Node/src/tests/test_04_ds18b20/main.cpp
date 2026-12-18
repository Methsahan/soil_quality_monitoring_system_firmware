#include <Arduino.h>
// =====================================================================
//  NODE TEST 04 - DS18B20 soil temperature x2 (J3 10 cm, J4 20 cm)
//
//  Both sensors share ONEWIRE (GPIO20, 4.7k pull-up R22 to 3V3_SW).
//  The sensors are powered from 3V3_SW, so SENS_EN is held LOW here.
//
//  Tell the firmware which probe is which (saved in NVS "smscal"):
//    1. hold one probe in your hand, watch which index warms up
//    2. type  10 <index>   or   20 <index>
//  node_main then uses these ROM IDs; without them it uses bus order.
//  85.00 C right after power-up or -127 C = wiring / pull-up problem.
// =====================================================================
#include <OneWire.h>
#include <DallasTemperature.h>
#include <Preferences.h>

#define PIN_SENS_EN 1
#define PIN_ONEWIRE 20

OneWire ow(PIN_ONEWIRE);
DallasTemperature ds(&ow);
uint8_t rom10[8], rom20[8];
bool has10 = false, has20 = false;

void printRom(const uint8_t* a) { for (int k = 0; k < 8; k++) Serial.printf("%02X", a[k]); }

void loadRoms() {
  Preferences p; p.begin("smscal", true);
  has10 = p.getBytes("ds_10", rom10, 8) == 8;
  has20 = p.getBytes("ds_20", rom20, 8) == 8;
  p.end();
}

void setup() {
  pinMode(10, OUTPUT); digitalWrite(10, LOW);
  pinMode(PIN_SENS_EN, OUTPUT); digitalWrite(PIN_SENS_EN, LOW);   // 3V3_SW on
  Serial.begin(115200); delay(1500);
  Serial.println("\n=== NODE TEST 04: DS18B20 ===");
  ds.begin();
  ds.setResolution(12);
  loadRoms();
  Serial.printf("Found %d sensor(s). Parasite power: %s\n", ds.getDeviceCount(), ds.isParasitePowerMode() ? "yes (check VDD wire!)" : "no");
}

void loop() {
  if (Serial.available()) {
    String c = Serial.readStringUntil('\n'); c.trim();
    int sp = c.indexOf(' ');
    if (sp > 0) {
      int depth = c.substring(0, sp).toInt(), idx = c.substring(sp + 1).toInt();
      DeviceAddress a;
      if ((depth == 10 || depth == 20) && ds.getAddress(a, idx)) {
        Preferences p; p.begin("smscal", false);
        p.putBytes(depth == 10 ? "ds_10" : "ds_20", a, 8); p.end();
        loadRoms();
        Serial.printf("Saved index %d as the %d cm probe\n", idx, depth);
      } else Serial.println("Use: 10 <index>  or  20 <index>");
    }
  }
  ds.begin();
  ds.requestTemperatures();
  int n = ds.getDeviceCount();
  if (n == 0) Serial.println("No DS18B20 found: check J3/J4 wiring (VDD red, DATA yellow, GND black)");
  for (int i = 0; i < n; i++) {
    DeviceAddress a;
    if (!ds.getAddress(a, i)) continue;
    float t = ds.getTempC(a);
    Serial.printf("  [%d] ", i); printRom(a);
    Serial.printf("  %7.3f C", t);
    if (has10 && !memcmp(a, rom10, 8)) Serial.print("  <- 10 cm");
    if (has20 && !memcmp(a, rom20, 8)) Serial.print("  <- 20 cm");
    if (t == 85.0f || t <= -100) Serial.print("  (bad reading)");
    Serial.println();
  }
  Serial.println();
  delay(2000);
}
