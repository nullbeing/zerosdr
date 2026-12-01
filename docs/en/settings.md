# Settings

[Back to the README](../../README.md)

## Settings (`H` → `→`)

Rarely changed options live in the settings tab instead of hotkeys:

| Item | Values | Default |
|------|--------|---------|
| FM de-emphasis | 50 µs (CN/EU/Asia) / 75 µs (US) | 50 µs |
| Audio AGC | On / Off | On |
| FFT size | 256 / 512 / 1024 / 2048 | 512 |
| Sample rate | 48 / 96 / 192 / 384 / 768 kHz, 1.024 / 1.2 / 1.8 / 2.048 / 2.4 MHz | 1.024 MHz |
| First-run guide | `SHOW GUIDE`: reopen it now | — |

The RTL-SDR cannot sample below 225 kHz, so the 48–768 kHz modes keep the
front end at 288 kHz (48/96 kHz), 1.152 MHz (192/384 kHz) or 1.536 MHz
(768 kHz) and decimate with a windowed-sinc low-pass. The selected rate is
what the demodulator and the spectrum use, so a 48 kHz span on 320 px shows
about 150 Hz per pixel and much finer FFT bins than the wide modes. These
rates are intended for AM/SSB/CW on shortwave; selecting one while in FM
broadcast switches to narrow FM automatically.

![48 kHz shortwave view](../../images/sdr-hf-48k.png)

*15.167 MHz AM at 48 kHz: the 320 px span is 48 kHz wide, so each pixel is
about 150 Hz and the axis labels resolve 10 Hz.*

Changing the sample rate resets the display span to the widest level that fits
the new band (1.2 M → 1.0 M, 2.048 M → 2.0 M), so `Y` never appears to do
nothing because the stored span was wider than the captured bandwidth.

All settings live in `~/.config/zerosdr/config.json`. The older
`sdr_settings.json`, `spectrum_range.txt`, `adsb_config.json` and `guide.json`
are imported once on first start and are no longer updated.

### Radar map background

The ADSB radar can fetch a low-detail raster patch and draw it as the scope
background. By default it fills the whole display, with the list and status
bar slightly translucent over it. It is optional, cached and downloaded by a
worker thread, so a slow or missing network never blocks the radar.

Default provider is **Esri World Dark Gray Base**: dark, no text labels and no
API key. Other values for `map.provider`:

| Provider | Notes |
|---|---|
| `esri_dark` | Default. No key, no labels, coastlines/rivers/land. |
| `esri_imagery` | Satellite imagery. No key, but noisier. |
| `osm` | Standard OSM tiles; shown as `OSM DARK` by default. |
| `amap` | Gaode web tiles. WGS-84 is converted to GCJ-02. |
| `carto_dark_nolabels` | CARTO now watermarks keyless tiles; use only with a keyed custom URL. |
| `custom` | Uses `map.url_template` with `{z}`, `{x}`, `{y}`. |

- `L` (or `H` → settings) opens the map source row; Enter on `Map source`
  cycles `ESRI DARK -> AMAP -> OSM -> ESRI DARK` and saves the choice
  immediately.
- By default a 5×5 tile grid is downloaded and cropped to a 1024×1024 patch
  centred on the observer, enough to fill the whole screen. Set
  `full_screen=false` for the older 3×3 / 512×512 patch clipped to the scope
  circle. Patches are cached in `~/.cache/zerosdr/radar_map/`.
- `dim` is the map opacity over the dark radar background (0.1–1.0). The
  Esri dark canvas is lifted with a midtone gamma so coastlines and rivers
  stay visible on the small panel.
- `dark` (optional) inverts, desaturates and blue-tints a light map. It
  defaults to `true` for `amap` and `osm`, so those sources are shown as
  `AMAP DARK` / `OSM DARK`; Esri dark leaves it off. Set `"dark": false` to
  see the original light style.
- `proxy` may be a standard proxy URL such as
  `socks5h://192.168.31.59:1082`; empty means direct or the inherited
  `https_proxy` environment variable.
- The download uses the system `curl` command, so the package depends on
  `curl`.
- Attribution is drawn small at the bottom-right of the scope. Esri, OSM and
  AMap data have their own attribution/usage terms.
- If the download fails, the previous patch (or the plain dark background)
  stays in use. Failed keys back off for 60 seconds.
- Carto's public tiles now require an API key; without one they contain an
  "API KEY REQUIRED" watermark. Use `esri_dark` for a keyless default.


## Demodulation bandwidth presets

**FM (broadcast)**: 200 / 250 / **300** / 400 / 500 kHz
**NFM**: 6.25 / **12.5** / 25 kHz
**AM**: 5 / **10** / 15 kHz
**SSB (USB/LSB)**: 2.4 / 2.7 / 3.0 kHz


## Display zoom levels

`Y` cycles 50k / 100k / 200k / 500k / 1M / 2M / 2.8M / 3.2M, limited to what
the current sample rate can fill.
