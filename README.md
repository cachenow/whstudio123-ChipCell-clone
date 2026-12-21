# <img src="docs/figures/chipcell.png" width="64" height="64" align="middle" alt=""> ChipCell

**English** · [简体中文](README.zh-CN.md)

**How small can an LTE base station be if all you want is for one phone to load one web page?**

**We fit it on a single ESP32-S31.** The same chip transmits the LTE signal, authenticates the test SIM and serves the page.

> [!WARNING]
> **RF transmission · Authorized, shielded labs only**
>
> Flashing, power-up or reset can start transmission even without a test subscriber. **A responding phone can keep the board transmitting indefinitely.** Close the RF enclosure and isolate the reference feed before connecting USB. Power off before opening it.
>
> We tested in a controlled, RF-shielded environment. Follow local spectrum regulations, obtain any required authorization and prevent interference with other users.

[Quick start](docs/getting-started.md) · [Test SIM](docs/usim.md) · [Settings](docs/settings.md) · [Architecture](docs/architecture.md) · [Results](docs/results.md) · [RC filter](docs/esp32s31-rc-filter.md) · [Roadmap](ROADMAP.md)

<p align="center"><a href="docs/figures/chipcell-iphone-16.jpg"><img src="docs/figures/chipcell-iphone-16.jpg" width="720" alt="ESP32-S31 board beside an iPhone 16 showing LTE in the status bar and “Welcome to ChipCell.” with the ChipCell logo in Safari."></a></p>

**Tested on iPhone 16 and vivo S17t · LTE Band 41 · 2500 MHz · 5 MHz TDD**

In separate shielded tests with Wi-Fi off, both phones registered with ChipCell over LTE and loaded `http://172.16.0.1/` from the ESP32-S31. The default demo serves only this local page. The iPhone 16 pictured above shows the current 660-byte page with the logo in Safari. The vivo S17t loaded the original 166-byte text-only page in its built-in browser.

[vivo S17t photo](docs/figures/chipcell-vivo-s17t.jpg) · [vivo screenshot](docs/figures/vivo-s17t-lte.png) · [Results for both phones](docs/results.md)

## Key contributions

1. **A single-chip LTE base station.** One ESP32-S31 handles radio timing, baseband processing, subscriber authentication and IP traffic for a commercial phone. The demo needs no external SDR or separate core network. [Architecture](docs/architecture.md) · [Phone tests](docs/results.md)
2. **Reverse engineering the ESP32-S31 TX RC filter.** We identified the register pair and mode bit that govern transmit bandwidth, then measured 17 settings in each of two modes. [Register map, analyzer traces and data](docs/esp32s31-rc-filter.md)

[![One ESP32-S31 serves a phone over LTE. CPU1 handles radio timing, CPU0 processes the baseband and lwIP serves the page. The strip shows the ten TDD subframes.](docs/figures/architecture.svg)](docs/figures/architecture.svg)

## How does LTE fit on a microcontroller?

At 16 million complex samples per second, a 5 ms half-frame spans **80,000 IQ samples**. How many actually change when the phone asks for a page? ChipCell fixes the cell layout and serves one subscriber, so it can prepare most of the waveform in advance.

1. **Replay the predictable parts.** Sync signals, pilots and system information live in [reusable waveform pages](main/replay.c). The schedule repeats every 80 ms. The broadcast channel changes with the frame number, so the firmware selects one of 1,024 variants and overlays just four symbols.
2. **Compute just the center of the channel.** The cell advertises 25 resource blocks. A signaling reply uses three and a data reply uses five. That lets the S31 [generate the response](main/rar_tx.c) with a 128-point inverse FFT at 1.92 Msps, then interpolate it to 16 Msps as it writes to radio memory.
3. **Encode the difference.** Only 11 input bits can change in our random access response. [One baseline and 11 precomputed masks](main/rar_tx.c) let the S31 assemble the correct coded bits with XOR. The phone’s actual preamble and timing determine which masks to use.
4. **Listen in short bursts.** The S31 tells the phone when to send its data. It [captures that window](main/prach_radio.h), saves just the samples the decoder needs and returns the same radio memory to the transmitter. CPU0 can finish decoding while CPU1 prepares the downlink.
5. **Prepare a reply before the phone finishes.** The firmware can [stage an ACK and the next uplink grant](main/prach_radio.h) in fast SRAM before reception. Once subframe 9 finishes playing, only 136 µs remain to switch buffers. The S31 uses the prepared grant only if decoding succeeds and the phone has more data to send.

