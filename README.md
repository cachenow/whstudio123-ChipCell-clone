# ChipCell

**English** · [简体中文](README.zh-CN.md)

**One chip. One cell.** An experimental LTE base station on the ESP32-S31.

[Get started](docs/getting-started.md) · [Set up a test SIM](docs/usim.md) · [Change settings](docs/settings.md) · [Results](docs/results.md) · [Roadmap](ROADMAP.md)

Turn off Wi-Fi on a phone, connect to the test cell and open `http://172.16.0.1/`. The same S31 that transmits the LTE signal registers the phone and serves these two lines.

> **Welcome to ChipCell.**
>
> This page came over LTE from one ESP32-S31.

The radio, LTE processing and web server run on the board. The local demo needs no external SDR, Raspberry Pi, Ethernet cable or separate core network. It provides a local page only. A phone may show **no internet** even when the demo works.

**TX is off by default.** Use a transmit build only in an authorized, RF-isolated lab. Resetting the board can start transmission. Disconnect power before opening the enclosure.

[![One ESP32-S31 serves a phone over LTE. CPU1 handles radio timing, CPU0 processes the baseband and lwIP serves the page. The strip shows the ten TDD subframes.](docs/figures/architecture.svg)](docs/figures/architecture.svg)

[Follow the radio signal paths](docs/architecture.md) from start-up calibration through interpolation and timed playback to uplink frequency tracking.

## Start with what you have

| I have… | What to do first |
| --- | --- |
| An ESP32-S31, 16 MiB flash, 40 MHz crystal and USB cable | [Build and boot with TX off](docs/getting-started.md). No SIM needed. Look for `ChipCell phase=warmup rf=off`. Without a suitable reference, the board stops at `no_reference`. |
| A Band 41 phone and a programmable test USIM | Use the N16R16 build and an isolated LTE reference at 2330.0 or 2624.6 MHz. [Prepare the card](docs/usim.md), [provision the board once](docs/subscriber.md), then follow the [shielded phone demo](docs/getting-started.md). |
| An eSIM or a second ESP32 running NoModem | [Check compatibility first](docs/interop.md). Both experiments are unverified. |
| A working setup | [Change the page, frequency or Ethernet mode](docs/settings.md). |

## What works today?

The demonstrated cell uses **Band 41 · 2500 MHz · 5 MHz · 25 RB · TDD configuration 1 · PCI 42**. It accepts one provisioned subscriber on PLMN `00101` with IPv4 APN `babylte`.

| Feature | Evidence |
| --- | --- |
| Protected registration and local HTTP | A vivo S17t received the same 166-byte body on 8 ordinary GETs and 4 split requests in one 60-second run. The 8 ordinary requests took 336–422 ms each including ADB overhead. |
| Ten-minute continuity check · failed | The phone reported about 235 seconds of continuous service. The first 23 page checks passed, then service was lost without recovery. See the [failure timeline](docs/results.md). |
| Experimental Ethernet forwarding | A separate build on the Function-CoreBoard-1 with YT8531 completed 7 of 8 transfers of 4 KiB. Enabling this mode replaces the local page. |
| Limits | One phone at a time. No voice, SMS, general paging or multi-user scheduler. Sustained operation has a known failure. Other handsets remain unverified. |

[Measurements and reproduction steps](docs/results.md) distinguish phone-side HTTP checks, board timing and offline replay. Next up on the [roadmap](ROADMAP.md) are diagnosing the reset, independent replication and repeated cold boots.

## Radio research

[**Mapping the ESP32-S31 TX RC filter**](docs/esp32s31-rc-filter.md) · How can the same 60/60 setting give both 12.27 and 35.69 MHz of −3 dB bandwidth? See four analyzer screens, 17 codes in two modes and a separate bit 17 test.

## Inside the firmware

Start at [boot](main/main.c), follow [radio playback](main/radio.c) and [registration](main/eps.c), then see the [gateway](main/gateway.c) and [page](main/page.c). The [architecture guide](docs/architecture.md) explains how both cores share the work. This repository contains the firmware and fixed waveform tables. Offline generators, host experiments and ESP-IDF are separate.

Related projects include [NoModem](https://github.com/jonathanmuller/NoModem) for LTE on the handset side, [ESPsoup](https://github.com/pit711/ESPsoup) for radio scanning and [ESP-SDR](https://github.com/ESPARGOS/esp-sdr) for raw IQ reception. ChipCell uses receive and PLL code from ESP-SDR.

[Contributing](CONTRIBUTING.md) · [Sources and credits](NOTICE.md) · [GPL-3.0-or-later](LICENSE)
