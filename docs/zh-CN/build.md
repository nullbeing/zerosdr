# 编译

[返回 README](../../README.zh-CN.md)

## 依赖

```bash
sudo apt-get install -y build-essential cmake librtlsdr-dev libasound2-dev \
    libpulse-dev libfreetype-dev libglib2.0-dev nlohmann-json3-dev \
    libfftw3-dev libfaad-dev libmpg123-dev
```

## 本机编译

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
sudo cmake --install build
```

## 交叉编译（aarch64 / Cardputer Zero）

```bash
sudo apt-get install -y gcc-aarch64-linux-gnu g++-aarch64-linux-gnu libfreetype-dev

cmake -S . -B build-aarch64 -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_SYSTEM_NAME=Linux \
  -DCMAKE_SYSTEM_PROCESSOR=aarch64 \
  -DCMAKE_C_COMPILER=aarch64-linux-gnu-gcc \
  -DCMAKE_CXX_COMPILER=aarch64-linux-gnu-g++ \
  -DCMAKE_FIND_ROOT_PATH=/usr/aarch64-linux-gnu
cmake --build build-aarch64 -j"$(nproc)"

scp build-aarch64/zerosdr pi@<cardputer-ip>:/tmp/
```

## 打包 .deb

```bash
sudo apt-get install -y debhelper devscripts
dpkg-buildpackage -us -uc -b     # 输出到上一级目录
```
