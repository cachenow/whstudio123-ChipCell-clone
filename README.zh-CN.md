# <img src="docs/figures/chipcell.png" width="64" height="64" align="middle" alt=""> ChipCell

[English](README.md) · **简体中文**

**如果只想让一部普通手机连上 4G、打开一个网页，一座 LTE 基站究竟能做多小？**

**我们把它装进了一颗 ESP32-S31。** 发射 LTE 信号、完成测试卡鉴权、给手机发网页，全由这颗芯片完成。

> [!WARNING]
> **无线电发射警告 · 仅限获准的射频屏蔽实验环境**
>
> 烧写、上电或复位后，开发板可能自动发射，即使没有写入测试卡资料。**手机持续回应时，开发板可一直发射。** 接 USB 前先闭合屏蔽箱并隔离参考通路，开箱前先断电。
>
> 我们在受控的屏蔽环境中完成了测试。请遵守当地无线电管理法规，取得所需许可，合理使用频谱，避免干扰其他用户。

[快速上手](docs/getting-started.zh-CN.md) · [写卡](docs/usim.zh-CN.md) · [配置](docs/settings.zh-CN.md) · [架构](docs/architecture.zh-CN.md) · [实测](docs/results.zh-CN.md) · [提速与稳定性](docs/performance.zh-CN.md) · [RC 滤波器](docs/esp32s31-rc-filter.zh-CN.md) · [路线图](ROADMAP.zh-CN.md)

<p align="center"><a href="docs/figures/chipcell-iphone-16.jpg"><img src="docs/figures/chipcell-iphone-16.jpg" width="720" alt="ESP32-S31 开发板与 iPhone 16 同框，状态栏显示 LTE，Safari 显示 Welcome to ChipCell. 和 ChipCell 标志。"></a></p>

**iPhone 16 和 vivo S17t 均已实测 · LTE B41 · 2500 MHz · 5 MHz TDD**

两部手机分别在屏蔽环境中关闭 Wi-Fi，通过 LTE 注册到 ChipCell，并访问 ESP32-S31 提供的 `http://172.16.0.1/`。默认模式只提供本地网页。图中 iPhone 16 的 Safari 显示了带标志的新版网页（660 字节）。vivo S17t 的自带浏览器加载了早期纯文字版（166 字节）。

[vivo S17t 实拍](docs/figures/chipcell-vivo-s17t.jpg) · [vivo 原始截图](docs/figures/vivo-s17t-lte.png) · [两款手机的实验记录](docs/results.zh-CN.md)

## 主要贡献

1. **让商用手机接入单芯片 LTE 基站。** 一颗 ESP32-S31 独立完成射频收发、基带处理、用户鉴权和 IP 通信，无需外置 SDR 或独立核心网。[系统架构](docs/architecture.zh-CN.md) · [真机实测](docs/results.zh-CN.md)
2. **逆向解析 ESP32-S31 发射侧 RC 滤波器。** 我们定位了控制发射带宽的一对寄存器和一个模式位，在宽、窄两种模式下各实测了 17 档配置。[寄存器配置、频谱仪原图与实测数据](docs/esp32s31-rc-filter.zh-CN.md)

[![手机通过 LTE 访问同一颗 ESP32-S31 上的网页。CPU1 控制射频时序，CPU0 处理基带，lwIP 提供网页。底部为十个 TDD 子帧。](docs/figures/architecture.zh-CN.svg)](docs/figures/architecture.zh-CN.svg)

## 一颗单片机怎么跑得动 LTE？

射频每秒收发 1600 万个复采样点，光是 5 ms 的半帧就有 **8 万个 IQ 点**。手机请求一次网页，里面有多少点真的需要重算？

ChipCell 固定小区布局，一次只服务一部手机，大部分波形都能提前算好。**让下载更快的关键，是缩短基站和手机等待发送的时间。** 基站利用更多子帧发送数据，手机也能更早发回 TCP 确认。查表和并行处理则为按时反馈留出了余量。

