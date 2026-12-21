# Build, boot and phone demo

**English** · [简体中文](getting-started.zh-CN.md) · [ChipCell home](../README.md)

**One firmware for the ESP32-S31 N16R16.** Use the prebuilt ZIP below or build the same firmware with ESP-IDF at the end of this guide. Either way, the phone demo needs a dedicated board, a B41 phone, a matching test subscriber and an isolated normal-CP LTE TDD reference at 2330.0 or 2624.6 MHz with a decodable MIB. No Ethernet cable is required.

> [!WARNING]
> **Before connecting USB**, enclose the phone and board and isolate the reference feed from the transmit path. Flashing, powering up or resetting can automatically trigger a calibration tone and LTE transmission, even with blank subscriber storage. The board cannot detect shielding. Disconnect power before opening the enclosure.

## Phone demo in an isolated enclosure

We ran the phone tests in a controlled, shielded enclosure. Follow local radio regulations, obtain all required permissions for the equipment and frequencies used, and [prevent harmful interference](https://www.itu.int/en/mediacentre/backgrounders/Pages/radio-interference.aspx). Shielding alone does not grant permission to transmit.

### Prepare the test SIM and mobile data

1. With the board unplugged, [prepare the test USIM](usim.md) and keep its matching credentials for the S31.
2. Insert the test USIM into a Band 41 phone. Select it for mobile data, enable cellular data and turn off Wi-Fi. Start with the phone’s automatic APN settings.
3. **Manual APN entry depends on the phone.** The [firmware](../main/eps.c) supplies `babylte` and IPv4 address `172.16.0.2` when it activates the default data bearer. It does not require a matching APN in the initial request. If the phone has no usable data profile or registers without a data connection, use the settings below for the test SIM only.

On iPhone, select the test SIM for cellular data. If the test profile permits editing, open **Settings → Cellular → Cellular Data Network**. Enter `babylte` under Cellular Data and leave username and password blank. Availability depends on carrier settings. See [Apple’s APN guide](https://support.apple.com/en-us/102483).

On Android, open **Settings → Mobile network → Test SIM → Access point names → Add**. Labels vary by device. Save and select the new profile. Leave all other fields at their defaults.

| Field | Value |
| --- | --- |
| Name | `ChipCell` (display label) |
| APN | `babylte` |
| APN protocol | IPv4 |
| APN type, if shown | `default` |
| Username and password | Leave both blank |

If the phone already has `172.16.0.2` on LTE and can fetch the page, leave its settings unchanged. The APN is a phone data setting and does not belong in the USIM credential fields.

### Flash the prebuilt firmware

Unpack `chipcell-<revision>-n16r16.zip` and open a terminal in the directory containing `flash_args`. This is a single firmware package. It contains the bootloader, partition table and application. Use a blank lab board for first installation. Replace `/dev/ttyACM0` with its actual USB port. Back up any previous installation first.

On Linux with Python 3.10 or newer and `python3-venv`, the commands below install the flashing and provisioning tools locally. No compiler is needed. If you built from source, skip this block and use the ESP-IDF flash command below.

```sh
python3 -m venv .venv
. .venv/bin/activate
python -m pip install esptool==5.7.0 esp-idf-nvs-partition-gen==0.4.0
python -m esptool --chip esp32s31 --port /dev/ttyACM0 --no-stub write-flash @flash_args
```

### Provision once and power up

1. The flash command writes three regions and leaves the ChipCell NVS partition intact. No credentials ship with the firmware. On a blank board, [write the matching test profile once](subscriber.md) using the same Python environment. Every reset can start a run. Keep the isolated reference disconnected during setup if you want to wait until the phone is ready.
2. Supply the isolated reference, open the USB serial console and power up or reset the board in the closed enclosure. Exit the terminal with Ctrl+]. Close other serial monitors before opening the port.

```sh
python -m serial.tools.miniterm /dev/ttyACM0 115200
```

The [serial progress table](../README.md) follows one boot. Warmup lasts 10.24 seconds. The reference search shares eight seconds across both channels. A fresh or cached correction triggers one software restart, then the S31 applies the correction and starts the idle timer. With `timer=idle`, registration, service restoration and valid uplink replies each restart the five-minute timer. **A responsive phone can keep RF on indefinitely.** Disconnect power before opening the enclosure. With saved calibration, the board can transmit even if both reference searches fail. A blank board needs a live reference first. The first broadcast half-frame produces `event=on_air`. The console reports each subsequent milestone once, then summarizes the run after RF stops. A quiet console between events is normal.

### Open the page

Wait for the phone to register with address `172.16.0.2`. Turn off Wi-Fi, leave cellular data enabled and enter `http://172.16.0.1/` including the scheme. Stay connected if the phone reports no internet access.

[The page](../main/page.c) runs on the S31 in the lwIP thread, bound to LTE TCP port 80. It serves HTTP/1.0 and HTTP/1.1 GET and HEAD for the root path, then closes the connection. Up to three clients can send headers of at most 4,096 bytes with a timeout of about ten seconds. No Ethernet cable or external DNS server is required. HTTPS and internet forwarding are unavailable. After RF shutdown, check `HTTP get/head/bad/timeout` and verify delivery separately on the phone.

At registration, the board advertises `172.16.0.1` as the DNS server in the default bearer’s protocol configuration options (PCO). A phone may check DNS settings when activating cellular data even if you open the page by IP address.

### Optional Ethernet forwarding

This experimental mode replaces the local page. Enable `CONFIG_CHIPCELL_ETHERNET` under ChipCell in `idf.py --preview menuconfig`, rebuild and flash. Throughput and continuity are not guaranteed. Before boot, connect a dedicated DHCP lab uplink outside `172.16.0.0/30`. The board advertises the first available IPv4 DNS server in the default bearer PCO at attach time. Ping the local gateway or request a page from a wired host.

## Troubleshooting

Look at the last stage in the [serial guide](../README.md). A `scan_failed` line concerns one frequency. The search may continue on the next one.

| Symptom | First check |
| --- | --- |
| `reason=no_mib`, `short_window` or `unstable` | No decoded broadcast, too few consistent frames or an unstable estimate. Check the reference feed |
| `no_reference_or_reset` | Unexpected reset or invalid calibration handoff. Keep RF isolated and investigate the reset cause |
| `tx_failed` | Check the last `PLAY` reason and completed half-frame count |
| `no_reference` | Check the reference path, frequency, normal CP and MIB decode. `CAL_CACHE unavailable=1` means no valid saved correction for this carrier. See [calibration](architecture.md) |
| `warmup_failed` or `timing_failed` | Last `PLAY` reason, fixed dual-core 320 MHz setup and PSRAM |
| `EPS vectors=0` | Test profile, NVS and next sequence number. Never restore an obsolete counter |
| `registered=0` | Follow `PRACH`, `RAR`, `MSG3` and `EPS_REPORT` in order |
| `PRACH_TIMING` | `waits` counts waits and `max_cycles` gives the longest one. For skipped captures, `busy` means the buffer was still owned at the cutoff and `late` means setup time ran out with the buffer free. |
| iPhone reports “Could not activate cellular data network” | Select the test line for data and check APN `babylte`. Upgrade older builds to one that advertises local DNS, then toggle airplane mode to register again. Look for `ipv4_up` after `bearer_ready`. See the [iPhone test](results.md) |
| `bearer_ready` but no `http_syn` | Verify local page mode, select the test SIM for data and turn off Wi-Fi. If `port_443` appears, enter the full `http://172.16.0.1/` URL. Check the APN |
| `http_syn` without `http_connected` | The connection attempt reached port 80 but the handshake has yet to complete. Check the radio link and bearer restorations |
| `http_connected` without `http_get` | Check the root path and the HTTP error and timeout counters. Each event is printed only on its first occurrence |
| `tx_complete rf=off` | The timed run ended. Playback alone cannot prove delivery |

## Build directly on Linux

Use the standard ESP-IDF `idf.py` workflow in a Linux shell. You can build without Docker, a VM, a board or any other project repository. We recommend **Ubuntu 24.04 LTS on x86-64**. Initial installation needs internet access. Unpack ChipCell into a path without spaces and open Bash in the project root containing `CMakeLists.txt`.

### 1. Install prerequisites

On Ubuntu 24.04, use the commands below. Skip package installation if the tools are present. The SDK needs **Python ≥ 3.10 and CMake ≥ 3.22**. Upgrade both first on a stock Ubuntu 20.04 installation.

```sh
sudo apt-get update
sudo apt-get install -y git wget ca-certificates flex bison gperf build-essential python3 python3-pip python3-venv cmake ninja-build ccache libffi-dev libssl-dev dfu-util libusb-1.0-0
python3 --version
cmake --version
```

### 2. Install the pinned ESP-IDF

ChipCell uses private PHY interfaces and a preview target. Use [this public commit](https://github.com/espressif/esp-idf/tree/624ded6069c4399e190d62b39ea67d2789ea496f) even if your SDK reports the same version. A fresh install creates `chipcell-idf` beside the project. If you already have this commit and toolchain, run only the last two lines using your SDK path.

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

Source `. ../chipcell-idf/export.sh` again in each new terminal. If a submodule download stops, repeat the `submodule update` command before proceeding. A shallow SDK checkout can make `idf.py --version` report `No names found` before printing `ESP-IDF v6.2.0`. Verify the full commit with `git -C ../chipcell-idf rev-parse HEAD`.

### 3. Build and flash

The [defaults](../sdkconfig.defaults) include PSRAM, random access, authentication, IPv4 and the local page. In a clean checkout run the first two commands. The third flashes the board and resets it. **Use only in the closed, authorized setup described above.**

```sh
idf.py --preview set-target esp32s31
idf.py --preview build
idf.py --preview -p /dev/ttyACM0 flash
```

`Project build complete` indicates success. In a ZIP checkout, missing Git version metadata is harmless. The factory application `build/chipcell.bin` starts at 0x10000. Use the command above for first installation. Return to [subscriber provisioning](subscriber.md) after flashing. With the same layout, subsequent source changes need only `idf.py --preview -p /dev/ttyACM0 app-flash`. Do not overwrite the subscriber counter. See [settings](settings.md) and [measurements](results.md).

## Tested hardware and build environment

| Component | Tested configuration |
| --- | --- |
| Development board | ESP32-S31-Function-CoreBoard-1 (N16R16), dual-core 320 MHz, 40 MHz crystal, 16 MiB flash and 16 MiB PSRAM |
| Interfaces | USB Serial/JTAG for flashing and logs. The optional Ethernet build uses the onboard YT8531 PHY over RGMII. |
| Native PC build | Ubuntu 20.04.5 LTS, x86-64, Linux `5.15.0-139-generic`, upgraded Python 3.12.12, CMake 3.28.3 and Ninja 1.11.1 |
| Additional build check | Ubuntu 24.04.4 LTS in Docker Engine 28.1.1 with Python 3.12.3, CMake 3.28.3 and Ninja 1.11.1 |
| SDK and compiler | ESP-IDF 6.2.0, [commit `624ded60`](https://github.com/espressif/esp-idf/tree/624ded6069c4399e190d62b39ea67d2789ea496f), preview target `esp32s31`, `riscv32-esp-elf-gcc` 16.1.0 |
| Phone | vivo S17t with a physical test USIM, LTE Band 41 |
