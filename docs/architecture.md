# Firmware architecture and radio timing

**English** · [简体中文](architecture.zh-CN.md) · [ChipCell home](../README.md)

[System overview and TDD frame](figures/architecture.svg) · [Full-size radio diagram](figures/radio-paths.svg)

When the phone requests the local page, CPU1 captures a short uplink window. CPU0 decodes the request and passes its IP packets to [lwIP](../main/gateway.c). The [HTTP server](../main/page.c) returns a fixed page. CPU0 prepares each downlink block and CPU1 places the resulting samples in RF memory before playback.

[![Start-up reference calibration, three downlink sources, PRACH and PUSCH reception, and a feedback loop from valid uplink data to the RX mixer.](figures/radio-paths.svg)](figures/radio-paths.svg)

**Serial output.** The [startup task](../main/main.c) on CPU0 reads [event flags](../main/progress.h) every 200 ms and prints each milestone once. A flag records a past event and does not indicate continued service. Playback, decoding and HTTP callbacks only set flags. For the detailed counters below, enable `CONFIG_CHIPCELL_VERBOSE`. Uplink tracing has its own switch.

## Where the sample rate changes

**5 MHz** is the LTE channel width. The radio plays and captures **16 million complex samples per second**. ChipCell saves work by calculating only the changing center resource blocks at **1.92 Msps**. The fixed waveform already contains the rest of the cell signals.

| Downlink source | How it reaches the radio |
| --- | --- |
| Sync, reference signals and system information | [`preload` and `fill`](../main/replay.c) reuse 16 Msps pages on an 80 ms cycle. A 200 Hz correction completes exactly one turn in 5 ms, so the same page at the same half-frame position can reuse its phase rotation. |
| Broadcast channel (PBCH) | CPU0 selects the four symbols by system frame number. [`render_pbch`](../main/replay.c) converts 1.92 to 16 Msps with a 25-phase FIR, 12 taps per output. It advances three phases per output, then applies the digital carrier rotation at 16 Msps. CPU1 [adds the result](../radio/rf_copy.S) to bank A. |
| Random access response, signaling and user data (PDSCH) | CPU0 maps three or eight PRBs, performs a 128-point inverse transform, adds the cyclic prefix and [rotates the IQ at 1.92 Msps](../main/rar_tx.c). CPU1 uses [`rar_mix`](../main/replay.c) to interpolate linearly by 25/3 and add the result to the prepared waveform in bank B. |

The [TX RC filter](esp32s31-rc-filter.md) acts on the combined signal. Its narrow-mode 60/60 setting controls the analog response. The two interpolation methods above operate on digital samples.

## What the phone can correct

- **At boot**, the [reference receiver](../main/cal.c) measures an isolated LTE carrier. After validation and a software restart, [`tx_hz`](../main/radio.c) sets the transmit rotation, corrects the 5 ms half-frame interval and supplies the initial receive correction.
- **During a receive window**, [CPU1](../main/prach_radio.h) reuses bank B for the ADC, extracts selected samples into SRAM and restores the downlink pages. SF3 preambles use sample pairs. For SF7 PUSCH, [`msg3_collect`](../main/msg3.c) averages six samples per output while removing the cyclic prefix. CPU0 works on that snapshot while the radio reuses bank B.
- **After registration**, CPU0 compares the two uplink pilot symbols (DMRS). The purple arrows show how a coherent, CRC-valid block adjusts the [next PUSCH receive mixer](../main/pbch_worker.h). The phone follows the downlink, so this measures relative drift. The transmitter keeps the boot correction.

## Checking calibration

**Saved calibration is enabled by default** in shielded TX builds (`CONFIG_CHIPCELL_HOLDOVER=y`). A reset can start RF even with the reference disconnected. After RF shutdown a successful measurement updates `cell_rf/ref_v1` separately from the subscriber record. Unchanged corrections for the same reference cell skip the write. The firmware verifies a new record by reading it back. If neither reference produces a stable measurement, the board reads the last verified correction for this carrier. Missing, partial and unstable observations cannot overwrite it. Reads have no use limit and cause no flash writes. The old v1 use counter is ignored. No trusted clock is available to determine age. A bad record, a PLL or capture fault, or a failed timing check still prevents cached transmission. After replacing the oscillator, clear the calibration record or require a new live calibration before relying on it.

