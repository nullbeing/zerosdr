# Keys and shortcuts

> A short `ESC` on any page opens the page menu; keep holding it for two
> seconds to quit. Inside a detail view or help overlay it closes that first.

> Hold `↑`/`↓` to repeat: after 400 ms the key repeats 8 times a second,
> speeding up to 16 times a second. Works on every page and in the `Tab` menu.

[Back to the README](../../README.md)

## Keyboard controls

### Press `H` first

`Tab` opens a translucent page menu: `←`/`→` (or `Tab`) select a page,
`↑`/`↓` move between the rows (SDR page row, RADAR / AIS / APRS / FAX /
Scanner on the second, DAB+ / SAT / Settings on the third), `Enter` opens it,
`Esc` closes the menu. The RADAR tile jumps straight into the ADSB radar view.

The SDR page has a built-in reference:

```text
H          open / close the overlay
← / →      switch between the key list and the settings tab
↑ / ↓      select a setting
Enter      change the selected setting
```

### Cardputer Zero keymap

The TCA8418 keyboard is detected automatically (`tca8418c`). Plain
`F`/`Z`/`X`/`C` act as arrow keys, `Fn` combinations emit the standard special
codes, and plain letters are used for the SDR controls.

| Key | Action |
|-----|--------|
| `Z` / `←` | Tune down |
| `C` / `→` | Tune up |
| `F` / `↑` | Gain up |
| `X` / `↓` | Gain down |
| `Alt`+`Z`/`C` | Coarse tune (step × 10) |
| `0-9` `.` | Direct frequency input (MHz) |
| `Enter` | Apply frequency |
| `Backspace` | Delete last digit |
| `Esc` | Cancel input / back |
| `P` | Frequency memories (`S` save, `Enter` recall, `Backspace` delete) |
| `D` | Cycle demodulation mode (FM/NFM/AM/USB/LSB) |
| `B` / `Fn`+`B` | Cycle demodulation bandwidth |
| `Fn`+`D` | System volume up (any page) |
| `Fn`+`S` | System volume down (any page) |
| `S` | Squelch (+5%; hold >0.5 s = 10%, >1.5 s = 25%) |
| `T` | Cycle tuning step (Auto/100/1k/5k/10k/100k/1M) |
| `Space` / `Fn`+`A` | Audio on/off |
| `G` | Hardware AGC on/off |
| `M` | Color theme for spectrum and waterfall |
| `Y` | Display zoom (only spans the sample rate can fill) |
| `Fn`+`P` (F12) | Screenshot (`~/zerosdr_screenshot_*.png`) |
| `H` | Key list, then `→` for settings |
| `Tab` | Page menu (select with arrows, `Enter` opens) |
| `Esc` | Back: close a help/detail view or cancel input |
| `Esc` (hold 2 s) | Quit, with a centered progress prompt |

### Frequency memories

`P` opens a bottom sheet over the waterfall; the spectrum stays visible.
`S` saves the current frequency, demodulation, bandwidth and squelch,
`Enter` recalls the highlighted memory, and `Backspace` deletes it after a
confirmation. Memories are sorted by frequency and named from the band
(`FM`, `AIR`, `2M`, `70CM`, ...). They are stored in the `sdr.memories`
array in `~/.config/zerosdr/config.json`.

The last tune (`sdr.last`) is restored on the next start, including the
demodulation, bandwidth and squelch. A command-line `-f` still takes
precedence over the saved frequency.

### PC keyboard

| Key | Action |
|-----|--------|
| `←` `→` | Tune (Alt = coarse); hold to repeat and accelerate |
| `Alt`+`Z`/`C` | Coarse tune (step × 10) |
| `↑` `↓` | Gain |
| `P` | Frequency memories |
| `D` | Demodulation mode |
| `B` / `Shift+B` | Demodulation bandwidth |
| `Space` | Audio on/off |
| `S` | Squelch |
| `T` | Tuning step |
| `M` | Color theme |
| `Shift+Z` | Display zoom |
| `Shift+R` | FFT size |
| `Shift+S` | Screenshot (PC alias of `Fn`+`P`) |
| `H` | Key list / settings |
| `Tab` | Page menu |
| `Esc` | Back / close |
| `Esc` (hold 2 s) | Quit, with a centered progress prompt |
