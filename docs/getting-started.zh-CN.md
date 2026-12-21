# 编译、上电与手机演示

[English](getting-started.md) · **简体中文** · [ChipCell 首页](../README.zh-CN.md)

**ESP32-S31 N16R16 使用一套完整固件。** 可以直接烧写预编译包，也可以按文末的 ESP-IDF 步骤自行编译。准备专用实验板、B41 手机、配套测试卡资料，以及隔离的 2330.0 或 2624.6 MHz LTE TDD 普通 CP 参考信号，要求能解出 MIB。默认无需网线。

> [!WARNING]
> **接 USB 前**，先将板子和手机放进闭合的屏蔽环境，确保参考通路不会把发射信号带出。即使尚未写入用户资料，烧写、上电或复位后也可能自动发出校准音和 LTE 广播。板子无法检测屏蔽状态，开箱前请先断电。

## 屏蔽箱内的手机演示

我们的手机实验在受控的射频屏蔽环境中完成。请遵守所在地的无线电管理法律法规，为所用设备和频率取得必要许可，合理使用无线电频谱资源，[防止有害干扰](https://www.itu.int/en/mediacentre/backgrounders/Pages/radio-interference.aspx)。屏蔽措施不能替代所需的发射许可。

### 准备测试卡与手机数据连接

1. 先给板子断电。[准备实体测试卡](usim.zh-CN.md)，保留配套用户参数，稍后写入 S31。
2. 将测试卡插入支持 B41 的手机，选它作为移动数据卡，开启蜂窝数据、关闭 Wi-Fi。先保留手机自动配置的接入点（APN）。
3. **是否需要手填 APN 取决于手机。** [固件](../main/eps.c)在激活默认数据承载时下发 `babylte` 和 IPv4 地址 `172.16.0.2`，初始接入请求无需携带同名 APN。如果手机没有可用的数据接入点，或已注册却没有数据连接，再按下表为测试卡单独添加配置。

iPhone 请先确认蜂窝数据使用测试卡。若测试卡允许编辑，在“设置 → 蜂窝网络 → 蜂窝数据网络”的蜂窝数据栏填入 `babylte`，用户名和密码留空。入口是否可见取决于运营商配置。参见 [Apple 的 APN 设置说明](https://support.apple.com/zh-cn/102483)。

Android 常见入口为 **设置 → 移动网络 → 测试卡 → 接入点名称（APN）→ 新建**。菜单名称因机型而异。填完后保存并选中新建的配置，其余字段保持默认。

| 字段 | 填写内容 |
| --- | --- |
| 名称 | `ChipCell`（仅作显示） |
| APN | `babylte` |
| APN 协议 | IPv4 |
| APN 类型（若有） | `default` |
| 用户名和密码 | 均留空 |

如果手机的 LTE 接口已获得 `172.16.0.2` 且能打开本地网页，保持原设置即可。APN 在手机的移动网络设置中配置，无需填入测试卡的鉴权字段。

### 烧写预编译固件

解压 `chipcell-<提交号>-n16r16.zip`，在含有 `flash_args` 的目录打开终端。包内引导程序、分区表和应用共同组成一套固件。首次安装请用专用空白实验板，将 `/dev/ttyACM0` 换成实际 USB 串口。如有旧系统请先备份。

Linux 下使用 Python 3.10 或更新版本，需已安装 `python3-venv`。下面几行在本地安装烧写和配置工具，无需安装编译器。自行编译的用户跳过此段，改用文末的 ESP-IDF 烧写命令。

```sh
python3 -m venv .venv
. .venv/bin/activate
python -m pip install esptool==5.7.0 esp-idf-nvs-partition-gen==0.4.0
python -m esptool --chip esp32s31 --port /dev/ttyACM0 --no-stub write-flash @flash_args
```

### 首次配置与上电

1. 烧写命令只写三个区域，保留 ChipCell 的 NVS 分区。固件不含卡密钥。首次在空板上使用时，在同一个 Python 环境里[写入一次配套测试卡资料](subscriber.zh-CN.md)。每次复位都可能启动广播。准备期间若想等手机就绪再开始，可先断开隔离的参考信号。
2. 接入隔离的参考信号，打开 USB 串口，在闭合的屏蔽环境中上电或复位。使用串口前先退出其他监视器，下面的终端按 Ctrl+] 退出。

```sh
python -m serial.tools.miniterm /dev/ttyACM0 115200
```

[串口进度表](../README.zh-CN.md)列出整个流程。预热 10.24 秒，两个参考频点共用 8 秒搜索预算。取得本次校频结果或读到有效缓存后自动软重启一次，应用补偿并开始空闲计时。`timer=idle` 时，注册、承载恢复或有效上行回应都会重新计时 5 分钟。**手机持续回应时可能一直发射，开箱前先断电。** 有有效缓存时，两路参考都未解出也可能发射。空板第一次需要实时参考。完成第一个广播半帧后提示 `event=on_air`。后续阶段首次到达时各提示一次，停发后汇总。两次事件之间串口安静是正常的。

### 打开网页

手机注册成功后会获得 `172.16.0.2`。关闭 Wi-Fi，保持蜂窝数据开启，在浏览器输入完整的 `http://172.16.0.1/`。如果系统提示网络无法访问互联网，请保持连接。

[本地网页](../main/page.c) 由 S31 的 lwIP 线程在 LTE 接口的 TCP 80 端口直接应答。仅支持根路径的 HTTP/1.0 和 HTTP/1.1 GET、HEAD。无外部资源，单次响应后关闭连接。最多同时接收三个请求头，每个上限 4096 字节，约 10 秒超时。无需网线或外部 DNS 服务器，不提供 HTTPS 或互联网转发。停发后查看 `HTTP get/head/bad/timeout`，手机实际收到的内容需在手机核验。

手机注册时，板子通过默认承载的协议配置选项（PCO）下发本地 DNS 地址 `172.16.0.1`。直接输入网页 IP 无需解析域名，但手机在启用蜂窝数据时也可能检查 DNS 配置。

### 可选以太网转发

可在 `idf.py --preview menuconfig` 的 ChipCell 菜单开启 `CONFIG_CHIPCELL_ETHERNET` 后重新编译烧写。该模式替换本地网页，吞吐和连续性不保证。启动前接入独立 DHCP 实验网，避开 `172.16.0.0/30`。若已取得 IPv4 DNS，注册时通过默认承载 PCO 下发。手机仍可 ping 本地网关，网页需访问有线侧服务器。

## 如何排错

按[串口进度表](../README.zh-CN.md)找最后到达的阶段。`scan_failed` 只表示这个参考频点失败，程序可能继续搜索下一频点。

| 现象 | 首先检查 |
| --- | --- |
| `reason=no_mib`、`short_window` 或 `unstable` | 未解出广播、一致观测不足或频偏不稳。检查参考信号通路 |
| `no_reference_or_reset` | 意外复位或校频记录无效。保持隔离，排查复位原因 |
| `tx_failed` | 查看最后的 `PLAY` 原因和已完成的半帧数 |
| `no_reference` | 检查参考通路、频点、普通 CP 与 MIB 译码。`CAL_CACHE unavailable=1` 表示当前载频没有可用校频记录。详见[校频原理](architecture.zh-CN.md) |
| `warmup_failed` 或 `timing_failed` | 最后一条 `PLAY` 的 `reason`、320 MHz 双核配置与 PSRAM |
| `EPS vectors=0` | 核对测试卡配置、NVS 和序列号。不要用旧镜像覆盖计数器 |
| `registered=0` | 依次查看 `PRACH`、`RAR`、`MSG3` 和 `EPS_REPORT` |
| `PRACH_TIMING` | `waits` 为等待次数，`max_cycles` 为最长等待。若跳过采集，`busy` 表示到截止时缓冲仍被占用，`late` 表示已空闲但准备时间不足。 |
| iPhone 提示“未能激活蜂窝数据网” | 确认测试卡用于蜂窝数据，APN 为 `babylte`。旧版本请升级到下发本地 DNS 的固件，再开关飞行模式重新注册。检查 `bearer_ready` 之后是否出现 `ipv4_up`，见 [iPhone 实测](results.zh-CN.md) |
| 已有 `bearer_ready` 但未见 `http_syn` | 确认使用本地网页模式，选测试卡上网并关闭 Wi-Fi。若看到 `port_443`，手动输入完整的 `http://172.16.0.1/`。再核对 APN |
| 看到 `http_syn` 后没有 `http_connected` | 80 端口已收到连接请求，握手尚未完成。检查无线链路与承载恢复次数 |
| 看到 `http_connected` 后没有 `http_get` | 查看浏览器是否请求根路径，检查 `HTTP` 的 `bad` 和 `timeout`。这些日志只报告每种事件首次发生的时刻 |
| `tx_complete rf=off` | 本次广播已结束。播放完成不代表手机已收到数据 |

## 在 Linux 上直接编译

使用普通 Linux 终端和 ESP-IDF 自带的 `idf.py`，无需 Docker、虚拟机、其他项目仓库或开发板。建议从 **Ubuntu 24.04 LTS x86-64** 开始。首次安装需要联网。请把源码解压到路径不含空格的目录，进入含有 `CMakeLists.txt` 的 ChipCell 根目录，打开 Bash 终端。

### 1. 安装编译依赖

Ubuntu 24.04 可执行下列命令。已有依赖时跳过安装。SDK 要求 **Python ≥ 3.10、CMake ≥ 3.22**。Ubuntu 20.04 自带的版本偏旧，需先升级这两项。

```sh
sudo apt-get update
sudo apt-get install -y git wget ca-certificates flex bison gperf build-essential python3 python3-pip python3-venv cmake ninja-build ccache libffi-dev libssl-dev dfu-util libusb-1.0-0
python3 --version
cmake --version
```

### 2. 安装固定版本的 ESP-IDF

本项目使用芯片专用 PHY 接口和预览目标。请使用[这个公开提交](https://github.com/espressif/esp-idf/tree/624ded6069c4399e190d62b39ea67d2789ea496f)，仅核对版本号还不够。首次安装在仓库旁新建 `chipcell-idf`。已有同一提交和工具链时，只执行最后两行，按实际路径加载环境。

```sh
git init ../chipcell-idf
git -C ../chipcell-idf remote add origin https://github.com/espressif/esp-idf.git
git -C ../chipcell-idf fetch --depth 1 origin 624ded6069c4399e190d62b39ea67d2789ea496f
git -C ../chipcell-idf checkout --detach FETCH_HEAD
git -C ../chipcell-idf submodule update --init --recursive --depth 1 --jobs 6
../chipcell-idf/install.sh esp32s31
. ../chipcell-idf/export.sh
idf.py --version
```

每次打开新终端都要重新加载 `. ../chipcell-idf/export.sh`。若子模块下载中断，重新执行上面的 `submodule update` 命令，完成后再继续。浅克隆的 SDK 缺少版本标签时，`idf.py --version` 可能先提示 `No names found`，随后打印 `ESP-IDF v6.2.0`。可用 `git -C ../chipcell-idf rev-parse HEAD` 核对完整提交号。

### 3. 编译与烧写

[默认配置](../sdkconfig.defaults)已包含 PSRAM、随机接入、鉴权、IPv4 和本地网页。在干净源码目录执行前两行即可编译。第三行会烧写并重启，**仅限在上文要求的获准且闭合的屏蔽环境中执行**。

```sh
idf.py --preview set-target esp32s31
idf.py --preview build
idf.py --preview -p /dev/ttyACM0 flash
```

看到 `Project build complete` 即为编译成功。源码压缩包缺少 Git 版本信息的提示不影响使用。`build/chipcell.bin` 是位于 0x10000 的应用，首次烧写请使用上面的完整命令。之后按[板端配置](subscriber.zh-CN.md)写入测试用户。分区布局相同时，后续修改源码只需 `idf.py --preview -p /dev/ttyACM0 app-flash`，请勿覆盖用户序列号。参见[参数位置](settings.zh-CN.md)和[实测记录](results.zh-CN.md)。

## 实测硬件与编译环境

| 项目 | 实测配置 |
| --- | --- |
| 开发板 | ESP32-S31-Function-CoreBoard-1（N16R16），双核 320 MHz，40 MHz 晶振，16 MiB Flash 和 16 MiB PSRAM |
| 接口 | 通过 USB Serial/JTAG 烧写和查看日志。可选以太网模式使用板载 YT8531 PHY 和 RGMII 接口。 |
| PC 原生编译 | Ubuntu 20.04.5 LTS，x86-64，Linux `5.15.0-139-generic`，另装 Python 3.12.12、CMake 3.28.3、Ninja 1.11.1 |
| 额外编译验证 | Docker Engine 28.1.1，容器内为 Ubuntu 24.04.4 LTS，Python 3.12.3、CMake 3.28.3、Ninja 1.11.1 |
| SDK 与编译器 | ESP-IDF 6.2.0，[提交 `624ded60`](https://github.com/espressif/esp-idf/tree/624ded6069c4399e190d62b39ea67d2789ea496f)，预览目标 `esp32s31`，`riscv32-esp-elf-gcc` 16.1.0 |
| 手机 | vivo S17t，实体测试 USIM，LTE B41 |