`CONFIG_CHIPCELL_UL_TRACE` reports `UL_OFFSET` after RF shutdown. Each second of the first minute aggregates coherent CRC-valid uplink blocks after registration. The phase between the two DMRS symbols measures residual offset modulo 2 kHz. The UE follows the downlink, so these samples do not update the saved correction or steer the transmitter. `UL_SIGNAL` includes failed attempts and shows mean pilot power and coherence. These are internal units, not calibrated RF measurements.

A +1,100 Hz offset produces the same phase change over 0.5 ms as −900 Hz. For an estimate of at least 400 Hz in magnitude, the [uplink demodulator](../main/msg3.c) compares the two nearest phase slopes on the four data symbols adjacent to the pilots. It rotates all 11 data symbols in this block only if the alternate slope improves the QPSK score ∑|I·Q| by more than 15%. It reuses the FFT and de-spreading results and decodes once. In verbose logs, `RX_PHASE` counts post-registration blocks with an estimated offset beyond ±1 kHz and how many passed CRC.

For registered PUSCH data only, CPU0 feeds one eighth of the measured phase drift in Hz back to the **receiver** mixer. Only coherent CRC-valid blocks update the estimate. For residuals above 250 Hz in magnitude, two observations within 80 ms must agree within 60 Hz before switching to their mean. Each jump requires a residual below 800 Hz in magnitude and a target within ±600 Hz. The correction saturates at ±500 Hz and resets on a new request or after 400 ms without a qualifying block. `UL_OFFSET mean_hz` reconstructs the offset from the original receiver tuning. `rx_mae_hz` is the mean absolute residual after applying the previous estimate, before per-block phase equalization. Neither metric measures absolute transmitter accuracy. In one run at second 30, all 25 qualifying blocks were above the original tuning (94–267 Hz, mean 172 Hz) and their remaining mean absolute error was about 38 Hz.

Both channels share an eight-second search budget, with a six-second initial budget per channel. Once nine valid observations have accumulated on one channel, that channel can use the remaining shared budget. Time is checked before each capture, so the last decode may finish slightly later. `CAL_TIME ms` starts at the first tune and excludes rehearsal, PHY initialization and restart. If the first 16 timing positions give no valid decode, the receiver tries gain code 78 after 71 within the same budget.

After the first MIB, capture timestamps predict the frame number and PBCH phase. The receiver verifies the CRC, frame number, cell, bandwidth and antenna count on each decode. `CAL_WINDOW` reports the window size, inlier count, median absolute deviation (MAD), difference between the last and first six-frame medians, and inlier span. The window holds up to 30 frames. The inlier radius about the median is 3.5 MAD, bounded below by 100 Hz and above by half the span limit. At least 18 frames and two thirds of the window must agree. The span limit is the smaller of 0.2 ppm and 500 Hz. The endpoint medians must differ by at most 75% of that limit. `CAL_RESULT tx_hz` is the proposed correction at 2500 MHz. Measure the transmitted frequency independently.

The lab profile uses B41 at 2500 MHz, PCI 42, PLMN 00101, 25 RB, TDD configuration 1 and special subframe configuration 0. A successful run reports `tx_complete` and returns to idle. A completed playback counter alone cannot verify RF quality or phone reception.

## Listening for a phone

The default configuration includes PRACH and random access responses. Warmup exercises the buffer handoff and correlator with synthetic data. During broadcast the radio listens for real preambles.

The current SIB2 offers PRACH in subframe 3 every 10 ms. In monitor-only mode or without the full waveform cache, the receiver samples odd frames to avoid flash reads in even frames. With the cache and RAR enabled, it can listen in both even and odd frames during initial access and recovery. CPU1 takes a bounded 16 Msps snapshot into bank B, copies selected sample pairs to 8 KiB of SRAM and restores all 108 downlink pages before SF4. CPU0 runs a 1,024-point correlation after SF4. The two-sample averaging stage is intended for an isolated single phone. Its rejection of other channels is limited.

