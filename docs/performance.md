# ChipCell Speed Up and Stability

**English** · [简体中文](performance.zh-CN.md) · [Results](results.md) · [Architecture](architecture.md) · [Home](../README.md)

At 320 MHz, one ESP32-S31 delivered **2,685 B/s** in the early 4 KiB download test and **7,023 B/s** across the two recent runs. Two changes cut time spent waiting for the radio. We used more downlink subframes and gave the phone an earlier chance to finish its uplink traffic. Lookup tables and BitScrambler left more processing time before feedback deadlines.

## Where the speed came from

The vivo S17t opened a fresh TCP connection over LTE for each 4 KiB response. Each row compares runs within one experiment. The early comparison fixed the frequency correction. Later runs used a stored calibration. The percentages do not compound across experiments.

| Change | Observed result | Why it helped |
| --- | --- | --- |
| Reuse subframe 4 (SF4) in even radio frames | 2,685 → 4,165 B/s, about +55% | With a ready cache and an active phone, the board could send a block every 10 ms. The extra opportunities carried 1,595 of 3,107 downlink blocks |
| Expand the downlink grant from five to six resource blocks | 4,240 → 5,592 B/s, about +32% | A larger block carried more data at the same modulation and coding level |
| Expand to eight resource blocks, then add one follow-up uplink grant | At eight blocks, 5,636 → 7,027 B/s with the extra grant, about +25% | The phone could finish a request or send a TCP acknowledgment sooner. Widening the downlink grant alone left goodput close to the six-block result |
| Check data readiness just before mixing | At eight resource blocks, deferred blocks fell from 13 to zero | CPU1 staged the independent waveform area while CPU0 finished encoding |
| Overlap BitScrambler unpacking with CPU1 decimation of the previous IQ group | With RF off, mean time per window fell from 348.2 to 284.4 µs, about 18% | The two on-air runs verified 207/207 responses. Overlap saved CPU time, but we measured no separate download speed gain from hardware unpacking alone |

The [earlier comparisons and test conditions](results.md) cover individual builds. Sections 2–5 explain the implementation, section 6 separates recovery fixes from fault injection, and section 7 tests continuous delivery of the default 660-byte page.

### Performance, reliability and diagnostics

| Category | Changes | Evidence |
| --- | --- | --- |
| Performance | Waveform lookup tables, faster FFT and CRC, concurrent BitScrambler and CPU1 work, more usable downlink resources | Processing time, feedback margin and verified body bytes per second on the phone |
| Reliability | Downweight weak pilot observations, restore retries across the 80 ms boundary and handle random access after interruptions | Uplink sequence gaps, recovered retries, longest interval between valid uplink blocks and HTTP timeouts |
| Diagnostics | Buffer per-half-frame events and temporarily withhold new uplink grants to exercise recovery | Match phone and radio events by time. The release excludes fault injection. These runs do not count towards normal goodput. |

## 1. Measure the phone and the two cores separately

We used one ESP32-S31 N16R16 at 320 MHz and a vivo S17t with a test USIM in a shielded setup. B41 at 2500 MHz, TDD configuration 1, 25 PRBs and QPSK stayed fixed. The recent runs used the same saved +15,400 Hz correction, with Wi-Fi and Ethernet off. Follow the [RF precautions](../README.md) before powering the board.

* The phone opened a new TCP connection for each GET. We checked the SHA-256 of the entire HTTP response. Goodput counts only verified body bytes over elapsed time including failed attempts. Median, P95 and maximum below cover successful requests. Unless specified, each row represents a separate boot and a roughly 60 s request window.
* CPU0 decodes uplink blocks and renders downlink data. CPU1 owns the RF banks, collects IQ and stages playback. Verbose builds report cycle counts after playback. Divide cycles by 320 for microseconds. Check missed captures, late feedback and bearer restorations alongside speed.
* For the boundary investigation we buffered event metadata in PSRAM and read it after TX stopped. The table reports gaps observed at the receiver. A gap does not identify the precise transmission that failed.

## 2. Reopen the missing retry window

Grouping missing uplink sequence numbers by position in the 80 ms cycle revealed a cluster at the boundary. The original 660-byte page includes the logo. We added 440 X characters in an HTTP header to make a 505-byte GET. The phone needs several uplink grants to send it.

