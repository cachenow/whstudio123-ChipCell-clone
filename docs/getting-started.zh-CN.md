# 编译、上电与手机演示

[English](getting-started.md) · **简体中文** · [ChipCell 首页](../README.zh-CN.md)

**先选一条路线。** 无卡试机选基础配置。要连手机，直接选 N16R16 配置，先保持发射关闭。两个 `set-target` 命令只选一个。改网页、换频点或切换网口请看[参数位置](settings.zh-CN.md)。

## 编译

需要 ESP32-S31、16 MiB Flash 和 40 MHz 参考时钟。可选网口配置仅针对 Function-CoreBoard-1 的 YT8531。本项目使用芯片专用 PHY 接口，建议使用下方验证过的 ESP-IDF 提交。

在已安装 ESP-IDF 构建依赖的 Linux 环境中，从 ChipCell 仓库根目录执行。若已安装对应的 SDK 和工具链，直接加载已有的导出脚本，跳过安装。

```sh
git clone --no-checkout https://github.com/espressif/esp-idf.git ../chipcell-idf
git -C ../chipcell-idf checkout --detach 624ded6069c4399e190d62b39ea67d2789ea496f
git -C ../chipcell-idf submodule update --init --recursive --depth 1
../chipcell-idf/install.sh esp32s31
. ../chipcell-idf/export.sh
```

### 仅接收的基础配置

```sh
idf.py --preview set-target esp32s31
idf.py --preview build
```

应用镜像是 `build/chipcell.bin`。该 SDK 中 S31 仍为预览目标。默认固定 320 MHz，启用 USB Serial/JTAG，关闭以太网，**关闭 LTE 发射**。复用旧的 sdkconfig 时请检查已有选项。

### N16R16 手机演示配置

选用下面这组命令初始化干净工作目录，先保持发射关闭。两个构建方案任选其一。外部内存设为 250 MHz，与 RGMII 共用 MPLL500。以太网 DMA 缓冲和描述符、接收译码工作区及任务栈保留在片内。使用指定 SDK 时，开启 `CONFIG_ETH_DMA_USE_PSRAM` 曾在射频运行期间触发网卡发送路径 `Cache_WriteBack_Addr` 非对齐读取异常。网口仅软件队列使用 PSRAM。仅接收的默认配置仍可不带 PSRAM 编译。

```sh
idf.py --preview -D 'SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.psram' set-target esp32s31
idf.py --preview build
```

## 上电观察

请使用专用实验板。完整烧写会更换引导程序、分区表和应用，先保存原有固件。仓库使用单应用布局，应用位于 0x10000，没有 OTA 分区。请替换为实际串口。

```sh
idf.py --preview -p /dev/ttyACM0 flash monitor
```

1. 默认无需网线。仅在选择实验性转发模式时，用网线接到提供 DHCP 的路由器，观察 `ETH link=up` 和 `ETH ipv4=...`。射频流程无需等待分配 IP。
2. 仅接收时默认先进行 2 秒无发射演练。需要 60 秒压力测试时，在 ChipCell 菜单开启 `CONFIG_CHIPCELL_LONG_REHEARSAL`。发射版默认演练 60 秒，关闭长演练后改为完整的 1024 帧周期（10.24 秒），保留应用频偏后的时限复测。提供隔离的 2330.0 或 2624.6 MHz LTE TDD 普通 CP 参考信号，接收机需要能解出 MIB。
3. 同一小区至少 18 个不同帧通过一致性检查后，板子会自动软重启一次，应用数字载波补偿并再次演练。默认结束状态是 `ChipCell state=dry_complete rf=off`。默认配置下无参考时显示 `no_reference` 并停止。时序超限可查最后一条 `PLAY` 的 reason。

## 屏蔽箱内的手机演示

保持发射关闭。先[准备实体测试卡](usim.zh-CN.md)，再用同一份资料[首次配置 S31](subscriber.zh-CN.md)，再返回仓库根目录。使用 B41 手机，选择测试卡作为数据卡。若需要手动配置 APN，填写 `babylte`，协议选 IPv4。

