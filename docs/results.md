# Measurements and limitations

**English** · [简体中文](results.zh-CN.md) · [ChipCell home](../README.md)

A complete response on the handset demonstrates end-to-end delivery. A playback counter measures local timing. Offline replay checks only the injected inputs. The runs below used different builds and should be evaluated separately.

## Page delivery on the default firmware

A vivo S17t connected to one ESP32-S31 at 320 MHz in a shielded setup on B41 at 2500 MHz, 5 MHz TDD. Wi-Fi, Ethernet, frame tracing and detailed counters were off. We injected no faults. Neither reference scan decoded a MIB, so the board applied +15,400 Hz from NVS. Registration completed 9.2 s after broadcast began. The first GET arrived at 11.4 s.

The tests ran in the order shown on one boot. Handset replies renewed the 300 s idle timer. Each GET opened a fresh TCP connection from the phone via ADB. The short request was 55 bytes and the long one 505 bytes. Both fetched the built-in 660-byte page. We checked SHA-256 over the entire HTTP response. Latency covers successful requests. Body goodput includes time spent on failures.

| Request and window | Verified | Median ms | P95 ms | Slowest success ms | Body B/s |
| --- | ---: | ---: | ---: | ---: | ---: |
| Short · 12 s | 33/33 | 284 | 625 | 699 | 1,776.5 |
| Long · 12 s | 10/11 | 572.5 | 877 | 877 | 528.3 |
| Long · 120 s | 199/201 | 516 | 678 | 1513 | 1,090.3 |
| Short · 120 s | 371/371 | 281 | 330 | 1269 | 2,037.0 |

The first long request timed out after 6.032 s. The next completed in 503 ms. Attempts 195 and 196 of the 120 s long-request run failed in 3.032 and 3.037 s. The next finished in 1.513 s without a reboot or airplane mode toggle. ADB samples showed LTE service throughout that run. The longest intervals between successful completions in the two 120 s windows were 7.688 s and 1.307 s respectively. This includes intervening failures and TCP setup, excluding the edges of each window. The early timeout remains unexplained. These short runs cannot establish long-term uptime. See [performance, access fixes and fault injection](performance.md).

## Eight downlink resource blocks and overlapped reception

Two shielded B41 runs on the vivo S17t delivered **6,926 and 7,119 B/s** with 207/207 verified 4 KiB responses. Every GET used a fresh TCP connection. The larger body is for measurement only. The default page remains 660 bytes.

The original page passed 90/90 long GETs of 505 bytes, with a 1.877 s maximum. The receiver still counted 61 sequence gaps and 51 dropped segments. A separate traced run passed 77/78 and timed out once during 5.77 s without CRC-valid uplink data. An intermediate build also timed out with zero gaps. See [the optimization steps, 80 ms boundary and failed trials](performance.md).

**Earlier default firmware.** A clean build with detailed counters off and the renewable 300 s idle timer registered after 10.0 s on air. The first GET reached the board at 12.2 s. In a 12 s window per request size, short requests verified 26/26 and long requests 9/10. One attempt timed out after 6.030 s and the next succeeded in 2.304 s. A follow-up on the same boot ran 30 s per size. Short requests verified 92/92 with a 287 ms median, long requests 50/50 with a 548 ms median. The default build lacks a per-frame trace, so this timeout cannot be tied to a particular radio event.

## Six resource blocks on the downlink

On a shielded vivo S17t link, expanding the data grant from five to six PRBs raised verified 4 KiB HTTP goodput from **4,240 to 5,592 B/s** in the final comparison. All runs used one ESP32-S31 N16R16 at a nominal 320 MHz, B41 at 2500 MHz, 5 MHz TDD configuration 1, QPSK, DL MCS 9 and UL MCS 4. The board reused the same +15,400 Hz NVS correction on every boot. Wi-Fi and Ethernet were off.

