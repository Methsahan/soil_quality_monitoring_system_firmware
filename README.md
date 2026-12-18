# SMS firmware: field node and central device

Firmware for the solar-powered soil monitoring system (BECS 43816 Team 4).
Pins, I2C addresses and analog front-end values come from the PCB nets (`soil_node` / `soil_gateway` KiCad files) and the *SMS PCB Soldering and Wiring Guide*.

```
Firmware/
├── common/                    shared headers: protocol.h, adxl345.h, heatpulse_math.h
├── Node/                      PlatformIO project (field node)
│   ├── platformio.ini         env node_main + one env per test (t01_power_rails … t15_deep_sleep)
│   └── src/
│       ├── node_main/         integrated firmware (main.cpp, config.h, calib.h)
│       └── tests/test_XX_*/   one test per module
└── Central_device/            PlatformIO project (gateway)
    ├── platformio.ini         env gateway_main + t01_power_and_leak … t11_spi_bus_all
    └── src/
        ├── gateway_main/      integrated firmware (main.cpp, config.h)
        └── tests/test_XX_*/
```

## PlatformIO

Open `Node` or `Central_device` as the PlatformIO project folder (or add both to a VS Code workspace).
Each sketch is its own environment, so pick it in the PlatformIO sidebar (Project Tasks → env → Upload / Monitor), or from a terminal:

```
cd Node
pio run -e t01_power_rails -t upload
pio device monitor
pio run -e node_main -t upload          # integrated firmware (default env)
```

Settings in both `platformio.ini` files: `espressif32@6.9.0` (Arduino core 2.0.x), board `esp32-c3-devkitm-1`, `ARDUINO_USB_CDC_ON_BOOT=1`.
USB CDC on boot is **required**: GPIO20/21 are wired to ONEWIRE/EC_B (node) and BUZ/SD_CS (gateway), so `Serial` must use the native USB, not UART0.
Libraries are pulled automatically from `lib_deps` (LoRa, U8g2, RTClib, Adafruit ADS1X15 / AHTX0 / BMP280, OneWire, DallasTemperature, Arduino Ethernet).

If the SuperMini does not show up for upload: hold BOOT, tap RESET, release BOOT, then upload.

## Bring-up order

Run the tests in number order (env `tNN_...`). Each one prints what it expects and what a fault looks like.

**Node** (JP1 on 2-3 = USB, JP2 cap on)

| Test | Checks | Saves to NVS |
|---|---|---|
| 01 power_rails | PWR_IN sense, 3V3, SENS_EN → 3V3_SW switching, idle shunt | `vs_scale` (`vin 4.12` = meter reading) |
| 02 i2c_scan | 0x38, 0x48, 0x49, 0x53, 0x76/77 | |
| 03 ads1115 | all 8 ADC channels | |
| 04 ds18b20 | both probes, which is 10 cm / 20 cm | `ds_10`, `ds_20` |
| 05 moisture | M1/M2 volts and index | `m1_dry/wet`, `m2_dry/wet`, `th_a/th_b` |
| 06 ph | MT3608 at 5.0 V **before** J7, Po, buffer calibration | `ph_v7`, `ph_slope` |
| 07 ec | bipolar ring measurement, resistor check, KCl calibration | `ec_k` |
| 08 ntc | needle NTC temperature and noise | `ntc_beta`, `ntc_r0` |
| 09 heater | Q4 switching, heater resistance (~7.8 Ω), current/power | |
| 10 heat_pulse | full 8 s pulse, CSV curve, C/α/ρb, **agar calibration of r** | `hp_r`, `hp_len`, `hp_cs` |
| 11 adxl345 | tilt, shock interrupt on GPIO0 | `tilt_x/y/z` (`zero`) |
| 12 aht20_bmp280 | humidity inside the head | |
| 13 leak | leak comb on the PCB / J12 | |
| 14 lora_tx | your working transmitter, on the PCB pins | |
| 15 deep_sleep | sleep current across JP2, timer and shock wake | |

The calibration values are stored in NVS (namespace `smscal`) and are kept when you flash `node_main`, (a normal `upload` does not erase NVS; `pio run -t erase` does). `node_main` prints them with the console command `cal`.

**Gateway**: 01 power + leak, 02 I2C scan, 03 OLED, 04 DS3231, 05 ADXL345, 06 AHT20/BMP280, 07 buzzer, 08 microSD, 09 W5500, 10 LoRa RX (your receiver, with the W5500/SD chip selects held high), 11 all three SPI devices together.

## Node firmware (`node_main`)

Each wake (every 30 min by default):

