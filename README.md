# AirGradient CYD Display (`ESP32-2432S028R`)

> A standalone, dark-mode weather-station and air-quality dashboard for the **ESP32-2432S028R ("Cheap Yellow Display" / CYD)** that polls two local **AirGradient** monitors directly over LAN—plus a 12-hour **Open-Meteo** rain forecast—with no Home Assistant, MQTT, or API keys required.

[![ESP32](https://img.shields.io/badge/ESP32-2432S028R%20(CYD)-E7352C?logo=espressif&logoColor=white)](https://www.espressif.com/)
[![C++](https://img.shields.io/badge/C%2B%2B-Arduino-00599C?logo=cplusplus&logoColor=white)](https://www.arduino.cc/)
[![PlatformIO](https://img.shields.io/badge/PlatformIO-espressif32@6.5.0-F5822A?logo=platformio&logoColor=white)](https://platformio.org/)
[![TFT_eSPI](https://img.shields.io/badge/TFT__eSPI-2.5.43-00979D?logo=arduino&logoColor=white)](https://github.com/Bodmer/TFT_eSPI)
[![ArduinoJson](https://img.shields.io/badge/ArduinoJson-7.x-2C3E50?logo=json&logoColor=white)](https://arduinojson.org/)
[![AirGradient](https://img.shields.io/badge/AirGradient-ONE%20%2B%20Open%20Air-1E88E5)](https://www.airgradient.com/)
[![Open-Meteo](https://img.shields.io/badge/Open--Meteo-12h%20Rain%20Forecast-00897B)](https://open-meteo.com/)
[![License: MIT](https://img.shields.io/badge/License-MIT-22C55E)](LICENSE)

- **Indoor:** AirGradient ONE (`http://<INDOOR_IP>/measures/current`)
- **Outdoor:** AirGradient Open Air (`http://<OUTDOOR_IP>/measures/current`)
- **Forecast:** Open-Meteo 12-hour precipitation probability & rainfall (with optional auto-geolocation via `ip-api.com`)

---

## Screen Previews (Simulated 320×240 Output)

| Page 1 — Air Quality & Weather Overview | Page 2 — Comfort & Gas Indices |
| :---: | :---: |
| ![Page 1 — Overview](docs/images/page1_overview.svg) | ![Page 2 — Comfort & Gases](docs/images/page2_comfort.svg) |
| Split Indoor/Outdoor cards with 240° smooth arc gauges, EPA/CO₂ threshold ticks, trend arrows, top AQ status bar, Smart Ventilation Advisory, and 6h rain pill. | Indoor Temperature & Humidity comfort bars with optimal zone brackets, **Outdoor** comparison rings, thermal comfort pill, Dew Point, Feels Like, and dual TVOC/NOx cards. |

| Page 3 — Live Trend Sparklines | Page 4 — 12-Hour Rain Forecast |
| :---: | :---: |
| ![Page 3 — Trends](docs/images/page3_trends.svg) | ![Page 4 — Rain Forecast](docs/images/page4_forecast.svg) |
| Rolling 60-sample (20-minute) shaded sparklines for Indoor vs. Outdoor PM2.5 and Indoor CO₂, with EPA (`12 µg/m³`) and ventilation (`1000 ppm`) threshold lines. | Current WMO weather icon & condition, 6-hour peak rain probability and rainfall total (`mm`), plus a 12-hour precipitation probability bar chart. |

---

## Key Features

- **Flicker-Free Banded Sprite Rendering:** Renders the full 320×240 16-bit display using a single reusable `320×60` `TFT_eSprite` (~38.4 KB RAM, safe without PSRAM) in 4 horizontal bands—eliminating full-screen clear flicker and ghost pixels.
- **Anti-Aliased Visuals & FreeFonts:** Uses `TFT_eSPI` `drawSmoothArc` gauges, GFX FreeFonts (`FreeSansBold12pt7b` / `FreeSansBold9pt7b`), shaded area sparklines, and custom vector icons.
- **Smart Ventilation Advisory:** Compares Indoor CO₂/PM2.5 against Outdoor PM2.5 to display actionable status (`VENTILATE`, `KEEP CLOSED`, `RUN PURIFIER`, `AIR GOOD`, `AIR STABLE`, or `SENSORS OFFLINE`).
- **LDR Auto-Dimming:** Continuously reads the CYD onboard photoresistor (GPIO 34) with EMA smoothing to adjust PWM backlight brightness automatically at night, with manual override via touch.
- **Zero-Touch Recovery Portal:** After 3 consecutive Wi-Fi connection failures, opens a captive setup access point (`AirGradientAP` at `http://192.168.4.1`) to edit Wi-Fi, sensor IPs, display labels, and weather coordinates in NVS flash.

---

## Hardware & Pinout

Designed specifically for the **ESP32-2432S028R** (`-R` revision with **ST7789** panel, not ILI9341).

| Subsystem | Interface / Driver | Pins (GPIO) |
| :--- | :--- | :--- |
| **Display** | 2.8" 240×320 ST7789 (VSPI, `TFT_BGR`, `TFT_INVERSION_OFF`) | `MOSI=13`, `SCLK=14`, `CS=15`, `DC=2`, `RST=-1` |
| **Backlight** | LEDC PWM (5 kHz, 8-bit) | `BL=21` |
| **Touch** | XPT2046 resistive (raw SPI on **HSPI**) | `CS=33`, `IRQ=36`, `MISO=39`, `MOSI=32`, `SCLK=25` |
| **Ambient Light** | Onboard LDR (12-bit ADC) | `LDR=34` |

---

## Touch Controls

| Gesture | Action |
| :--- | :--- |
| **Tap Right Half / Swipe Left** | Next page (`Overview → Comfort → Trends → Forecast`) |
| **Tap Left Half / Swipe Right** | Previous page |
| **Tap Top-Right Sun Icon** | Cycle backlight mode: `AUTO` (cyan) → `HIGH` (yellow) → `LOW` → `OFF` |
| **Tap Anywhere (when OFF)** | Wake display back to `AUTO` without changing pages |
| **Hold (1.2s)** | Force immediate refresh of both AirGradient sensors & Open-Meteo forecast (`SYNC` indicator) |
| **Idle (15s)** | Automatically rotates through all 4 pages |

---

## Software Architecture

```text
src/
├── main.cpp        # Boot flow, Wi-Fi retry/portal gate, LDR auto-dimming, timers & touch dispatch
├── config.h/.cpp   # Compile-time defaults (config_defaults.h) + NVS overrides + softAP setup portal
├── sensors.h/.cpp  # Local LAN HTTP GET client (3s timeout) for AirGradient ONE & Open Air
├── weather.h/.cpp  # IP auto-geolocation (ip-api.com) + Open-Meteo 12h rain forecast (HTTP/1.0)
├── touch.h/.cpp    # Raw HSPI XPT2046 driver (tap, swipe, hold, brightness zone)
└── ui.h/.cpp       # 4-band 320x60 sprite renderer, 4 pages, circular history buffers & vector icons
```

### Polling & Memory Budget
- **AirGradient sensors:** Polled every **20 seconds** (`3s` timeout each). Offline sensors retain last-known values while showing a red status dot.
- **Trend history:** 60-sample circular buffer in RAM (`60 × 20s = 20 minutes`) for Indoor/Outdoor PM2.5 and CO₂.
- **Rain forecast:** Polled at boot and every **15 minutes** over HTTP/1.0 with `ArduinoJson` field filtering (~870 B payload).
- **Footprint:** ~15% RAM (`49 KB` static + `38.4 KB` band sprite), ~80% Flash (`1.05 MB` / `1.31 MB`).

---

## Configuration

1. Copy the example config file (the real `include/config_defaults.h` is git-ignored):
   ```bash
   cp include/config_defaults.h.example include/config_defaults.h
   ```
2. Edit `include/config_defaults.h` with your Wi-Fi credentials, static AirGradient IPs, card labels, and optional weather coordinates:
   ```cpp
   #define WIFI_SSID       "YOUR_WIFI_SSID"
   #define WIFI_PASS       "YOUR_WIFI_PASS"
   #define INDOOR_IP       "192.168.1.50"
   #define OUTDOOR_IP      "192.168.1.51"
   #define INDOOR_NAME     "AirGradient ONE"
   #define OUTDOOR_NAME    "AirGradient Open Air"
   #define WEATHER_LAT     ""   // leave blank for automatic IP city lookup
   #define WEATHER_LON     ""
   ```
3. Runtime changes can also be made via the built-in setup portal (`AirGradientAP` / `http://192.168.4.1`) whenever Wi-Fi fails 3 times; NVS values override compile-time defaults.

---

## Build & Flash

Requires **PlatformIO** with `platform = espressif32@6.5.0` (ESP-IDF v4—do not upgrade to v8/v9, which breaks `TFT_eSPI` 2.5.x on this board).

```bash
# Build only
pio run

# Flash over local USB serial
pio run -t upload

# Flash remotely over an RFC2217 serial bridge (optional)
pio run -t upload --upload-port "rfc2217://<host>:4000?ign_set_control"
```

---

## License

Released under the [MIT License](LICENSE) — free to use, modify, and share.