| Downlink build | Verified GETs | Median | P95 | Body B/s | Deferred blocks | Bearer restorations |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 5 PRBs, baseline | 66/67 | 771 ms | 1,514 ms | 4,240 | 1 | 1 |
| 6 PRBs, first build | 84/84 | 637.5 ms | 889 ms | 5,719 | 5 | 1 |
| 6 PRBs, timed 4-bit lookup | 83/83 | 661 ms | 959 ms | 5,645 | 6 | 0 |
| 6 PRBs, timed 8-bit lookup | 83/83 | 643 ms | 940 ms | 5,592 | 0 | 0 |

Use the 4 KiB method below with automatic calibration. Each row is one 100 s broadcast with a 60 s request window. The timed builds add a cycle sum and count around `render_data`. For the last row apply the [byte lookup](../main/rar_tx.c) to the same six-PRB code. The current verbose build also breaks down deferrals. The phone starts a fresh TCP connection per request. The failed baseline request ended after 4.04 s with no matching response. The four runs played 20,000/20,000 half-frames each with no missed scheduled uplink captures or late feedback.

**Where the time went.** With 3,436 and 3,440 render attempts, respectively, mean CPU0 time fell from 414,556 to 319,846 cycles (1.296 to 1.000 ms at 320 MHz). The observed maximum fell from 560,429 to 498,137 cycles. The byte table cost 5,451,264 extra bytes of PSRAM. Minimum free heap was 10,111,856 bytes. The two timed builds delivered nearly identical goodput. The main benefit was more time before handoff. Each downlink block can carry 114 rather than 94 PDCP bytes. The final run had 3,221/3,635 first-pass uplink CRC successes, nine uplink sequence gaps, ten drops and 73 µs minimum feedback margin. Uplink conditions varied between boots. The measured 32% gain includes those differences and a baseline timeout.

**Offline checks.** An independent srsRAN UE decoded 256 random 936-bit blocks at each of 0, +7, −20 and +20 kHz with alternating NDI. Both the byte lookup and per-bit fallback passed every CRC and payload comparison. Cycling each MAC byte through all 256 values produced byte-identical packed IQ on both paths at 0, +15.4 and ±20 kHz. A separate fragmentation test with a stub cipher replayed all IP lengths from 28 to 1,500 bytes, including a repeated render before each commit. All 10,612 blocks reassembled correctly.

### Original 660-byte page with logo

The same phone requested the unmodified page with the 55-byte and 505-byte requests described below. Both builds used +15,400 Hz from NVS. Each request size ran for 30 s. Times include TCP setup and SHA-256 verification, excluding browser rendering.

| Request | 5 PRBs, the optimized rounding build verified · median · P95 | 6 PRBs, the six-PRB byte lookup build verified · median · P95 |
| --- | --- | --- |
| 55 bytes | 45/46 · 409 ms · 949 ms | 61/62 · 356 ms · 599 ms |
| 505 bytes | 31/31 · 709 ms · 2,246 ms | 47/47 · 591 ms · 721 ms |

The six-PRB run had one failed request after 3.028 s, followed by a 2.606 s success. The board counted 108 GETs for 109 attempts, one bearer restoration, five uplink gaps and four drops. It played all 20,000 half-frames with 1,185 data blocks, zero deferrals and 101 µs minimum feedback margin. The counters cannot link the failed request to a particular radio event.

**Default firmware check.** A clean build of the six-PRB byte lookup build with detailed counters off and the renewable 300 s idle timer registered 22.6 s after RF start. The board reused +15,400 Hz from NVS, reported a UE reply and renewed its timer. Two consecutive tests on this boot used 12 s and then 15 s per request size. Short requests verified 25/25 and 38/38. Long requests verified 9/10 and 7/8. The first long-request failure took 6.034 s and was followed by successful responses without intervention. Longer requests still stall intermittently. The firmware serves the original page with its logo.

## B41 TDD throughput on a vivo S17t

We compared `264778e` with the five-PRB SF4 reuse build on one shielded ESP32-S31 N16R16 at 320 MHz. Both used 2500 MHz, 5 MHz TDD configuration 1, PCI 42, the same test SIM, UL MCS 4 and DL MCS 9. Wi-Fi and Ethernet were off. The phone reached the S31 directly over LTE. ADB started the test and read the results.

