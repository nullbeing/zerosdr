# Pages and features

[Back to the README](../../README.md)

## RFI equipment comparison (experimental)

![RFI menu](../../images/rfi-menu.png)
![RFI difference graph and waterfall](../../images/rfi-page.png)

Select **RFI** from the `Tab` page menu. The receive survey presets are 10m
(28.0–29.7 MHz), 20m (14.0–14.35 MHz), 40m (7.0–7.3 MHz), and 80m
(3.5–4.0 MHz). These spans do not define regional transmit privileges.
HF reception requires a suitable receiver and driver; the prototype was tuned
with an RTL-SDR Blog V4.

With the suspected equipment **on**, select a band with Left/Right and set
manual gain with Up/Down. Press **Enter** (or B) and leave the equipment on
until all eight baseline sweeps finish. Then switch the equipment off.
The green spectrum is live; the yellow spectrum is the frozen reference.
The waterfall shows changes: **cyan means less received power**, red means
more. Each row represents a completed sweep, rather than a fixed time interval.
**Space** switches the graph to a fixed ±20 dB difference scale. The median
readout is the typical per-bin change across the band, not a calibrated noise
figure or an identification of the interference source. Strong individual
signals can be inspected on the graph. Levels are relative, not calibrated dBm.

Band/gain changes, retry, and leaving/re-entering RFI clear the reference.
`R` retries/reset acquisition; `H` opens help; `Fn+P` saves a screenshot.
Keep the antenna/probe and its position unchanged during a comparison.
No automatic equipment control or source classification is performed.

Measurement checks can be run without SDR hardware:

```sh
c++ -std=c++17 -Iinclude tests/rfi_measurement_test.cpp src/fft_processor.cpp -o /tmp/rfi-test
/tmp/rfi-test
```


## ADSB page

`Tab` opens the page menu (SDR, Spectrum, RFI, ADSB, ACARS, with RADAR,
AIS, APRS and Scanner on the second row). In the ADSB list, `↑`/`↓` select, `←`/`→` move five
rows and `Enter` cycles radar → detail → list. `H` shows every key.

The list is sorted by distance, nearest first; aircraft without a decoded
position go last. In MODERN the list is a graphite panel set in IBM Plex Mono:
`CALLSIGN / ICAO / ALT / SPD / DIST / AGE`, a cyan selection bar, amber
altitude and small green/red climb-descent triangles. The header carries the
`AC` count, message rate and gain, and the footer totals messages, CRC errors
and range. The detail text column uses the same graphite panel, with a
callsign heading and label/value rows. RETRO keeps the amber paper list.
The radar's left panel lists `ICAO` / altitude / distance, with the selected
aircraft's callsign shown in large text on a dim strip that spans the full
width of the panel.

The detail view has a full-height pixel-style PFD on the left (200 px) and
the aircraft text column on the right (120 px). There is no frame and no
bottom status bar. A big circular attitude ball with a gradient sky/ground, a
rotating horizon bar, a pitch ladder and bank pointer fills the left column,
with frameless speed and altitude scales on either side and a heading strip at
the bottom. Speed and altitude are amber seven-segment digits drawn directly
on the panel; the altitude readout keeps leading zeros and its last two
digits are independent wheels (ones rolls every foot, tens only on the
carry); each change is a single roll, up for a climb and down for a descent.
The detail view also has an audio variometer: dense short dots play only
while the altitude digits are rolling (each new sample gives one short
burst), with the spacing tightening as the climb/descent rate grows, and a
rising pitch for a climb and a falling pitch for a descent. The callsign is
not repeated inside the PFD; the right-hand text column keeps `Call:` together
with the ICAO/position data. Pitch is derived from vertical rate and ground speed;
bank is estimated from the track change rate.

### Compass (BMI270 + BMM150)

Some Cardputer Zero boards carry a BMI270 accelerometer and a BMM150
magnetometer (the magnetometer is reached through the BMI270 auxiliary I²C
bus). ZeroSDR reads both through the kernel's IIO sysfs devices, so no extra
driver, daemon or permission is needed. When they are present the radar can be
**heading-up**: the compass rose rotates so that the direction the top edge of
the device points is at the top of the scope, and the aircraft blips (and the
sweep) turn with it.

- `I` toggles heading-up / north-up. The status bar shows `HDG 123`, bright
  while heading-up is active and dim while the compass keeps tracking in
  north-up.
- `0` stores a compass zero: point the top edge north first (or true north to
  fold in the local magnetic declination), then press it. The offset is kept
  in the config file.
- The heading uses the BMI270 gyro (projected on gravity, so it works while
  the board is tilted) and falls back to the tilt-compensated magnetometer.
  The magnetometer is only trusted when its field magnitude looks like
  Earth's (~0.2–1.2 gauss); the BMM150 sits next to the speaker magnet on
  this board, where it reads several gauss and barely rotates.
- With a compromised magnetometer the gyro carries the heading; `0` aligns
  the current direction to north. `imu.invert` flips the rotation direction.
- On boards without the IMU the radar simply stays north-up and `I` beeps.

Settings live in `~/.config/zerosdr/config.json`:

```json
"imu": {
  "enabled": true,
  "heading_up": true,
  "offset_deg": 0.0,
  "invert": false
}
```

`offset_deg` rotates the rose to match how the chip is mounted in the case (and
can absorb the declination); `invert` flips the rotation direction for a mirrored
mount.

The observer position can come from a GPS receiver (gpsd on port 2947 or an
NMEA stream on `/dev/serial0`, `/dev/ttyAMA0`, `/dev/ttyS0`, `/dev/ttyUSB0`
or `/dev/ttyACM0`). The last fix is remembered; a manually entered position
takes precedence until it is cleared, and the ADSB settings overlay shows
whether the current source is GPS, MANUAL, SAVED or NOT SET.

