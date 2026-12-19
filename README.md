# ChipCell

**One chip. One cell.** · [中文](README.zh-CN.md)

How much of an LTE cell fits inside a Wi-Fi microcontroller?

ChipCell uses the ESP32-S31's own radio and two RISC-V cores to measure a reference cell, correct carrier offset and play a 5 MHz LTE TDD downlink. One core prepares the next system frame number while the other feeds two banks of RF SRAM. A single firmware image holds the waveform and runs the receiver. No external SDR or host IQ stream is required.

**The firmware implements EPS attach and IPv4 for one test UE.** With transmission off, the board has passed injected-IQ tests and a separate HTTP test with Linux endpoints over USB. A commercial handset and the physical Ethernet path still need a joint test.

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
2. RX-only boots start with a two-second timing rehearsal. Enable `CONFIG_CHIPCELL_LONG_REHEARSAL` under ChipCell for a 60-second stress test. Broadcast builds always rehearse for 60 seconds. Supply an isolated normal-CP LTE TDD reference at 2330.0 or 2624.6 MHz with a decodable MIB.
3. On a stable result, the board restarts once, applies the correction and rehearses again. Expect `ChipCell state=dry_complete rf=off`. With no suitable reference it stops at `no_reference`. A timing failure stops playback. Read the last `PLAY` line for the failing stage.
4. For the optional broadcast, use only an authorized, RF-isolated lab setup. Select **ChipCell → Enable a single timed broadcast** in `idf.py --preview menuconfig`, then build and flash. This setting persists. Power-up or hardware reset can trigger a calibration tone and one transmission (60–3,600 s; default 600 s) after the checks pass. Disconnect power before opening the enclosure. The board cannot detect shielding.

### Checking calibration

Both channels share an eight-second search budget, with about six seconds available on each. Time is checked before each capture, so the last decode may finish slightly later. `CAL_TIME ms` starts at the first tune and excludes rehearsal, PHY initialization and restart. A failed search never reuses a previous correction.

After the first MIB, capture timestamps predict the frame number and PBCH phase. The receiver verifies the CRC, frame number, cell, bandwidth and antenna count on each decode. `CAL_WINDOW` reports the window size, inlier count, median absolute deviation (MAD), difference between the last and first six-frame medians, and inlier span. The window holds up to 30 frames. The inlier radius about the median is 3.5 MAD, bounded below by 100 Hz and above by half the span limit. At least 18 frames and two thirds of the window must agree. The span limit is the smaller of 0.2 ppm and 500 Hz. The endpoint medians must differ by at most 75% of that limit. `CAL_RESULT tx_hz` is the proposed correction at 2500 MHz. RX-only tests cannot verify the transmitted frequency.

The lab profile uses B41 at 2500 MHz, PCI 42, PLMN 00101, 25 RB, TDD configuration 1 and special subframe configuration 0. A successful run reports `tx_complete` and returns to idle. A completed playback counter alone cannot verify RF quality or phone reception.

## Listening for a phone

Enable `CONFIG_CHIPCELL_PRACH` in the ChipCell menu to rehearse the buffer handoff and correlation without transmitting. Both this option and shielded TX default to off. A dry run uses synthetic buffer contents. Only a shielded broadcast with both options enabled listens for real uplink preambles.

The current SIB2 offers PRACH in subframe 3 every 10 ms. The receiver covers odd frame numbers only, once per 20 ms. This leaves the longer flash reads in even frames undisturbed. CPU1 takes a bounded 16 Msps snapshot into bank B, copies selected sample pairs to 8 KiB of SRAM and restores all 108 downlink pages before SF4. CPU0 runs a 1,024-point correlation after SF4. The two-sample averaging stage is intended for an isolated single phone. Its rejection of other channels is limited.

After RF shutdown, check the `PRACH` summary. With preamble monitoring alone, a full 60 s run should have 3,000 captures and analyses with zero skips. Cycle counts use 320 cycles per microsecond. Up to 16 recent `PRACH_HIT` records show the candidate preamble ID, residual delay in 16 Msps samples, seven-byte response and disposition. The delay includes unmeasured hardware latency.

### Optional single-phone access experiment

`CONFIG_CHIPCELL_RAR` requires PRACH and defaults to off. With TX off, startup exercises detection and forces synthetic responses at eligible opportunities. With shielded TX enabled, a detected preamble can trigger a real SF9 downlink response, which may cause a phone to transmit Msg3. Use an isolated test phone and RF enclosure. ChipCell replies with Msg4, schedules seven-byte uplink blocks and extracts the initial NAS message. A received Attach Request does not register a phone.

