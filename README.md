# ZeroSDR

[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](https://www.gnu.org/licenses/gpl-3.0)
[![Platform](https://img.shields.io/badge/platform-Raspberry%20Pi%20%7C%20M5Stack-orange.svg)]()
[![Ko-fi](https://img.shields.io/badge/Ko--fi-Buy%20me%20a%20coffee-ff5e5b?logo=ko-fi&logoColor=white&style=flat-square)](https://ko-fi.com/nu11being)

**English** | [简体中文](README.zh-CN.md)

ZeroSDR is an open source SDR receiver for Linux handhelds and small-screen
embedded systems. It draws the spectrum and waterfall straight into the
framebuffer, demodulates FM / NFM / AM / USB / LSB through ALSA, and turns the
same RTL-SDR into an ADSB, AIS, ACARS, APRS, weather-fax, DAB/DAB+ and RFI
receiver, and predicts satellite passes with a built-in SGP4.

![ZeroSDR pages](images/showcase.png)

## Features

- Spectrum, waterfall and FM / NFM / AM / USB / LSB audio with squelch, audio
  AGC and FM de-emphasis, from 48 kHz to 2.4 MHz
- Wideband swept spectrum (custom range, max hold, six colour themes) and an
  RFI survey that compares HF noise with your equipment on and off
- ADSB: list sorted by distance, radar with map background, gyro heading-up
  compass and a PFD detail view with tapes and a variometer
- AIS: native dual-channel decoder, plot with CPA guard ring, ship dossier,
  console and a standard NMEA UDP 10110 feed
- ACARS: message list and decoded detail (position, route, altitude) with
  airport names resolved locally
- APRS: receive-only 1200 baud AFSK / AX.25, list / map / detail / console,
  Mic-E and compressed positions, weather and messages
- HF weather fax: panadapter with SNR and carrier offset, automatic start on
  the APT tone, automatic row alignment and PNG capture
- DAB / DAB+ radio: international Band III scan, saved station list and stereo
  audio
- 2.4 GHz analyzer: up to 80 MHz live with Wi-Fi, Zigbee and BLE channel marks,
  using an ESP32-S3 with ESP-SDR firmware as the receiver
- Drones: position, height, speed and pilot location of drones that broadcast
  Remote ID, using a classic ESP32 (WROOM) as the Wi-Fi and Bluetooth receiver,
  the built-in Bluetooth, or both
- Scanner: sweeps a band or your presets, lists what it hears, parks and plays
  it, with lockouts and hang time
- Satellites: Celestrak TLEs, a 24 h pass list, a polar sky track with a
  visible-pass marker, Doppler-corrected tracking with audio, and Meteor-M
  LRPT recordings decoded to images with SatDump (built-in near-Earth SGP4)
- Page menu with a RADAR shortcut, on-screen key help (`H`), settings (`H` →
  `→`), screenshots and system volume on every page

## Install

```bash
# Cardputer Zero (arm64) — APPLaunch entry and udev rules are included
sudo apt install ./zerosdr_0.5.9_arm64.deb

# Desktop / Raspberry Pi from source
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j"$(nproc)"
```

Plug in an RTL-SDR dongle, press `H` on the SDR page for the key list and
`Tab` for the page menu.

## Documentation

| Topic | Document |
|---|---|
| Hardware, install, first run, command line | [docs/en/install.md](docs/en/install.md) |
| Keys, keymap, frequency memories | [docs/en/controls.md](docs/en/controls.md) |
| Pages: RFI, ADSB, AIS, ACARS, APRS, spectrum, fax, DAB, scanner, satellites | [docs/en/pages.md](docs/en/pages.md) |
| Settings, radar map, bandwidth, zoom | [docs/en/settings.md](docs/en/settings.md) |
| Troubleshooting | [docs/en/troubleshooting.md](docs/en/troubleshooting.md) |
| Build and cross-compile | [docs/en/build.md](docs/en/build.md) |

## License

GPLv3 — see [LICENSE](LICENSE). The RTL-SDR V4 mount files in
[`hardware/rtl-sdr-v4-mount/`](hardware/rtl-sdr-v4-mount/) are CC0 1.0.

## Acknowledgments

- [rtl-sdr](https://github.com/osmocom/rtl-sdr), [readsb](https://github.com/wiedehopf/readsb),
  [acarsdec](https://github.com/TLeconte/acarsdec), [welle.io](https://github.com/AlbrechtL/welle.io)
- Designed for the M5Stack Cardputer Zero