**仅在获准且射频隔离的实验环境中继续。** 将板子与手机置于闭合的屏蔽环境，确保参考信号通路不会将发射信号带出。发射版在烧写重启、上电或硬复位后可能自动发出校准音和 LTE 广播（默认 2500 MHz）。板子无法检测屏蔽状态，开箱前断电。

在 `idf.py --preview menuconfig` 的 **ChipCell** 菜单检查以下选项。设置会保存在本地 `sdkconfig`。

| 配置项 | 首次演示建议 | 作用 |
| --- | --- | --- |
| `CHIPCELL_SHIELDED_TX` | 开 | 每次启动检查通过后广播一次 |
| `CHIPCELL_LAB_SECONDS` | 60 | 广播时长，可设 60～3600 秒，菜单默认 600 秒 |
| `CHIPCELL_LONG_REHEARSAL` | 关 | 发射前演练 10.24 秒，打开则演练 60 秒 |
| `CHIPCELL_HOLDOVER` | 关 | 必须使用本次合格参考。开启后缺少参考也可能发射 |
| `CHIPCELL_PRACH`、`CHIPCELL_RAR`、`CHIPCELL_IP` | 全开 | 手机接入、注册与 IPv4 承载 |
| `CHIPCELL_ETHERNET` | 关 | 默认本地网页，开启后改为以太网转发 |

保持相同分区布局时只更新应用。以下命令会使设备重新启动。

```sh
idf.py --preview build
idf.py --preview -p /dev/ttyACM0 app-flash monitor
```

### 打开网页

手机注册成功后会获得 `172.16.0.2`。关闭 Wi-Fi，保持蜂窝数据开启，在浏览器输入完整的 `http://172.16.0.1/`。如果系统提示网络无法访问互联网，请保持连接。

[本地网页](../main/page.c) 由 S31 的 lwIP 线程在 LTE 接口的 TCP 80 端口直接应答。仅支持根路径的 HTTP/1.0 和 HTTP/1.1 GET、HEAD。无外部资源，单次响应后关闭连接。最多同时接收三个请求头，每个上限 4096 字节，约 10 秒超时。无需网线、DNS 或外部服务器，不提供 HTTPS 或互联网转发。停发后查看 `HTTP get/head/bad/timeout`，手机实际收到的内容需在手机核验。

### 可选以太网转发

可在 `idf.py --preview menuconfig` 的 ChipCell 菜单开启 `CONFIG_CHIPCELL_ETHERNET` 后重新编译烧写。该模式替换本地网页，吞吐和连续性不保证。启动前接入独立 DHCP 实验网，避开 `172.16.0.0/30`。若已取得 IPv4 DNS，注册时通过默认承载 PCO 下发。手机仍可 ping 本地网关，网页需访问有线侧服务器。

## 如何排错

演练也会打印统计。查看最后一组 `PLAY rf=1` 附近的记录，并在手机上核对结果。

| 现象 | 首先检查 |
| --- | --- |
| `no_reference` | 参考通路、频点、普通 CP 与 MIB 译码，详见[校频原理](architecture.zh-CN.md) |
| `warmup_failed` 或 `timing_failed` | 最后一条 `PLAY` 的 `reason`、320 MHz 双核配置与 PSRAM |
| `EPS vectors=0` | 核对测试卡配置、NVS 和序列号。不要用旧镜像覆盖计数器 |
| `registered=0` | 依次查看 `PRACH`、`RAR`、`MSG3` 和 `EPS_REPORT` |
| 手机已注册但页面打不开 | 核对蜂窝数据、APN、HTTP 协议和以太网开关。检查 `HTTP get`、`GATEWAY` 和 `SERVICE` |
| `tx_complete rf=off` | 本次广播已结束。播放完成不代表手机已收到数据 |

实验结束后，用关闭 `CHIPCELL_SHIELDED_TX` 的应用覆盖发射版，再恢复普通上电使用。参见[实测记录](results.zh-CN.md)。
