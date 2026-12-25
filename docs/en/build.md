# Build

[Back to the README](../../README.md)


## Prerequisites

Install required dependencies:

```bash
sudo apt-get update
sudo apt-get install -y build-essential cmake librtlsdr-dev libasound2-dev libpulse-dev libfreetype-dev libglib2.0-dev nlohmann-json3-dev git \
    libfftw3-dev libfaad-dev libmpg123-dev
```

## Building from Source

```bash
# Clone the repository (if not already done)
cd zeroSDR

cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"

# Optional install
sudo cmake --install build
```

## Building DEB Package

```bash
# Install packaging tools
sudo apt-get install -y debhelper devscripts

# Build the package
dpkg-buildpackage -us -uc -b

# The .deb file will be created in the parent directory
```

## Cross-compilation for Raspberry Pi Zero 2W

If building on a more powerful machine for deployment on Pi Zero 2W:

```bash
# Install cross-compilation toolchain
sudo apt-get install -y gcc-arm-linux-gnueabihf g++-arm-linux-gnueabihf

# Configure with cross-compilation
mkdir build-armhf
cd build-armhf
cmake -DCMAKE_TOOLCHAIN_FILE=../cmake/armhf-toolchain.cmake ..
make -j$(nproc)
```

## Testing

After building, test the application:

```bash
# Run with default settings
./zerosdr

# Run with custom frequency (FM radio)
./zerosdr -f 100000000

# Run with custom sample rate
./zerosdr -s 2048000 -g 20
```

## Troubleshooting

### RTL-SDR not detected
- Check USB connection: `lsusb | grep RTL`
- Verify rtl-sdr installation: `rtl_test`

### Framebuffer issues
- Check framebuffer device: `ls -l /dev/fb0`
- Verify display is configured correctly

### Permission denied
- Add user to video group: `sudo usermod -a -G video $USER`
- Reboot or log out and back in