After RF shutdown, check the `PRACH` summary. With preamble monitoring alone, a full 60 s run should have 3,000 captures and analyses with zero skips. Cycle counts use 320 cycles per microsecond. Up to 16 recent `PRACH_HIT` records show the candidate preamble ID, residual delay in 16 Msps samples, seven-byte response and disposition. The delay includes unmeasured hardware latency.

CPU1 shares the capture buffer with CPU0. If CPU0 still owns it, CPU1 can wait until 150 µs before the scheduled capture. This leaves the full RF setup interval. Missing a window still increments `skipped` and results in `tx_failed`.

### Single-phone access

A detected preamble can trigger an SF9 downlink response, which may cause a phone to transmit Msg3. ChipCell replies with Msg4, schedules seven-byte uplink blocks and extracts the initial NAS message. A received Attach Request alone does not register a phone.

- SF3 uses format 0. SF9 uses RA-RNTI 4, DCI 1A, central PRBs 11–13 and a 56-bit RAR. The grant uses temporary C-RNTI `0x1234`, three PRBs and MCS 0. Only one phone and timing advance 0–17 are supported.
- At most six preambles per 80 ms can receive an answer with the cache, up from three. SF9 in half-frames 1, 3, 5, 7, 9 and 11 can answer the immediately preceding SF3. Phase 13 would put Msg3 in phase 15, when CPU1 stages SIB2. Both 13 and 15 are reserved. Existing grants and pending responses reduce the available opportunities. Msg4 also reserves the preceding SF3 capture and corresponding RAR opportunity because it shares bank B. During RF operation, only current-frame detections qualify. A late result leaves the original SF9 in place. A partial write requires a full restore before the TX deadline.
- Check `RAR` for slot, deadline and playback counters. Per-hit `response` values include `monitor`, `reserved`, `unplayed`, `late`, `aborted` and `played`. Playback completion only measures the local radio. The lab waveform ends 128 samples (8 µs) early for the bank switch. The last symbol is truncated.
- The host srsRAN UE decoded 4,608 generated responses with added noise (20 dB average subframe SNR, known timing and carrier compensation).

### Receiving a connection request

Only completed SF9 responses arm a capture in SF7 of the following frame. The 16 Msps ADC window covers 13 symbols. CPU1 averages six adjacent samples, removes the CP and restores bank B. CPU0 uses 128-point FFTs at 1.92 Msps, both DMRS symbols, 36-point despreading and an 80-bit Turbo block with CRC24A and up to six iterations. The last symbol is an erasure. This receiver assumes the published SIB2, a fixed three-PRB grant and a single dominant UE.

RX retains manual gain across TX transitions and uses the nominal 13 MHz analog filter. Remove DC and smooth the channel estimates across up to nine adjacent subcarriers. This assumes a short shielded link.

- Two 8 KiB areas hold the handoff and DSP scratch respectively. PRACH, RAR, Msg3 and Msg4 reuse them in sequence. The six-byte contention identity goes directly into Msg4 and is omitted from logs.
- Read the `MSG3` line after the run. `missed` counts unavailable capture windows, `dmrs` counts pilot matches, `crc` counts valid transport blocks and `requests` counts accepted six-byte RRCConnectionRequest messages. `max_iter` includes failures. `MEM` reports stack and heap watermarks in bytes.
- Dry runs use synthetic data to exercise ACK, NACK and Msg4 generation. Zero valid requests is normal. In RF mode only a current transport block with a good CRC and a valid connection request can trigger RRCConnectionSetup.
- Optional `CONFIG_CHIPCELL_UL_TRACE` emits up to 16 failed Msg3 events, the first 48 post-registration UL events, the last 64 other events and one failed pilot pair after RF shutdown. It omits payloads.

### Replying with RRCConnectionSetup