ADSB decoding is done by a `readsb` build with the RTL-SDR backend that ships
inside this package (`/usr/lib/zerosdr/readsb`); no separate decoder install is
needed. A system `/usr/bin/readsb` is used as a fallback if present.

`H` opens a translucent rounded popup with two tabs: the key list and a settings tab
where you can view/edit the observer latitude and longitude (opening the usual
position editor) or clear the stored position. In the editor `SYM`+`R` types a
minus sign (press it again to clear the sign), so southern and western
coordinates work the same way as positive ones. `←`/`→` switch tabs, `↑`/`↓`
select, `Enter` edits, `H` closes.

Audio feedback:

- a short beep when the list selection moves,
- one sonar ping per radar revolution (6 s at 60°/s),
- a quiet tick every 90° of the sweep,
- a two-tone chime when a new aircraft appears (at most once every 3 s).


## AIS vessel tracking

ZeroSDR decodes AIS itself; no external decoder is required. It tunes
162.000 MHz at 1.92 Msps and receives AIS1 (161.975 MHz) and AIS2
(162.025 MHz) simultaneously, then runs the GMSK / HDLC / CRC / 6-bit chain in
a dedicated thread.

| LIST | PLOT |
| --- | --- |
| ![AIS list](../../images/ais-list.png) | ![AIS plot with map and CPA guard ring](../../images/ais-plot.png) |
| **DOSSIER** | **CONSOLE** |
| ![AIS dossier with the porthole ship portrait](../../images/ais-dossier.png) | ![AIS console](../../images/ais-console.png) |

Select **AIS** in the `Tab` page menu. `Enter` cycles LIST → PLOT → DOSSIER
→ CONSOLE; `↑`/`↓` scroll, `←`/`→` change target, and `H` shows every key.

- **LIST** — MMSI, name, SOG, COG, distance and age, nearest first. Class A,
  Class B, AtoN and base stations use different markers.
- **PLOT** — north-up PPI with a cached map background, four range rings,
  compass ticks, COG vectors, ten-point trails, a 0.5 NM CPA guard ring and
  a selected-target card. Class A ships are oriented triangles, Class B
  diamonds, AtoN circles and base stations squares. `Up` / `Down` zooms
  from 0.5 to 32 NM (starts at 2 NM).
- **DOSSIER** — 200x170 porthole instrument: gradient sky/sea, compass bezel,
  heading bug and a type-specific side-view ship (cargo, tanker, passenger,
  fishing, sailing, tug, Class B, AtoN, base station), plus MMSI, callsign,
  IMO, navigation status, position, motion, range/bearing, CPA/TCPA,
  destination and ETA. Under-way targets get bow/stern foam and underwater
  flow streaks scaled by SOG, while moored vessels stay calm.
- **CONSOLE** — decoded message log with time, channel, type and MMSI.

CPA/TCPA is calculated for a stationary shore station; targets that are
opening out show `T--` rather than a false zero. A target with CPA below
0.5 NM and TCPA below 10 minutes turns red, sits inside the guard ring and
beeps once every 5 seconds.

### NMEA UDP output

`U` toggles a standard NMEA 0183 feed on UDP port 10110. The output is
`!AIVDM` (single and multipart, with checksums); a message received on both
AIS channels is forwarded once. Point OpenCPN or Signal K at UDP 10110.

```json
"ais": {
  "udp_export": true,
  "udp_host": "255.255.255.255",
  "udp_port": 10110
}
```

Use `127.0.0.1` when the consumer runs on the Cardputer itself, or the
consumer's LAN address if broadcast is filtered. The setting is saved when
`U` is pressed.

AIS reception needs a 162 MHz vertical antenna and plenty of gain; on the
Cardputer Zero / RTL-SDR Blog V4, 49.6 dB worked well while 25–40 dB was too
deaf. The display is a situational view, not calibrated navigation data.

Offline tools:

```sh
./build/ais_replay recording.cu8 --rate 1920000 --nmea
./build/nmea_encoder_test
```


## ACARS aircraft messages

![ACARS message list and detail](../../images/acars.png)

The ACARS page decodes VHF ACARS text messages from aircraft. The decoder is
the bundled `acarsdec` binary at `/usr/lib/zerosdr/acarsdec`. It is
GPLv2-only while ZeroSDR is GPL-3.0, so it is executed as a separate process
and its JSON output is read over loopback UDP; no code is linked into the
application.

`Enter` opens a message, `↑`/`↓` select or scroll, `←`/`→` step to the
previous/next message, `R` restarts the decoder, and `H` shows every key.

ACARS frequencies depend on the region. `131.550 MHz` is the common primary
channel; `129.125` carries a large share of the traffic in some regions, and
the defaults also listen on `131.725` and `131.825`. Override them
in `~/.config/zerosdr/config.json`:

```json
"acars": {
  "channels": [131.550, 131.725, 131.825],
  "gain": 40,
  "udp_port": 5556
}
```

The three default channels span 275 kHz; the decoder runs at 1.536 Msps and
covers them with one tuner setting. ACARS traffic is much sparser than AIS,
so the page can sit on `WAITING FOR ACARS` for a while between messages.
Use a VHF antenna; a quarter wave at 131 MHz is about 57 cm.

Each row shows time, flight, registration, label, payload tag and the first
line of text; `Enter` opens the full message with word wrapping and scrolling.
The detail view also spells out the usual meaning of the label (`H1`
position/weather, `Q0` link test, `5Z` airline-defined, ...) and shows the
sublabel, block id, message number and channel. Airline-specific labels are
hints, not authoritative decodes.

