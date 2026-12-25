# 安装、硬件与首次启动

[返回 README](../../README.zh-CN.md)

## 硬件要求

![Cardputer Zero](../../images/zerosdr.jpg)

*运行 ZeroSDR 的 Cardputer Zero（M5Stack CM0）。*

- Raspberry Pi 5 / Pi Zero 2W / M5Stack Cardputer Zero（CM0，aarch64）
- RTL-SDR 电视棒（已验证：RTL-SDR Blog V4，RTL2832U）
- 320×170 framebuffer 屏幕（`/dev/fb0`，Cardputer Zero 上还有 `/dev/fb_lcd`）
- 尽量新的 rtl-sdr 驱动（直接影响调谐准确性）
- 可选：[3D 打印的 RTL-SDR V4 支架](#rtl-sdr-v4-支架)


## RTL-SDR V4 支架

这是作者为 RTL-SDR Blog V4 电视棒设计的 3D 打印支架。它把电视棒固定在
Cardputer Zero 背面，接收机和天线接口可以作为一个整体携带，短 USB-C 线从
电视棒绕回设备。

<a href="hardware/rtl-sdr-v4-mount/CardputerZero_RTLSDR_V4_mount.jpg"><img src="hardware/rtl-sdr-v4-mount/CardputerZero_RTLSDR_V4_mount.jpg" alt="装在支架上的 RTL-SDR V4 电视棒" width="320"></a>

可打印的 STL：
[CardputerZero_RTLSDR_V4_mount.stl](../../hardware/rtl-sdr-v4-mount/CardputerZero_RTLSDR_V4_mount.stl)，
需要自备 2 颗 M2×6 mm 螺丝（不含），采用
[CC0 1.0](../../hardware/rtl-sdr-v4-mount/LICENSE) 许可。尺寸和打印说明见
[支架目录](../../hardware/rtl-sdr-v4-mount/)。


## 快速开始（桌面 / 树莓派）

```bash
sudo apt-get update
sudo apt-get install -y build-essential cmake librtlsdr-dev libasound2-dev libpulse-dev libfreetype-dev libglib2.0-dev nlohmann-json3-dev libfftw3-dev libfaad-dev libmpg123-dev curl

cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"

./build/zerosdr                    # 默认：100 MHz、1.024 MS/s、自动增益
./build/zerosdr -f 99300000        # 99.3 MHz FM
./build/zerosdr -s 2048000 -g 20   # 指定采样率和增益
```

在 CM0 上**必须用 Release 构建**：FFT、解调、重采样要在四个小核上实时跑。


## 在 Cardputer Zero 上安装

ZeroSDR 已在 Cardputer Zero 应用商店（AppStore）上架：打开商店搜 **ZeroSDR**
安装即可。在设备终端等价于：

```bash
sudo apt update && sudo apt install zerosdr
```

包里已经带好程序本体、APPLaunch 入口与图标，以及带 RTL-SDR 后端的
`readsb` 解码器，不需要再装别的东西。


## Cardputer Zero 手动部署

推荐直接安装 AppStore / `.deb` 包。手动安装时用 Release 构建，然后复制程序、
wrapper 和启动文件：

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
sudo install -Dm755 build/zerosdr /usr/share/APPLaunch/bin/zerosdr
sudo install -Dm755 share/bin/run-zerosdr /usr/share/APPLaunch/bin/run-zerosdr
sudo install -Dm644 share/APPLaunch/applications/zerosdr.desktop \
    /usr/share/APPLaunch/applications/zerosdr.desktop
sudo install -Dm644 share/images/zerosdr.png \
    /usr/share/APPLaunch/share/images/zerosdr.png
systemctl --user restart APPLaunch.service
```

`run-zerosdr` 会选择 LCD framebuffer 和键盘，复用 APPLaunch 的 PipeWire
会话，并把 ES8389 DAC 保持在 -6 dB。运行只需要标准的 librtlsdr udev 规则，
不需要 root；新系统上请先安装该规则，或把用户加入 `plugdev`。

完整部署与恢复说明见 [cardputerzero.md](../../cardputerzero.md)；构建与打包见
[BUILD.md](build.md)。

构建安装包：

```bash
dpkg-buildpackage -us -uc -b
sudo dpkg -i ../zerosdr_*.deb
```

### 卸载

```bash
sudo rm -f /usr/share/APPLaunch/bin/zerosdr \
           /usr/share/APPLaunch/bin/run-zerosdr \
           /usr/share/APPLaunch/applications/zerosdr.desktop \
           /usr/share/APPLaunch/share/images/zerosdr.png
systemctl --user restart APPLaunch.service
```


## 首次启动

第一次运行会显示一个简短引导（之后可从 `H` → 设置 → `SHOW GUIDE` 重新打开）：

- `H` 打开按键列表与设置
- `Tab` 打开页面菜单：第一行是 SDR、频谱、RFI、ADSB、ACARS，第二行是 RADAR、AIS、APRS、FAX、扫描仪，第三行是 DAB+、SAT、设置；RADAR 快捷入口直接进入 ADSB 雷达视图
- `Enter` 在 ADSB 的 雷达 → 详情 → 列表 之间循环
- `M` 切换 SDR / 雷达配色主题
- 观测点位置：可以手动输入，也可以在检测到 GPS 时自动读取（gpsd 或串口
  NMEA）。手动输入会一直覆盖 GPS，直到在设置里清除位置。编辑器支持负数
  （南纬/西经）：按 `SYM`+`R` 输入减号，再按一次则去掉负号。


## 命令行参数

```text
Usage: zerosdr [options]
  -f <freq>     中心频率（Hz，默认 100000000）
  -s <rate>     采样率（Hz，默认 1024000）
  -g <gain>     增益（dB，默认自动）
  -d <device>   framebuffer 设备（默认 /dev/fb0）
  -k <device>   键盘输入设备（默认自动检测）
  -h            显示帮助
```
