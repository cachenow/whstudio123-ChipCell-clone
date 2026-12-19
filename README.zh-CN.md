# ChipCell

**One chip. One cell.** · [English](README.md)

一颗 Wi-Fi 芯片能完成多少 LTE 基站的工作？

ChipCell 在 ESP32-S31 上接收 LTE 参考小区、估计频偏，在屏蔽实验模式下生成 5 MHz LTE TDD 广播。CPU0 准备下一帧的 PBCH，CPU1 负责 IQ 装载和定时播放。波形存放在板上 Flash，运行时无需外接 SDR 或电脑传输 IQ。

**目前支持下行广播，单手机接入实验已推进到生成并定时播放 Msg4。** 第一个联网目标是一部手机经 LTE 和板载网口打开一个小网页。以太网已接入 ESP-IDF 的 DHCP 客户端。网口获得的 IPv4 地址属于 S31，手机注册、数据承载和 IP 转发仍待实现。

## 编译

需要 ESP32-S31、16 MiB Flash 和 40 MHz 参考时钟。网口配置针对 Function-CoreBoard-1 的 YT8531。其他板型请先在 menuconfig 的 ChipCell 菜单关闭以太网。本项目使用芯片专用 PHY 接口，建议使用下方验证过的 ESP-IDF 提交。

以下命令从 ChipCell 仓库根目录执行。Linux 主机需先安装 ESP-IDF 构建依赖。已有对应 SDK 和工具链时可跳过第一段。

```sh
git clone --no-checkout https://github.com/espressif/esp-idf.git ../chipcell-idf
git -C ../chipcell-idf checkout --detach 624ded6069c4399e190d62b39ea67d2789ea496f
git -C ../chipcell-idf submodule update --init --recursive --depth 1
../chipcell-idf/install.sh esp32s31
```

```sh
. ../chipcell-idf/export.sh
idf.py --preview set-target esp32s31
idf.py --preview build
```

应用镜像是 `build/chipcell.bin`。该 SDK 中 S31 仍为预览目标。默认固定 320 MHz，启用 USB Serial/JTAG 和以太网 DHCP，**关闭 LTE 发射**。复用旧的 sdkconfig 时请检查已有选项。

## 上电观察

请使用专用实验板。完整烧写会更换引导程序、分区表和应用，先保存原有固件。仓库使用单应用布局，应用位于 0x10000，没有 OTA 分区。请替换为实际串口。

```sh
idf.py --preview -p /dev/ttyACM0 flash monitor
```

1. 用网线接到提供 DHCP 的路由器，观察 `ETH link=up` 和 `ETH ipv4=...`。射频流程无需等待分配 IP。
2. 板子先进行 60 秒无发射演练。接入隔离的 2330.0 或 2624.6 MHz LTE TDD 普通 CP 信号，需要能解出 MIB。每个频点最多尝试 144 次，搜索预算 20 秒。
3. 同一小区连续三组、每组六帧通过检查后，板子会自动软重启一次，应用数字载波补偿并再次演练。默认结束状态是 `ChipCell state=dry_complete rf=off`。无参考时显示 `no_reference` 并停止。时序超限可查最后一条 `PLAY` 的 reason。
4. 仅在获准且射频隔离的实验环境中启用广播。执行 `idf.py --preview menuconfig`，在 ChipCell 菜单开启单次 60 秒广播，再编译烧写。这个选项会保留。每次上电或硬复位通过检查后都可能产生校准音并广播一次。板子无法检测屏蔽状态，开箱前请断电。

固定广播配置为 B41、2500 MHz、PCI 42、PLMN 00101、25 RB、TDD 配置 1、特殊子帧配置 0。播放完成后显示 `tx_complete` 并关闭射频。完成计数无法证明天线端波形质量或手机接收成功。

## 监听手机接入

