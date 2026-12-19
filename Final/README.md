# Smart Soil Health Node: final firmware

Field firmware for the node and the gateway (central device). It covers the Crop Quality Index (CQI), thermal soil-compaction sensing and the self-checks.

```
Final/
├── common/     protocol.h (LoRa packets, flags, energy modes), adxl345.h, heatpulse_math.h
├── Node/       PlatformIO project: field node (ESP32-C3 SuperMini)
└── Gateway/    PlatformIO project: central device (ESP32-C3 SuperMini)
```

The bench test sketches are still in `../Node` and `../Central_device`.

## Flashing

```
cd Final/Node      &&  pio run -t upload
cd Final/Gateway   &&  pio run -t upload
```

**Flash both boards.** The radio now uses **SF9**, so an old gateway will not hear a new node, and the reverse is also true. If two boards are plugged in at once, add `--upload-port COMxx`.

The node sleeps between readings. To flash it, hold BOOT, tap RESET, release BOOT, then upload.

## What the node does

It wakes every 30 minutes and works through this cycle:

1. **Supply check and energy mode.** The thresholds are in `protocol.h`.

   | Mode | Supply | Behaviour |
   |---|---|---|
   | FULL | > 3.9 V | Everything. Live mode and its own Wi-Fi page are allowed. |
   | NORMAL | 3.5–3.9 V | All readings and the daily heat pulse. No live mode. |
   | SURVIVAL | 3.2–3.5 V | No heat pulse and no pH. One packet every 4th interval. |
   | OFF | < 3.2 V | No sensors and no radio. Sleeps for 2 h. |

2. **Sensors.** Soil temperature at 10 and 20 cm plus the needle NTC, moisture M1/M2, θ, pH, EC (25 °C), and humidity, temperature and pressure inside the head.
3. **Self-checks.** Each failed check sets a flag, and flagged readings are left out of the indices.

   | Check | Warning | Critical |
   |---|---|---|
   | Tilt from vertical, acos(\|z\|/\|g\|) | 10° | 45° |
   | Alignment change since install | 5° | 15° |
   | Shock wake | 2 g | – |
   | Leak comb | – | 0.3 V |
   | Humidity in the head | Above 85 %, or the daily maximum rises 3 days in a row | – |
   | Heater resistance | Outside 7.5–8.0 Ω | Open or short: pulse disabled |
   | Heat-pulse peak time | – | Implausible: density not trusted |

   Open or shorted sensors are also flagged.

   The alignment baseline is saved automatically 10 minutes after power-on. After moving a node, press **Save install baseline** on either web page.
4. **Heat pulse**, once a day before sunrise (04:30). The sequence is a 10 s baseline, 8 s of heating, then NTC readings at 5 Hz for 90 s. From those it computes ΔTm, C, α and ρb.
5. **LoRa packet** with the readings, ΔTm, supply and fault flags. The node waits for an ACK, which carries the time and any command, and retries up to 3 times. It then sends the raw-signal packet.
6. Deep sleep, with the accelerometer armed for a shock wake.

For 10 minutes after power-on, the node stays awake in live mode for installation checks and calibration. During that time it runs its own Wi-Fi network `SMS-<id>` with a page at http://192.168.4.1.

## What the gateway does

- Receives the packets and sends an ACK, which also syncs the node's clock and carries any queued command.
- Logs everything to the SD card in `/log/YYYYMMDD.csv`.
- Shows status on the OLED and sounds the buzzer for alarms.
- Serves a web page on the Wi-Fi network `SMS-Gateway` (http://192.168.4.1) or over Ethernet. The page shows:
  - every node, with calibration over LoRa;
  - the decisions for each node: CQI, SSI, sub-scores and advice;
  - the passive diffusivity, plus the crop and soil type for each node.
- **CQI** = 100·Σwᵢsᵢ / Σwᵢ over water, pH, EC, temperature and soil structure. It is left blank if less than half the total weight has valid data.
- **SSI** = (ρ_limit − ρb) / (ρ_limit − ρ_ideal), using the USDA limits for each soil texture.
- **Alerts:**
  - *Irrigate now*: θ is below the crop's band.
  - *Keep machinery off*: θ is above the soil's trafficable limit.
  - *Compaction rising*: ρb is within 0.05 of the limit, or has risen by 0.05 g/cm³ since last month.
  - *Sensor fault* and *no packet for 2 cycles*.
- **Passive method.** A 24 h sine is fitted to the 10 cm and 20 cm temperatures. The phase lag gives α = Δz²/(2ωΔt²), and the amplitude ratio is shown for comparison. A result needs about 20 h of data.
- **Website.** For each node packet, the gateway POSTs JSON to `https://CLOUD_HOST/api/sms/ingest` with the header `X-API-Key: CLOUD_KEY`.
  - The JSON holds the raw C, θ, EC and T for the later ML model, plus CQI, SSI, α, the energy mode, the reporting interval and the node's current warnings. The dashboard builds its warnings and notifications from these.
  - HTTPS goes over Wi-Fi only, because the W5500 Ethernet chip has no TLS. Plain HTTP to a PC on the LAN (`CLOUD_TLS 0`) can also use Ethernet.
  - Failed posts are stored in `/outbox.jsonl` on the SD card and sent again later.
  - The gateway's own page shows the upload status: OK, key rejected, or how many kB are waiting on the SD card.
  - The node firmware needs no change for the website, because the node only talks to the gateway over LoRa.
- **Watchdogs.** The node restarts if it hangs for 180 s, and the gateway if it hangs for 60 s.

## Before the field

| Where | What |
|---|---|
| `Node/src/config.h` | `NODE_AP_PASS`: change it. `DEFAULT_NODE_ID`, or rename each node from the web page. |
| `Gateway/src/config.h` | `AP_PASS`: change it. |
| `Gateway/src/secrets.h` (copy `secrets.example.h`; not in git) | `CLOUD_HOST`, `CLOUD_KEY` (the website's `INGEST_KEY`) |
| Gateway page, **Internet Wi-Fi** card | The router name and password: Scan, pick the network, type the password, then Save and connect. Kept in flash, so it survives restarts and re-flashing. |
| `Gateway/src/decisions.h` | **Starting values.** Replace the crop bands and weights and the trafficable θ limits with the agronomy team's thresholds. |
| `Gateway/src/config.h` | `DEPTH_T1_M` / `DEPTH_T2_M`: the real depths of the two DS18B20 rings. |

Calibrate each node as in the bring-up guide: supply, moisture dry/wet, θ bucket points, pH buffers, EC standard, NTC, the agar spacing r, and the DS18B20 depths. The calibration is stored on the node, in NVS, and survives reflashing.