| Change, cumulative | Verified | Median / P95 / max (ms) | Gaps / dropped segments | Bearer restores |
| --- | ---: | ---: | ---: | ---: |
| Six-PRB baseline | 68/68 | 612 / 1873 / 4852 | 15 / 76 | 0 |
| Reduce unreliable soft history | 64/65 | 718 / 1381 / 2013 | 5 / 16 | 1 |
| Restore phase 15 retries | 66/67 | 675.5 / 1375 / 3002 | 0 / 0 | 2 |
| Allow fresh phase 13 data and speed up CRC | 87/87 | 590 / 1067 / 1317 | 0 / 0 | 0 |

1. **13 of 15** gaps appeared at phase 1, just after wrap. Eleven followed failures in phases 11 and 13 with retries still available. Two had already exhausted the four attempts. The first decode keeps full soft values. If it fails with a pilot score below 600/1000, scale its saved values by ¼. Weak retries receive the same weight before combining. All five remaining gaps followed a failed phase 13 reception. Four appeared in phase 1 and one in phase 5.
2. One cycle has sixteen 5 ms half-frames. A new SF7 uplink in phase 13 may need a retry in phase 15. System information for the next cycle occupied that staging window. After bank release at 1,224 µs, CPU1 stages the last 69 pages of A before the 1,976 µs capture. While the ADC owns B, CPU1 finishes the first 84 pages of A from cache and zeroes and overlays PBCH once. This path requires the cached layout with no tail reads from B.
3. With the window available, allow a new block in phase 13. Reserve the phase 15 **capture** for retries. A grant prepared there for the next cycle is a separate operation. In the final row, 78 of 81 boundary retries passed CRC. The minimum observed feedback margin was 105 µs with no missed scheduled captures or late feedback.

One intermediate run still timed out with zero sequence gaps. It included about 7.9 s without a valid uplink block. The timing change addresses a repeatable loss pattern. Poor reception and service restoration can still stall a request.

## 3. Spend cycles where they buy time

* **Downlink.** Reuse SF4 on active frames when the cache is ready. Advance the 25:3 interpolator by a repeating 8, 8, 9 samples and reuse the exact weights. CPU1 uses hardware loops and vector instructions for aligned copies and PBCH. CPU0 expands the downlink mask table in PSRAM at startup. At six PRBs, replacing two nibble lookups with a byte lookup reduced mean render time from 1,296 to 1,000 µs and deferrals from six to zero. Verified throughput barely changed.
* **Uplink.** Average six ADC points, unroll the radix-4 stages of the 128-point FFT and round soft decisions with RISC-V `fcvt.w.s rmm`. For 232 hard bits, scalar packing took 769 cycles, shifts 638, multiplication 509, and a padded synchronous BitScrambler transfer 5,754. Packing with multiplication and a 256-entry CRC24A table together took 835 cycles. Bitwise CRC alone took 2,354. The compiler reduced a hand-written shift-and-add reciprocal to the same multiply.
* **Eight PRBs.** Keep DL MCS 9 and UL MCS 4. A 157-byte downlink transport block carries up to 154 PDCP bytes, up from 114 at six PRBs. Encode the longer MAC length when required. The byte table now takes 157 × 256 × 276 = 11,092,992 bytes of PSRAM. The per-bit renderer remains available. One extra grant after a nonempty data block lets the phone finish a request or TCP ACK without waiting for a new scheduling request. Empty responses cannot extend this chain indefinitely. CPU1 checks readiness immediately before mixing, after independent bank work.

## 4. Overlap the BitScrambler and CPU1

The ADC releases RF bank B before either reader starts. [GDMA descriptors](../main/iq_pipe.c) read 26 half-symbol windows directly from B. Each covers 536 packed words. The [BitScrambler program](../main/iq_lanes.bsasm) spaces the two 10-bit components into independent 16-bit lanes. CPU1 flips the sign bits, sums six pairs with six packed adds, removes the bias and applies the same scaling and sample phases as the CPU reference.

```text
time        →
GDMA + BS   [0–2 → ping][3–5 → pong][6–8 → ping] ... [24–25 → ping]
CPU1                    [0–2 → IQ  ][3–5 → IQ  ] ...                 [24–25 → IQ]
CPU0                                                                      → decode
```

The two groups use 12,864 bytes of internal DMA memory. One borrows idle decoder scratch, leaving 6,432 bytes of extra payload storage. CPU1 checks that the previous job is idle before borrowing the space and releases it before notifying CPU0. CPU1 checks ownership, EOF and lengths, launches the next group and then consumes the completed one. No full-bank copy, interrupt or semaphore is needed. Some waiting remains during startup and at group boundaries. A timed-out or malformed group disables the pipeline and recomputes the window on the CPU. The boot check compares all 33 supported offsets against the CPU path, covering 54,912 complex output samples.

