# ChipCell 源码与第三方来源

[English](NOTICE.md) · **简体中文** · [ChipCell 首页](README.zh-CN.md)

ChipCell 从作者的 babyLTE 实验仓库提交 `12fdb501db5fb23a827743861d267c279c21087c` 独立提取 ESP32-S31 固件。编译无需原仓库或其 Git 历史。当前版本移除了基准负载与主机控制，独立实现了接收侧 128 点 FFT，提供本地网页和可选的有线 IPv4 转发。

- ChipCell 沿用原固件 SPDX 声明，采用 [GPL 第 3 版或更高版本](LICENSE)。许可证原文保留英文。
- [ESPARGOS/esp-sdr](https://github.com/ESPARGOS/esp-sdr/tree/e74f2a470972ec163c247f1fe88d32e08579242a) 提供了 `radio/rx_pll_cal.h`、`radio/rf_profile.c` 和 `main/cal_radio.c` 使用的锁相环恢复算法与接收配置。上游采用 GPL 第 3 版或更高版本。
- `main/waveform/dl.h` 是用 [srsRAN 4G](https://github.com/srsran/srsRAN_4G/tree/6bcbd9e5bf8686aa7085202cd847c5ddd64a9c16) 和作者的重采样、打包工具离线生成的数值数据。包含 1024 种 PBCH 帧波形、FIR 系数、128 点 IQ 页和 80 毫秒页调度。配套摘要用于播放前校验。主机生成程序与 srsRAN 库不在本发行包内。
- `main/waveform/rar_sf9.h` 来自同一 srsRAN 版本的离线结果，包含子帧 9 前两个符号和 12 组压缩 QPSK 符号模式。改变小区、授权或临时标识需要重新生成。
- `main/waveform/msg3_sf7.h` 的导频样本来自该版本离线生成的 UE 波形。其余表整合固定授权的加扰、交织、速率匹配和变换索引。修改上行配置后需要重新生成。
- `main/waveform/setup_sf4.h` 的子帧 4 控制数据、差分 QPSK 掩码和子帧 1 的 PHICH 增量来自相同版本和固定 RRCConnectionSetup。改变小区、消息、资源分配或临时标识都需要重建数据。
- `main/waveform/sr_sf7.h` 的 PUCCH 模板和子帧 1 控制样本由同一版本离线生成。在 PDCCH 编码前明确写入两个 TDD DAI 位。它们取决于 SR 资源、小区和固定的上行分配。
- `main/waveform/complete_sf.h` 保存交替 NDI 授权及子帧 4 的 RLC STATUS 控制与编码掩码，使用相同的离线生成流程。`main/waveform/rv_sf7.h` 为固定的 56 位传输块映射冗余版本。改变资源分配或块长需要重新生成。
- `main/waveform/dcch_sf4.h` 中的 144 位子帧 4 传输块基底和 NDI=0 控制数据，以及 `main/eps.c` 中的固定 RRC 编码，使用该版本的离线结果。设备使用 ESP-IDF PSA Crypto。仓库不提供用户密钥。
- `main/waveform/data_sf7.h` 的用户数据授权、软比特映射和 `main/waveform/drb_sf4.h` 的 776 位下行编码基底由同一版本离线生成。下行覆盖 PRB 10～14。改变资源分配或传输块大小时，需要重建对应掩码和控制数据。
- `main/waveform/ack_sf8.h` 是 PCI 42、资源 12 的 PUCCH 1a 子帧 8 参考模板，仅用于诊断。
- [TCP 初始序号生成](main/lwip_isn.c)在构建时使用指定 ESP-IDF 的 lwIP 源文件 `contrib/addons/tcp_isn/tcp_isn.c` 和 `src/netif/ppp/polarssl/md5.c`。版权和许可见各自源文件。
- 以太网转发版在构建目录内复制指定 ESP-IDF 版本的 lwIP NAPT 源文件，调整 TCP 映射刷新行为。副本保留上游版权及许可说明。
- 以太网初始化基于作者对 YT8531 的实测。PHY 标识参考 [Linux Motorcomm 设备编号](https://github.com/torvalds/linux/blob/master/drivers/net/phy/motorcomm.c)。
- [ESP-IDF](https://github.com/espressif/esp-idf/tree/624ded6069c4399e190d62b39ea67d2789ea496f) 及厂商 PHY 库属于外部构建依赖，各自的声明和条款单独适用。本源码仓库不附带 SDK、厂商库或固件二进制文件。