N is the radio frame with the detected preamble. The table assumes Msg3 succeeds on its first attempt. Each Msg3 retry shifts the feedback by one radio frame. Msg4 uses the next eligible odd frame. A half-frame sequence number prevents stale results triggering a later reply.

| Frame | Subframe | Action |
|---|---|---|
| N | 3, 9 | Detect preamble and respond with RAR |
| N+1 | 7 | Capture Msg3. CPU0 publishes its CRC decision before rendering the reply. CPU1 restores bank B concurrently |
| N+2 | 1 | Overlay PHICH in the first DwPTS symbol. A late decision defaults to NACK |
| N+2 (odd N) or N+3 (even N) | 4 | Schedule Msg4 using the temporary C-RNTI, three central PRBs, MCS 2 and RV0 for 144 bits |

Two padding subheaders, a contention resolution CE subheader and a CCCH subheader take four bytes. The CE takes six bytes, followed by an eight-byte RRCConnectionSetup for SRB1, TDD ACK/NACK bundling and scheduling requests. Identity bits select the coding masks. Msg4 reuses the Msg2 IFFT and mixer.

Check `MSG4` for zero `feedback_late`, `late` and `aborted` counts. The minimum interval from CPU1 submission to CRC decision readout, including handoff, is `budget_min_cycles`. Verbose builds timestamp the decision just before publication and the check just before reading it, using a shared microsecond clock. `FEEDBACK` reports matched half-frames, minimum observed margin and the count below 100 µs. Read this alongside `feedback_late`, which counts missing decisions separately. The `played` count measures local completion only. A host srsRAN UE verified 2,048 Msg4 blocks and 2,048 PHICH responses at four carrier offsets. See the [handset measurements](results.md).

### From Msg4 to SetupComplete

Msg4 configures PUCCH format 1, resource 0 and SR index 12. Raising dsr-TransMax from n8 to n64 permits more requests when grants briefly disappear. The board can grant immediately. A phone can request resources in SF7 every 10 ms. The detector samples 64 points per symbol over 13 symbols and correlates the two slots separately to allow independent phases at opposite band edges. Its normalized score threshold is 100 out of 1,000. Sparse sampling assumes one isolated UE.

| Frame | Subframe | Action |
|---|---|---|
| M | 7 | Prepare an uplink grant at the next available opportunity |
| M+1 | 1 | Send DCI 0 for the new C-RNTI, three central PRBs, MCS 0 and NDI 1 |
| M+1 | 7 | Receive a 56-bit block using the same PUSCH decoder |
| M+2 | 1 | Send PHICH ACK or NACK |

M is the grant preparation frame. After Msg4 or the last segment of a downlink request, proactively grant the expected response. Only a validated response advances the protocol. After registration the IP profile grants proactively, even without an SR. The firmware suspends new random access while waiting. The basic profile allows two new uplink grants per 80 ms. The PSRAM profile below can chain more grants. It suppresses grants too close to the playback boundary for feedback. Only a played grant arms reception.

Before granting a new block, the scheduler reserves both its first reception and the first synchronous retry. An SR that would conflict with SIB2 preparation is retained for 40 ms. Consecutive signaling blocks are normally 20 or 60 ms apart. The fixed SF7 process toggles NDI for each new block. On a timely CRC failure it listens again 10 ms later without a new grant, combining RV 0, 2, 3, 1 in a shared buffer (252 bytes for signaling, 708 for user data). Playback end, a late decision, a collision with SIB2 preparation or exhaustion of three retries can end the transfer. Msg3 uses the same soft buffer, reset for each new RAR. Optional SF8 monitoring is diagnostic only.

One 512-byte buffer holds an initial SRB1 PDCP PDU, with a limit of 136 new grants. RLC AM accepts consecutive segments from SN 0, ignores duplicates and stops on a gap, resegmentation or a length indicator. After reassembly the receiver checks the initial PDCP header, zero MAC-I and the RRC root fields, then extracts NAS in place. Optional non-critical extensions are opaque. A complete message triggers a cumulative RLC STATUS in SF4. There is no general RLC retransmission window.