在 ChipCell 菜单中打开 `CONFIG_CHIPCELL_PRACH`，可以在无发射模式下用模拟数据演练缓存交接和相关检测。该选项与屏蔽实验发射选项默认都关闭。只有同时启用两项，在屏蔽实验广播阶段才会实际采集上行。

当前 SIB2 每 10 ms 在子帧 3 提供一次随机接入机会。为避开偶数帧较多的 Flash 读取，第一版只监听奇数帧，每 20 ms 一次。CPU1 以 16 Msps 采集到 B 区，将选中的采样对保存到 8 KiB 普通 SRAM，在子帧 4 前完整恢复 108 页下行数据。CPU0 在子帧 4 播放结束后做 1024 点相关。抽取只做两点平均，抗邻道干扰能力有限，面向屏蔽环境下的单手机实验。

射频关闭后查看 `PRACH` 汇总。仅开启前导监听时，完整 60 秒应有 3000 次采集和分析，跳过数为零。每微秒对应 320 个周期。最近 16 条 `PRACH_HIT` 包含候选前导编号、以 16 Msps 采样点为单位的剩余偏移、7 字节响应内容和处理结果。偏移包含尚未标定的硬件延时。

### 可选的单手机接入实验

`CONFIG_CHIPCELL_RAR` 依赖 PRACH，默认关闭。关闭发射时，启动演练会执行前导检测，并在可应答的时隙强制生成模拟响应。启用屏蔽实验发射后，真实检测到的前导可能触发子帧 9 的应答，手机收到后可能发送 Msg3。请在屏蔽环境中使用隔离的测试手机。目前只处理首次上行授权，可回复 Msg4，尚未接收连接建立完成消息，也未实现 HARQ 重传处理和手机注册。

- 子帧 3 使用前导格式 0。子帧 9 使用 RA-RNTI 4、DCI 1A、中心 PRB 11～13 和 56 位响应。临时 C-RNTI 固定为 `0x1234`，给 Msg3 分配 3 个 PRB、MCS 0。仅支持一部手机和 0～17 的定时提前量。
- 每 80 ms 最后一个奇数帧的应答时间留给 SIB2 准备。Msg4 占用的子帧 4 与前导采集共用 B 区，因此会预留对应的前导和应答机会。实际发射只接受当帧结果。检测迟到则保留原广播，若响应已写入一部分再超时，则须在发射期限前完整恢复广播。
- `RAR` 汇总包含可用次数、超时和播放记录。每次命中的 `response` 值为 `monitor` 仅监听、`reserved` 留给广播、`unplayed` 未播放、`late` 检测迟到、`aborted` 装载超时或 `played` 本机播放完成。实验波形最后一个符号截短 128 个采样点，为切换缓存区预留 8 μs。
- 在已知定时和频偏补偿、子帧平均信噪比 20 dB 的主机仿真中，srsRAN UE 解出了全部 4608 组响应。射频切换和手机实收仍需屏蔽环境验证。

### 接收连接请求

本机完成子帧 9 的响应播放后，才安排下一帧子帧 7 的接收。16 Msps 采集窗口覆盖 13 个符号。CPU1 选取采样对、去除 CP 并恢复 B 区。CPU0 在 1.92 Msps 下做 128 点 FFT，用两组 DMRS 均衡，做 36 点解扩，再对 80 位码块做 Turbo 译码，CRC24A 通过即退出，最多迭代六次。最后一个符号按擦除处理。仅支持当前 SIB2、固定 RV0 授权和单个主要信号源。

- 前导检测、接入响应、Msg3 和 Msg4 先后复用两块各 8 KiB 的内存，分别用于跨核交接和信号处理。从有效请求中直接提取六字节竞争解决标识生成 Msg4，不打印该标识。
- 结束后查看 `MSG3`。其中 `missed` 是错过的采集窗口数，`dmrs` 是导频匹配数，`crc` 是通过校验的传输块数，`requests` 是接受的六字节 RRCConnectionRequest 数。最大迭代次数 `max_iter` 包括失败尝试。`MEM` 记录栈和堆的剩余量，单位为字节。
- 无发射演练使用测时用模拟数据，有效请求数为零属于正常结果。演练强制覆盖 ACK、NACK 和 Msg4 生成路径。开启发射时，只有当前上行块通过 CRC 且解析出有效接入请求才会生成 Msg4。