| Response body and request | Build | Verified | Median | P95 | Body bytes/s |
| --- | --- | ---: | ---: | ---: | ---: |
| 660 B page, 55 B GET | Original | 48/49 | 454.5 ms | 927 ms | 1,043 |
| 660 B page, 55 B GET | Optimized | 59/59 | 366 ms | 987 ms | 1,296 |
| 660 B page, 505 B GET | Original | 33/33 | 760 ms | 1,642 ms | 711 |
| 660 B page, 505 B GET | Optimized | 36/37 | 691.5 ms | 1,582 ms | 666 |
| 4 KiB test body, 55 B GET | Original | 40/41 | 1,259.5 ms | 2,257 ms | 2,685 |
| 4 KiB test body, 55 B GET | Optimized | 61/62 | 743 ms | 1,553 ms | 4,165 |

The larger transfer delivered **55% more verified bytes per second**. The small page still pays for TCP setup and uplink grants. Its short-request P95 rose by 60 ms. A 6.04 s timeout on the last long request reduced that group’s goodput despite the lower median. Each build had one failed 4 KiB request and two bearer restorations during its 100-second bulk run. All four broadcasts played 20,000/20,000 half-frames each. In the optimized bulk run, 1,595 of 3,107 data blocks used the extra SF4 opportunities. Of 4,213 matching feedback decisions, 65 had less than 100 µs to spare. The minimum was 41 µs, with zero missing decisions. These are short runs on a single phone.

### Repeating the comparison

- Keep the setup shielded. Enable detailed counters, set a fixed 100 s window and disable extension. Two initial boots could not decode the reference MIB. For these comparisons only, both lab builds used the same previously measured +9,600 Hz after the normal 10.24 s warm-up. Both still ran the timing checks. The repository retains automatic reference acquisition. The correction is specific to this board and session.
- Check `event=bearer_ready`, PLMN `00101`, EARFCN 39690, PCI 42 and the phone route from `172.16.0.2` to `172.16.0.1`. Use fresh TCP connections in sequence. Run the two GET sizes for 30 s each. In a separate build replace only the test response body with the 4,096 ASCII characters from Python’s `hashlib.shake_256(b'ChipCell/TDD/4096').hexdigest(2048)`, updating Content-Length and the size assertion. Run for 60 s. Let the last request finish.
- On the phone send `GET / HTTP/1.1`, `Host: 172.16.0.1`, `Connection: close` and an empty line with CRLF line endings. For the long request insert `X-Test: ` plus 440 uppercase X characters before Connection. Time from before opening TCP through SHA-256 verification of the entire HTTP/1.0 response, including headers. Use a 6 s timeout for the page and 10 s for the test body. Median and nearest-rank P95 cover verified responses. Divide verified body bytes by elapsed time from the first attempt to the last completion, including failures and gaps.
- A separate exploratory run with 32 s per request size measured original medians of 514 and 842 ms. Enabling just the extra SF4 opportunities gave 360 and 667 ms. The last long request crossed RF shutdown and failed. The short tests vary between boots.

## Starting from saved calibration

Two further 100 s runs on the same vivo setup used the board’s existing NVS record. Neither startup decoded a fresh MIB. Both printed `CAL_HOLDOVER source=cached` for PCI 186 at 2330 MHz, applied +15,400 Hz and completed 20,000 half-frames. The age of this record is unknown. These results are separate from the fixed +9,600 Hz comparison above.

| Build | Registration after RF start | Verified GETs, short + long | Feedback matched | Margin below 100 µs | Minimum margin |
| --- | ---: | ---: | ---: | ---: | ---: |
| Saved correction | 19.6 s | 54/54 + 37/37 | 4,883 | 50 | 65 µs |
| the optimized rounding build | 8.8 s | 45/46 + 31/31 | 5,288 | 5 | 81 µs |