- `SR` and `UL` distinguish dry-run overrides (`forced`) from detected requests and CRC passes. RF operation never forces success. `MSG4.feedback_late` covers both Msg3 and subsequent blocks.
- `RLC` counts continuation grants, retries and transfers cut short by playback (`boundary`). `status` counts local playback. `complete` means a decoded SetupComplete. `attach` checks the mandatory containers of a plain Attach Request. No subscriber identity or NAS payload is logged.

### Single test subscriber

With RAR enabled, [the access handler](../main/access.h) passes the first NAS message to [the EPS state machine](../main/eps.c). Eight single-use vectors are prepared before RF starts. The profile is Milenage, AMF 8000, EEA2/EIA2, APN `babylte`, EPS bearer 5 and IPv4 172.16.0.2. An old local GUTI may trigger fresh AKA but cannot restore a session. No AUTS resynchronization, ESM information exchange, or general RLC recovery is provided. Only the fresh challenge response is checked inside an old integrity-only NAS envelope. No old session is resumed.

Follow the [test SIM guide](subscriber.md) on a dedicated board. NVS namespace `chipcell` takes a 40-byte blob `subscriber` (8-byte encoded EPS mobile identity for a 15-digit IMSI, 16-byte K, 16-byte OPc) and a u64 `sqn` with the next unused 48-bit sequence number. It reserves 256 sequence numbers per broadcast before use. Do not roll back the counter. This layout uses ordinary unencrypted lab NVS. Without a valid profile the firmware can only exercise the initial access path. Never publish NVS or a full flash dump.

`EPS registered` requires a protected Attach Complete for EBI 5. The PTI must match the request or be zero (unassigned) in the response. A conflicting explicit PTI fails the attach. A single 512-byte assembly area serves SRB1 and SRB2 in sequence. After registration the board schedules neutral timing advance every 800 ms. `LINK active` records local state. Check reception separately on the handset. For a combined attach the lab cell assigns a local LAI and temporary identity. No CS core, voice or SMS service is provided.

The IP profile checks the last CRC-valid uplink data block every 80 ms. After at least 80 ms of silence, the next check starts alternating 80 ms of random access with 80 ms of probes on the existing bearer. Scheduled HARQ takes priority. During recovery Msg3 can use up to four attempts while keeping the system information window clear. Verbose `REACQUIRE` counts reserved cycles and actual captures. `UL_GAP` counts intervals of at least 160 ms between valid uplink data blocks. Both `max_halves` and `last_ack` use 5 ms units. Check the final playback position against `last_ack` separately for a gap that never closed.

Msg3 may instead carry a C-RNTI control element. The board accepts only a CRC-valid seven-byte control-only block with complete subheaders, lengths and the local C-RNTI. On an existing bearer, it schedules a data grant. Between Setup and SetupComplete, for up to three seconds after Setup, it can schedule only a seven-byte signaling grant and preserves any partial RLC message. Each extra grant requires a matching Msg3. This validity window adds no wait to normal traffic. Scheduling reserves a first reception and retry clear of system information staging. Verbose `crnti_grants` counts scheduled opportunities, not successful registrations.

For a well-formed reestablishment request matching the registered phone’s old C-RNTI and PCI, the board sends `RRCConnectionReestablishmentReject` in the Msg4 slot so the phone can return to idle and reconnect. `RRC_REEST reject_played` counts local transmissions only. The request grants no data access and leaves the registration intact.

A fresh connection request can carry an LTE Service Request for this broadcast’s registered phone. The board checks S-TMSI, KSI, forward COUNT and the short MAC, derives new access keys and requires both protected RRC completions before restarting DRB1. `SERVICE attempts/valid/restored` counts these separately from a fresh attach. The registration lives only in RAM for one broadcast. Recovery starts a new gateway session and may interrupt open TCP connections.

## IPv4 on the single default bearer

[The local page](../main/page.c) runs on the S31 in the lwIP thread, bound to LTE TCP port 80. It serves HTTP/1.0 and HTTP/1.1 GET and HEAD for the root path, then closes the connection. Up to three clients can send headers of at most 4,096 bytes with a timeout of about ten seconds. No Ethernet cable or external DNS server is required. This mode offers neither HTTPS nor internet forwarding. After RF shutdown, check `HTTP get/head/bad/timeout` and verify delivery separately on the phone.