| RF-off test on the board, 128 repetitions | Mean µs per window |
| --- | ---: |
| CPU only | 348.2 |
| Full transfer followed by CPU extraction | 377.5 |
| Pipeline, one half-symbol per launch | 374.4 |
| Two per launch | 302.6 |
| Three per launch | 284.4 |
| Four / five / six per launch | 277.4 / 276.5 / 275.3 |

Larger batches save little time while consuming another 4,288 bytes per step. These times cover extraction of 13 × 128 complex samples. They exclude the ADC capture, FFT, decoding and TCP.

## 5. Check the entire data path

A direct bank-B to bank-A experiment with RF off showed why a standalone benchmark can mislead. At 15,040 samples, unpacking alone took 160 µs in hardware and 567 µs in a dedicated CPU unpack loop. The CPU reference already fuses unpacking and extraction. Only the **overlapped** path beat that reference.

The first three-window prototype allocated both DMA buffers separately. The boot comparison passed but the board reported zero EPS vectors. NVS reads succeeded and generation of the first vector failed. Reducing the allocation restored vector preparation. Sharing the idle decoder buffer let us keep the three-window grouping. The check covers registration and verified downloads as well as IQ equality. It does not establish which internal allocation caused the original failure.

| Eight-PRB build, 4 KiB test body | Verified | Body B/s | Median / P95 (ms) | Deferred blocks |
| --- | ---: | ---: | ---: | ---: |
| Wider grant only | 83/85 | 5,636 | 545 / 743 | 11 |
| One follow-up grant | 103/103 | 7,027 | 533 / 688 | 13 |
| Check readiness just before mixing, CPU receiver | 105/105 | 7,134 | 515 / 656 | 0 |
| BitScrambler pipeline, run 1 | 102/102 | 6,926 | 536 / 709 | 0 |
| BitScrambler pipeline, run 2 | 105/105 | 7,119 | 531 / 619 | 0 |

Final counters from the same receiver build. The long GET used the original 660-byte page.

| Run | Hardware / CPU fallback | Mean / max µs | Min feedback margin µs | Wrap ACK / windows | Gaps / drops | Restores |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 4 KiB · 1 | 5508 / 0 | 283.2 / 297.3 | 155 | 54 / 59 | 0 / 0 | 0 |
| 4 KiB · 2 | 5379 / 0 | 282.9 / 297.1 | 133 | 51 / 54 | 0 / 0 | 0 |
| 505 B GET | 6428 / 0 | 283.3 / 297.1 | 157 | 105 / 150 | 61 / 51 | 0 |

The long GET verified 90/90 responses with a 583 ms median, 1,108 ms P95 and 1,877 ms maximum. The gaps show why successful HTTP delivery cannot establish lossless uplink reception.

**A timeout in the repeat run.** With the PSRAM trace on, 77/78 long GETs verified. One attempt timed out at 6.034 s. Between half-frames 8031 and 9185, the receiver saw no CRC-valid data for 5.77 s across 140 failed attempts. Android still reported LTE. The board detected a new access preamble at half-frame 9074 and restored the bearer once. The only sequence gap came later, at half-frame 9653, following failures in phases 13 and 15. In this run the retry window actually opened, with 96/100 boundary ACKs. All 5,865 feedback decisions matched, with a minimum margin of 155 µs. The trace cannot distinguish a silent handset from an uplink too weak or distorted to decode.

Across the two downloads and the first long-GET run, all 17,315 IQ windows used hardware. No scheduled uplink capture was missed, no feedback was late and no downlink data block was deferred. The measured benefit is extra processing time before feedback. These runs do not establish an increase in application throughput from BitScrambler alone.

**Checks before flashing.** An independent srsRAN UE validated 2,048 downlink blocks including the payload and CRC, both NDI values, both lookup paths and corrections of 0, +7 and ±20 kHz. With a stub cipher, 8,052 MAC blocks reassembled all 1,473 IP lengths from 28 to 1,500 bytes. Host checks also covered 40,000 CRC cases, 1,081,600 IQ pairs and 640 split-versus-unsplit waveforms. The application and the Ethernet build both compile against the pinned ESP-IDF. The recent over-the-air results cover the local server only.

## 6. Reliability fixes and fault injection