### 回复连接建立消息

以收到前导的帧为 N，当前固件按下表执行。每个半帧使用绝对序号，上一轮迟到的结果无法触发本轮应答。

| 帧 | 子帧 | 动作 |
|---|---|---|
| N | 3、9 | 检测前导并回复 RAR |
| N+1 | 7 | 接收 Msg3，CPU0 发布 CRC 判决后生成波形，CPU1 并行恢复 B 区 |
| N+2 | 1 | 在特殊子帧的第一个符号叠加 PHICH，判决迟到时回复 NACK |
| N+2 | 4 | 经临时 C-RNTI 调度 Msg4，使用中心 3 PRB、MCS 2、RV0，共 144 位 |

两字节填充子头、竞争解决控制单元子头和 CCCH 子头占 4 字节，竞争解决标识占 6 字节，固定的 RRCConnectionSetup 占 8 字节。消息配置 SRB1、TDD ACK/NACK 绑定和调度请求。每次按标识选择编码掩码，复用 Msg2 的逆变换和波形合成。

检查 `MSG4` 的 `feedback_late`、`late` 和 `aborted`，应全为零。`budget_min_cycles` 是从 CPU1 投递到读取 CRC 判决的最短时间，包含跨核交接。`played` 只表示本地播放完成。主机在四组频偏下通过 srsRAN UE 核对了 2048 个 Msg4 和 2048 次 PHICH 反馈。尚需手机空口验证。

### 实测范围

S31 以 320 MHz 运行，启用以太网，未使用 PSRAM。60 秒无发射演练完成 1875 次前导采集和 1500 次 Msg3 译码。模拟判决安排了 1125 次 ACK 和对应的 Msg4，以及 375 次 NACK。译码最大迭代次数为六次，未发生反馈或 Msg4 迟到。固件让恢复 B 区与译码并行，将译码和 FFT 关键代码放在片内指令 RAM。

独立测试固件在采样抽取后重复注入同一组有效 IQ，关闭模拟 ACK。100 次请求全部通过 CRC 并触发本地 Msg4 播放。主机另用不同请求交叉验证，预期的 1408 条回复全部解出且内容一致。两项测试都未覆盖手机空口。接收调度请求和 RRCConnectionSetupComplete 仍待实现。

## 代码入口

- [启动流程](main/main.c) 和 [启动校验](main/startup.h) 管理预热、测频结果的一次性交接和射频启停。
- [测频](main/cal.c) 完成 16 到 1.92 Msps 转换、同步搜索、PBCH 译码和频偏估计。
- [广播](main/replay.c) 和 [射频定时](main/radio.c) 复用两块 RF RAM，缓存 200 个常用页，展开冷页并叠加动态 PBCH。
- [接入采集](main/prach_radio.h)、[前导检测](main/prach.c)、[响应组包](main/rar.h) 和 [响应波形](main/rar_tx.c) 负责单手机接入实验。
- [Msg3 接收](main/msg3.c) 处理首次授权的 PUSCH 和上行公共控制信道请求。
- [波形表](main/waveform) 包含固定的小区标识、系统信息和资源布局。改变这些参数需要重新生成表，离线工具单独维护。
- [以太网](main/ethernet.c) 负责 RGMII、PHY 初始化和 DHCP。[硬件代码](radio) 包含射频、时钟和向量搬运实现。

固件沿用 [GPL-3.0-or-later](LICENSE)。来源、第三方组件和依赖见 [NOTICE.md](NOTICE.md)。反馈问题时请注明板型、SDK 提交、编译配置和现象，隐去设备标识，勿提交密钥、抓包或固件备份。