At registration, the board advertises `172.16.0.1` as the DNS server in the default bearer’s protocol configuration options (PCO). A phone may check DNS settings when activating cellular data even if you open the page by IP address. The [local DNS responder](../main/local_dns.h) accepts queries from the test phone on LTE UDP port 53. It returns the board address for the A record of `chipcell.test`, refuses other names and never forwards queries. At shutdown, `LOCAL_DNS` counts valid questions and replies accepted by the network stack.

When a TCP connection opens, [sequence number generation](../main/lwip_isn.c) uses the software implementation from the pinned SDK’s lwIP. This keeps the call independent of bank B, which the S31 ROM routine reads while the radio can take ownership of it.

- [DRB1](../main/bearer.c) uses LCID 3, LCG1, 7-bit PDCP SN with EEA2, and in-order 10-bit RLC UM. A missing segment discards the affected packet. Only plain IPv4 headers with ICMP echo, TCP or UDP up to 1500 bytes are supported. IP fragments are dropped.
- [The gateway](../main/gateway.c) runs in the lwIP thread. The first session requires a protected Attach Complete. Resumption requires the complete Service Request procedure above. Uplink queues two packets. When PSRAM allocation succeeds, downlink schedules ICMP, TCP and UDP at packet boundaries with two, sixteen and four slots respectively. TCP has two turns per round. The fallback is a shared two-slot FIFO. Full queues drop packets. The following forwarding features apply only in Ethernet mode. NAPT has 64 entries. The build fixes spurious TCP resets on mapping refresh in a local copy of the pinned SDK source. Replacing the session invalidates queued traffic and clears mappings. Use an isolated test network, as an attached device has access to routed destinations.
- The radio and rendering tasks use static 6 KiB and 4 KiB stacks in high-speed SRAM. The base packet buffers occupy 6,032 bytes of low-power RAM. Queue indices stay in high-speed SRAM. Extra queues use 30,160 bytes of PSRAM. Before playback the board expands the public coding masks into 157 × 256 rows of 276 bytes (11,092,992 bytes). Each nonzero MAC byte selects one row to XOR into the scrambled block. Only coding differences are cached. If the allocation fails, the renderer combines the original per-bit masks directly. That fallback has passed offline decoding but has no on-air timing measurement for this profile.
- Signaling uses 7-byte UL grants with up to six Turbo iterations. After registration the IP profile uses 26 bytes (three PRBs, MCS 4, QPSK, up to two iterations). Downlink data uses 157 bytes (PRBs 8–15, MCS 9, QPSK). Signaling retains 18 bytes. Blocks carry up to 23 bytes up and 154 down for PDCP. The PDCP discard timer is 1,500 ms. Two standalone UL grant opportunities remain per 80 ms. With PSRAM, a conditional grant with positive feedback is staged in internal SRAM and committed only after CRC success. The UE can request more data, or a DRB segment can earn one follow-up grant. Padding alone cannot extend the chain. An active UE can also receive an SF1 grant prepared after SF0 staging in half-frame 15. This permits SF7 first attempts in phases 1, 3, 5, 7, 9 and 11. A complete waveform cache also allows a continuation in 13 with a retry in 15. During this retry the ADC owns B while CPU1 finishes staging A. See the [timing and measurements](performance.md). Timing advance takes precedence once per 800 ms. Downlink data can use SF4 in half-frames 2, 6, 10 and 14. Phase 10 requires a valid uplink within the last 80 ms. With the full pre-rotated waveform cache and a recent valid uplink, even radio frames also offer SF4 in half-frames 0, 4, 8 and 12. This leaves the SIB2 broadcast intact. Signaling, timing advance and reacquisition take priority. At most eight blocks of 154 bytes fit in 80 ms, giving a ceiling of 15,400 B/s down (7,700 without the extra opportunities) and up to 2,012.5 B/s up (1,725 without the extra grant) before overhead. Scheduling gaps, timing updates, retries and packet headers reduce usable rates. Bulk traffic and HTTPS may time out. General downlink HARQ and paging are not implemented.
- At shutdown inspect `EPS registered`, `DRB up/down` (queued uplink IP packets and fully played downlink packets), `GATEWAY input/output` (packets submitted to lwIP and enqueued for LTE), `offline`, `drops`, and `dropped`. These counters do not confirm receipt at the other endpoint. Optional `CONFIG_CHIPCELL_ECHO_PROBE` attempts one local echo request every five seconds, up to twelve. SF8 feedback is grouped by signaling, timing advance and data.