- SF3 uses format 0. SF9 uses RA-RNTI 4, DCI 1A, central PRBs 11–13 and a 56-bit RAR. The grant uses temporary C-RNTI `0x1234`, three PRBs and MCS 0. Only one phone and timing advance 0–17 are supported.
- The firmware reserves the last odd frame in each 80 ms cycle for SIB2 preparation. Msg4 also reserves the preceding SF3 capture and corresponding RAR opportunity because it shares bank B. During RF operation, only current-frame detections qualify. A late result leaves the original SF9 in place. A partial write requires a full restore before the TX deadline.
- Check `RAR` for slot, deadline and playback counters. Per-hit `response` values include `monitor`, `reserved`, `unplayed`, `late`, `aborted` and `played`. Playback completion only measures the local radio. The lab waveform ends 128 samples (8 µs) early for the bank switch. The last symbol is truncated.
- The host srsRAN UE decoded 4,608 generated responses with added noise (20 dB average subframe SNR, known timing and carrier compensation). The RF turnaround and reception by a phone still need a shielded test.

### Receiving a connection request

Only completed SF9 responses arm a capture in SF7 of the following frame. The 16 Msps ADC window covers 13 symbols. CPU1 selects pairs of samples, removes the CP and restores bank B. CPU0 uses 128-point FFTs at 1.92 Msps, both DMRS symbols, 36-point despreading and an 80-bit Turbo block with CRC24A and up to six iterations. The last symbol is an erasure. This receiver assumes the published SIB2, the fixed RV0 grant and a single dominant UE.

- Two 8 KiB areas hold the handoff and DSP scratch respectively. PRACH, RAR, Msg3 and Msg4 reuse them in sequence. The six-byte contention identity goes directly into Msg4 and is omitted from logs.
- Read the `MSG3` line after the run. `missed` counts unavailable capture windows, `dmrs` counts pilot matches, `crc` counts valid transport blocks and `requests` counts accepted six-byte RRCConnectionRequest messages. `max_iter` includes failures. `MEM` reports stack and heap watermarks in bytes.
- Dry runs use synthetic data to exercise ACK, NACK and Msg4 generation. Zero valid requests is normal. In RF mode only a current transport block with a good CRC and a valid connection request can trigger Msg4.

### Replying with RRCConnectionSetup

N is the radio frame with the detected preamble. A half-frame sequence number prevents stale results triggering a later reply.

| Frame | Subframe | Action |
|---|---|---|
| N | 3, 9 | Detect preamble and respond with RAR |
| N+1 | 7 | Capture Msg3. CPU0 publishes its CRC decision before rendering the reply. CPU1 restores bank B concurrently |
| N+2 | 1 | Overlay PHICH in the first DwPTS symbol. A late decision defaults to NACK |
| N+2 | 4 | Schedule Msg4 using the temporary C-RNTI, three central PRBs, MCS 2 and RV0 for 144 bits |

Two padding subheaders, a contention resolution CE subheader and a CCCH subheader take four bytes. The CE takes six bytes, followed by an eight-byte RRCConnectionSetup for SRB1, TDD ACK/NACK bundling and scheduling requests. Identity bits select the coding masks. Msg4 reuses the Msg2 IFFT and mixer.

Check `MSG4` for zero `feedback_late`, `late` and `aborted` counts. The minimum interval from CPU1 submission to CRC decision readout, including handoff, is `budget_min_cycles`. The `played` count measures local completion only. A host srsRAN UE verified 2,048 Msg4 blocks and 2,048 PHICH responses at four carrier offsets. Over-the-air phone testing is outstanding.

### From Msg4 to SetupComplete

Msg4 configures PUCCH format 1, resource 0 and SR index 12. A phone can request resources in SF7 every 10 ms. The detector samples 64 points per symbol over 13 symbols and correlates the two slots separately to allow independent phases at opposite band edges. Its normalized score threshold is 400 out of 1,000. Sparse sampling assumes one isolated UE.

| Frame | Subframe | Action |
|---|---|---|
| M | 7 | Detect an SR in the same ADC window used for Msg3 |
| M+1 | 1 | Send DCI 0 for the new C-RNTI, three central PRBs, MCS 0 and NDI 1 |
| M+1 | 7 | Receive a 56-bit block using the same PUSCH decoder |
| M+2 | 1 | Send PHICH ACK or NACK |

M is the frame of the detected SR. The firmware suspends new random access while waiting. It checks three odd-frame opportunities per full 80 ms window, skipping SIB2 preparation. It suppresses grants too close to the playback boundary for feedback. Only a played grant arms reception.