Payload tags classify what the text looks like: `POS` position report, `ATS`
ARINC 622 datalink, `ADSC` ADS-C contract, `SYS` media/system advisory, `TXT`
free text and `---` empty payload (link test or uplink acknowledge). A
`DECODED` block above the raw text shows what could be recovered reliably:
latitude/longitude, departure/arrival airport, report time and an explicit
`ALT` altitude. The raw text is always shown and is never replaced by a guess;
formats that need airline tables (POX tail fields, ARINC 622 internals,
ADS-C binary payloads) are left as text.

When a message decodes a position, a full-width **MAP** flows directly below
the message text, like a web page: `UP`/`DN` scrolls the whole document and a
thin scrollbar on the right shows the position. The map keeps its normal tile
colours (no line-art filtering) and is drawn over the paper background; the
first view downloads the patch and shows `MAP LOADING...` until it arrives.
A small top-down aircraft silhouette with a dark halo marks the reported
position at the centre of the map.
It is requested at zoom 13 and drawn 1:1, about 5.8 x 1.8 km around the
position, so street names and roads are readable on the 320 px panel.

Frames the ACARS link layer repeats are merged into one row with an `xN`
counter, and multi-block messages (`msgno` suffix A, B, C ...) are reassembled
into a single text before display. `MULTI` marks a message built from more
than one block.

Airport codes are resolved locally against a filtered OurAirports extract
installed at `/usr/share/zerosdr/airports.csv` (public domain). The detail
view adds a city line such as `BEIJING > SHENZHEN`, and the list shows the
route or the coordinates instead of the raw position text. Airports outside
the table keep their ICAO code. The extract is generated with
`tools/build_airports_csv.py`; the upstream dump is described in
`data/airports-README.md`.

Messages are appended to daily JSONL files under
`~/.local/share/zerosdr/acars/` (`YYYY-MM-DD.jsonl`, one object per line), so
the log is split by date and survives restarts. The list reloads the newest
500 messages and inserts a date header whenever the day changes.


## APRS station tracking

ZeroSDR decodes APRS itself; no TNC or `direwolf` is required. It tunes the
APRS frequency at 1.2 Msps, FM-demodulates in software and runs the Bell 202
AFSK (1200 / 2200 Hz), NRZI, HDLC and CRC-16/X.25 chain in a dedicated
thread. RTL-SDR hardware cannot transmit, so the page is receive-only: it
shows stations, weather and messages but never sends.

Select **APRS** in the `Tab` page menu. `Enter` cycles LIST → MAP → DETAIL →
CONSOLE; `↑`/`↓` zoom the detail/map view, `+`/`-` scroll the detail
text, `←`/`→` select a station and `H` shows every key. `T` cycles the three common frequencies (144.640 / 144.800 /
144.390 MHz) and clears the station table.

| LIST | MAP |
| --- | --- |
| ![APRS station list](../../images/aprs-list.png) | ![APRS map](../../images/aprs-map.png) |
| **DETAIL (map + track)** | **CONSOLE** |
| ![APRS detail view](../../images/aprs-detail.png) | ![APRS packet console](../../images/aprs-console.png) |

The weather block lists every field (wind, gust, temperature, humidity,
pressure and the three rain totals) and scrolls with `↑` / `↓`:

![APRS weather fields](../../images/aprs-weather.png)

- **LIST** — callsign, type, speed, course, distance and age, most recently
  heard first. Stations without a decoded position sort by the same rule. A
  callsign dims after 30 minutes without a packet and is removed after seven
  days.
- **MAP** — north-up PPI with the cached map background, four range rings
  and compass ticks. Moving stations are triangles oriented by course,
  weather stations squares and messages circles. The selected station gets
  a crosshair, a callsign label and a connected track line, while other
  stations keep faint trail dots. `Up` / `Down` zoom from 1 to 200 NM
  (starts at 25 NM).
- **DETAIL** — a map/track panel on the left and a scrollable station
  column on the right. The panel is centred on the station's track (or its
  latest position), with the track and start/latest markers. `Up` / `Down`
  zoom the map, `+` / `-` scroll the text, and `Left` / `Right` change
  station. The text lists position, range/bearing, speed/course, altitude,
  age, packet count, symbol type, destination/path, the full weather block
  and the comment.
- **CONSOLE** — two lines per packet: time/source/type and the decoded
  fields (position, speed/course/altitude, weather, message or status).

The APRS symbol table is decoded instead of showing the raw character.
The list has a `TYP` text column (`CAR`, `TRK`, `AIR`, `SHP`, `WX`, `DIG`,
`IGT`, `HOM`, `ANT`, ...) and the detail spells the type out
(`House / QTH`, `Weather station`, `iGate / gateway`, ...).

Weather reports are decoded field by field: wind direction/speed, gust,
temperature, humidity, pressure and rain in the last hour, last 24 hours
and since midnight. The detail column shows all of them with units; the
console summary shows the main values. Positions and tracks are labelled
with units throughout (`NM`, `KN`, `FT`, `DEG`, `MPH`, `HPA`, `MM`).

The DETAIL track panel keeps the recent track of the selected station:
it is drawn on the map, marks the start with a circle and the latest
position with a course arrow, and shows the track length, duration, point
count (`TRK 0.6NM 1MIN 5PTS`). Up to 120 positions from the
last two hours are kept; a new point is added when the station moves more
than about 13 m, so GPS jitter does not fill the history. The same track is
drawn as a line on the MAP view, with older segments dim and the newest
part amber. The selection follows the callsign, not the row number, so it
stays on the same station while new stations appear and the list re-sorts
by last update.