**Observed fault.** In the timeout in step 5, valid uplink data disappeared before the only sequence gap. Android still reported LTE and the board met its capture and feedback deadlines. This needs a separate test from the retry at the cycle boundary in step 2. Restoring the bearer may still break the original TCP connection.

**Changes retained.** Check for silence every 80 ms and reserve random access after one silent period instead of five. Honor scheduled HARQ first. Allow Msg3 retries in recovery and explicitly reject matching reestablishment requests so the handset can reconnect. A matching C-RNTI control element can request a signaling or data grant according to the current state. The phone can repeat scheduling requests more often if necessary, with immediate grants still possible. See [access and recovery timing](architecture.md). All authentication checks remain in force.

**Separating natural outages from induced ones.** A separate test image attempted to withhold new uplink grants six times at 20 s intervals starting 40 s after broadcast began. An uplink grant tells the phone when and where to transmit. The 160 ms and 1 s holds simulate missing grants. The 20 s interval separates trials. None of these durations applies to SIM authentication. Broadcast and scheduled retries continued. A phone can wait for a grant or start random access, so the interval between valid blocks can outlast the imposed pause. We aligned phone timestamps approximately to the first HTTP SYN event, polled every 200 ms. The release source has no pause switch.

| Build and condition | Verified 505-byte GETs | Observation |
| --- | ---: | --- |
| Earlier access windows and reestablishment replies, no injection | 206/206 | 120 s of requests, median 525.5 ms and max 1,397 ms. Longest interval between valid uplink blocks was 80 ms |
| C-RNTI grants only after registration, 160 ms holds | 197/197 | Six holds produced 260–270 ms gaps. A spontaneous 3.88 s gap followed the HTTP window |
| Same policy, 1 s holds | 108/118 | A 7.86 s spontaneous gap preceded the first hold. All six Msg3 blocks with a matching C-RNTI arrived after Setup but before registration and received no grant under that policy |
| Proactive replacement grants after signaling retries ran out, 1 s holds | 16/51 | No recovery after the first hold. Two replacement grants gave no recovery and five Service Requests failed validation. We dropped this approach |
| Grant only on matching Msg3 and current state, 1 s holds | 189/189 | 120 s of requests, median 542 ms, P95 995 ms, max 1,812 ms. Longest interval between valid uplink blocks in 175 s on air was 1.25 s |

**Scope of the last row.** Five holds fell within the request window, producing 1.06–1.15 s gaps. During the sixth, after requests ended, a matching C-RNTI triggered a grant and valid uplink returned after 730 ms. The handset subsequently requested reestablishment. The board sent a rejection and one protected Service Request restored the bearer. The grant was after registration. This run did not exercise the pre-registration grant on the handset. The receiver missed none of 10,905 scheduled uplink captures, reported 156 µs minimum margin across 10,914 feedback decisions and counted no uplink sequence gaps. Phone retry timing differed across runs, so a single change cannot explain the entire difference in success rates.

**Offline checks.** We cross-checked 5,120 reestablishment classification inputs with srsRAN. At +15,400 Hz the independent receiver checked 512 downlink blocks and corresponding PHICH responses each for the updated Setup and the reestablishment rejection. Host tests also covered 25,600 scheduling combinations, 1,536 feedback and recovery combinations and control element boundaries. These results cover the tested inputs only.

### Retesting with more random access opportunities

After the recovery test, we ran the preceding default build without fault injection. Two 12 s windows passed 32/32 short requests and 21/21 long requests. A further 120 s on the same boot passed 178/182 long requests. The first three failures were consecutive and the link recovered on its own. Successful requests took 535 ms median and 702 ms P95. With frame tracing off we could not tell when the handset tried random access.

The receiver previously listened only in odd frames. With a full waveform cache and random access responses enabled, up to six opportunities per 80 ms are now available during acquisition and recovery, up from three. Previously scheduled uplink and system information preparation keep priority. Host checks covered 20,000 cycles across cached and fallback paths.

**Tracing enabled, no fault injection.** In 175 s the board detected seven preambles and played a response for each. Three came from newly covered even frames 202, 216 and 264. The board captured 2,133 preamble windows and recorded three processing deadline misses. Local playback cannot confirm reception at the handset. Over 120 s, 199/199 long GETs passed at 524 ms median, 890 ms P95 and 1,690 ms maximum. Two intervals between valid uplink blocks reached 440 and 400 ms. The receiver also counted 10 sequence gaps and 43 dropped segments.

