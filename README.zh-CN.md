# ChipCell

[English](README.md) · **简体中文**

**一颗芯片，一个小区。** 运行在 ESP32-S31 上的实验性 LTE 基站。

[快速上手](docs/getting-started.zh-CN.md) · [测试卡写卡](docs/usim.zh-CN.md) · [修改参数](docs/settings.zh-CN.md) · [实测结果](docs/results.zh-CN.md) · [路线图](ROADMAP.zh-CN.md)

关闭手机 Wi-Fi，接入测试小区，打开 `http://172.16.0.1/`。发射 LTE 信号的这颗 S31 负责手机注册，也负责把下面两句话发给手机。

> **Welcome to ChipCell.**
>
> This page came over LTE from one ESP32-S31.

射频收发、LTE 处理和网页服务都在板上完成。本地演示无需外置 SDR、树莓派、网线或独立核心网。默认只提供本地网页，手机提示**无法访问互联网**也可能正常打开。

**默认关闭发射。** 发射版仅限获准且射频隔离的实验环境。复位可能自动开始发射，打开屏蔽箱前请先断电。

[![手机通过 LTE 访问同一颗 ESP32-S31 上的网页。CPU1 控制射频时序，CPU0 处理基带，lwIP 提供网页。底部为十个 TDD 子帧。](docs/figures/architecture.zh-CN.svg)](docs/figures/architecture.zh-CN.svg)

[查看射频链路详图](docs/architecture.zh-CN.md)，从开机校频、下行插值和定时发射，一直看到上行频偏跟踪。

## 从手头的设备开始

| 我有什么 | 第一步做什么 |
| --- | --- |
| ESP32-S31、16 MiB Flash、40 MHz 晶振和一根 USB 线 | [关闭发射编译并上电](docs/getting-started.zh-CN.md)。不需要卡。先看串口有没有 `ChipCell phase=warmup rf=off`。缺少合适的参考信号时，板子会停在 `no_reference`。 |
| B41 手机和一张可编程测试 USIM | 选择 N16R16 构建，准备隔离的 2330.0 或 2624.6 MHz LTE 参考信号。[准备测试卡](docs/usim.zh-CN.md)，[首次配置板子](docs/subscriber.zh-CN.md)，再按[屏蔽箱手机演示](docs/getting-started.zh-CN.md)操作。 |
| 一张 eSIM 或另一块运行 NoModem 的 ESP32 | [先看兼容性](docs/interop.zh-CN.md)。两条路径都待验证。 |
| 已经跑通的设备 | [改网页、换频点或开启以太网](docs/settings.zh-CN.md)。 |

## 目前跑通了什么？

实测小区使用 **B41 · 2500 MHz · 5 MHz · 25 RB · TDD 配置 1 · PCI 42**。允许一个已配置的测试用户接入，PLMN 为 `00101`，IPv4 APN 为 `babylte`。

| 功能 | 验证结果 |
| --- | --- |
| 受保护注册和本地 HTTP | 一轮 60 秒实验中，vivo S17t 的 8 个普通 GET 和 4 个分段请求均收到相同的 166 字节正文。8 个普通请求各耗时 336～422 ms，含 ADB 开销。 |
| 10 分钟连续性 · 未通过 | 一次长测中手机连续报告在网约 235 秒，前 23 次网页检查成功，之后掉网，未自行恢复。详见[故障记录](docs/results.zh-CN.md)。 |
| 实验性以太网转发 | 另一个构建在配有 YT8531 的 Function-CoreBoard-1 上完成了 8 次 4 KiB 传输中的 7 次。开启此模式会替换本地网页。 |
| 当前限制 | 一次一部手机。没有话音、短信、通用寻呼或多用户调度。持续运行故障待修复，其他机型待验证。 |

[实测数据与复现方法](docs/results.zh-CN.md)分别说明了手机端 HTTP 测试、板端计时和离线回放。[路线图](ROADMAP.zh-CN.md)优先排查长测复位，再验证独立复现和多次冷启动。

## 射频研究

[**ESP32-S31 发射侧 RC 滤波器实测与配置表**](docs/esp32s31-rc-filter.zh-CN.md) · 为什么同样写入 60/60，−3 dB 全宽会从 12.27 MHz 变为 35.69 MHz？四张频谱仪原图、17 档双模式实测表与 bit 17 单独对照实验。

## 源码从哪儿读？

从[启动入口](main/main.c)看[射频播放](main/radio.c)和[注册](main/eps.c)，再看[网关](main/gateway.c)与[网页](main/page.c)。[架构指南](docs/architecture.zh-CN.md)说明了两个核心如何分工。仓库只包含固件和固定波形表，离线生成器、主机实验和 ESP-IDF 另行维护。

相关项目有做 LTE 终端的 [NoModem](https://github.com/jonathanmuller/NoModem)、做无线电扫描的 [ESPsoup](https://github.com/pit711/ESPsoup) 和接收原始 IQ 的 [ESP-SDR](https://github.com/ESPARGOS/esp-sdr)。ChipCell 使用了 ESP-SDR 的部分接收与 PLL 代码。

[参与开发](CONTRIBUTING.zh-CN.md) · [来源和致谢](NOTICE.zh-CN.md) · [GPL-3.0-or-later](LICENSE)