The [IQ pipeline](../main/iq_pipe.c) reads the released ADC bank through BitScrambler into alternating SRAM buffers. CPU1 sums six samples per output in parallel. The CPU-only path handles setup failure, a failed startup comparison and Ethernet builds. The receiver removes DC per symbol and publishes feedback immediately after CRC. After tracing the pilots and handing off the uplink, it can reuse the same buffer for the next SF4. `SF4 even_played` counts completed extra transmissions and `even_fill_max_cycles` tracks their longest preparation. Inspect `DATA_UL` for first attempts, `UL_CHAIN` for consecutive grants, `DATA_DL` for renders after uplink, and `EGRESS` for accepted/rejected packet counts. Divide cycle counts by 320 for microseconds.

In verbose mode, `DATA_DL` reports the count, mean and maximum CPU0 cycles per render attempt, including fragmentation. The three deferral counters add up to `DRB deferred`. At the handoff, `busy` means CPU0 still owned the buffer and `unready` means it had released the buffer without a block for this half-frame. A later `stage_late` means CPU1 abandoned the RF memory update. CPU1 only commits the fragment after playback. These counters are printed after RF shutdown.

## Inside the firmware

| Path | Purpose |
| --- | --- |
| [main/main.c](../main/main.c) | Boot sequence and one-shot RF policy |
| [main/cal.c](../main/cal.c) | 16 to 1.92 Msps conversion, PSS/SSS, PBCH and frequency estimation |
| [main/radio.c](../main/radio.c) | Hardware playback and deadline checks |
| [main/prach_radio.h](../main/prach_radio.h) | SF3 capture, buffer restoration and bounded diagnostics |
| [main/prach.c](../main/prach.c) and [main/rar.h](../main/rar.h) | Preamble correlation and MAC response packing |
| [main/rar_tx.c](../main/rar_tx.c) | Fixed-grant RAR, Msg4 and RLC STATUS coding and waveform generation |
| [main/msg3.c](../main/msg3.c) | Shared PUSCH receiver and Msg3 UL-CCCH validation |
| [main/sr.c](../main/sr.c), [main/first_ul.h](../main/first_ul.h) | Scheduling requests and initial uplink MAC parsing |
| [main/connection.c](../main/connection.c) | Bounded SRB1 reassembly and initial NAS extraction |
| [main/replay.c](../main/replay.c) | IQ expansion, PBCH overlay and carrier correction |
| [main/waveform](../main/waveform) | Fixed signal tables for this cell and RF memory checks |
| [main/eps.c](../main/eps.c), [main/subscriber.c](../main/subscriber.c), [main/access.h](../main/access.h) | Test profile, registration and bearer recovery |
| [main/bearer.c](../main/bearer.c), [main/gateway.c](../main/gateway.c), [main/page.c](../main/page.c) | DRB1, IPv4 and the local page |
| [main/ethernet.c](../main/ethernet.c) | RGMII, PHY configuration and DHCP |
| [radio](../radio) | S31 clock assumptions, RF setup and vector memory copies |

The firmware keeps 200 frequently used pages on chip and caches 639 pre-rotated pages plus up to ten fixed control waveforms in PSRAM. CPU1 uses 128-bit PIE for copying and PBCH overlay. CPU0 renders the changing payloads. The tables fix cell identity, SIBs and resource layout. Changing these parameters requires new tables. Offline generation and validation tools live outside this firmware project.