Every decoded packet is appended to a daily history file under
`~/.local/share/zerosdr/aprs/` (`YYYY-MM-DD.jsonl`). On startup the last
seven daily files are replayed into the station table and console, so
stations, recent tracks, weather and the packet log survive a restart. The
files are pruned after seven days, and the in-memory station table follows
the same one-week retention (dimmed after 30 minutes).

The decoder handles uncompressed and compressed positions, Mic-E (the format
used by most Kenwood/Yaesu mobile trackers), messages (receive-only) and
positionless weather reports. A station that only sends weather or status
packets keeps its last known position.

The frequency and gain live in `~/.config/zerosdr/config.json`; `+`/`-` and
`G` change the gain from the page and save it immediately:

```json
"aprs": {
  "frequency": 144640000,
  "gain_tenths": 400,
  "agc": true
}
```

`144.640 MHz` is the common APRS frequency in China; Europe uses 144.800 and
North America 144.390. A 2 m vertical or a 144/430 dual-band antenna works
better than the AIS 162 MHz antenna. APRS traffic is sparse compared with AIS,
so the page can sit on `WAITING FOR APRS` between packets.

An offline replay tool shares the native decoder:

```sh
./build/aprs_replay recording.cu8
```


## Wideband spectrum page

`Tab` opens the page menu (SDR, Spectrum, RFI, ADSB, ACARS, with RADAR,
AIS, APRS and Scanner on the second row). The spectrum page is a
swept analyzer in the style of qspectrumanalyzer: it retunes the RTL-SDR
across a user supplied range, stitches the slices into one wide spectrum and draws a yellow trace
with a waterfall below it. The RTL-SDR V4 range is 24–1766 MHz.

On first use it asks for START and STOP in MHz. Use the digits and `.`,
`Up`/`Down` to switch fields and `Enter` to accept each field; the range is
saved to the `spectrum` section of `~/.config/zerosdr/config.json` and
reused afterwards.

`←`/`→` pan, `↑`/`↓` zoom, `Enter` resets the span, `R` edits the range and
`H` shows the key list.

Notes:

- Each slice uses a 1.024 MHz sample rate and the middle ~0.78 MHz, with a
  15 ms retune settling time; one step takes roughly 20 ms.
  A 20 MHz range sweeps in well under a second, 100 MHz in a few seconds.
- Wide bins are about 2 kHz; zooming in shows them one bin per pixel.
- The wideband page always uses the tuner's automatic gain (AGC). Fixed
  manual gain amplifies the RTL-SDR's 28.8 MHz clock spur, so it is not
  offered here; use the SDR page's gain control if you need it.
- `Space` toggles display smoothing: a median filter over about 1 MHz of the
  drawn trace, mixed 50/50 with the raw trace. It knocks narrow clock spurs
  down and makes broad signals stand out, while keeping some of a real narrow
  signal. The captured bins, max hold and its decay are not changed; only the
  trace and the new waterfall row are filtered. The status bar shows `SM`
  while it is on.
- Max hold is on by default (red envelope); `P` toggles it and clears the
  stored peaks. The envelope decays at 1.5 dB/s
  (`spectrum.max_hold_decay_db_s`; set 0 to hold forever), so stale peaks
  fall away while a persistent signal keeps refreshing its level.
- `M` cycles the waterfall palette: CLASSIC, DEFAULT, TURBO, INFERNO,
  VIRIDIS and PLASMA. The choice is saved as `spectrum.theme` and restored
  on the next start.
- `L` toggles peak labels: the strongest local maxima in the visible trace
  are tagged with their frequency in MHz (up to three, kept apart so the
  labels do not overlap). The choice is saved as `spectrum.peak_labels`.
- The waterfall window is cleared when you pan or zoom so stale history from
  another part of the band is not shown.
- The page stops the SDR capture when you leave it, releasing the dongle for
  the SDR and ADSB pages.


## 2.4 GHz analyzer (ESP32)

