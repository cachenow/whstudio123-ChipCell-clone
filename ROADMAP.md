# ChipCell roadmap

**English** · [简体中文](ROADMAP.zh-CN.md) · [ChipCell home](README.md)

The next milestone is a second person reproducing the phone demo from a clean checkout. The latest ten-minute run delivered 59 of 60 pages. The following tests have no release dates.

## Demonstrated

- [x] Run an LTE TDD cell on one ESP32-S31 at 2500 MHz, 5 MHz, 25 RB.
- [x] Register a vivo S17t with a physical lab USIM and assign an IPv4 address.
- [x] Serve a local page to that phone over LTE. In one 60-second test, 12 GET requests returned the expected body.
- [x] [Display the page in the vivo browser](docs/figures/vivo-s17t-lte.png) with Wi-Fi off. Verify the LTE route and the board's HTTP counter in the same run.
- [x] Display the local page and logo in Safari on an iPhone 16 over LTE and confirm the GET on the board.
- [x] Forward phone traffic over Ethernet in an experimental build. Seven of eight 4 KiB transfers completed. One timed out.

See [measurements and limitations](docs/results.md) for the conditions of each run.

## Next · make the demo reproducible

- [ ] **First run.** From a clean checkout on a second board, verify automatic reference search, calibration and broadcast, protected registration and the exact page body. Record the board variant, SDK revision and build options.
- [ ] **Repeatability.** Try ten cold starts. Report calibration successes, registrations, successful first GETs and elapsed time for each stage. Include failed runs.
- [ ] **Continuity.** Trace the [remaining connection timeout](docs/results.md) across TCP setup and bearer recovery. Require 60/60 correct pages in ten minutes, continuous service after registration and a complete playback report. Capture the faulting instruction if reset 26 recurs.

## Experiments · unverified

| Experiment | First useful result | What still needs proof |
| --- | --- | --- |
| Another phone or [lab eSIM](docs/interop.md) | Record the profile type, model and OS version | Protected registration and a correct page on that device |
| [NoModem](docs/interop.md) | Compare receive-only scans with ChipCell off and on | Decode TDD system information before attempting 5 MHz access and data |
| [Another B41 center](docs/settings.md) | Measure the RF output and verify that the receiver finds PCI 42 | Repeat registration and local HTTP at that center |
| Ethernet reliability | Reproduce the interrupted transfer with matched RF and TCP counters | Verify recovery under repeated transfers and publish timeouts as well as throughput |

## Longer term

Document how to reproduce the fixed waveform tables and verify a second cell profile. The current design targets one test subscriber. Multi-user scheduling, voice, SMS and public-network operation are outside the current scope.

[How to report an experiment](CONTRIBUTING.md)