Each run restored the bearer once. No feedback was late, no scheduled uplink capture was missed and no data block was deferred. One GET timed out in the second run. Registration times include phone search and retries. They cannot isolate SIM latency. The second build inlines RISC-V rounding for soft bits. Two runs cannot establish causality or a worst-case timing guarantee.

A third boot of the optimized rounding build used a clean default build with detailed counters off and the renewable 300 s idle timer on. Both searches returned `no_mib`. The same NVS correction started the cell. The board reported `idle_timer_renewed` and `ue_reply`. Over two 12 s windows the phone verified 21/21 short and 11/11 long requests. Registration took 21.4 s after RF start. This short check did not test idle expiry.

## iPhone 16 and the local page

**Safari on an iPhone 16 displayed the local page and ChipCell logo over LTE.** We used a shielded setup on Band 41 at 2500 MHz, 5 MHz TDD, with APN `babylte`. The URL stayed the same throughout, `http://172.16.0.1/`.

| Run | Observations |
| --- | --- |
| Earlier build `0142677` | The phone accepted the default bearer after about 82 s and showed LTE, then reported that cellular data could not be activated. Playback completed all 60,000 half-frames. No complete uplink IPv4 packet reached the gateway. |
| No DNS advertised, 150 s diagnostic | The phone requested IPv4 DNS. The gateway received 15 ICMP echo replies and no HTTP request. |
| Local DNS advertised, 150 s diagnostic | Playback completed all 30,000 half-frames. The board answered 11 of 11 DNS queries and received a GET at 29.2 s. The phone displayed the page and logo. |
| Default build `b5b46d2`, probes off | The phone registered at 7.6 s. The board saw uplink IPv4 at 7.8 s, a TCP connection at 13.6 s and a GET at 14.0 s. Safari displayed the page and logo in a new private tab. |

The board polls events every 200 ms. Times start at `event=on_air` and include time waiting for user input. Both diagnostic runs used ICMP probes. The results support advertising DNS in the default bearer PCO. Each boot recalibrates the radio, so the tests cannot isolate DNS as the only factor.

The current page embeds an SVG logo in 660 bytes of plain HTML, 769 bytes including HTTP headers. A host lwIP loopback test verified the exact response for all 54 two-part splits of a 55-byte request. The vivo tests below used the original 166-byte page.

## Investigating the resets and uplink stalls

The tests below used an ESP32-S31 N16R16 at 320 MHz and one vivo S17t with a test USIM. The setup was shielded. Wi-Fi and Ethernet were off. The cell was B41 at 2500 MHz, 5 MHz TDD, PCI 42. All times start at `event=on_air` unless stated otherwise.

### Earlier default image · 60 seconds (`45eb646`)

We built the then-default firmware from a clean source archive with ESP-IDF, then wrote and verified the application partition on the provisioned board. We kept the existing bootloader, partition table and subscriber data. The board measured PCI 186 at 2330 MHz, applied +10,800 Hz and reported the bearer ready 3.2 s after broadcast started. The phone first reported connected at 4.093 s.

We checked **14/14** replies byte for byte. Eight ordinary GETs took 334–647 ms (median 381 ms). Four split GETs with a one-second pause and a 600-character field value, one HEAD and one 404 also passed. Playback completed 12,000/12,000 half-frames, with one bearer restoration, no PRACH skips, no HTTP header timeouts and no gateway drops. The board reported `tx_complete rf=off`.

### Ten-minute result after the HTTP fix

Firmware `45eb646` used the default configuration with only `CONFIG_CHIPCELL_LAB_SECONDS=600` changed. It measured a fresh 2330 MHz reference (PCI 186) and applied +10,600 Hz at 2500 MHz.

