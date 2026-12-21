# 想改一个参数，去哪儿改？

[English](settings.md) · **简体中文** · [ChipCell 首页](../README.zh-CN.md)

第一次试建议保留 **2500 MHz**，先改网页标题。请从[编译指南](getting-started.zh-CN.md)开始。板上网页只能看，当前固件没有运行时配置服务。

## 修改位置

| 想改什么 | 在哪里改 | 还要注意什么 |
| --- | --- | --- |
| 广播时长、发射开关、演练、缓存校频或以太网 | `idf.py --preview menuconfig` → **ChipCell** · [配置定义](../main/Kconfig.projbuild) | 保存后重新编译。[默认值](../sdkconfig.defaults)用于初始化新配置。复用已有目录时核对本地 `sdkconfig`。 |
| 校频回退 | `CONFIG_CHIPCELL_HOLDOVER` | 新建的屏蔽发射配置默认开启，沿用旧 sdkconfig 时请核对开关。详见[回退机制](architecture.zh-CN.md)。 |
| 上行 IQ 流水线 | `CONFIG_CHIPCELL_IQ_PIPE` | 本地网页默认开启。使用 BitScrambler 和一对 AXI GDMA 通道，复用空闲的译码内存。关闭后用 CPU 做抽取。以太网模式不启用。[读懂计时](performance.zh-CN.md) |
| 串口详情 | `CONFIG_CHIPCELL_VERBOSE` | 默认关闭。开启后可查看逐帧 MIB、射频寄存器和完整时序统计。仅排查上行时才需要 `CONFIG_CHIPCELL_UL_TRACE`。 |
| 网页内容 | [main/page.c](../main/page.c) 的 `BODY` | 可把 `Welcome to ChipCell.` 换成等长的 `Welcome to MyLabLTE.`。字节数改变时，按整段 HTML 正文的新字节数同步改 `Content-Length` 和长度断言。 |
| 用户资料 | [测试卡](usim.zh-CN.md) → [S31 的 NVS](subscriber.zh-CN.md) | 密钥不要写进源码。只更新应用可保留用户计数器。 |
| 小区中心频率 | [radio/rf_channel.h](../radio/rf_channel.h) 的 `RF_CARRIER_MHZ` | 以整数 MHz 为单位，编译时生效。下文有例子。 |
| 发射滤波器 | [RC 滤波器实测表](esp32s31-rc-filter.zh-CN.md) | 先核对模式，再选 12/13 号寄存器的配置码。 |
| 校频参考信号 | [main/cal_radio.c](../main/cal_radio.c) 和 [main/startup.h](../main/startup.h) | 接收机搜索 2330.0 和 2624.6 MHz，启动时也会检查保存的参考频点。它们只用于校频。 |
| 本地 DNS | [域名和 A 记录](../main/local_dns.h) · [网关](../main/gateway.c) | 默认通过承载下发板端地址。更改 IP 时请同步更新 DNS 应答、手机源地址检查和承载参数。 |
| APN 或 IP | [main/eps.c](../main/eps.c) 中的 `send_nas`、[网关](../main/gateway.c)、[承载](../main/bearer.c)、[IP 过滤](../main/ip_filter.h) | APN `babylte` 和手机地址 `172.16.0.2` 编在默认承载消息中。长度变化会影响二进制编码，地址和过滤规则也要配套。 |
| 频段、PLMN、PCI、带宽或上下行时隙配比 | [波形表](../main/waveform/)与[固件架构](architecture.zh-CN.md) | 当前表和接入时序对应一个固定小区。要换配置，需重新生成并验证相关波形、信令及时序。离线生成器另行维护。 |

默认 **5 分钟（300 秒）** 是空闲超时时间。启用 `CONFIG_CHIPCELL_EXTEND_ON_UE=y` 后，手机持续回应时可一直发射。注册、承载恢复，或收到 CRC 通过且 MAC 结构有效的已调度上行回应时重新计时。回应可以不含用户数据。仅检测到接入前导或仅有下行发射均不续期。需要固定时长测试时关闭此项（`timer=fixed`）。

已有工程若保留旧的 `sdkconfig`，请在菜单中将时长改为 300 秒后重新编译。在 ChipCell 菜单可将 `CONFIG_CHIPCELL_LAB_SECONDS` 设为 60～3600 秒。长测有[已知稳定性问题](results.zh-CN.md)。保持 `CONFIG_ETH_DMA_USE_PSRAM` 关闭。将以太网 DMA 放进 PSRAM 曾在射频运行时触发 `Cache_WriteBack_Addr` 非对齐访问。

## 示例 · 在 B41 内把中心频率提高 1 MHz

**目前只有 2500 MHz 完成了真机验证。** 下面的 2501 MHz 只做编译检查，射频性能、搜网和注册均待验证。实验只限获准且隔离的射频环境，整个信道都要留在获准范围内。准备时保持板子断电，关闭缓存校频。

1. 在 [radio/rf_channel.h](../radio/rf_channel.h) 只改这一行。

   ```diff
   -#define RF_CARRIER_MHZ 2500u
   +#define RF_CARRIER_MHZ 2501u
   ```

2. 保留 `RF_CHANNEL 14u`，它用于厂商校准音。[收发 PLL](../radio/rf_profile.c) 共用上面的中心频率。校频会按目标中心频率换算测得的偏差，再按 200 Hz 取整。其他中心频率留下的校频记录无法通过[缓存检查](../main/holdover.h)。
3. 执行 `idf.py --preview build`。编译成功或 PLL 状态正常都不能证明实际发射频率准确。
4. 若具备获准的射频测试条件，按[屏蔽箱演示](getting-started.zh-CN.md)操作。分区布局相同时只更新应用。核对 `phase=broadcast` 中的 `MHz=2501`，用独立仪器测量载波，再分别检查搜网、注册和网页收取。改回 `2500u` 并重新编译即可恢复原配置。

**想试 NoModem？** 建议先改扫描器的搜索范围，ChipCell 保持 2500 MHz。换中心频率仍然是 TDD 和 25 RB。详见[仅接收实验及限制](interop.zh-CN.md)。
