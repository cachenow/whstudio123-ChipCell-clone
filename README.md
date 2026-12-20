# <img src="docs/figures/chipcell.png" width="64" height="64" align="middle" alt=""> ChipCell

**English** · [简体中文](README.zh-CN.md)

**How small can an LTE base station be if all you want is for one phone to load one web page?**

**We fit it on a single ESP32-S31.** The same chip transmits the LTE signal, authenticates the test SIM and serves the page.

With Wi-Fi and Ethernet disabled, a vivo S17t registered on the cell and fetched [166 bytes of HTML](docs/results.md) from `http://172.16.0.1/`. The entire page fits in two lines.

> **Welcome to ChipCell.**
>
> This page came over LTE from one ESP32-S31.

The local demo runs without an external SDR, Raspberry Pi or separate core network. It serves a single phone and a local page. A “no internet” warning is expected. In a [longer test](docs/results.md), the phone lost service after about four minutes.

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
