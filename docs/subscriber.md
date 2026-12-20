# Provision the S31 for one test subscriber

**English** · [简体中文](subscriber.zh-CN.md) · [ChipCell home](../README.md)

Start with the [physical USIM guide](usim.md) or [eSIM compatibility](interop.md). This page covers the board side.

Skip this step for receive-only builds. For the phone demo, use your own lab USIM and matching credentials from its issuer. This procedure configures the S31. It does not program the SIM. The device stores the profile in **unencrypted** NVS. Keep the board, files and serial logs private.

## Before you write

- Start with the [receive-only firmware and partition layout](getting-started.md) on a dedicated, blank lab board. Leave TX off. Stop the serial monitor before using the port.
- The phone must support LTE TDD Band 41. The fixed profile uses PLMN `00101`, a 15-digit IMSI, Milenage, AMF `8000`, EEA2/EIA2 and APN `babylte` with IPv4.
- Obtain the 16-byte K, 16-byte **OPc** and the next unused sequence number from your test profile. OP and OPc are different values. No example credentials are shipped.
- **Use the image below for first provisioning only.** It replaces the entire NVS partition, including any existing subscriber counter and saved frequency correction. For routine firmware changes, keep NVS intact. Never reflash an old sequence number. This build does not implement AUTS resynchronization.

## Create the NVS image offline

In the ESP-IDF shell, enter an empty private directory outside the repository. Pick one method below. Keep secrets out of command arguments, shell history and screenshots.

### Option A · let Python arrange the bytes

Save the following as `prepare.py` there and run `python prepare.py` in a local interactive terminal. All four inputs are hidden. It checks field formats and creates `subscriber.csv` without overwriting an existing file. It cannot check that the keys match the card. Continue at “Generate the partition image”.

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

### Option B · fill out the CSV manually

Save this template as `subscriber.csv` and replace both placeholders locally. For the fictional IMSI `001010000000001`, the first eight bytes are `09 10 10 00 00 00 00 10`.

```csv
key,type,encoding,value
chipcell,namespace,,
subscriber,data,hex2bin,<80_HEX_DIGITS>
sqn,data,u64,<NEXT_SQN_DECIMAL>
```

| Field | Encoding |
| --- | --- |
| First 8 bytes of `subscriber` | EPS mobile identity. Number the IMSI digits d1 through d15. The high and low nibbles of byte 1 are d1 and 9. The following pairs are d3/d2, d5/d4, …, d15/d14. Preserve leading zeros. |
| Next 16 bytes | K in its original byte order |
| Last 16 bytes | OPc in its original byte order |
| `sqn` | Separate unsigned decimal integer, less than 2⁴⁸ − 256. Each broadcast reserves 256 values in advance. |

Join the three byte fields into exactly 80 hex digits without spaces or a prefix. See [the NVS reader](../main/subscriber.c) and [the profile layout](../main/eps.h).

## Generate the partition image

In the private directory, run the generator included with ESP-IDF.

```sh
umask 077
python -m esp_idf_nvs_partition_gen generate subscriber.csv subscriber.bin 0x6000
test "$(wc -c < subscriber.bin)" -eq 24576
```

## First write to a blank lab board

Check the actual port and partition before writing. The first command reads the device layout. Continue only if the NVS offset and size match [partitions.csv](../partitions.csv), `0x9000 0x6000`, and there is no existing data to keep.

```sh
PORT=/dev/ttyACM0
TOOL="$IDF_PATH/components/partition_table/parttool.py"
python "$TOOL" --port "$PORT" get_partition_info --partition-name nvs
```

The next command erases and replaces **all NVS data**. Do this once on the blank board only.

```sh
python "$TOOL" --port "$PORT" write_partition --partition-name nvs --input subscriber.bin
```

Return to the [shielded demo](getting-started.md). `EPS vectors=8` indicates that the board prepared the authentication data. Check the final `EPS` line for `registered=1` to confirm a completed attach. If authentication fails, check the issuer’s profile and sequence state before retrying. Do not post profile files or a flash dump.