The board played 35,000/35,000 half-frames, missed none of 10,680 scheduled uplink captures and met all 10,690 feedback deadlines with at least 141 µs to spare. Pipelined IQ extraction took 282.7 µs on average and 299.6 µs at most, with no CPU fallback. Handset access and retry timing varied between runs. This confirms use of the additional windows. The cause of the initial loss of valid uplink remains open. See [default firmware measurements](results.md) for runs with tracing off.

## 7. Ten minutes of continuous requests on the default firmware

On 2026-12-22 we tested the default 660-byte page on one ESP32-S31 at 320 MHz and a vivo S17t in a shielded setup. The phone opened a new TCP connection for each request. **The first 1,000 attempts delivered 997 verified responses.** The phone reached 1,000 successes on attempt 1,003 after 5 min 41 s. We then increased the request size to exercise the uplink for the rest of the run.

| GET size | Verified | Median | P95 | Longest interval between successes | Body goodput |
| --- | ---: | ---: | ---: | ---: | ---: |
| 55 bytes | 1,000/1,003 | 280 ms | 328 ms | 10.789 s | 1,936 B/s |
| 505 bytes | 412/419 | 510 ms | 573 ms | 23.683 s | 1,048 B/s |

The phone started 1,422 requests in 600 s. It verified 1,411 responses by the cutoff. The final response arrived at 600.447 s, bringing the total to 1,412. Latency covers successful attempts. Goodput includes time spent on failures. Opening a new connection for each small page makes these rates sensitive to TCP setup time.

### Interruptions and recovery

Ten requests returned zero bytes in four groups. Delivery resumed without intervention each time.

| Failed attempts | Interval between successful responses |
| --- | ---: |
| 128–129 | 10.789 s |
| 607 | 8.930 s |
| 1,188–1,193 | 23.683 s |
| 1,324 | 6.641 s |

All 582 phone samples showed LTE data service, with at most 1.098 s between samples. We observed no board reset or loss of the cellular route during the timed run. Brief interruptions can fall between samples. The longest HTTP stall includes client timeouts and reconnections, so it does not establish the duration of any radio outage.

During setup an earlier idle session failed to serve the page and the phone later lost service. Reopening the USB serial port also triggered a reset. We kept it open throughout the timed run. This test leaves recovery after extended idle periods unverified.

### Test method

- Follow the [RF precautions](../README.md) and [setup guide](getting-started.md). The test used B41 at 2500 MHz, 5 MHz TDD, Wi-Fi and Ethernet off, and the default 300 s renewable idle timer. The board reused its own +15,400 Hz correction from NVS. Registration completed 26.8 s after broadcast began.
- Start timing after registration and bearer activation. Use ADB to confirm that the phone routes `172.16.0.1` via its cellular interface from `172.16.0.2`. Send a 55-byte GET for `/` with `Connection: close`. Start the next request immediately after the previous attempt ends.
- After 1,000 verified responses, add an `X-Test` header containing 440 X characters. Keep the response body unchanged. On the phone, pipe each request into `timeout 6 nc -n -w 3 -W 4 172.16.0.1 80` and compare the SHA-256 of the entire response with the expected response from the tested build.

## Reading a run

Use the [test procedure](results.md#repeating-the-comparison) in an authorized enclosure. Turn on `CONFIG_CHIPCELL_VERBOSE` and select a fixed broadcast duration for final counters. The shipping page is still 660 bytes. A separate lab image serves the 4 KiB body.

* `EPS vectors=8` confirms the board prepared test credentials. With zero vectors it can broadcast but cannot register the phone.
* `IQ_PIPE enabled=1` means the startup check passed. Use the **last** `IQ_RX` line from the RF run. Check `piped`, CPU fallback count `scalar`, `avg_cycles` and `max_cycles`. Rehearsals also emit counters.
* `UL_WRAP windows/ack` counts phase 15 opportunities used and acknowledged. `followups` counts requests for another grant. Resource and timing checks still apply.
* Check `FEEDBACK`, `UL missed`, `MSG4 feedback_late`, `DRB gaps/drops/deferred`, `SERVICE restored` and `PLAY` alongside the handset digest. A complete playback alone cannot establish delivery.

**Boot recovery.** A reference search without a usable MIB can reuse a validated correction for the same carrier across reboots. The age is unknown. Recalibrate after hardware or clock changes. A USB reset also left an idle RF bank selected in an earlier test. Before the first dry run the firmware now clears only a known A or B owner after a USB reset, with playback and ADC both idle. It verifies the readback. The original stuck state was cleared manually. Automatic recovery from that exact fault still needs a repeat occurrence.
