# Build, boot and phone demo

**English** · [简体中文](getting-started.zh-CN.md) · [ChipCell home](../README.md)

**Pick one build.** For a board-only check, choose the basic configuration. For a phone, start with N16R16 and leave TX off. Run only one of the two `set-target` commands. For page text, frequency or Ethernet, see [what to change](settings.md).

## Build

Use an ESP32-S31 with 16 MiB of flash and a 40 MHz reference. Optional Ethernet support targets the Function-CoreBoard-1 with a YT8531 PHY. This project uses private PHY interfaces, so use the tested [ESP-IDF revision](https://github.com/espressif/esp-idf/tree/624ded6069c4399e190d62b39ea67d2789ea496f).

Run these commands from the ChipCell root in a Linux shell with the ESP-IDF build prerequisites installed. If you already have this SDK revision, source its export script and skip installation.

```sh
git clone --no-checkout https://github.com/espressif/esp-idf.git ../chipcell-idf
git -C ../chipcell-idf checkout --detach 624ded6069c4399e190d62b39ea67d2789ea496f
git -C ../chipcell-idf submodule update --init --recursive --depth 1
../chipcell-idf/install.sh esp32s31
. ../chipcell-idf/export.sh
```

### Basic receive-only build

```sh
idf.py --preview set-target esp32s31
idf.py --preview build
```

The output is `build/chipcell.bin`. The target is a preview in this SDK. A clean build uses 320 MHz, USB Serial/JTAG, Ethernet off and **LTE transmission disabled**. Check menuconfig if reusing an existing sdkconfig.

### N16R16 build for the phone demo

Choose this build in a clean checkout for the phone demo. It enables PSRAM and keeps TX off initially. The 250 MHz PSRAM shares MPLL500 with RGMII. Keep the Ethernet DMA buffers and descriptors, decoder scratch and task stacks on chip. With the pinned SDK, enabling `CONFIG_ETH_DMA_USE_PSRAM` caused a misaligned load in `Cache_WriteBack_Addr` during Ethernet transmission while RF was active. Only software queues use PSRAM for Ethernet traffic. The default RX-only configuration still builds without PSRAM.

```sh
idf.py --preview -D 'SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.psram' set-target esp32s31
idf.py --preview build
```

## First boot

Use a dedicated lab board. A full flash replaces the bootloader, partition table and application. Back up any existing installation first. The supplied layout has one factory app at 0x10000 and no OTA slots. Select the correct USB port.

```sh
idf.py --preview -p /dev/ttyACM0 flash monitor
```

1. The default demo needs no cable. Only for experimental forwarding, connect Ethernet to a DHCP router. Look for `ETH link=up` and `ETH ipv4=...` on the serial console. The radio can run without a lease.
2. RX-only boots start with a two-second timing rehearsal. Enable `CONFIG_CHIPCELL_LONG_REHEARSAL` under ChipCell for a 60-second stress test. The default TX rehearsal lasts 60 seconds. Disabling the long rehearsal runs one 1,024-frame cycle (10.24 s) and keeps the post-calibration timing checks. Supply an isolated normal-CP LTE TDD reference at 2330.0 or 2624.6 MHz with a decodable MIB.
3. On a stable result, the board restarts once, applies the correction and rehearses again. Expect `ChipCell state=dry_complete rf=off`. By default, with no suitable reference it stops at `no_reference`. A timing failure stops playback. Read the last `PLAY` line for the failing stage.

## Phone demo in an isolated enclosure

With TX still off, [prepare the physical test USIM](usim.md), then [provision the S31](subscriber.md) with the same profile and return to the repository root. Use a Band 41 phone and select the test SIM for mobile data. If the phone needs a manual APN, enter `babylte` and select IPv4.

**Continue only in an authorized, RF-isolated lab.** Enclose the phone and board and isolate the reference feed from the transmit path. Flashing, powering up or resetting a TX build can trigger a calibration tone and an LTE broadcast (default 2500 MHz). The board cannot detect shielding. Disconnect power before opening the enclosure.

In `idf.py --preview menuconfig`, check these **ChipCell** options. Settings persist in the local `sdkconfig`.

| Option | First demo | Effect |
| --- | --- | --- |
| `CHIPCELL_SHIELDED_TX` | On | One timed transmission after startup checks |
| `CHIPCELL_LAB_SECONDS` | 60 | Duration in seconds, range 60–3,600, menu default 600 |
| `CHIPCELL_LONG_REHEARSAL` | Off | Rehearse for 10.24 seconds before TX, or 60 seconds when enabled |
| `CHIPCELL_HOLDOVER` | Off | Require a fresh reference. Enabling this can permit TX without a reference |
| `CHIPCELL_PRACH`, `CHIPCELL_RAR`, `CHIPCELL_IP` | All on | Access, registration and an IPv4 bearer |
| `CHIPCELL_ETHERNET` | Off | Serve the local page. Enabling this selects Ethernet forwarding |

For the same partition layout, update only the app. The commands below restart the board.

```sh
idf.py --preview build
idf.py --preview -p /dev/ttyACM0 app-flash monitor
```

### Open the page

Wait for the phone to register with address `172.16.0.2`. Turn off Wi-Fi, leave cellular data enabled and enter `http://172.16.0.1/` including the scheme. Stay connected if the phone reports no internet access.

[The page](../main/page.c) runs on the S31 in the lwIP thread, bound to LTE TCP port 80. It serves HTTP/1.0 and HTTP/1.1 GET and HEAD for the root path, then closes the connection. Up to three clients can send headers of at most 4,096 bytes with a timeout of about ten seconds. No cable, DNS or external assets are required. HTTPS and internet forwarding are unavailable. After RF shutdown, check `HTTP get/head/bad/timeout` and verify delivery separately on the phone.

### Optional Ethernet forwarding

This experimental mode replaces the local page. Enable `CONFIG_CHIPCELL_ETHERNET` under ChipCell in `idf.py --preview menuconfig`, rebuild and flash. Throughput and continuity are not guaranteed. Before boot, connect a dedicated DHCP lab uplink outside `172.16.0.0/30`. The board advertises the first available IPv4 DNS server in the default bearer PCO at attach time. Ping the local gateway or request a page from a wired host.

## Troubleshooting

Rehearsals also print counters. Inspect the final group around `PLAY rf=1` and verify the result on the phone.

| Symptom | First check |
| --- | --- |
| `no_reference` | Reference path, frequency, normal CP and MIB decode. See [calibration](architecture.md) |
| `warmup_failed` or `timing_failed` | Last `PLAY` reason, fixed dual-core 320 MHz setup and PSRAM |
| `EPS vectors=0` | Test profile, NVS and next sequence number. Never restore an obsolete counter |
| `registered=0` | Follow `PRACH`, `RAR`, `MSG3` and `EPS_REPORT` in order |
| Registered but the page fails | Check mobile data, APN, HTTP scheme and Ethernet setting. Inspect `HTTP get`, `GATEWAY` and `SERVICE` |
| `tx_complete rf=off` | The timed run ended. Playback alone cannot prove delivery |

After the experiment, replace the TX image with an app built with `CHIPCELL_SHIELDED_TX` off before ordinary power-up. See [measurements](results.md).
