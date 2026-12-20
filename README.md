# ChipCell

**One chip. One cell.** · [中文](README.zh-CN.md)

How much of an LTE cell fits inside a Wi-Fi microcontroller?

ChipCell uses the ESP32-S31's own radio and two RISC-V cores to measure a reference cell, correct carrier offset and play a 5 MHz LTE TDD downlink. One core prepares the next system frame number while the other feeds two banks of RF SRAM. A single firmware image holds the waveform and runs the receiver. No external SDR or host IQ stream is required.

**A vivo S17t registered over LTE and fetched a page served directly by the S31.** The shielded B41 test used PLMN 00101, phone address `172.16.0.2` and local gateway `172.16.0.1`. In the optional forwarding mode the phone fetched a random HTTP response from a wired PC and received an external HTTP 204 through the PC’s existing proxy. Timeouts and reconnections still occur.

## Build

Use an ESP32-S31 with 16 MiB of flash and a 40 MHz reference. Optional Ethernet support targets the Function-CoreBoard-1 with a YT8531 PHY. This project uses private PHY interfaces, so use the tested [ESP-IDF revision](https://github.com/espressif/esp-idf/tree/624ded6069c4399e190d62b39ea67d2789ea496f).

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

The output is `build/chipcell.bin`. The target is a preview in this SDK. A clean build uses 320 MHz, USB Serial/JTAG, Ethernet off and **LTE transmission disabled**. Check menuconfig if reusing an existing sdkconfig.

Use PSRAM for the full single-phone experiment on the N16R16. In a clean checkout, replace the target and build steps with the commands below. The 250 MHz PSRAM shares MPLL500 with RGMII. Keep the Ethernet DMA buffers and descriptors, decoder scratch and task stacks on chip. With the pinned SDK, enabling CONFIG_ETH_DMA_USE_PSRAM caused a misaligned load in Cache_WriteBack_Addr during Ethernet transmission while RF was active. Only software queues use PSRAM for Ethernet traffic. The default RX-only configuration still builds without PSRAM.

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
2. RX-only boots start with a two-second timing rehearsal. Enable `CONFIG_CHIPCELL_LONG_REHEARSAL` under ChipCell for a 60-second stress test. Broadcast builds default to 60 seconds. Disabling the long rehearsal runs one 1,024-frame cycle (10.24 s) and keeps the post-calibration timing checks. Supply an isolated normal-CP LTE TDD reference at 2330.0 or 2624.6 MHz with a decodable MIB.
3. On a stable result, the board restarts once, applies the correction and rehearses again. Expect `ChipCell state=dry_complete rf=off`. By default, with no suitable reference it stops at `no_reference`. A timing failure stops playback. Read the last `PLAY` line for the failing stage.
4. For the optional broadcast, use only an authorized, RF-isolated lab setup. Select **ChipCell → Enable a single timed broadcast** in `idf.py --preview menuconfig`, then build and flash. This setting persists. Power-up or hardware reset can trigger a calibration tone and one transmission (60–3,600 s; default 600 s) after the checks pass. Disconnect power before opening the enclosure. The board cannot detect shielding.

### Checking calibration

**Optional shielded holdover.** `CONFIG_CHIPCELL_HOLDOVER` defaults off. With this option enabled a reset can start a transmission even without a reference signal. Keep the enclosure closed and power down before opening it. After a validated measurement, the firmware stores the correction in NVS `cell_rf/ref_v1` with the radio off. It skips unchanged corrections and keeps subscriber state separate. The board has no trusted wall clock. A clean search with no decoded MIB permits up to three consecutive cached starts. A short window of fewer than 18 observations can also permit reuse if frame timing and cell identity are consistent within the window. At 2500 MHz, all observations translated to the transmit carrier must fit within a 500 Hz span and lie within 600 Hz of the stored correction. They cannot replace it. A failed full stability window, PLL or ADC failure, invalid record or failed counter commit prevents fallback. Look for `CAL_CACHE verified=1` on measurement or `CAL_HOLDOVER` on reuse. Disable holdover after changing the oscillator until a fresh lock is available.

`CONFIG_CHIPCELL_UL_TRACE` reports `UL_OFFSET` after RF shutdown. Each second of the first minute aggregates coherent CRC-valid uplink blocks after registration. The phase between the two DMRS symbols measures residual offset modulo 2 kHz. The UE follows the downlink, so these samples do not update the saved correction or steer the transmitter. `UL_SIGNAL` includes failed attempts and shows mean pilot power and coherence. These are internal units, not calibrated RF measurements.

For registered PUSCH data only, CPU0 feeds one eighth of the measured phase drift in Hz back to the **receiver** mixer. Only coherent CRC-valid blocks update the estimate. For residuals above 250 Hz in magnitude, two observations within 80 ms must agree within 60 Hz before switching to their mean. Each jump requires a residual below 800 Hz in magnitude and a target within ±600 Hz. The correction saturates at ±500 Hz and resets on a new request or after 400 ms without a qualifying block. `UL_OFFSET mean_hz` reconstructs the offset from the original receiver tuning. `rx_mae_hz` is the mean absolute residual after applying the previous estimate, before per-block phase equalization. Neither metric measures absolute transmitter accuracy. In one run at second 30, all 25 qualifying blocks were above the original tuning (94–267 Hz, mean 172 Hz) and their remaining mean absolute error was about 38 Hz.

Both channels share an eight-second search budget, with a six-second initial budget per channel. Once nine valid observations have accumulated on one channel, that channel can use the remaining shared budget. Time is checked before each capture, so the last decode may finish slightly later. `CAL_TIME ms` starts at the first tune and excludes rehearsal, PHY initialization and restart. By default a failed search leaves RF off. If the first 16 timing positions give no valid decode, the receiver tries gain code 78 after 71 within the same budget.

After the first MIB, capture timestamps predict the frame number and PBCH phase. The receiver verifies the CRC, frame number, cell, bandwidth and antenna count on each decode. `CAL_WINDOW` reports the window size, inlier count, median absolute deviation (MAD), difference between the last and first six-frame medians, and inlier span. The window holds up to 30 frames. The inlier radius about the median is 3.5 MAD, bounded below by 100 Hz and above by half the span limit. At least 18 frames and two thirds of the window must agree. The span limit is the smaller of 0.2 ppm and 500 Hz. The endpoint medians must differ by at most 75% of that limit. `CAL_RESULT tx_hz` is the proposed correction at 2500 MHz. RX-only tests cannot verify the transmitted frequency.

The lab profile uses B41 at 2500 MHz, PCI 42, PLMN 00101, 25 RB, TDD configuration 1 and special subframe configuration 0. A successful run reports `tx_complete` and returns to idle. A completed playback counter alone cannot verify RF quality or phone reception.

## Listening for a phone

Enable `CONFIG_CHIPCELL_PRACH` in the ChipCell menu to rehearse the buffer handoff and correlation without transmitting. On a fresh configuration, PRACH defaults on when shielded TX is enabled. A dry run uses synthetic buffer contents. Only a shielded broadcast with both options enabled listens for real uplink preambles.

The current SIB2 offers PRACH in subframe 3 every 10 ms. The receiver covers odd frame numbers only, once per 20 ms. This leaves the longer flash reads in even frames undisturbed. CPU1 takes a bounded 16 Msps snapshot into bank B, copies selected sample pairs to 8 KiB of SRAM and restores all 108 downlink pages before SF4. CPU0 runs a 1,024-point correlation after SF4. The two-sample averaging stage is intended for an isolated single phone. Its rejection of other channels is limited.

After RF shutdown, check the `PRACH` summary. With preamble monitoring alone, a full 60 s run should have 3,000 captures and analyses with zero skips. Cycle counts use 320 cycles per microsecond. Up to 16 recent `PRACH_HIT` records show the candidate preamble ID, residual delay in 16 Msps samples, seven-byte response and disposition. The delay includes unmeasured hardware latency.

### Optional single-phone access experiment

`CONFIG_CHIPCELL_RAR` requires PRACH and defaults on for a fresh shielded TX configuration. With TX off, startup exercises detection and forces synthetic responses at eligible opportunities. With shielded TX enabled, a detected preamble can trigger a real SF9 downlink response, which may cause a phone to transmit Msg3. Use an isolated test phone and RF enclosure. ChipCell replies with Msg4, schedules seven-byte uplink blocks and extracts the initial NAS message. A received Attach Request does not register a phone.

- SF3 uses format 0. SF9 uses RA-RNTI 4, DCI 1A, central PRBs 11–13 and a 56-bit RAR. The grant uses temporary C-RNTI `0x1234`, three PRBs and MCS 0. Only one phone and timing advance 0–17 are supported.
- The firmware reserves the last odd frame in each 80 ms cycle for SIB2 preparation. Msg4 also reserves the preceding SF3 capture and corresponding RAR opportunity because it shares bank B. During RF operation, only current-frame detections qualify. A late result leaves the original SF9 in place. A partial write requires a full restore before the TX deadline.
- Check `RAR` for slot, deadline and playback counters. Per-hit `response` values include `monitor`, `reserved`, `unplayed`, `late`, `aborted` and `played`. Playback completion only measures the local radio. The lab waveform ends 128 samples (8 µs) early for the bank switch. The last symbol is truncated.
- The host srsRAN UE decoded 4,608 generated responses with added noise (20 dB average subframe SNR, known timing and carrier compensation).

### Receiving a connection request

Only completed SF9 responses arm a capture in SF7 of the following frame. The 16 Msps ADC window covers 13 symbols. CPU1 averages four adjacent samples, removes the CP and restores bank B. CPU0 uses 128-point FFTs at 1.92 Msps, both DMRS symbols, 36-point despreading and an 80-bit Turbo block with CRC24A and up to six iterations. The last symbol is an erasure. This receiver assumes the published SIB2, a fixed three-PRB grant and a single dominant UE.

RX retains manual gain across TX transitions and uses the nominal 13 MHz analog filter. Remove DC and smooth the channel estimates across up to nine adjacent subcarriers. This assumes a short shielded link.

- Two 8 KiB areas hold the handoff and DSP scratch respectively. PRACH, RAR, Msg3 and Msg4 reuse them in sequence. The six-byte contention identity goes directly into Msg4 and is omitted from logs.
- Read the `MSG3` line after the run. `missed` counts unavailable capture windows, `dmrs` counts pilot matches, `crc` counts valid transport blocks and `requests` counts accepted six-byte RRCConnectionRequest messages. `max_iter` includes failures. `MEM` reports stack and heap watermarks in bytes.
- Dry runs use synthetic data to exercise ACK, NACK and Msg4 generation. Zero valid requests is normal. In RF mode only a current transport block with a good CRC and a valid connection request can trigger Msg4.
- Optional `CONFIG_CHIPCELL_UL_TRACE` emits up to 16 failed Msg3 events, the first 48 post-registration UL events, the last 64 other events and one failed pilot pair after RF shutdown. It omits payloads.

### Replying with RRCConnectionSetup

N is the radio frame with the detected preamble. A half-frame sequence number prevents stale results triggering a later reply.

| Frame | Subframe | Action |
|---|---|---|
| N | 3, 9 | Detect preamble and respond with RAR |
| N+1 | 7 | Capture Msg3. CPU0 publishes its CRC decision before rendering the reply. CPU1 restores bank B concurrently |
| N+2 | 1 | Overlay PHICH in the first DwPTS symbol. A late decision defaults to NACK |
| N+2 | 4 | Schedule Msg4 using the temporary C-RNTI, three central PRBs, MCS 2 and RV0 for 144 bits |

Two padding subheaders, a contention resolution CE subheader and a CCCH subheader take four bytes. The CE takes six bytes, followed by an eight-byte RRCConnectionSetup for SRB1, TDD ACK/NACK bundling and scheduling requests. Identity bits select the coding masks. Msg4 reuses the Msg2 IFFT and mixer.

Check `MSG4` for zero `feedback_late`, `late` and `aborted` counts. The minimum interval from CPU1 submission to CRC decision readout, including handoff, is `budget_min_cycles`. The `played` count measures local completion only. A host srsRAN UE verified 2,048 Msg4 blocks and 2,048 PHICH responses at four carrier offsets. See the handset measurements below.

### From Msg4 to SetupComplete

Msg4 configures PUCCH format 1, resource 0 and SR index 12. A phone can request resources in SF7 every 10 ms. The detector samples 64 points per symbol over 13 symbols and correlates the two slots separately to allow independent phases at opposite band edges. Its normalized score threshold is 100 out of 1,000. Sparse sampling assumes one isolated UE.

| Frame | Subframe | Action |
|---|---|---|
| M | 7 | Prepare an uplink grant at the next available opportunity |
| M+1 | 1 | Send DCI 0 for the new C-RNTI, three central PRBs, MCS 0 and NDI 1 |
| M+1 | 7 | Receive a 56-bit block using the same PUSCH decoder |
| M+2 | 1 | Send PHICH ACK or NACK |

M is the grant preparation frame. After Msg4 or the last segment of a downlink request, proactively grant the expected response. Only a validated response advances the protocol. After registration the IP profile grants proactively, even without an SR. The firmware suspends new random access while waiting. Registered UL data normally has two new grant opportunities per 80 ms, allowing time for retries and SIB2. It suppresses grants too close to the playback boundary for feedback. Only a played grant arms reception.

Before granting a new block, reserve both its first reception and the first synchronous retry. An SR that would conflict with SIB2 preparation is retained for 40 ms. Consecutive signaling blocks are normally 20 or 60 ms apart. The fixed SF7 process toggles NDI for each new block. On a timely CRC failure it listens again 10 ms later without a new grant, combining RV 0, 2, 3, 1 in a shared buffer (252 bytes for signaling, 708 for user data). Playback end, a late decision, a collision with SIB2 preparation or exhaustion of three retries can end the transfer. Msg3 uses the same soft buffer, reset for each new RAR. Optional SF8 monitoring is diagnostic only.

One 512-byte buffer holds an initial SRB1 PDCP PDU, with a limit of 136 new grants. RLC AM accepts consecutive segments from SN 0, ignores duplicates and stops on a gap, resegmentation or a length indicator. After reassembly the receiver checks the initial PDCP header, zero MAC-I and the RRC root fields, then extracts NAS in place. Optional non-critical extensions are opaque. A complete message triggers a cumulative RLC STATUS in SF4. There is no general RLC retransmission window.

- `SR` and `UL` distinguish dry-run overrides (`forced`) from detected requests and CRC passes. RF operation never forces success. `MSG4.feedback_late` covers both Msg3 and subsequent blocks.
- `RLC` counts continuation grants, retries and transfers cut short by playback (`boundary`). `status` counts local playback. `complete` means a decoded SetupComplete; `attach` checks the mandatory containers of a plain Attach Request. No subscriber identity or NAS payload is logged.

### Single test subscriber

With RAR enabled, [the access handler](main/access.h) passes the first NAS message to [the EPS state machine](main/eps.c). Eight single-use vectors are prepared before RF starts. The profile is Milenage, AMF 8000, EEA2/EIA2, APN `babylte`, EPS bearer 5 and IPv4 172.16.0.2. An old local GUTI may trigger fresh AKA but cannot restore a session. No AUTS resynchronization, ESM information exchange, or general RLC recovery is provided. Only the fresh challenge response is checked inside an old integrity-only NAS envelope. No old session is resumed.

Provision a dedicated test board separately. NVS namespace `chipcell` takes a 40-byte blob `subscriber` (8-byte encoded EPS mobile identity for a 15-digit IMSI, 16-byte K, 16-byte OPc) and a u64 `sqn` with the next unused 48-bit sequence number. It reserves 256 sequence numbers per broadcast before use; do not roll back the counter. This layout uses ordinary unencrypted lab NVS. Without a valid profile the firmware can only exercise the initial access path. Never publish NVS or a full flash dump.

`EPS registered` requires a protected Attach Complete for EBI 5. The PTI must match the request or be zero (unassigned) in the response. A conflicting explicit PTI fails the attach. A single 512-byte assembly area serves SRB1 and SRB2 in sequence. After registration the board schedules neutral timing advance every 800 ms. `LINK active` records local state, not proof that the phone still hears the cell. For a combined attach the lab cell assigns a local LAI and temporary identity. No CS core, voice or SMS service is provided.

After at least 400 ms without a valid uplink block, the IP profile alternates 80 ms of random-access opportunities with 80 ms of probes for the existing bearer. `REACQUIRE` counts the reserved cycles and actual captures. A fresh connection request can carry an LTE Service Request for this broadcast’s registered phone. The board checks S-TMSI, KSI, forward COUNT and the short MAC, derives new access keys and requires both protected RRC completions before restarting DRB1. `SERVICE attempts/valid/restored` counts these separately from a fresh attach. The registration lives only in RAM for one broadcast. Recovery starts a new gateway session and may interrupt open TCP connections.

### IPv4 on the single default bearer

**The default phone demo serves a local page.** Enable TX only in an isolated lab with a provisioned test SIM. Check that PRACH, RAR and `CONFIG_CHIPCELL_IP` are enabled under ChipCell. If reusing an old configuration, turn off `CONFIG_CHIPCELL_ETHERNET`. Build, flash and wait for the phone to register with address `172.16.0.2`. Turn off Wi-Fi, leave cellular data enabled and enter **http://172.16.0.1/** including the scheme. Stay connected if the phone reports no internet access.

[The page](main/page.c) runs on the S31 in the lwIP thread, bound to LTE TCP port 80. It serves HTTP/1.0 and HTTP/1.1 GET and HEAD for the root path, then closes the connection. Up to three clients can send headers of at most 4,096 bytes with a timeout of about ten seconds. No cable, DNS or external assets are required. HTTPS and internet forwarding are unavailable. After RF shutdown, check `HTTP get/head/bad/timeout` and verify delivery separately on the phone.

**Experimental Ethernet forwarding** replaces the page. Enable `CONFIG_CHIPCELL_ETHERNET` under ChipCell in `idf.py --preview menuconfig`, rebuild and flash. Throughput and continuity are not guaranteed. Before boot, connect a dedicated DHCP lab uplink outside `172.16.0.0/30`. The board advertises the first available IPv4 DNS server in the default bearer PCO at attach time. Ping the local gateway or request a page from a wired host.

- [DRB1](main/bearer.c) uses LCID 3, LCG1, 7-bit PDCP SN with EEA2, and in-order 10-bit RLC UM. A missing segment discards the affected packet. Only plain IPv4 headers with ICMP echo, TCP or UDP up to 1500 bytes are supported. IP fragments are dropped.
- [The gateway](main/gateway.c) runs in the lwIP thread. The first session requires a protected Attach Complete. Resumption requires the complete Service Request procedure above. Uplink queues two packets. When PSRAM allocation succeeds, downlink schedules ICMP, TCP and UDP at packet boundaries with two, sixteen and four slots respectively. TCP has two turns per round. The fallback is a shared two-slot FIFO. Full queues drop packets. The following forwarding features apply only in Ethernet mode. NAPT has 64 entries. The build fixes spurious TCP resets on mapping refresh in a local copy of the pinned SDK source. Replacing the session invalidates queued traffic and clears mappings. Use an isolated test network, as an attached device has access to routed destinations.
- The radio and rendering tasks use static 6 KiB and 4 KiB stacks in high-speed SRAM. The base packet buffers occupy 6,032 bytes of low-power RAM. Queue indices stay in high-speed SRAM. Extra queues and coding differences use 30,160 and 546,304 bytes of PSRAM respectively.
- Signaling uses 7-byte UL grants with up to six Turbo iterations. After registration the IP profile uses 26 bytes (three PRBs, MCS 4, QPSK, up to two iterations). Downlink data uses 97 bytes (five PRBs, MCS 9, QPSK). Signaling retains 18 bytes. Blocks carry up to 23 bytes up and 94 down for PDCP. The PDCP discard timer is 1,500 ms. Two standalone UL grant opportunities remain per 80 ms. With PSRAM, a conditional grant with positive feedback is staged in internal SRAM and selected only on CRC success with further data pending. An active UE can also receive an SF1 grant prepared after SF0 staging in half-frame 15. This permits SF7 first attempts in phases 1, 3, 5, 7, 9 and 11. Phase 13 remains available for a retry. Timing advance takes precedence once per 800 ms. Downlink data can use SF4 in phases 2, 6, 10 and 14. Phase 10 is available only if a valid uplink was seen within 80 ms. The per-cycle ceilings before overhead are 1,725 B/s up and 4,700 B/s down. Scheduling gaps, timing updates, retries and packet headers reduce usable rates. Bulk traffic and HTTPS may time out. General downlink HARQ and paging are not implemented.
- At shutdown inspect `EPS registered`, `DRB up/down` (queued uplink IP packets and fully played downlink packets), `GATEWAY input/output` (packets submitted to lwIP and enqueued for LTE), `offline`, `drops`, and `dropped`. These counters do not confirm receipt at the other endpoint. Optional `CONFIG_CHIPCELL_ECHO_PROBE` attempts one local echo request every five seconds, up to twelve. SF8 feedback is grouped by signaling, timing advance and data.

The receiver removes DC per symbol and publishes feedback immediately after CRC. After tracing the pilots and handing off the uplink, it can reuse the same buffer for the next SF4. Inspect `DATA_UL` for first attempts, `UL_CHAIN` for consecutive grants, `DATA_DL` for renders after uplink, and `EGRESS` for accepted/rejected packet counts. Divide cycle counts by 320 for microseconds.

### What has been tested

**Local HTTP over the air.** With Ethernet and IP forwarding disabled, a vivo S17t on PLMN 00101 fetched the page at `http://172.16.0.1/` over B41 in a shielded test. All eight GETs returned the same 166-byte HTML body. Host elapsed time for each fresh connection, including ADB overhead, ranged from 336 to 422 ms (median 357 ms). Four more requests split across writes one second apart with a 600-byte test field also returned identical responses. HEAD returned headers only and a missing icon returned 404. These are phone-side HTTP checks using Android nc, not browser render timings.

**Wired data on the standalone S31.** A shielded vivo S17t used B41, 5 MHz, a 320 MHz CPU, uplink MCS 4 and downlink MCS 9. Two boots of the same firmware broadcast for 60 seconds each. Each run used four separate HTTP/1.0 connections from the phone over LTE to a directly wired PC. The server set a TCP MSS of 480 and sent a fixed 4,096-byte pseudorandom body. Timing on the phone included connection setup and SHA-256 verification with an 18-second request timeout. Other phone traffic remained enabled.

| Run | Download times in seconds | First transmission UL CRC passes | Bearer restorations |
|---|---|---:|---:|
| 1 | 16.088, 1.936, 1.468, 1.408 | 3062/3171 | 0 |
| 2 | 14.703, timeout, 3.554, 1.465 | 2630/2754 | 1 |

Seven of eight transfers passed the digest check. Median successful time was 1.936 s and the fastest request reached 2,909 B/s. Counting complete bodies over total request time, including the timeout, gives 489 B/s. Each run played all 12,000 half-frames without late feedback or deferred downlink blocks. Run 2 had no coherent CRC-valid uplink blocks in seconds 25 through 29. A Service Request restored the bearer. The interrupted TCP request delivered the first 3,216 bytes. Both runs received an external HTTP 204 through the PC proxy and a LAN HTTP 200. Sustained internet throughput and HTTPS remain unverified.

A third run changed the PC sender to write up to 468 bytes every 130 ms. Three transfers passed in 3.994, 6.638 and 11.079 seconds. One TCP connection timed out. For the completed transfers, timestamps on the two hosts suggest about 1.2, 1.2 and 1.8 seconds from the GET at the PC to verification on the phone. This run also required one bearer restoration. The pacing was confined to the test server.

Both restorations followed five consecutive one-second intervals without a coherent, CRC-valid uplink block. Run 2 recorded 118 captures in seconds 25–29 and run 3 recorded 130 in seconds 27–31. Both gaps included fresh random access preambles. Run 3 also yielded an RRC reestablishment request. Capture counts include probes, so empty windows cannot be counted as lost UE packets. Restoration starts a new gateway session that can interrupt TCP. These observations do not establish the initial cause of link loss.

A host srsRAN UE independently decoded 256 random 776-bit downlink blocks at each of 0, +7, −20 and +20 kHz. All CRCs and payloads matched.

**Earlier experiments**

In a shielded 60-second B41 run at 320 MHz, the standalone board played 12,000/12,000 half-frames. The vivo S17t completed a protected attach and received replies to 2/2 local pings with 8-byte payloads and 10/10 with 24-byte payloads (219–549 ms for the latter). The board received 232 uplink IP packets and played 23 downlink packets. It counted 365 CRC failures in 1,575 uplink captures, including retries. That count is distinct from IP loss. No Ethernet lease was present. The phone was attached for part of the broadcast window.

**Recovery test, vivo S17t, 5 MHz B41.** Earlier runs lost uplink data after 26–32 seconds even though playback continued. One clean reference timeout started from +11,000 Hz after 8.07 seconds, but only 8/12 local pings returned. Four subsequent Service Requests went unhandled in that build.

With the recovery code, one normal run returned 12/12 pings and decoded 1,448/1,524 uplink attempts including retries. Two further 60-second tests distinguished fresh registration from bearer restoration.

- Toggling airplane mode for six seconds produced two complete attaches in one broadcast. All six pings after the second attach returned.
- In a separate fault-injection image, withholding downlink transmission from second 16 to 22 produced a loss of service. The phone returned to LTE about five seconds after downlink resumed. The board logged one attach and `SERVICE attempts=1 valid=1 restored=1`. Pings 6–10 were lost and 11–24 returned. The interruption is absent from the distributed source.

These tests demonstrate recovery on one handset. The cause of the original loss and long-term stability remain under investigation.

Two subsequent shielded tests used a live reference and cached holdover. In the latter, a separate test image zeroed both reference search inputs after ADC capture and bounds checks. The handset still used real RF. Both runs completed a 60-second broadcast and a protected attach without a physical WAN.

| Observation | Live reference | Injected reference loss |
|---|---:|---:|
| TX correction | +10,200 Hz | +10,200 Hz |
| Half-frames played | 12,000/12,000 | 12,000/12,000 |
| UL CRC passes / captures including retries | 1,446/1,513 | 1,435/1,489 |
| Phone to local gateway pings | 12/12 | 12/12 |
| Blocks in residual measurement | 1,391 | 1,380 |
| Block-weighted mean of one-second estimates | −9.9 Hz | +28.7 Hz |

`PLAY_TIME stale_before` counts pre-read timestamps that would have signaled an early completion. The duration check uses the post-read timestamp. Late triggers still stop playback. The 8 µs gap after an extended subframe is reserved for the RF bank switch. Protocol bookkeeping resumes after the next segment starts.

Two TX-off tests of the earlier 7-byte profile used a synthetic subscriber on the S31 at 320 MHz. Neither used a phone or a physical WAN.

1. Injected srsRAN IQ after sample extraction passed 99/99 UL CRCs including registration. Local echo and scripted DNS, TCP and HTTP packets produced four byte-exact IP responses. The host independently decoded 20 regenerated downlink blocks at each of four offsets. An 84-byte echo took about 977 ms from SR to the final SF4.
2. A diagnostic USB build exchanged dynamic MAC blocks and IP packets with two isolated Linux hosts. A real curl client verified 24 random response bytes from an HTTP server in 2.54 s. Deliberately dropping the first HTTP payload on the simulated WAN gave a 4.06 s transfer after TCP retransmission. This test bypassed user-data IQ decoding. The USB harness and synthetic credentials are excluded from this repository.

A 64-second board replay completed 12,800 half-frames, one EPS attach (31/31 uplink CRCs, no forced grants or ACKs) and 78 scheduled timing refreshes. The test used synthetic PRACH, injected UE IQ and a synthetic subscriber. A separate srsRAN check decoded 64/64 SF4 blocks at four offsets. These are deterministic tests, not a live UE session.

Earlier access-only measurements:

The TX-off firmware with Ethernet enabled ran 12,000 half-frames in 60 seconds at 320 MHz without PSRAM. It exercised 964 synthetic grants and 322 retries without missed captures or late feedback. Minimum free heap was 37,044 bytes. This rehearsal uses forced decisions and measures timing only.

A dedicated TX-off board build injected srsRAN-generated IQ after sample extraction at 320 MHz. During eight seconds it detected 23 scheduling requests and recovered 12 deliberately erased first transmissions. All 177 decoded blocks matched the source, with no forced acknowledgements. There were 22 complete eight-block messages with byte-exact 21-byte NAS payloads, plus one block of a final message at cutoff. The preamble stimulus was synthetic. This does not test the analog link or phone interoperability.

Host tests decoded 512 alternating NDI grants and 512 RLC STATUS blocks at four carrier offsets using a reference srsRAN UE. Six RRC examples spanned 8–39 uplink blocks. In an artificial erasure test, only the two pilot symbols and two data symbols survived in each reception. Both individual receptions failed in 2,195 of 2,200 pairs. Soft combining returned 2,047 byte-exact blocks. This is not a channel error rate estimate. The host tools and test vectors are separate from the firmware.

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

The firmware keeps 200 frequently used pages on chip and caches 639 pre-rotated pages plus up to eight fixed control waveforms in PSRAM. CPU1 uses 128-bit PIE for copying and PBCH overlay. CPU0 computes the changing payloads and renders PBCH for the current frame. The included tables fix the cell identity, SIBs and resource layout. Changing these requires new tables. Offline generation and validation tools live outside this firmware project.

## Credits and license

ChipCell firmware is distributed under [GPL-3.0-or-later](LICENSE). See [NOTICE.md](NOTICE.md) for the RF implementation, waveform sources and SDK dependencies. Contributions should identify the SDK revision, board, build options and observed behavior. Please redact device identifiers and keep captures, credentials and binaries out of issues and patches.
