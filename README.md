# ChipCell

**English** · [简体中文](README.zh-CN.md)

**One chip. One cell.**

A phone opens a web page over LTE. An ESP32-S31 at the other end runs the radio, registers the phone, and serves the page itself.

> **Welcome to ChipCell.**
> This page came over LTE from one ESP32-S31.

ChipCell is an experimental, single-phone LTE TDD base station. It uses the S31’s own RF hardware and both RISC-V cores. The local demo runs without an external SDR, host IQ stream, Ethernet cable, or separate core network.

**Transmission is off by default.** Use the transmit build only in an authorized, RF-isolated lab. A powered board can transmit on reset. Disconnect power before opening the enclosure.

## What works

| Feature | Scope |
| --- | --- |
| Radio | Band 41 at 2500 MHz, 5 MHz channel, 25 RB, TDD configuration 1, PCI 42 |
| Access | One provisioned test USIM on PLMN `00101`, protected EPS registration and one IPv4 bearer |
| Default phone demo | A 166-byte [HTML page](main/page.c) at `http://172.16.0.1/` over the LTE link |
| Optional Ethernet | IPv4 forwarding through the YT8531 on the Function-CoreBoard-1, with variable speed and occasional interruptions |

In one shielded 60-second run, a **vivo S17t** received the same page on all eight ordinary GETs and four requests split across TCP writes. The eight ordinary requests took **336–422 ms** each, including ADB overhead. See the [measurements and limits](docs/results.md) for the test method and earlier failures.

The firmware uses a fixed cell profile and a small subset of LTE procedures. It has no voice, SMS, general paging, or multi-user scheduling. Long-term continuity and general handset compatibility remain unverified.

## Try it

1. **Start with receive only.** Follow the [build and boot guide](docs/getting-started.md) with an ESP32-S31, 16 MiB flash, a 40 MHz reference and the pinned ESP-IDF checkout. No SIM is needed to check timing and calibration.
2. **Prepare the phone demo.** Use the tested N16R16 configuration, an isolated LTE reference signal, a Band 41 phone and a [dedicated test USIM](docs/subscriber.md). The repository contains no subscriber credentials.
3. **Verify delivery.** After registration, turn off Wi-Fi and open `http://172.16.0.1/` using mobile data. The local demo has no internet uplink. The phone may report that the network is offline.

## Documentation

| Guide | What you’ll find |
| --- | --- |
| [Build, boot and phone demo](docs/getting-started.md) | SDK revision, PSRAM, RF isolation, menuconfig and troubleshooting |
| [Test subscriber](docs/subscriber.md) | SIM requirements, NVS layout and first-time provisioning |
| [Firmware architecture](docs/architecture.md) | Dual-core timing, calibration, random access, registration and IP data path |
| [Measurements](docs/results.md) | Handset results, Ethernet experiments, recovery and offline replay |
| [Contributing](CONTRIBUTING.md) | Reproducing a result and reporting problems without exposing private data |

## Source and license

[GPL-3.0-or-later](LICENSE). See [NOTICE](NOTICE.md) for source credits, precomputed waveform tables and external dependencies. This repository contains the S31 firmware and its fixed tables. Offline waveform generators, host test tools and the SDK are maintained separately.
