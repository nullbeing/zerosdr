# ZeroSDR

[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](https://www.gnu.org/licenses/gpl-3.0)
[![Platform](https://img.shields.io/badge/platform-Raspberry%20Pi%20%7C%20M5Stack-orange.svg)]()
[![Ko-fi](https://img.shields.io/badge/Ko--fi-Buy%20me%20a%20coffee-ff5e5b?logo=ko-fi&logoColor=white&style=flat-square)](https://ko-fi.com/nu11being)

**简体中文** | [English](README.md)

ZeroSDR 是一个面向小屏幕嵌入式 Linux 与手持设备的开源 SDR 接收程序。频谱和
瀑布直接画进 framebuffer，音频（FM / NFM / AM / USB / LSB）通过 ALSA 输出，
同一根 RTL-SDR 还能当 ADSB、AIS、ACARS、APRS、气象传真、DAB/DAB+ 与 RFI
接收机用，还能用内置 SGP4 预测卫星过境。

![ZeroSDR 页面](images/showcase.png)

## 功能

- 频谱、瀑布与 FM / NFM / AM / USB / LSB 解调，带静噪、音频 AGC、FM 去加重，
  采样率从 48 kHz 到 2.4 MHz
- 宽带扫描频谱（自定义起止、峰值保持、六种配色）与 RFI 底噪对比
- ADSB：按距离排序的列表、带地图的雷达、罗盘航向朝上、带速度/高度带和
  变音器的 PFD 详情
- AIS：原生双通道解码，地图 CPA 警戒圈、船舶档案、控制台与标准 NMEA UDP 输出
- ACARS：报文列表与解码详情（位置、航路、高度），机场名本地解析
- APRS：只收 1200 baud AFSK / AX.25，列表 / 地图 / 详情 / 控制台，支持 Mic-E、
  压缩位置、天气与报文
- 气象传真：频谱与瀑布、SNR 与载波偏移、按起始音自动开图、自动对齐、自动存 PNG
- DAB / DAB+ 数字广播：Band III 扫描、电台列表与立体声播放
- 扫描仪：按频段或预设扫描，列出信号并驻留播放，支持锁定与 hang time
- 卫星：Celestrak TLE、24 小时过境列表、极坐标星空图（标出最高点、实时位置
  与可见过境）、带多普勒修正和音频的过境跟踪，以及 Meteor-M LRPT 录制并用
  SatDump 解出云图（内置近地 SGP4）
- 页面菜单带 RADAR 快捷入口；任意页面有按键帮助（`H`）、设置（`H` → `→`）、
  截图与系统音量

## 安装

```bash
# Cardputer Zero（arm64），自带 APPLaunch 入口与 udev 规则
sudo apt install ./zerosdr_0.5.9_arm64.deb

# 桌面 / 树莓派从源码编译
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j"$(nproc)"
```

插上 RTL-SDR，在 SDR 页按 `H` 看按键，按 `Tab` 打开页面菜单。

## 文档

| 主题 | 文档 |
|---|---|
| 硬件、安装、首次启动、命令行 | [docs/zh-CN/install.md](docs/zh-CN/install.md) |
| 按键、键位表、频率记忆 | [docs/zh-CN/controls.md](docs/zh-CN/controls.md) |
| 页面：RFI、ADSB、AIS、ACARS、APRS、频谱、传真、DAB、扫描仪、卫星 | [docs/zh-CN/pages.md](docs/zh-CN/pages.md) |
| 设置、雷达地图、带宽、缩放 | [docs/zh-CN/settings.md](docs/zh-CN/settings.md) |
| 常见问题 | [docs/zh-CN/troubleshooting.md](docs/zh-CN/troubleshooting.md) |
| 编译与交叉编译 | [docs/zh-CN/build.md](docs/zh-CN/build.md) |
| English docs | [docs/en/](docs/en/) |

## 许可证

GPLv3，见 [LICENSE](LICENSE)。`hardware/rtl-sdr-v4-mount/` 下的 RTL-SDR V4
支架模型单独以 CC0 1.0 发布。

## 致谢

- [rtl-sdr](https://github.com/osmocom/rtl-sdr)、[readsb](https://github.com/wiedehopf/readsb)、
  [acarsdec](https://github.com/TLeconte/acarsdec)、[welle.io](https://github.com/AlbrechtL/welle.io)
- 为 M5Stack Cardputer Zero 设计