Before granting a new block, reserve both its first reception and the first synchronous retry. An SR that would conflict with SIB2 preparation is retained for 40 ms. Consecutive successful blocks are normally 20 or 60 ms apart. The fixed SF7 process toggles NDI for each new block. On a timely CRC failure it listens again 10 ms later without a new grant, combining RV 0, 2, 3, 1 in a 252-byte buffer. Playback end, a late decision, a collision with SIB2 preparation or exhaustion of three retries can end the transfer. Msg3 retransmission and UE feedback for downlink HARQ are not implemented.

One 512-byte buffer holds an initial SRB1 PDCP PDU, with a limit of 136 new grants. RLC AM accepts consecutive segments from SN 0, ignores duplicates and stops on a gap, resegmentation or a length indicator. After reassembly the receiver checks the initial PDCP header, zero MAC-I and the RRC root fields, then extracts NAS in place. Optional non-critical extensions are opaque. A complete message triggers a cumulative RLC STATUS in SF4. There is no general RLC retransmission window.

- `SR` and `UL` distinguish dry-run overrides (`forced`) from detected requests and CRC passes. RF operation never forces success. `MSG4.feedback_late` covers both Msg3 and subsequent blocks.
- `RLC` counts continuation grants, retries and transfers cut short by playback (`boundary`). `status` counts local playback. `complete` means a decoded SetupComplete; `attach` checks the mandatory containers of a plain Attach Request. No subscriber identity or NAS payload is logged.

### Single test subscriber

With RAR enabled, [the access handler](main/access.h) passes the first NAS message to [the EPS state machine](main/eps.c). Eight single-use vectors are prepared before RF starts. The profile is Milenage, AMF 8000, EEA2/EIA2, APN `babylte`, EPS bearer 5 and IPv4 172.16.0.2. An old local GUTI may trigger fresh AKA but cannot restore a session. No AUTS resynchronization, ESM information exchange, or general RLC recovery is provided.

Provision a dedicated test board separately. NVS namespace `chipcell` takes a 40-byte blob `subscriber` (8-byte encoded EPS mobile identity for a 15-digit IMSI, 16-byte K, 16-byte OPc) and a u64 `sqn` with the next unused 48-bit sequence number. It reserves 256 sequence numbers per broadcast before use; do not roll back the counter. This layout uses ordinary unencrypted lab NVS. Without a valid profile the firmware can only exercise the initial access path. Never publish NVS or a full flash dump.

`EPS registered` requires a protected Attach Complete with the expected transaction and bearer acceptance. A single 512-byte assembly area serves SRB1 and SRB2 in sequence. After registration the board schedules neutral timing advance every 800 ms. `LINK active` records local state, not proof that the phone still hears the cell.

### IPv4 on the single default bearer

With PRACH, RAR, Ethernet, lwIP IPv4/ICMP and hardware AES enabled, `CONFIG_CHIPCELL_IP` defaults on. The RF switch remains independent. Use a dedicated lab uplink with DHCP and a subnet disjoint from `172.16.0.0/30`. Connect the cable before startup. The firmware advertises the first available IPv4 DNS server in the default bearer PCO at attach time. Start with a small ping to `172.16.0.1`, then an HTTP endpoint on the wired lab network. The UE is `172.16.0.2`. The Ethernet lease belongs to the board.

- [DRB1](main/bearer.c) uses LCID 3, LCG1, 7-bit PDCP SN with EEA2, and in-order 10-bit RLC UM. A missing segment discards the affected packet. Only plain IPv4 headers with ICMP echo, TCP or UDP up to 1500 bytes are supported. IP fragments are dropped.
- [The gateway](main/gateway.c) runs in the lwIP thread. Only a protected Attach Complete starts a session. Each direction queues two packets. A full queue drops traffic. The board limits NAPT to 32 entries. Replacing the session invalidates queued traffic and clears mappings. Use an isolated test network, as an attached device has access to routed destinations.
- The radio and rendering tasks use static 6 KiB and 4 KiB stacks in high-speed SRAM. The four IP packet slots occupy 6,032 bytes of low-power RAM. Queue indices stay in high-speed SRAM.
- Grants still carry 7 bytes up and 18 down, typically leaving 4 and 15 bytes for the respective PDCP streams. The current two new UL grants per 80 ms cap UL payload at 100 bytes/s before further overhead. Small exchanges are the intended workload. Bulk traffic and HTTPS may time out. There is no general downlink HARQ or idle-mode recovery.
- At shutdown inspect `EPS registered`, `DRB up/down` (queued uplink IP packets and fully played downlink packets), `GATEWAY input/output` (packets submitted to lwIP and enqueued for LTE), `offline`, `drops`, and `dropped`. These counters do not confirm receipt at the other endpoint.