| Check | Observed |
| --- | --- |
| Handset | **59/60** complete HTTP responses. For successes, 313–578 ms including TCP setup and ADB, median 357 ms, P95 475 ms. |
| Exception | At 447 s the phone's TCP client reported `nc: Timeout` after 4.133 s. The next check at 457 s succeeded. The server saw 59 complete GET headers. No empty successful client exits. |
| Continuity | 596 consecutive LTE data samples from 4.466 to 599.414 s, with at most 1.127 s between samples. Three bearer restorations. Short disruptions can fall between samples. |
| Firmware | 120,000/120,000 half-frames, zero PRACH skips, zero gateway drops, no unexpected reset, `tx_complete rf=off`. |

**The 60/60 target remains open.** The same phone returned 53/60 in the preceding run. The reference and propagation conditions can vary between runs, so the difference cannot be attributed entirely to one change.

### What changed

- **Reset during TCP setup.** A diagnostic build of the earlier code reset during the first GET. The recorded PC was in the ROM reset routine. The ROM path used when opening TCP connections reads a stack guard in bank B, which becomes inaccessible when the radio owns it. This is a plausible trigger. We could not recover the original fault stack. The [new TCP path](../main/lwip_isn.c) uses lwIP’s software implementation. With RF off, 100,000 calls to the sequence number hook completed alongside 9,684 bank switches. This test exercised the hook only.
- **Missed random access.** [CPU1](../main/prach_radio.h) now lets CPU0 finish using the capture buffer until the 150 µs setup cutoff. `PRACH_TIMING` separates ownership conflicts from late setup.
- **Uplink offset.** In one diagnostic run, the last one-second mean before a gap was −824 Hz. We could not tell whether the phone kept transmitting. The [new phase check](../main/msg3.c) handles a known ambiguity around ±1 kHz. It does not alter the transmit reference.
- **GET received, empty response.** When the request ends with TCP FIN, the receive window in the pinned lwIP is still one byte short during the data callback. After consuming all bytes, closing the connection could cause a reset and discard the queued page. The [HTTP handler](../main/page.c) now performs a graceful close in this case. A host loopback test using the SDK’s lwIP reproduced the reset for GET, split GET, HEAD and a missing file. After the fix, all four responses matched expectations. All 54 possible two-part splits of a 55-byte GET, with FIN on the second part, returned the exact 275-byte response. This test isolates a TCP failure mode. We did not capture the flags of individual failed requests on the phone.

### How to repeat the ten-minute test

1. In the [build settings](settings.md) disable `CONFIG_CHIPCELL_EXTEND_ON_UE` and set `CONFIG_CHIPCELL_LAB_SECONDS=600`. Keep the default HTTP server, leave holdover off and follow the [setup instructions](getting-started.md).
2. Use the first serial `event=on_air` as time zero. Disable airplane mode then. Keep Wi-Fi off. Once per second, record LTE, PLMN, PCI, channel, registration and data connection state. Sampling can miss short interruptions.
3. At 7 s and every 10 s through 597 s, check that `172.16.0.1` routes from `172.16.0.2`. Count a missing route as a missed check. Otherwise open a new TCP connection for one GET. Compare the entire response against the selected build (166-byte body in this run, 660 today). Count zero bytes, timeouts and mismatches separately. Latency includes ADB and TCP setup.
4. Require 60 correct replies, no observed loss of service after attachment, 120,000/120,000 half-frames and `tx_complete rf=off`. Record bearer restorations separately. A positive `HTTP get` counter only confirms receipt of headers.

### Engineering runs before the HTTP fix