That saves CPU time at the cost of throughput. A download can use only five of the 25 blocks, and changing the resource layout requires new tables. [See the radio diagram](docs/architecture.md) for the two interpolation methods, timed playback and uplink frequency tracking.

## First run

Use an **ESP32-S31-Function-CoreBoard-1 (N16R16)**, a Band 41 phone and a [programmable test USIM](docs/usim.md). Supply an isolated LTE reference at 2330.0 or 2624.6 MHz inside the shielded setup.

1. [Flash the firmware](docs/getting-started.md) and [provision the board once](docs/subscriber.md) with the test USIM’s credentials.
2. On each normal power-up the S31 searches for a reference cell, calibrates, restarts once and starts broadcasting at 2500 MHz. **Five minutes without a registered phone responding turns RF off.** Registration, service restoration and valid scheduled uplink replies restart the timer. No serial commands are required.
3. Select the test SIM for mobile data and turn off Wi-Fi. Open **`http://172.16.0.1/`** when you see `event=bearer_ready`. Use automatic APN settings first. If the phone lacks a working profile, enter `babylte` (IPv4).

Building from source? Activate the [pinned ESP-IDF](https://github.com/espressif/esp-idf/tree/624ded6069c4399e190d62b39ea67d2789ea496f) and run these commands in a clean project root. The defaults include phone access, authentication and the local page. No VM or Docker needed.

```sh
idf.py --preview set-target esp32s31
idf.py --preview build
```

[Change the page, frequency, duration or Ethernet mode](docs/settings.md) · [eSIM and NoModem compatibility (unverified)](docs/interop.md)

### Follow progress on the serial console

USB Serial/JTAG, 115200 baud. Look for these keywords. During the broadcast each event appears on its first occurrence.

| Serial keywords | What happened |
| --- | --- |
| `phase=warmup` → `phase=scan` | About ten seconds of warmup, then a reference search at the displayed `khz` |
| `CAL_RESULT source=fresh` → `phase=apply` | Calibration succeeded. At `phase=restart` the board reboots once to apply `tx_hz` |
| `EPS vectors=8` | Authentication data ready. With `0`, the cell can broadcast but the phone cannot register |
| `phase=broadcast` → `event=on_air` | TX initialization started, then the board completed the first broadcast half-frame |
| `event=connection_request` → `event=authenticated` → `event=registered` | Phone requested access, passed authentication and completed registration |
| `event=bearer_ready` | The board data interface is ready. Open `http://172.16.0.1/` now |
| `event=idle_timer_renewed` → `event=ue_reply` | The timer first restarted at registration or service restoration, then the phone answered a scheduled uplink grant |
| `event=ipv4_up` | A complete IPv4 packet from the phone reached the gateway. It may be background traffic |
| `event=http_syn` → `event=http_connected` → `event=http_get` | The board received a connection request on port 80, completed the TCP handshake and received a complete GET for the home page. Confirm delivery on the phone |
| `event=port_443` | The phone tried port 443 on the board. Check the URL scheme. Only HTTP is available |
| `state=tx_complete rf=off` | The idle timeout or fixed test duration elapsed and RF is off |

With `state=no_reference` the board could not lock to a suitable reference and stops by default. See [troubleshooting](docs/getting-started.md) for other outcomes.

## Measured performance

Separate shielded tests with each phone, **ESP32-S31 at 320 MHz · Band 41 · 2500 MHz · 5 MHz · 25 RB · TDD configuration 1**. The cell uses PCI 42, PLMN `00101` and IPv4 APN `babylte`. The first row covers the iPhone 16. All other measurements used the vivo S17t.

| Test | Measurement | Result |
| --- | --- | --- |
| iPhone 16 · Safari | First GET after broadcast started | Registered at **7.6 s**. The board received the GET at **14.0 s**, including time for user input. A private tab displayed the page and logo. |
| Browser · 60 s | Built-in vivo browser | The page rendered in one run. A preceding run timed out after registration. |
| Earlier firmware · 60 s | Local HTTP | **14/14** exact replies, including eight ordinary GETs, four split GETs, HEAD and 404. |
| Same run | Ordinary GET latency | **381 ms** median, 334–647 ms including TCP setup and ADB. |
| Same run | Board timing | **12,000/12,000** half-frames played, no PRACH skips, one bearer restoration. |
| Local page · 10 min | Phone delivery | **59/60** verified, one connection timeout. Successful requests took **357 ms** median and **475 ms** P95. |
| Same run | Radio and phone | **120,000/120,000** half-frames, zero PRACH skips. LTE data was connected at 596 consecutive phone samples spanning **594.95 s**. Three bearer restorations. |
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