1. **能重播的就重播。** 同步信号、导频和系统信息预先存成[波形页](main/replay.c)，每 80 ms 循环一次。广播信道随帧号变化，固件从 1,024 种预计算波形中选出对应的一种，只叠加四个符号。
2. **只算用到的频带，多用可发的子帧。** 小区有 25 个资源块，下行信令用 3 个，数据用 8 个。S31 在 1.92 Msps 下用 128 点逆变换[生成应答](main/rar_tx.c)，写入射频内存时插值到 16 Msps。缓存就绪且手机活跃时，偶数帧的子帧 4 也能发数据，最快每 10 ms 发一块。
3. **只编码变化的部分。** 随机接入应答只有 11 个输入比特会变。S31 用[一份基准码字和 11 份差分掩码](main/rar_tx.c)按需异或。下行数据量更大，固件在启动时把掩码展开成 PSRAM 里的整字节查找表。
4. **让硬件和两个核并行工作。** S31 [只采集约定的上行窗口](main/prach_radio.h)。[BitScrambler](main/iq_pipe.c) 拆分下一组 IQ 时，CPU1 对上一组做抽取。随后 CPU0 译码，CPU1 同时准备下行波形，等到叠加前才检查编码结果是否就绪。
5. **提前准备下一次发送机会。** S31 在接收前把[确认应答和下一次上行授权](main/prach_radio.h)备在片内 SRAM，因为子帧 9 播完后只有 136 µs 可切换缓冲区。收到最后一个数据分段后，再给手机一次机会发送 TCP 确认。即使重传跨过 80 ms 周期边界，固件也会为它预留接收窗口。

**[提速与稳定性 → 查看逐项优化对照、重传修复和十分钟真机测试](docs/performance.zh-CN.md)**

代价是灵活性。改变资源布局需要重新生成波形表，下载时也用不满全部 25 个资源块。[射频链路详图](docs/architecture.zh-CN.md)进一步解释了两种插值方法、定时播放，以及为什么手机导频只用来微调接收频率。

## 第一次使用

用 **ESP32-S31-Function-CoreBoard-1（N16R16）**、一部支持 B41 的手机和一张[可编程测试 USIM](docs/usim.zh-CN.md)。在屏蔽环境内提供隔离的 2330.0 或 2624.6 MHz LTE 参考信号。

1. [烧写完整固件](docs/getting-started.zh-CN.md)，用同一份测试卡资料[配置板端用户](docs/subscriber.zh-CN.md)。板端只需配置一次。
2. 每次正常上电，S31 先搜索参考小区，优先用本次校频结果，未取得稳定结果时自动读取 NVS 中同一载频上次通过校验的补偿值。软重启一次并通过时序检查后，在 2500 MHz 开播。**有校频记录时，断开参考信号仍可能发射。****连续 5 分钟没有已注册手机回应就自动停发。** 注册成功、承载恢复或收到有效的上行回应都会重新计时。无需串口命令。
3. 手机选测试卡上网，关闭 Wi-Fi。看到 `event=bearer_ready` 后打开 **`http://172.16.0.1/`**。先使用自动 APN，手机缺少可用配置时再手填 `babylte`（IPv4）。