- **Calibration.** Six starts failed to decode a MIB despite the connected reference. All stopped with RF off. A separate 60 s experiment using a recent +8,800 Hz measurement returned 7/8 ordinary GETs and 4/4 split GETs. One request timed out. The default build requires fresh calibration.
- **TCP and PRACH changes, before phase correction.** A diagnostic build based on `61711cb` used a fresh 2330 MHz PCI 186 reference (+8,400 Hz at 2500 MHz). A lab fallback was present but unused. Of 60 checks, three had no route before registration. All **57/57** transmitted GETs matched (median 354 ms, P95 2,032 ms, maximum 3,075 ms). The phone reported connected from 37.425 to 599.424 s. The board played all 120,000 half-frames, skipped no PRACH captures and had no late feedback. It recorded five bearer restorations, one uplink sequence gap and one drop.
- **Phase correction, 60 s diagnostic run on `ca12c85`.** Fresh calibration took 2.373 s and applied +11,000 Hz. All 8 ordinary GETs (median 380.5 ms), 4 split GETs, HEAD and 404 matched. All 2,449 first data transmissions passed CRC. Both blocks reported beyond ±1 kHz passed CRC. All 12,000 half-frames played with zero missed PRACH captures or late feedback.
- **Same PHY, 600 s without detailed logging.** The `ca12c85` firmware used a fresh +10,800 Hz correction. The phone reported LTE data from 5.418 to 599.443 s. Of 60 scheduled checks, 53 returned the exact page (median 387 ms, P95 1,384 ms, maximum 3,287 ms). Five returned no bytes with exit status 0. Two exited with status 1 after about 4.1 s. The server counted 58 GETs. Playback completed all 120,000 half-frames, with two bearer restorations and no PRACH skips.

### Offline uplink comparison

For each offset we injected 64 known 26-byte payloads, each with four separately decoded redundancy versions. We compared the complete payload and CRC. The noisy sweep used nine offsets from −1,500 to +1,500 Hz with ±40 Hz jitter. The receiver recovered **2,302/2,304** blocks, up from **1,211/2,304**. Both remaining errors were in the +1,500 Hz group. None of 256 noise-only windows passed CRC. In the 0 → +824 → +1,030 → 0 Hz step test, correct blocks rose from 130/256 to 256/256. These are synthetic receiver tests. They cannot establish why a particular HTTP request timed out.

## Browser demonstration and repeat runs

We flashed the N16R16 package from `3b66c11` with the [documented command](getting-started.md), retaining the provisioned test subscriber. The bootloader, partition table and application all passed write verification. Tests used one vivo S17t in an RF-shielded setup, 5 MHz TDD on B41 at 2500 MHz, with Wi-Fi and Ethernet off.

[Original ADB screenshot · vivo S17t, 1260 × 2800](figures/vivo-s17t-lte.png). The stock browser shows the page title after loading. The phone routed `172.16.0.1` over `ccmni0` from `172.16.0.2`. The board measured a fresh 2330 MHz reference, applied +10,000 Hz and reported the following milestones. Times are relative to the first `on_air` message and include the serial reporting interval.

| Elapsed | Observed on the board |
| --- | --- |
| 1.6 s | Connection request |
| 3.2 s | Authentication succeeded |
| 4.0 s | Registration and bearer ready |
| 5.4 s | First HTTP GET received |
| 60.0 s | 12,000/12,000 half-frames played, one GET, zero HTTP timeouts, one bearer restoration and RF off |

**Results varied across starts.** In the preceding browser run the phone registered, but the page failed to load. The board reported five HTTP timeouts and no completed GET request headers. A separate command-line repeat returned the expected body for 2/8 ordinary GETs and 0/4 split GETs. The last split requests ran into the end of the broadcast window. In a power-on run the phone received one complete page, then lost service about ten seconds after the first connected sample. JTAG later reported reset cause 26. The successful screenshot demonstrates one page load.

After restoring the 60-second image, 5/8 ordinary GETs returned the exact response (557 ms median among successes). The first two split GETs succeeded. The next check spanned shutdown and the last started after RF was off, so neither is counted. The board played all 12,000 half-frames but skipped one PRACH receive window and reported `state=tx_failed rf=off`. [The receive check](../main/prach_radio.h) skips when the worker is busy or less than 150 µs remain. That build counted both causes together.

## Earlier ten-minute checks · failed

### Repeat with the release configuration

We rebuilt `3b66c11` with only `CONFIG_CHIPCELL_LAB_SECONDS` changed from 60 to 600. The board applied +9,200 Hz from a fresh reference. From the first `on_air` report, 46 consecutive phone samples from 5.431 to 50.412 s showed a connected LTE bearer, spanning **44.981 s**. The phone reported no service at 51.400 s.

