# ChipCell

**One chip. One cell.** · [中文](README.zh-CN.md)

How much of an LTE cell fits inside a Wi-Fi microcontroller?

ChipCell uses the ESP32-S31's own radio and two RISC-V cores to measure a reference cell, correct carrier offset and play a 5 MHz LTE TDD downlink. One core prepares the next system frame number while the other feeds two banks of RF SRAM. A single firmware image holds the waveform and runs the receiver. No external SDR or host IQ stream is required.

**Experimental broadcast and optional random access monitoring.** The first networking goal is one phone loading a small web page over LTE through the board's Ethernet port. The wired interface can request an IPv4 lease for the board. Phone registration, a cellular data bearer and IP forwarding are still missing.

## Build

Use an ESP32-S31 with 16 MiB of flash and a 40 MHz reference. Ethernet targets the Function-CoreBoard-1 with a YT8531 PHY. Disable it under **ChipCell** in menuconfig on other boards. This project uses private PHY interfaces, so use the tested [ESP-IDF revision](https://github.com/espressif/esp-idf/tree/624ded6069c4399e190d62b39ea67d2789ea496f).

With the Linux ESP-IDF build prerequisites installed, start in the ChipCell checkout. Skip the first block if that SDK and its tools are already installed.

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

The output is `build/chipcell.bin`. The target is a preview in this SDK. A clean build uses 320 MHz, USB Serial/JTAG, wired DHCP and **LTE transmission disabled**. Check menuconfig if reusing an existing sdkconfig.

## First boot

Use a dedicated lab board. A full flash replaces the bootloader, partition table and application. Back up any existing installation first. The supplied layout has one factory app at 0x10000 and no OTA slots. Select the correct USB port.

```sh
idf.py --preview -p /dev/ttyACM0 flash monitor
```

1. Connect Ethernet to a DHCP router. Look for `ETH link=up` and `ETH ipv4=...` on the serial console. The radio can run without a lease.
2. Allow 60 seconds for a timed memory rehearsal. Supply an isolated normal-CP LTE TDD reference at 2330.0 or 2624.6 MHz. The receiver needs a decodable MIB. Each frequency gets up to 144 capture attempts with a 20-second search budget.
3. On a stable result, the board restarts once, applies the correction and rehearses again. Expect `ChipCell state=dry_complete rf=off`. With no suitable reference it stops at `no_reference`. A timing failure stops playback. Read the last `PLAY` line for the failing stage.
4. For the optional broadcast, use only an authorized, RF-isolated lab setup. Select **ChipCell → Enable a single 60-second broadcast** in `idf.py --preview menuconfig`, then build and flash. This setting persists. Power-up or hardware reset can trigger a calibration tone and one 60-second transmission after the checks pass. Disconnect power before opening the enclosure. The board cannot detect shielding.

The lab profile uses B41 at 2500 MHz, PCI 42, PLMN 00101, 25 RB, TDD configuration 1 and special subframe configuration 0. A successful run reports `tx_complete` and returns to idle. A completed playback counter alone cannot verify RF quality or phone reception.

## Listening for a phone

Enable `CONFIG_CHIPCELL_PRACH` in the ChipCell menu to rehearse the buffer handoff and correlation without transmitting. Both this option and shielded TX default to off. A dry run uses synthetic buffer contents. Only a shielded broadcast with both options enabled listens for real uplink preambles.

The current SIB2 offers PRACH in subframe 3 every 10 ms. The receiver covers odd frame numbers only, once per 20 ms. This leaves the longer flash reads in even frames undisturbed. CPU1 takes a bounded 16 Msps snapshot into bank B, copies selected sample pairs to 8 KiB of SRAM and restores all 108 downlink pages before SF4. CPU0 runs a 1,024-point correlation after SF4. The two-sample averaging stage is intended for an isolated single phone. Its rejection of other channels is limited.

After RF shutdown, check the `PRACH` summary. A full 60 s run should have 3,000 captures and analyses, zero skips. Cycle counts use 320 cycles per microsecond. Up to 16 recent `PRACH_HIT` records show candidate preamble IDs, residual delay in 16 Msps samples and a seven-byte MAC response preview. The delay includes unmeasured hardware latency. The preview uses a fixed temporary identifier and a three-PRB Msg3 grant at MCS 0. `sent=0` means the response never went on air. Preamble detection, radio turnaround and gain still need verification on hardware with a phone.

## Inside the firmware

| Path | Purpose |
| --- | --- |
| [main/main.c](main/main.c) | Boot sequence and one-shot RF policy |
| [main/cal.c](main/cal.c) | 16 to 1.92 Msps conversion, PSS/SSS, PBCH and frequency estimation |
| [main/radio.c](main/radio.c) | Hardware playback and deadline checks |
| [main/prach_radio.h](main/prach_radio.h) | SF3 capture, buffer restoration and bounded diagnostics |
| [main/prach.c](main/prach.c) and [main/rar.h](main/rar.h) | Preamble correlation and MAC response preview |
| [main/replay.c](main/replay.c) | IQ expansion, PBCH overlay and carrier correction |
| [main/waveform](main/waveform) | Fixed signal tables for this cell and RF memory checks |
| [main/ethernet.c](main/ethernet.c) | RGMII, PHY configuration and DHCP |
| [radio](radio) | S31 clock assumptions, RF setup and vector memory copies |

The firmware keeps 200 frequently used pages in RF RAM, expands the remaining pages from flash and renders PBCH for the current frame. The included tables fix the cell identity, SIBs and resource layout. Changing these requires new tables. Offline generation and validation tools live outside this firmware project.

## Credits and license

ChipCell firmware is distributed under [GPL-3.0-or-later](LICENSE). See [NOTICE.md](NOTICE.md) for the RF implementation, waveform sources and SDK dependencies. Contributions should identify the SDK revision, board, build options and observed behavior. Please redact device identifiers and keep captures, credentials and binaries out of issues and patches.