`Tab` → **2.4 GHz**. Uses an ESP32-S3 board with the
[ESP-SDR](https://github.com/ESPARGOS/esp-sdr) firmware instead of the RTL-SDR.
The chip computes the FFTs itself and sends finished spectra, so the page shows
16, 40 or 80 MHz at once without sweeping. It is a display-only mode: there is
no audio and nothing is decoded.

Flash the board with the ESP-SDR
[browser installer](https://espargos.net/espsdr/app/flash.html) and connect its
**native USB** port (marked `USB`, not `UART`). The page finds the board by its
USB ID (303a:1001) and reconnects after an unplug. The RTL-SDR can stay
connected; without one, press `E` in the "RTL-SDR Not Found" dialog to start
directly on this page.

| Key | Action |
|-----|--------|
| `←` / `→` | Tune by 2, 5 or 10 MHz, depending on the span |
| `↑` / `↓` | Span 16 / 40 / 80 MHz |
| `0`–`9`, `Enter` | Tune to a frequency in MHz (1850–2850) |
| `Enter` | Whole 2.4 GHz band (2442 MHz, 80 MHz span) |
| `G`, `+` / `-` | Automatic / manual gain, manual gain index |
| `D` | Detector: peak (short bursts stay visible) or mean power |
| `P` | Max hold, decays at 1.5 dB/s |
| `L` | Channel marks: Wi-Fi, Zigbee, BLE advertising, off |
| `Space` | Pause |
| `H` | Key list |

Notes:

- `COV` is the share of the signal that went into an FFT. The chip cannot
  analyze everything it receives, so single short bursts can be missed.
- Levels are dBFS, not dBm: the gain is not calibrated. The default is a manual
  gain index of 50. Automatic gain settles on Wi-Fi packets, which raises the
  noise floor and makes levels jump.
- The three FFT bins around the center frequency are interpolated to hide the
  receiver's own carrier leakage. Retune slightly to look at that spot.
- The tuner only works from about 1850 to 2800 MHz. Outside that the display
  still moves, but it does not show the selected frequency.
- Strong signals just outside the span can appear mirrored at its edges.
- Settings are stored in the `esp32` section of the configuration. Set
  `esp32.port` to a device path if the automatic search picks the wrong board.

## Drones (Remote ID)

`Tab` → **Drones**. Shows drones that broadcast
[Open Drone ID](https://github.com/opendroneid/opendroneid-core-c) (ASTM F3411,
EN 4709-002) over Wi-Fi or Bluetooth: ID, position, height, speed and the
pilot's or takeoff position, if sent. The RTL-SDR is not needed. There are two
sources, used together when both are present:

- A classic ESP32 board such as the ESP32-WROOM-32D: Wi-Fi and Bluetooth.
- The built-in Bluetooth, through BlueZ: Bluetooth only. **Many drones broadcast
  over Wi-Fi only and are invisible without the ESP32.**

For the ESP32, flash the board with the firmware in
[firmware/remote-id-receiver](../../firmware/remote-id-receiver/README.md) and
connect it over USB. The page tries the USB serial ports until one answers and
reconnects after an unplug. Without an RTL-SDR, press `E` in the "RTL-SDR Not
Found" dialog.

| Key | Action |
|-----|--------|
| `↑` / `↓` | Select a drone |
| `Enter` | Details, and back |
| `B` | Built-in Bluetooth on / off (remembered) |
| `Backspace` | Clear the list |
| `H` | Key list |

Notes:

- The map is centered on the observer position of the ADSB page. Without one it
  is centered on the selected drone's pilot. North is up and the range follows
  the drones; the square marks the pilot.
- `WI-FI` and `BLE` count everything the ESP32 hears, `BT` what the built-in
  Bluetooth reports. If they rise while the list stays empty, reception works
  but no drone nearby sends Remote ID.
- A drone heard by both sources is listed once.
- Scanning can disturb Bluetooth audio; press `B` in that case. The page never
  switches the Bluetooth adapter on by itself.
- Many small and older drones do not broadcast at all. Neither source receives
  Bluetooth 5 long range, and the ESP32 does not receive 5 GHz Wi-Fi.
- The broadcasts are not checked for authenticity and can be forged.
- Drones disappear ten minutes after their last message.
- While searching, the page opens each USB serial port at 460800 baud. If
  another device is disturbed by that, set `drones.port` to the receiver's
  device path.

## HF weather fax

![Weather fax page with the panadapter and the tone meters](../../images/fax-page.png)

`Tab` → **FAX** (second row). Receives HF radiofax charts (IOC 576, 120 lpm)
from stations such as XSG (Shanghai), JMH (Tokyo) and HLL2 (Seoul). Tune
**1.9 kHz below** the published carrier: the decoder mixes the 1900 Hz
subcarrier out of the 288 kHz IQ, discriminates it to 12 kHz video and samples
1810 px per line.

| Key | Action |
|-----|--------|
| `ENTER` | Start now (random line phase) / stop and save |
| `R` | Clear the chart, back to WAIT |
| `S` | Save the image without stopping |
| `ESC` | Back to the SDR page (an unsaved chart is saved first) |
| `L` | Preset list (arrows, `ENTER` to tune, `D` deletes a custom entry) |
| `1`-`0`, `P` | Quick presets / cycle all presets |
| `U` | Store the tuned frequency as a custom preset |
| `←`/`→` | Fine tune 100 Hz |
| `+`/`-`, `G` | Gain, AGC |
| `↑`/`↓` | Shift the chart phase (auto-aligned after a few lines) |
| `I` / `M` | Quarter-turn the chart for stations that drum it rotated |
| `A` | Re-run the automatic line-phase alignment |
| `Shift`+`Z` | Show or hide the panadapter strip |
| `H` | Key help |

- **Panadapter**: 4096-point FFT over ±8 kHz plus a 26-line waterfall, with the
  +1.9 kHz carrier marked. `SNR` and `OFF` (carrier offset) tell you whether the
  signal is worth waiting for before the chart starts.
- **Automatic start** on the APT 300 Hz tone, phasing lock, then the image;
  a 450 Hz stop tone or 2400 lines ends the chart. While it arrives the chart
  keeps the full line width and, once it fills the area, scrolls upwards line
  by line instead of shrinking; the saved PNG always holds the whole chart. Charts are saved to
  `~/.local/share/zerosdr/fax/fax_12.6274MHz_YYYYMMDD_HHMMSS.png` and the page returns to
  WAIT four seconds later, so back-to-back charts are received unattended.
- Charts that are already on the air have no start tone: press `ENTER` to join,
  then `A` (or `↑`/`↓`) to align the rows.

![Weather fax receiving a 48 h forecast chart](../../images/fax-receiving.png)

[![FWEA024 XSQ 24 h wave forecast chart saved by the page](../../images/wefax-decoded-thumb.png)](../../images/wefax-decoded.png)

*Click the thumbnail for the full size chart.*

## DAB and DAB+ digital radio

![DAB channel scan](../../images/dab-scan.png)

Connect an RTL-SDR and a VHF Band III antenna. Open **DAB+** from the second
row of the `Tab` page menu.

| Key | Action |
| --- | --- |
| `S` | Scan for terrestrial DAB and DAB+ stations |
| `M` | Enter a single centre frequency in MHz, such as `225.648`, then press `Enter` to scan it |
| `↑` / `↓` | Select a station |
| `Enter` | Play the selected station |
| `Space` / `Esc` | Stop playback or cancel the scan |

On a Cardputer Zero, `SYM`+`M` opens the frequency entry.

The scan covers Band III blocks 5A–13F, including the N offsets, and the
alternative Chinese and Korean frequency rasters. Reception depends on local
transmissions, antenna and signal conditions. ZeroSDR decodes terrestrial
Mode I DAB and DAB+ audio and saves the list in `~/.config/zerosdr/config.json`.
A complete band scan can take several minutes. A single-frequency scan updates
the entries on that frequency. Install `fonts-noto-cjk` for East Asian labels.

The [bundled welle.io backend](../../vendor/welle/README.md) decodes the broadcast
and ZeroSDR plays it through ALSA. Reception works offline.


## Scanner page

![Scanner with a live signal list](../../images/scanner.png)

`Tab` → **Scanner** (second row, after AIS/APRS). An amber,
tape-deck styled scanner, always drawn in the paper RETRO look, built for
finding signals with as few key presses as possible.

- The top strip shows the scanner state (`SCAN`, `LOCK`, `HANG`, `HOLD`),
  how many signals are live, battery and clock.
- The list shows every signal heard in the last 30 s, highest frequency at
  the top: its ID, a 20 s activity history, its position on the band scale
  and a frequency tag. The tuned one is filled in, with RF (SNR) and AF
  (audio) meters; the others show their SNR and how long they have been on
  or how long ago they were last heard.
- The big frequency and the `OSC` audio scope sit at the top; a sweep strip
  below them shows `SWEEP n%`, `NEXT IN n.ns` or `HOLD SNR.. n.ns` with a
  progress bar. The list of signals is in the middle.
- The bottom strip shows range, preset, gain, threshold, hang time, noise
  floor and the number of lockouts.

How it scans: the range is swept in ~0.8 MHz slices (a 19 MHz airband sweep
takes about 0.6 s). After each sweep the scanner tunes to the strongest new
signal and plays it. When its carrier stops for the hang time (`T`, default
2 s) it jumps to another signal it can still hear nearby, or resumes sweeping.
The listening window also keeps neighbouring signals in the list up to date.

| Key | Action |
|-----|--------|
| `Space` | Hold the tuned frequency / resume scanning |
| `Enter` | Skip this transmission (ignored for 15 s) |
| `↑` / `↓` | Pick a signal from the list and hold it |
| `←` / `→` | Threshold −/+ 1 dB; with USB/LSB, fine tune −/+ 100 Hz |
| `L` | Lock out the tuned frequency (or restore it) |
| `Backspace` | Clear all lockouts |
| `D` | Mode AM / NFM / USB / LSB / FM |
| `Fn+B` | USB/LSB bandwidth (2.4 / 2.7 / 3.0 kHz) |
| `G` | Gain: AUTO, then roughly 10/20/30/40/50 dB |
| `T` | Hang time 0.5 / 1 / 2 / 3 / 5 / 10 s |
| `M` | Mute |
| `R` | Range editor: presets, ALL, add your own |
| `H` | Key list |

`R` opens the range editor. On the PRESET line `←`/`→` cycle through:

- **ALL**: sweeps every preset in turn, each with its own mode and channel
  step, and parks on whatever it finds. The bottom strip shows
  `ALL n PRESETS` and the preset currently being swept or listened to.
- The built-in presets: AIR 118–137 AM, MARINE, 2M HAM, 70CM HAM, PMR446,
  FRS/GMRS, NOAA WX, 80M LSB, 40M LSB, 20M USB, 2M SSB and FM BC
  (87.5–108 MHz, 100 kHz raster). The RTL-SDR Blog V4 can tune the HF
  presets directly.
- Your own presets (`USER 1`, `USER 2`, ...). `Backspace` twice on the
  PRESET line deletes the one shown.
- **+ ADD NEW**: fill in START/STOP, MODE and STEP below, then `Enter` saves
  them as the next `USER n` preset and starts scanning it. Up to 16 can be
  saved; a range identical to an existing preset is refused.

`↑`/`↓` move between PRESET, START, STOP, MODE and STEP. START/STOP take
digits and `.`; MODE (AM/NFM/USB/LSB) and STEP (1–25 kHz) change with
`←`/`→`.
Editing a preset's values without + ADD NEW scans them as a one-off custom
range. `Enter` starts scanning, `Esc` leaves without changes. In ALL mode `D`
does nothing, since each preset brings its own mode. Everything, including
your presets and lockouts, is saved in the `scanner` section of
`~/.config/zerosdr/config.json`.

Notes:

- Detection uses a 1 kHz FFT, averaged and compared with the slice's noise
  floor. Frequencies are snapped to the preset's channel raster (5 kHz by
  default, 6.25 kHz for PMR446, 12.5/25 kHz for the marine and weather
  presets).
- The tuner's DC spike is masked, and alternate sweeps are offset by half a
  slice so nothing hides under it. Weak mirror images of strong signals
  (a direct-conversion artefact) are dropped.
- Steady carriers on multiples of the dongle's 28.8 MHz crystal (144.000,
  432.000 MHz, ...) are generated inside the RTL-SDR and are ignored.