All five requests started before service loss (7, 17, 27, 37 and 47 s) timed out. The board never reported `event=http_get`. Three further checks after service loss also timed out. JTAG repeatedly reported reset cause 26. We stopped the test early without a final playback report. The faulting instruction is unknown.

### Earlier run

Firmware `27a01b4`, ESP32-S31 N16R16, 320 MHz, B41 at 2500 MHz, 5 MHz, vivo S17t with a physical test USIM. The phone was locked, LTE only, in the shielded setup. Wi-Fi and Ethernet were off. UL diagnostics and holdover were enabled. A fresh measurement at 2330 MHz gave a +11,800 Hz correction. **The phone was monitored for 600 seconds. The board did not confirm playback completion.**

| Time from serial `RF_CHANNEL` | Observation |
| --- | --- |
| 6.461–241.419 s | 236 consecutive samples met all connection criteria, spanning about **235 seconds**. |
| 7–227 s | The first 23 checks received the complete HTTP response with its 166-byte body. Successful requests took **392 ms** median, **1,433 ms** P95 and **2,872 ms** maximum. |
| 237 s | First failed request, no response after about 4.1 s. The phone still reported a data connection. |
| 242.449–599.450 s | The phone reported no service. There was no airplane-mode intervention and no spontaneous recovery during observation. |
| After observation | No final `PLAY rf=1` or `tx_complete` arrived. Two JTAG connections reported reset cause 26 (`CPU lockup reset`). The faulting PC and stack were unavailable. The trigger remains unknown. |

We sampled Android roughly once a second, requiring LTE, PLMN `00101`, PCI 42, EARFCN 39690, in-service data registration and a connected data bearer. Short gaps between samples can go undetected. Starting at second 7, every 10 seconds we checked the LTE source address, opened a fresh TCP connection if available and compared the whole response byte for byte. Of 60 scheduled checks, **23 succeeded, 12 received no data and 25 skipped sending because the LTE route was gone**. Latency includes ADB overhead. P95 is the 22nd of 23 sorted successful times.

The final board timing counters are missing. Reset status cannot date the lockup. The planned higher request rate and airplane-mode reattachment runs could not start because serial communication with the board failed. The 60-second results below are from a separate earlier run.

## Local HTTP over the air

With Ethernet and IP forwarding disabled, a vivo S17t on PLMN 00101 fetched the page at `http://172.16.0.1/` over B41 in a shielded test. All eight GETs returned the same 166-byte HTML body. Host elapsed time for each fresh connection, including ADB overhead, ranged from 336 to 422 ms (median 357 ms). Four more requests split across writes one second apart with a 600-byte test field also returned identical responses. HEAD returned headers only and a missing icon returned 404. These are phone-side HTTP checks using Android nc, not browser render timings.

During the same 60-second run, the board logged one protected registration, 12 GETs, one HEAD and no bearer restoration. It played all 12,000 half-frames. The downlink TCP queue accepted 52 packets and rejected none. The gateway declined 187 non-local packets. This was one short run on one handset.

The same run logged 2,286 CRC passes in 2,368 first attempts on the registered uplink data channel (96.5%). At 320 MHz, the maximum delay from the scheduled trigger to the cycle count immediately after [writing PLAY](../main/radio.c) was 135 cycles (0.422 µs). This measures local software timing. RF output timing would require an external measurement. The longest half-frame preparation took 651,199 of 878,080 budgeted cycles (2.035 of 2.744 ms).

### Reproduce a single request with Android

Follow the [phone demo](getting-started.md). With Wi-Fi off and USB debugging authorized, run the first command and check for `src 172.16.0.2`. Run the second during the broadcast. This uses Android’s `nc` utility. Options can vary across builds.

```sh
adb shell 'ip -4 route get 172.16.0.1'
adb shell 'printf "GET / HTTP/1.1\r\nHost: 172.16.0.1\r\nConnection: close\r\n\r\n" | timeout 8 nc -n -w 4 -W 5 172.16.0.1 80'
```