想自己编译？加载[指定 ESP-IDF](https://github.com/espressif/esp-idf/tree/624ded6069c4399e190d62b39ea67d2789ea496f) 后在干净的工程根目录执行下面两条命令，默认包含手机接入、鉴权和本地网页。无需虚拟机或 Docker。

```sh
idf.py --preview set-target esp32s31
idf.py --preview build
```

[改网页、频点、时长或以太网](docs/settings.zh-CN.md) · [eSIM 与 NoModem 兼容性（待验证）](docs/interop.zh-CN.md)

### 串口看到哪一步了？

USB Serial/JTAG，115200。下表只列关键字。广播期间，首次到达每一步时提示一次。

| 串口关键字 | 进度 |
| --- | --- |
| `phase=warmup` → `phase=scan` | 预热约 10 秒，随后在 `khz` 所示频点搜索参考小区 |
| `CAL_RESULT source=fresh` → `phase=apply` | 本次校频成功，`phase=restart` 后自动重启并应用 `tx_hz` 补偿 |
| `CAL_HOLDOVER source=cached` → `phase=apply` | 本轮搜索未取得稳定结果，复用上次保存的补偿值，记录年龄未知 |
| `EPS vectors=8` | 鉴权数据已就绪。若为 `0`，仍能广播，手机无法注册 |
| `phase=broadcast` → `event=on_air` | 开始发射初始化，随后板端完成首个广播半帧 |
| `event=connection_request` → `event=authenticated` → `event=registered` | 收到手机接入请求，鉴权通过，完成注册 |
| `event=bearer_ready` | 板端数据接口就绪。现在打开 `http://172.16.0.1/` |
| `event=idle_timer_renewed` → `event=ue_reply` | 注册或恢复后首次重新计时，随后收到手机对上行授权的有效回应 |
| `event=ipv4_up` | 网关收到了手机发来的完整 IPv4 包，也可能是后台流量 |
| `event=http_syn` → `event=http_connected` → `event=http_get` | 依次表示收到 80 端口建连请求、TCP 建连完成、收到完整的首页 GET。请在手机上确认页面显示 |
| `event=port_443` | 手机尝试访问板端 443 端口。当前仅支持 HTTP，请检查网址前缀 |
| `state=tx_complete rf=off` | 空闲超时或固定时长测试结束，射频已关闭 |

`state=no_reference` 表示校频失败，且无法使用已有记录。空板首次校频需要实时参考信号。其他情况见[故障排查](docs/getting-started.zh-CN.md)。

## 性能实测

两款手机分别在屏蔽环境中测试，**ESP32-S31 运行在 320 MHz · B41 · 2500 MHz · 5 MHz · 25 RB · TDD 配置 1**。小区使用 PCI 42、PLMN `00101` 和 IPv4 APN `babylte`。除 iPhone 16 的 Safari 测试外，其余数据均来自 vivo S17t。

| 实验 | 指标 | 实测结果 |
| --- | --- | --- |
| vivo S17t · 下载速度 | 8 PRB 下行，4 KiB 测试正文，两轮各 60 秒 | 207/207 份响应通过校验，合计正文有效吞吐 **7,023 B/s**。 |
| vivo S17t · 默认网页 | 55 字节 GET，660 字节正文 | 请求成功率 **99.70%**，耗时中位数 **280 ms**，P95 **328 ms**。 |
| vivo S17t · 加长请求 | 505 字节 GET，同一网页 | 请求成功率 **98.33%**，耗时中位数 **510 ms**，P95 **573 ms**。 |
| vivo S17t · 连续请求 10 分钟 | 先发普通请求，再发加长请求 | 整体成功率 **99.30%**。582 次采样均显示 LTE 数据连接正常，未观察到板端复位。最长 **23.68 秒**未收到完整网页，随后自行恢复。 |
| iPhone 16 · Safari | 从开播到首次 GET | 约 **7.6 秒**完成注册，约 **14.0 秒**收到 GET。无痕标签页显示网页和标志。时间包含用户操作。 |
| 实验性以太网转发 | 从有线 PC 下载 4 KiB 文件，两轮各 60 秒 | 7/8 次校验通过，计入超时后的正文有效吞吐为 **489 B/s**。 |

默认网页测试每次都新建 TCP 连接，耗时只统计通过校验的响应。4 KiB 下载和以太网转发分别独立测试。

[提速与稳定性](docs/performance.zh-CN.md) · [历史实测与复现步骤](docs/results.zh-CN.md) · [路线图](ROADMAP.zh-CN.md)

一次只支持一部手机，暂不支持话音、短信、通用寻呼和多用户调度。启用实验性以太网转发会替换本地网页。

## ESP32-S31 发射侧 RC 滤波器实测

我们同步调节两个发射滤波寄存器，发现同样写入 **60/60**，发射链路的 −3 dB 全宽在**窄模式下为 12.27 MHz**，在**宽模式下为 35.69 MHz**。ChipCell 采用下图的窄模式。

[![SIGLENT 频谱仪原图，中心频率 2484 MHz，窄模式 60/60 多音响应](docs/rf/ht20_cap_60.png)](docs/esp32s31-rc-filter.zh-CN.md)

*SIGLENT SNA5082X · 2484 MHz 多音台架测试 · 扫宽 80 MHz · RBW 100 kHz。测试波形在中心留空，形成图中的窄凹口。上述全宽由保存的扫频数据计算。实际 LTE 小区工作在 2500 MHz，信道带宽为 5 MHz。*

[查看寄存器配置、bit 17 单独对照、四张频谱仪原图与全部 34 组实测数据 →](docs/esp32s31-rc-filter.zh-CN.md)

## 源码从哪儿读？

从[启动入口](main/main.c)看[射频播放](main/radio.c)和[注册](main/eps.c)，再看[网关](main/gateway.c)与[网页](main/page.c)。[架构指南](docs/architecture.zh-CN.md)说明了两个核心如何分工。仓库只包含固件和固定波形表，离线生成器、主机实验和 ESP-IDF 另行维护。

相关项目有做 LTE 终端的 [NoModem](https://github.com/jonathanmuller/NoModem)、做无线电扫描的 [ESPsoup](https://github.com/pit711/ESPsoup) 和接收原始 IQ 的 [ESP-SDR](https://github.com/ESPARGOS/esp-sdr)。ChipCell 使用了 ESP-SDR 的部分接收与 PLL 代码。

[参与开发](CONTRIBUTING.zh-CN.md) · [来源和致谢](NOTICE.zh-CN.md) · [GPL-3.0-or-later](LICENSE)
