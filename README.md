# VOC Meter

Printer-room air monitor: a Sensirion **SGP40** VOC sensor on an ESP32.

- **Install:** https://proxyproto66-boop.github.io/voc-meter (web flasher, Chrome or Edge)
- **Now:** Elegoo ESP32 (ESP32-WROOM DevKit). No screen: the web page at `http://voc-meter.local` shows everything.
- **Later:** a XIAO ESP32-C3 version, shown as a module in DeskCYD's Control center.

## What it shows
- **x clean air**: how many times more VOCs than your saved clean-air baseline
  (the SGP40's raw signal drops about 870 ticks each time VOCs double).
- **VOC index**: Sensirion's 1-500 index (100 = typical for the room), via their Gas Index Algorithm.
- Green / yellow / red at alert levels you choose (default 2x and 4x), and a 3-hour graph.

## Baseline
Leave it on an hour, air the room out with nothing printing, then **Set clean air** on the page
(or hold BOOT for 3 s). It averages 10 minutes. Without that it uses the cleanest 10-minute
stretch of the past week automatically.

## Wiring
| SGP40 | ESP32 |
|---|---|
| VIN | 3V3 |
| GND | GND |
| SDA | GPIO 21 |
| SCL | GPIO 22 |

## Blue LED (GPIO 2) and BOOT button
- LED on: Wi-Fi setup open (join `VOC-Meter-Setup`)
- off = fine, slow blink = elevated, fast blink = high, double blink = calibrating, flicker = sensor not found
- Hold BOOT 3 s: start / cancel the clean-air calibration. Hold 10 s: forget Wi-Fi.

## Data for other devices
`GET /api/voc` returns JSON (`ratio`, `index`, `level`, `base`, `warmLeft`, `calib`, `yellow`, `red`, ...).
`?hist=1` adds the 3-hour history.

`firmware/VocESP32/sensirion_gas_index_algorithm.*` is Sensirion's Gas Index Algorithm (BSD-3-Clause, copyright Sensirion AG).
