# <img src="docs/figures/chipcell.png" width="64" height="64" align="middle" alt=""> ChipCell

**English** · [简体中文](README.zh-CN.md)

**How small can an LTE base station be if all you want is for one phone to load one web page?**

**We fit it on a single ESP32-S31.** The same chip transmits the LTE signal, authenticates the test SIM and serves the page.

With Wi-Fi and Ethernet disabled, a vivo S17t registered on the cell and fetched [166 bytes of HTML](docs/results.md) from `http://172.16.0.1/`. The entire page fits in two lines.

> **Welcome to ChipCell.**
>
> This page came over LTE from one ESP32-S31.

## Key contributions

1. **A single-chip LTE base station.** One ESP32-S31 handles radio timing, baseband processing, subscriber authentication and IP traffic for a commercial phone. The demo needs no external SDR, Raspberry Pi or separate core network. [Architecture](docs/architecture.md) · [Phone tests](docs/results.md)
2. **Reverse engineering the ESP32-S31 TX RC filter.** We identified the register pair and mode bit that govern transmit bandwidth, then measured 17 settings in each of two modes. [Register map, analyzer traces and data](docs/esp32s31-rc-filter.md)

The demo serves one phone and a local page. A “no internet” warning is expected. In a [longer test](docs/results.md), the phone lost service after about four minutes.

[Get started](docs/getting-started.md) · [Set up a test SIM](docs/usim.md) · [Change settings](docs/settings.md) · [Results](docs/results.md) · [Roadmap](ROADMAP.md)

**TX is off by default.** Use a transmit build only in an authorized, RF-isolated lab. Resetting the board can start transmission. Disconnect power before opening the enclosure.

[![One ESP32-S31 serves a phone over LTE. CPU1 handles radio timing, CPU0 processes the baseband and lwIP serves the page. The strip shows the ten TDD subframes.](docs/figures/architecture.svg)](docs/figures/architecture.svg)

## How does LTE fit on a microcontroller?

At 16 million complex samples per second, a 5 ms half-frame spans **80,000 IQ samples**. How many actually change when the phone asks for a page? ChipCell fixes the cell layout and serves one subscriber, so it can prepare most of the waveform in advance.

1. **Replay the predictable parts.** Sync signals, pilots and system information live in [reusable waveform pages](main/replay.c). The schedule repeats every 80 ms. The broadcast channel changes with the frame number, so the firmware selects one of 1,024 variants and overlays just four symbols.
2. **Compute just the center of the channel.** The cell advertises 25 resource blocks. A signaling reply uses three and a data reply uses five. That lets the S31 [generate the response](main/rar_tx.c) with a 128-point inverse FFT at 1.92 Msps, then interpolate it to 16 Msps as it writes to radio memory.
3. **Encode the difference.** Only 11 input bits can change in our random access response. [One baseline and 11 precomputed masks](main/rar_tx.c) let the S31 assemble the correct coded bits with XOR. The phone’s actual preamble and timing determine which masks to use.
4. **Listen in short bursts.** The S31 tells the phone when to send its data. It [captures that window](main/prach_radio.h), saves just the samples the decoder needs and returns the same radio memory to the transmitter. CPU0 can finish decoding while CPU1 prepares the downlink.
5. **Prepare a reply before the phone finishes.** On the PSRAM build, the firmware can [stage an ACK and the next uplink grant](main/prach_radio.h) in fast SRAM before reception. Once subframe 9 finishes playing, only 136 µs remain to switch buffers. The S31 uses the prepared grant only if decoding succeeds and the phone has more data to send.

That saves CPU time at the cost of throughput. A download can use only five of the 25 blocks, and changing the resource layout requires new tables. [See the radio diagram](docs/architecture.md) for the two interpolation methods, timed playback and receive-only frequency tracking.

## Start with what you have