### What has been tested

Two separate TX-off tests exercised IPv4 on the S31 at 320 MHz with a synthetic subscriber. Neither used a phone or a physical WAN.

1. Injected srsRAN IQ after sample extraction passed 99/99 UL CRCs including registration. Local echo and scripted DNS, TCP and HTTP packets produced four byte-exact IP responses. The host independently decoded 20 regenerated downlink blocks at each of four offsets. An 84-byte echo took about 977 ms from SR to the final SF4.
2. A diagnostic USB build exchanged dynamic MAC blocks and IP packets with two isolated Linux hosts. A real curl client verified 24 random response bytes from an HTTP server in 2.54 s. Deliberately dropping the first HTTP payload on the simulated WAN gave a 4.06 s transfer after TCP retransmission. This test bypassed user-data IQ decoding. The USB harness and synthetic credentials are excluded from this repository.

A 64-second board replay completed 12,800 half-frames, one EPS attach (31/31 uplink CRCs, no forced grants or ACKs) and 78 scheduled timing refreshes. The test used synthetic PRACH, injected UE IQ and a synthetic subscriber. A separate srsRAN check decoded 64/64 SF4 blocks at four offsets. These are deterministic tests, not a live UE session.

Earlier access-only measurements:

The TX-off firmware with Ethernet enabled ran 12,000 half-frames in 60 seconds at 320 MHz without PSRAM. It exercised 964 synthetic grants and 322 retries without missed captures or late feedback. Minimum free heap was 37,044 bytes. This rehearsal uses forced decisions and measures timing only.

A dedicated TX-off board build injected srsRAN-generated IQ after sample extraction at 320 MHz. During eight seconds it detected 23 scheduling requests and recovered 12 deliberately erased first transmissions. All 177 decoded blocks matched the source, with no forced acknowledgements. There were 22 complete eight-block messages with byte-exact 21-byte NAS payloads, plus one block of a final message at cutoff. The preamble stimulus was synthetic. This does not test the analog link or phone interoperability.

Host tests decoded 512 alternating NDI grants and 512 RLC STATUS blocks at four carrier offsets using a reference srsRAN UE. Six RRC examples spanned 8–39 uplink blocks. In an artificial erasure test, only the two pilot symbols and two data symbols survived in each reception. Neither RV0 nor RV2 decoded alone in any of 2,200 pairs; soft combining recovered 2,072 byte-exact blocks. This is not a channel error rate estimate. The host tools and test vectors are separate from the firmware.

## Inside the firmware

| Path | Purpose |
| --- | --- |
| [main/main.c](main/main.c) | Boot sequence and one-shot RF policy |
| [main/cal.c](main/cal.c) | 16 to 1.92 Msps conversion, PSS/SSS, PBCH and frequency estimation |
| [main/radio.c](main/radio.c) | Hardware playback and deadline checks |
| [main/prach_radio.h](main/prach_radio.h) | SF3 capture, buffer restoration and bounded diagnostics |
| [main/prach.c](main/prach.c) and [main/rar.h](main/rar.h) | Preamble correlation and MAC response packing |
| [main/rar_tx.c](main/rar_tx.c) | Fixed-grant RAR, Msg4 and RLC STATUS coding and waveform generation |
| [main/msg3.c](main/msg3.c) | Shared PUSCH receiver and Msg3 UL-CCCH validation |
| [main/sr.c](main/sr.c), [main/first_ul.h](main/first_ul.h) | Scheduling requests and initial uplink MAC parsing |
| [main/connection.c](main/connection.c) | Bounded SRB1 reassembly and initial NAS extraction |
| [main/replay.c](main/replay.c) | IQ expansion, PBCH overlay and carrier correction |
| [main/waveform](main/waveform) | Fixed signal tables for this cell and RF memory checks |
| [main/ethernet.c](main/ethernet.c) | RGMII, PHY configuration and DHCP |
| [radio](radio) | S31 clock assumptions, RF setup and vector memory copies |

The firmware keeps 200 frequently used pages in RF RAM, expands the remaining pages from flash and renders PBCH for the current frame. The included tables fix the cell identity, SIBs and resource layout. Changing these requires new tables. Offline generation and validation tools live outside this firmware project.

## Credits and license

ChipCell firmware is distributed under [GPL-3.0-or-later](LICENSE). See [NOTICE.md](NOTICE.md) for the RF implementation, waveform sources and SDK dependencies. Contributions should identify the SDK revision, board, build options and observed behavior. Please redact device identifiers and keep captures, credentials and binaries out of issues and patches.