1. Read the supply voltage. Below 3.30 V the node skips the cycle and sleeps for twice the interval.
2. Switch 3V3_SW on and read: DS18B20 ×2, moisture ×2 (index + θ), needle NTC, EC (bipolar, compensated to 25 °C), leak, AHT20/BMP280, tilt. After 3 s of warm-up, read pH (skipped below 3.45 V).
3. Once a day, in a 3-hour window from 04:30 local (needs time from the gateway; otherwise every 48th wake): heater check, 10 s baseline, 8 s heat, NTC logged at 5 Hz for 90 s. It computes ΔTm, tm, C with the plan's formula and with the finite-pulse model, α, and ρb = (C − 4.18θ)/cs. θ comes from M2, the 25 cm sensor at the density probe. The pulse is skipped below 3.60 V.
4. Switch the sensor rail off, then send one packet and wait 700 ms for an ACK, up to 3 tries. The ACK carries UTC time and an optional command.
5. Deep sleep. The ADXL345 activity interrupt (1.5 g) on GPIO0 wakes the node, and it sends a short shock event (`S`). Shock wake is then disarmed until the next scheduled wake, so carrying a node does not drain it.

**Bench console:** after a power-on or reset, press Enter within 5 s. Commands: `read`, `hp` (heat pulse with the full curve), `send`, `cal`, `id N02`, `zero`, `interval 5`, `ds`, `run`. Flash the same firmware to every node and give each one its own ID with `id`.

## Gateway firmware (`gateway_main`)

- **LoRa:** continuous RX with DIO0 polled, so packets are not lost while the loop is busy. It sends the ACK first, then logs. Duplicate retries are ACKed again but not logged twice.
- **SD:** one file per local day, `/log/YYYYMMDD.csv` (all fields, RSSI/SNR), plus `/log/events.csv` for alarms and events.
- **Time:** the DS3231 holds UTC. NTP runs over Ethernet (or Wi-Fi STA if configured) at boot and daily. Serial `settime YYYY-MM-DD HH:MM:SS` sets it by hand (local time).
- **Ethernet (W5500):** DHCP, with 192.168.1.250 as the static fallback. It serves the dashboard and `/api/latest` (JSON). An optional cloud POST is set with `CLOUD_HOST` in `config.h`.
- **Wi-Fi AP** `SMS-Gateway` / `12345678` at http://192.168.4.1. It serves the same dashboard, plus `/files` to download the SD logs.
- **Dashboard buttons:** per node, queue a heat pulse, zero the tilt, or set the interval (5/30 min). There are also buttons to silence the alarm and zero the box tilt.
- **Alarms:**
  - Critical (3 beeps every 20 s until silenced): water in a node head or in the gateway box, a node knocked over (>45°), LoRa radio missing.
  - Warning (one beep): tilt >10°, humidity rising, heater fault, sensor fault, low supply, node offline (2.5 missed intervals), SD failure, box tilt/humidity, 5 V supply low.
- **OLED:** rotating pages for status, each node, and alarms. Set `OLED_SH1106` in `config.h` (1 = SH1106 like your bench receiver, 0 = SSD1306).
- **Serial:** `help`, `time`, `settime`, `ntp`, `nodes`, `cmd N01 HP`, `silence`, `zero`, `json`.

## LoRa packet

433 MHz, SF7, BW 125 kHz, CR 4/5, sync 0x12 (same as your working link test), CRC on.

```
node → gw   D|N01|123|T|40000|4.105,25.31,24.80,24.12,45.2,51.0,0.255,6.52,312,61.2,27.4,1008.6,2.1,,,,,,,
gw → node   A|N01|123|1766050000|-          (cmd: - | HP | I<min> | Z | R)
```

The field order and flag bits are in `protocol.h`. A packet is about 110–140 bytes, roughly 220 ms airtime at SF7.

## Hardware notes found while writing this

- **The SuperMini power LED** draws about 1 mA all the time. Remove it, or its resistor, on field nodes, or it will dominate the sleep current.
- **VSENSE (node)** is a 1 MΩ / 1 MΩ divider. The ADS1115 input impedance (a few MΩ) loads it, so set `vs_scale` with test 01 and a meter.
- **VSENSE5 (gateway)**: the C3 ADC reads up to about 2.5 V, so the 5 V reading clips near 5.0 V. It is fine for the low-supply warning.
- **Sensor rail**: SENS_EN is active-LOW (P-FET with a pull-up), and the heater gate has a pull-down. Both are safe during reset and deep sleep.
- **MCP1700 (250 mA)**: the firmware switches the sensor rail (MT3608 + pH board) off before transmitting, so the two never load the regulator together. The heater runs from PWR_IN, not from the LDO.
- **ZS-042 RTC board**: with a CR2032 (not an LIR2032), remove its charging diode or resistor.
- **3V3 measurement trick**: EC_A is driven high with EC_B floating, so ring A sits at the 3V3 rail and ADS #2 A2 reads it. The NTC and EC maths use this measured value instead of a nominal 3.30 V.
- **Daily-wave diffusivity** (passive method) needs a full day of T10/T20/needle readings. It is not computed on the node; do it from the logged data (gateway CSV or cloud).

## Status

All environments build with PlatformIO (espressif32 6.9.0). Nothing has been run on the PCBs yet. The heat-pulse analysis was checked against a simulated curve (C = 2.18 MJ/m³K, α = 0.5 mm²/s), and both came back within 1.5 %.