The phone returned the following response.

```http
HTTP/1.0 200 OK
Content-Type: text/html
Cache-Control: no-store
Content-Length: 166
Connection: close

<!doctype html><meta name=viewport content="width=device-width"><title>ChipCell</title><h1>Welcome to ChipCell.</h1><p>This page came over LTE from one ESP32-S31.</p>
```

## Experimental Ethernet forwarding

A shielded vivo S17t used B41, 5 MHz, a 320 MHz CPU, uplink MCS 4 and downlink MCS 9. Two boots of the same firmware broadcast for 60 seconds each. Each run used four separate HTTP/1.0 connections from the phone over LTE to a directly wired PC. The server set a TCP MSS of 480 and sent a fixed 4,096-byte pseudorandom body. Timing on the phone included connection setup and SHA-256 verification with an 18-second request timeout. Other phone traffic remained enabled.

| Run | Download times in seconds | First transmission UL CRC passes | Bearer restorations |
|---|---|---:|---:|
| 1 | 16.088, 1.936, 1.468, 1.408 | 3062/3171 | 0 |
| 2 | 14.703, timeout, 3.554, 1.465 | 2630/2754 | 1 |

Seven of eight transfers passed the digest check. Median successful time was 1.936 s and the fastest request reached 2,909 B/s. Counting complete bodies over total request time, including the timeout, gives 489 B/s. Each run played all 12,000 half-frames without late feedback or deferred downlink blocks. Run 2 had no coherent CRC-valid uplink blocks in seconds 25 through 29. A Service Request restored the bearer. The interrupted TCP request delivered the first 3,216 bytes. Both runs received an external HTTP 204 through the PC proxy and a LAN HTTP 200. Sustained internet throughput and HTTPS remain unverified.

A third run changed the PC sender to write up to 468 bytes every 130 ms. Three transfers passed in 3.994, 6.638 and 11.079 seconds. One TCP connection timed out. For the completed transfers, timestamps on the two hosts suggest about 1.2, 1.2 and 1.8 seconds from the GET at the PC to verification on the phone. This run also required one bearer restoration. The pacing was confined to the test server.

Both restorations followed five consecutive one-second intervals without a coherent, CRC-valid uplink block. Run 2 recorded 118 captures in seconds 25–29 and run 3 recorded 130 in seconds 27–31. Both gaps included fresh random access preambles. Run 3 also yielded an RRC reestablishment request. Capture counts include probes, so empty windows cannot be counted as lost UE packets. Restoration starts a new gateway session that can interrupt TCP. These observations do not establish the initial cause of link loss.

A host srsRAN UE independently decoded 256 random 776-bit downlink blocks at each of 0, +7, −20 and +20 kHz. All CRCs and payloads matched.

## Earlier experiments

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

### Access-only measurements

The TX-off firmware with Ethernet enabled ran 12,000 half-frames in 60 seconds at 320 MHz without PSRAM. It exercised 964 synthetic grants and 322 retries without missed captures or late feedback. Minimum free heap was 37,044 bytes. This rehearsal uses forced decisions and measures timing only.

A dedicated TX-off board build injected srsRAN-generated IQ after sample extraction at 320 MHz. During eight seconds it detected 23 scheduling requests and recovered 12 deliberately erased first transmissions. All 177 decoded blocks matched the source, with no forced acknowledgements. There were 22 complete eight-block messages with byte-exact 21-byte NAS payloads, plus one block of a final message at cutoff. The preamble stimulus was synthetic. This does not test the analog link or phone interoperability.

Host tests decoded 512 alternating NDI grants and 512 RLC STATUS blocks at four carrier offsets using a reference srsRAN UE. Six RRC examples spanned 8–39 uplink blocks. In an artificial erasure test, only the two pilot symbols and two data symbols survived in each reception. Both individual receptions failed in 2,195 of 2,200 pairs. Soft combining returned 2,047 byte-exact blocks. This is not a channel error rate estimate. The host tools and test vectors are separate from the firmware.