- FM (WFM) uses a 256 kS/s wide channel (110 kHz filter) and the SDR page's
  FM discriminator/deemphasis; it is mono, with the usual 50 µs deemphasis.
  The scanner finds the station peak and plays it; use manual gain if a
  strong transmitter overloads the front end.
- USB/LSB reuse the SDR page's Weaver demodulator: the channelizer feeds it
  64 kS/s complex samples, so there is only one SSB implementation. In SSB
  the scanner still parks on carriers, but voice is best found in a known
  band (7.050–7.070, 14.2–14.3) with the raster at 1 kHz; `←`/`→` shifts the
  demodulator in 100 Hz steps after locking (`F+200` in the readout).
- While listening, the dongle is tuned 200 kHz below the signal and the
  channel is filtered and demodulated in software, so neighbouring channels
  and the DC spike do not leak into the audio.
- A carrier that never stops (a birdie or a broadcast) keeps the scanner
  parked: press `L` to lock it out, or `Enter` to skip it for now.
- The page stops the SDR capture when you leave it, like the spectrum page.

## Satellite passes (SAT)

![Satellite pass list](../../images/sat-page.png)

`Tab` → **SAT** (third row, after DAB+). The page downloads the Celestrak
*amateur* and *weather* TLE groups over Wi-Fi, caches them in
`~/.cache/zerosdr/tle/amateur.txt` and refreshes it once a day. Every satellite
is propagated with the built-in near-Earth SGP4 (Vallado), and the list shows
the next pass within 24 hours, soonest first: time to AOS (`now` while the
pass is in progress), peak elevation and the AOS compass point. A small amber
dot (`*` in RETRO) marks passes that are sunlit at the peak, i.e. visible
against a dark sky.

