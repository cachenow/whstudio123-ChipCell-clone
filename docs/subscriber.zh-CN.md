# 在 S31 上配置测试用户

[English](subscriber.md) · **简体中文** · [ChipCell 首页](../README.zh-CN.md)

先看[实体卡写卡指南](usim.zh-CN.md)或[eSIM 兼容性](interop.zh-CN.md)。本页是板端步骤。

仅接收时跳过本页。手机演示需要你自己的实验 USIM 和发卡方提供的配套参数。下面的步骤只配置 S31，不会改写 SIM 卡。板上的 NVS **未加密**，请妥善保管板子、配置文件和串口日志。

## 写入前检查

- 在空白专用实验板上先安装[仅接收固件及分区表](getting-started.zh-CN.md)，保持发射关闭。操作串口前退出串口监视器。
- 手机需要支持 LTE TDD B41。固定配置使用 PLMN `00101`、15 位 IMSI、Milenage、AMF `8000`、EEA2/EIA2 和 IPv4 APN `babylte`。
- 从测试卡资料中取得 16 字节 K、16 字节 **OPc** 和下一个未使用的序列号。OP 与 OPc 是不同参数。仓库不提供示例密钥。
- **以下镜像仅用于首次配置。** 写入会替换整个 NVS 分区，包括原有的用户序列号和频偏缓存。日常更新固件应保留 NVS，不要写回旧序列号。固件尚未实现 AUTS 重同步。

## 离线生成 NVS 镜像

在已加载 ESP-IDF 的终端中，进入仓库外的空白私有目录。自动生成和手工填写二选一。密钥不要出现在命令参数、终端历史或截图中。

### 方法一 · 让 Python 排好字节

在该目录将以下内容另存为 `prepare.py`，在本地交互终端运行 `python prepare.py`。按提示输入测试用户的四个值，输入不回显。脚本检查格式并新建 `subscriber.csv`，已有同名文件时停止。它无法检查密钥是否与卡相符。完成后跳到“生成分区镜像”。

```python
import os, re
from getpass import getpass

def field(prompt, pattern):
    value = getpass(prompt)
    if not re.fullmatch(pattern, value):
        raise SystemExit("Invalid field")
    return value

imsi = field("IMSI: ", r"00101[0-9]{10}")
k = field("K: ", r"[0-9a-fA-F]{32}")
opc = field("OPc: ", r"[0-9a-fA-F]{32}")
sqn = int(field("Next SQN (decimal): ", r"[0-9]{1,15}"))
if sqn >= (1 << 48) - 256:
    raise SystemExit("SQN out of range")
identity = imsi[0] + "9" + "".join(imsi[i+1] + imsi[i] for i in range(1, 15, 2))
os.umask(0o077)
with open("subscriber.csv", "x", encoding="ascii") as out:
    out.write("key,type,encoding,value\nchipcell,namespace,,\n")
    out.write(f"subscriber,data,hex2bin,{identity}{k}{opc}\nsqn,data,u64,{sqn}\n")
```

### 方法二 · 手工填写

将以下模板保存为 `subscriber.csv`，在本地替换两个占位符。以虚构的 IMSI `001010000000001` 为例，前 8 字节应为 `09 10 10 00 00 00 00 10`。

```csv
key,type,encoding,value
chipcell,namespace,,
subscriber,data,hex2bin,<80_HEX_DIGITS>
sqn,data,u64,<NEXT_SQN_DECIMAL>
```

| 字段 | 编码 |
| --- | --- |
| `subscriber` 前 8 字节 | EPS 移动身份。将 IMSI 各位依次记作 d1 到 d15。首字节的高、低半字节分别为 d1 和 9。后续依次为 d3/d2、d5/d4，直到 d15/d14。保留前导零。 |
| 随后 16 字节 | 原始字节顺序的 K |
| 最后 16 字节 | 原始字节顺序的 OPc |
| `sqn` | 独立的十进制无符号整数，小于 2⁴⁸ − 256。每次广播前预留 256 个序号。 |

将前三段拼成恰好 80 个十六进制字符，不加空格和前缀。对应代码见 [NVS 读取](../main/subscriber.c)和[配置结构](../main/eps.h)。

## 生成分区镜像

在私有目录中使用 ESP-IDF 自带的生成工具。

```sh
umask 077
python -m esp_idf_nvs_partition_gen generate subscriber.csv subscriber.bin 0x6000
test "$(wc -c < subscriber.bin)" -eq 24576
```

## 首次写入空白实验板

确认实际串口。先读取板子的分区信息，只有当 NVS 偏移和长度与[仓库分区表](../partitions.csv)一致，输出为 `0x9000 0x6000`，且没有需要保留的 NVS 数据时才继续。

```sh
PORT=/dev/ttyACM0
TOOL="$IDF_PATH/components/partition_table/parttool.py"
python "$TOOL" --port "$PORT" get_partition_info --partition-name nvs
```

以下命令会擦除并替换 **NVS 全部内容**，只在空白实验板首次配置时执行一次。

```sh
python "$TOOL" --port "$PORT" write_partition --partition-name nvs --input subscriber.bin
```

回到[屏蔽实验步骤](getting-started.zh-CN.md)。`EPS vectors=8` 表示板端已生成鉴权数据。最后一条 `EPS` 中出现 `registered=1` 才表示完成了一次注册。鉴权失败时，先核对发卡方配置与序列号状态。请勿公开配置文件或 Flash 备份。