| I have… | What to do first |
| --- | --- |
| An ESP32-S31, 16 MiB flash, 40 MHz crystal and USB cable | [Build and boot with TX off](docs/getting-started.md). No SIM needed. Look for `ChipCell phase=warmup rf=off`. Without a suitable reference, the board stops at `no_reference`. |
| A Band 41 phone and a programmable test USIM | Use the N16R16 build and an isolated LTE reference at 2330.0 or 2624.6 MHz. [Prepare the card](docs/usim.md), [provision the board once](docs/subscriber.md), then follow the [shielded phone demo](docs/getting-started.md). |
| An eSIM or a second ESP32 running NoModem | [Check compatibility first](docs/interop.md). Both experiments are unverified. |
| A working setup | [Change the page, frequency or Ethernet mode](docs/settings.md). |

## Measured performance

One vivo S17t in a shielded setup, **ESP32-S31 at 320 MHz · Band 41 · 2500 MHz · 5 MHz · 25 RB · TDD configuration 1**. The cell uses PCI 42, PLMN `00101` and IPv4 APN `babylte`. The local page, continuity and Ethernet tests ran separately.

| Test | Measurement | Result |
| --- | --- | --- |
| Local page · 60 s | Protected registration and HTTP | One attach. **8/8** ordinary GETs and **4/4** split requests returned the exact 166-byte body. |
| Same run | Ordinary GET latency | **357 ms** median, 336–422 ms including TCP setup and ADB. |
| Same run | Uplink data CRC on first transmission | **96.5%** passed (2,286/2,368), excluding retries. |
| Same run | Board timing | **12,000/12,000** half-frames played. Maximum measured delay to the PLAY register write was **0.42 µs**. |
| Continuity · 10 min | Phone registration and data | **Failed.** About **235 s** in service. The first 23 page checks passed, then service was lost without recovery. |
| Ethernet forwarding · 2 × 60 s | 4 KiB downloads from a wired PC | **7/8** verified. Median successful time **1.936 s**. Goodput across all eight requests was **489 B/s** including the timeout. |

[Methods, reproduction steps and failure timeline](docs/results.md) · [Roadmap](ROADMAP.md)

One phone at a time. Voice, SMS, general paging and multi-user scheduling are unsupported. The experimental Ethernet build replaces the local page.

## Inside the ESP32-S31 TX RC filter

We swept both TX filter registers together. At the same **60/60** setting, the measured −3 dB width of the transmit chain was **12.27 MHz in narrow mode** and **35.69 MHz in wide mode**. ChipCell uses narrow mode.

[![SIGLENT spectrum analyzer showing the narrow-mode 60/60 multitone response centered at 2484 MHz](docs/rf/ht20_cap_60.png)](docs/esp32s31-rc-filter.md)

*SIGLENT SNA5082X · 2484 MHz multitone bench test · 80 MHz span · 100 kHz RBW. The test waveform leaves the center unexcited. The widths above come from the saved sweep data. The live LTE cell uses a 5 MHz channel at 2500 MHz.*

[See the register map, bit 17 experiment, four analyzer screens and all 34 measurements →](docs/esp32s31-rc-filter.md)

## Inside the firmware

Start at [boot](main/main.c), follow [radio playback](main/radio.c) and [registration](main/eps.c), then see the [gateway](main/gateway.c) and [page](main/page.c). The [architecture guide](docs/architecture.md) explains how both cores share the work. This repository contains the firmware and fixed waveform tables. Offline generators, host experiments and ESP-IDF are separate.

Related projects include [NoModem](https://github.com/jonathanmuller/NoModem) for LTE on the handset side, [ESPsoup](https://github.com/pit711/ESPsoup) for radio scanning and [ESP-SDR](https://github.com/ESPARGOS/esp-sdr) for raw IQ reception. ChipCell uses receive and PLL code from ESP-SDR.

[Contributing](CONTRIBUTING.md) · [Sources and credits](NOTICE.md) · [GPL-3.0-or-later](LICENSE)