In MODERN the SAT page uses the same graphite panel and IBM Plex Mono as
Settings and ADSB: cyan selection bar, amber values, a slim scroll position
and a header with the satellite count and TLE age. RETRO keeps the paper list
and the older radar-style sky and track views.

| Key | Action |
|-----|--------|
| `↑`/`↓` | Select a satellite |
| `Enter` | Toggle the list and sky views |
| `T` | Track the selected satellite (takes the RTL-SDR) |
| `I` | Sky view: heading-up / fixed north (compass) |
| `0` | Sky view: zero the compass (point the top edge north) |
| `S` | Download fresh TLEs (Wi-Fi) |
| `H` | Key help |
| `ESC` | Sky / track: back to the list; from the list: page menu |
| `Tab` | Page menu |

In MODERN the sky view is drawn on the graphite panel with cyan elevation
rings, a cyan pass track, cyan AOS/LOS squares, an amber diamond at the peak
and a green square for the current satellite position. RETRO keeps the ADSB
radar scope style (following `radar.theme`). The horizon is the solid rim, the
dashed rings are 30° and 60° elevation, ticks run around the rim and the
N/E/S/W labels ride on the compass rose. The right column lists AOS / MAX /
LOS in UTC, the pass duration and whether the peak is in sunlight, counts
down to AOS and draws the AOS→LOS timeline with the peak marked. During a
pass it adds live azimuth, elevation and range.

The scope is heading-up by default, using the same BMI270 + BMM150 compass as
the ADSB radar (the heading is shared, not read twice). The top-right of the
status bar shows the current `HDG` and the `I NORTH` shortcut; `I` switches
between heading-up and fixed north. Without an IMU the scope stays north-up.

![Pass sky view](../../images/sat-sky.png)

- Receive only: the RTL-SDR cannot transmit.
- The observer position is the shared one from Settings → POSITION & MAP,
  the same one ADSB, AIS and APRS use.
- Offline, the last cached TLE file keeps the page working; the footer shows
  `update failed (offline)` when the download fails.
- Only passes at least 10° above the horizon are listed. Orbits with a period
  of 225 minutes or more (geostationary weather satellites) are outside this
  near-Earth SGP4 model.

### Tracking a pass

Press `T` in the list or the sky view. The page stops the SDR / ADSB capture,
takes the dongle, tunes the downlink and demodulates it at 1.024 Msps. The
track screen shows the Doppler-corrected receive frequency (large), the
nominal downlink and the current offset, live azimuth / elevation / range /
range rate, the mode, gain and system volume, an audio level bar and the pass
timeline with the time to LOS.

![Tracking a pass](../../images/sat-track.png)

A built-in table covers the common birds: ISS, SO-50, AO-27, AO-85 (FOX-1A),
AO-91 (FOX-1B), AO-92 (FOX-1D), PO-101, TEVEL, and the linear transponders
AO-7, FO-29, RS-44, AO-73, XW-2A…2F, CAS-4A/4B, EO-88. Anything else can be
entered by hand: type the MHz value with the number keys and the dot, then
`Enter`. The frequency is remembered per satellite in `sat.frequencies` in the
config file, and choosing a table entry also stores it.

| Key | Action |
|-----|--------|
| `T` / `Enter` | Stop tracking and release the dongle |
| `L` | Track: open the LRPT image; image: back to the track |
| `U` | Track: discard the LRPT recording (no decode); image: delete the kept IQ |
| `D` | Demodulation: NFM 12.5 kHz → USB 2.7 kHz → AM 10 kHz |
| `P` | Doppler correction on/off (tunes every 1 s in ≥40 Hz steps) |
| `Space` | Mute / unmute |
| `A` | Audio AGC |
| `+` / `-`, `G` | Manual gain / hardware AGC |
| `0`-`9`, `.`, `Enter` | Set the downlink (MHz), saved per satellite |
| `H` | Key help |

- The system volume (`Fn`+`D`/`S`) is the audio volume; the page mirrors the
  sink percentage.
- Stopping, leaving the page or pressing `ESC` releases the dongle; the SDR
  page re-opens and retunes it when you go back.
