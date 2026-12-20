# eSIM 和 NoModem 兼容性

[English](interop.md) · **简体中文** · [ChipCell 首页](../README.zh-CN.md)

**两条路径都未与 ChipCell 实机联调，待验证。** 想复现实测结果，请先用[实体测试 USIM](usim.zh-CN.md)。已有这张卡可以跳过本页。

## eSIM 提示填号码，具体填什么？

分两步看。手机从发卡方下载配置，S31 保存与它配套的实验用户资料。板载网页不能签发 eSIM，也不能提供运营商配置下载。

| 看到的字段 | 填写方法 |
| --- | --- |
| 手机号码 / MSISDN / 本机号码 | ChipCell 数据演示不需要手机号。可选字段保持原样。若运营商要求用手机号验证账户，使用其分配的号码。 |
| 手机要求二维码或激活码 | 使用发卡方给这份 eSIM 的激活信息。若分开询问 SM-DP+ 地址、激活码、确认码，按发卡资料逐项填写。 |
| EID / ICCID | 分别是设备 eUICC 标识和已安装配置的标识。都不能填到 S31 的用户身份字段。 |
| 实验配置生成页面要求 MCC、MNC 和 IMSI | 选择支持自定义实验网络的发卡服务。ChipCell 的 MCC 为 `001`，MNC 为 `01`，15 位测试 IMSI 以 `00101` 开头。见[字段对照表](usim.zh-CN.md)。 |
| S31 用户配置 | 与实验配置匹配的 IMSI、K、OPc 和下一可用 SQN。二维码和电话号码都无法代替这些字段。 |

**购买前先确认**发卡服务支持手机的 eUICC、允许使用该实验 PLMN，并能提供实验网络侧匹配的 Milenage 参数与序列号状态。普通旅行 eSIM 只有激活二维码，信息不足。使用测试证书的配置可能要求专用测试 eUICC。可参考 [sysmocom eSIM Manager 手册](https://esim.sysmocom.de/manual/)，该服务与 ChipCell 的配合待验证。

1. 先用独立网络联网安装。核对具体机型和销售地区是否支持 eSIM。参考 [Apple 的 eSIM 设置说明](https://support.apple.com/en-us/118669)或 [Google Pixel 设置说明](https://support.google.com/pixelphone/answer/16115470?hl=en)。其他 Android 手机菜单可能不同。
2. 选择“添加 eSIM”，扫描发卡方的二维码。手动输入时对照上表。请勿将二维码、EID、激活码或导出的配置贴到公开问题中。
3. 安装兼容的实验配置后，[配置专用 S31](subscriber.zh-CN.md)。选择该线路作为移动数据卡，关闭自动切换数据卡，再关闭 Wi-Fi。需要时设置 IPv4 APN `babylte`。
4. 进行[屏蔽箱内的演示](getting-started.zh-CN.md)。板端完成受保护的注册，手机通过 LTE 收到正确网页，才算验证通过。安装成功只能证明下载步骤成功。

## 另一块 ESP32 能跑 NoModem 当手机吗？

**按已核对的上游配置，暂时不能直接注册。** [NoModem](https://github.com/jonathanmuller/NoModem/tree/c47d28d62d4e1b0a96826e987c8fd857d81acecb) 在 ESP32-S3 上扮演终端。它的 SoftSIM 是终端使用的软件配置。手机 eSIM 的下载码和 ChipCell 的 NVS 镜像都不能当作 NoModem 的 SoftSIM 文件。

| 项目 | ChipCell | NoModem `c47d28d` |
| --- | --- | --- |
| 角色 | ESP32-S31 基站 | ESP32-S3 扫描器或终端 |
| 无线参数 | B41，2500 MHz，TDD 配置 1，5 MHz，25 RB | 文档中的终端示例采用 FDD B1 10 MHz 或实验性 B7 20 MHz |
| 发现小区 | PCI 42，PLMN `00101` | 默认扫频跳过 2500 MHz。可能报告 TDD 候选，但不解该小区的 MIB 和 SIB1。 |
| 注册 | 单个实验用户 | 上游没有文档说明可按 B41 TDD 5 MHz 接入。 |

### 仅接收的对照实验 · 待验证

保持屏蔽环境。在**第二块板子**上运行 NoModem 的[小区扫描器](https://github.com/jonathanmuller/NoModem/blob/c47d28d62d4e1b0a96826e987c8fd857d81acecb/docs/getting-started.md)，不要运行会发射的 sockets 应用。在扫描器的 `lte>` 提示符下，分别于 ChipCell 停发和获准广播期间输入以下范围。

```text
scan 2499 2501
```

记录该硬件能否调到此范围，比较是否仅在广播时于 2500 MHz 附近出现 PCI 42 的 TDD 候选。也可能没有结果。[命令解析代码](https://github.com/jonathanmuller/NoModem/blob/c47d28d62d4e1b0a96826e987c8fd857d81acecb/apps/cell_scan/main/app_main.c)接受以 MHz 为单位的上下限。[扫描器](https://github.com/jonathanmuller/NoModem/blob/c47d28d62d4e1b0a96826e987c8fd857d81acecb/apps/cell_scan/main/scan.c)会跳过 TDD 详细解码，也可能丢弃弱候选。只看到 PCI 不能证明读到了 PLMN 或完成了注册。

完整互通还需要 TDD 系统信息、25 RB 处理、匹配的随机接入和反馈时序，以及与 S31 配套的实验 SoftSIM。只改 APN 或频率不能补齐这些能力。见[上游路线图](https://github.com/jonathanmuller/NoModem/blob/c47d28d62d4e1b0a96826e987c8fd857d81acecb/docs/roadmap.md)和 [ChipCell 路线图](../ROADMAP.zh-CN.md)。 参见[修改中心频率](settings.zh-CN.md)。
