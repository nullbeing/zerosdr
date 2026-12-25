# Drone Remote ID receiver

Firmware for a classic ESP32 board (tested build: ESP32-WROOM-32D) that feeds
ZeroSDR's **Drones** page. It listens for
[Open Drone ID](https://github.com/opendroneid/opendroneid-core-c) broadcasts:

- Wi-Fi beacons on 2.4 GHz channels 1–13 and NAN frames on channel 6
- Bluetooth LE legacy advertising

It cannot hear Bluetooth 5 long range or 5 GHz Wi-Fi, and it never transmits.

```sh
pio run -t upload    # needs PlatformIO
```

The board prints text lines at 460800 baud; the format is described at the top
of [src/main.c](src/main.c). All decoding happens in ZeroSDR.
