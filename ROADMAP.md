# ChipCell roadmap

**English** · [简体中文](ROADMAP.zh-CN.md) · [ChipCell home](README.md)

The next milestone is a second person reproducing the phone demo from a clean checkout. A short phone test succeeded. The ten-minute check lost service. These are proposed tests, with no release dates.

## Demonstrated

- [x] Run an LTE TDD cell on one ESP32-S31 at 2500 MHz, 5 MHz, 25 RB.
- [x] Register a vivo S17t with a physical lab USIM and assign an IPv4 address.
- [x] Serve a local page to that phone over LTE. In one 60-second test, 12 GET requests returned the expected body.
- [x] Forward phone traffic over Ethernet in an experimental build. Seven of eight 4 KiB transfers completed. One timed out.

See [measurements and limitations](docs/results.md) for the conditions of each run.

## Next · make the demo reproducible

- [ ] **First run.** From a clean checkout on a second board, verify automatic reference search, calibration and broadcast, protected registration and the exact page body. Record the board variant, SDK revision and build options.
- [ ] **Browser.** Capture an actual browser load over mobile data with Wi-Fi off. Check the route and board GET counter. Publish only the page and address, with no subscriber or handset identifiers.
- [ ] **Repeatability.** Try ten cold starts. Report calibration successes, registrations, successful first GETs and elapsed time for each stage. Include failed runs.
- [ ] **Continuity.** Investigate the [first missed GET at 237 s and the subsequent lockup reset report](docs/results.md). Repeat the 10-minute run with a local request every 10 seconds. Verify all 60 responses, phone service and final playback counters.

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