- `Fn`+`P` screenshots, `Tab` opens the page menu as everywhere else.
- The big receive frequency is drawn in IBM Plex Mono, matching the rest of
  the SAT page; the old JetBrains Mono fallback is no longer used here.
- `LVL` is the IQ RMS in dBFS with a white peak marker, so noise sits around
  -35 dB and a signal stands out; hardware AGC compresses it, so use `G` for a
  meaningful manual-gain reading.
- GreenCube (IO-117) orbits at about 6000 km, so its passes can last an hour;
  most amateur birds are up for 8-15 minutes.

### Meteor-M LRPT (weather images)

The old NOAA APT service ended in August 2025; the 137 MHz weather images now
come from the Meteor-M satellites as **LRPT**, a digital QPSK signal. The SAT
catalogue includes the `weather` group, so Meteor-M2 3/4 (137.900 MHz) appear
next to the amateur birds.

Pressing `T` before the pass does not record noise: it opens a live preview of
the band (spectrum, waterfall, `LVL` and the AOS countdown), tagged `PREVIEW`
in the status line, so the antenna and the receiver can be checked while the
satellite is still below the horizon. No IQ file exists yet; the recording
starts by itself 20 seconds before AOS (a pass that is already over is
refused). `T` or `ESC` cancels the preview and releases the dongle. During or
after the recording `U` discards it without running SatDump.

The raw 8-bit IQ at 288 ksps is written into
`~/.local/share/zerosdr/lrpt/<satellite>_<date>_<time>.cs8` (about 350 MB for a
ten-minute pass). The track screen shows `LRPT REC` and the file size; audio is
not used.

Both in the preview and while recording the track screen shows a live ±144 kHz
spectrum and waterfall around the tuned frequency, plus the `LVL` meter in dBFS with a peak marker and
the AOS/LOS countdown in the top-right corner. The LRPT signal appears as a
wide hump in the spectrum and a bright band in the waterfall; a flat noise
floor means the antenna or the pass is not delivering signal.

When tracking stops (LOS, `T` or `ESC`) the page runs **SatDump** on the file:

```
satdump meteor_m2-x_lrpt baseband <file>.cs8 <outdir> \
    --samplerate 288000 --baseband_format cu8
```

and opens the largest decoded image in the LRPT view (`L`). The image/JSON
products stay in the out directory next to the recording. The recording is
deleted only after an image has been produced, unless `sat.lrpt_keep_iq` is
true; a silent pass keeps its file so it can be decoded again or copied to a
PC. On the Zero 2W the decode takes a while (SatDump is CPU heavy); the page
keeps running while it works.

- A 137 MHz turnstile, V-dipole or QFH is recommended. A 2 m/70 cm vertical or
  a 50 cm telescopic whip can work on high passes (the satellite is circularly
  polarised, so a linear antenna loses ~3 dB and fades); the YouLoop HF loop is
  not suitable at 137 MHz.
- `satdump` is a Recommends of the package; without it the page still records,
  and the same command can be run on a PC.
- The LRPT image is the raw RGB composite (no map overlay yet).

## Settings

![Settings page](../../images/settings.png)

`Tab` → **Settings** (last tile). In MODERN it is a graphite panel set in
IBM Plex Mono, with a cyan selection bar, amber values and pill switches for
the page list; RETRO uses the amber paper sheet. Everything is stored in
`~/.config/zerosdr/config.json`.

| Section | Items |
|---|---|
| SYSTEM | Backlight (`←`/`→`), Theme: MODERN / RETRO |
| POSITION & MAP | Latitude / Longitude (`ENTER` edits, ADSB / AIS / APRS / SAT share them), map source |
| REGION | APRS frequency preset (China 144.640 / Europe 144.800 / US 144.390) |
| MENU ITEMS | `ENTER` hides or shows that page in the `Tab` menu |
| ABOUT | Firmware version |

- Hidden pages are listed under `menu.hidden`; the remaining tiles flow up to
  fill the gap, five per row. **Settings itself can never be hidden**, and the
  there is no separate RADAR tile: the radar lives inside ADSB (Enter cycles
  radar -> detail -> list).
- **Theme** switches the whole UI between MODERN and RETRO (stored as
  `ui.theme`). Retro draws the text pages as dark ink on paper: amber for
  Scanner and ACARS, green for the APRS list/console, cyan for the AIS
  list/console, amber for the ADSB list, cool grey for the SAT list, amber for Settings too (with a reverse-video title bar in IBM Plex Mono).
  The MODERN SAT page also uses the graphite panel and IBM Plex Mono.
  The MODERN Settings page also uses IBM Plex Mono, on graphite with amber
  values and cyan selection.
  Retro also uses IBM Plex Mono for the lists and the big readouts and
  B612 Mono (the Airbus cockpit face) for ACARS and the ADSB status bar,
  falling back to the bitmap fonts when the packages are missing.
  Instrument pages (SDR,
  ADSB radar/PFD, AIS plot/dossier) keep their phosphor look in both themes;
  RETRO also keeps the old radar-style SAT sky/track and image views. Spectrum,
  RFI and FAX follow the theme: RETRO
  draws them on the amber sheet with ink traces, thermal waterfalls and
  reverse-video status bars. The FAX page follows the switch: RETRO
  gives it amber paper with a thermal-grey waterfall and a paper/ink duotone
  chart; MODERN keeps the dark instrument palette. The Scanner always uses
  the amber paper style; its old dark phosphor mode and the `I` inverse-video
  key are gone.
- The map background is always on; only its source can change.
- `ESC` returns to the SDR page.
