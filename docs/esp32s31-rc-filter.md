# Mapping the ESP32-S31 TX RC filter

**English** · [简体中文](esp32s31-rc-filter.zh-CN.md) · [ChipCell home](../README.md)

**Which setting actually changes the transmit bandwidth?** We found a pair of six-bit fields in PHY-I2C block `0x67`, registers **12 and 13**. Their effect depends on **bit 17 of `0x20100874`**. In the narrow mode, raising both codes from 28 to 60 nearly halved the −10 dB cutoff offset. In the wide mode the edge barely moved.

## Four screens from the same sweep

Read **across** each row to see the effect of the RC code. Read **down** either column to see the effect of the mode. The same S31 played the same multitone waveform at fixed gain. Each original SIGLENT SNA5082X screen spans 2444–2524 MHz, centered at 2484 MHz, with 10 dB per vertical division.

| Mode | C = 28 on both registers | C = 60 on both registers |
| --- | --- | --- |
| Narrow · bit 17 clear | [![Narrow, C28](rf/ht20_cap_28.png)](rf/ht20_cap_28.png) | [![Narrow, C60](rf/ht20_cap_60.png)](rf/ht20_cap_60.png) |
| Wide · bit 17 set | [![Wide, C28](rf/ht40_cap_28.png)](rf/ht40_cap_28.png) | [![Wide, C60](rf/ht40_cap_60.png)](rf/ht40_cap_60.png) |

- **Top row.** Both shoulders move toward the carrier. The mean one-sided −10 dB edge moves from **12.34 to 6.93 MHz**. The full −3 dB width goes from **21.54 to 12.27 MHz**.
- **Bottom row.** The −10 dB edge moves from **22.27 to 22.18 MHz**. This difference is smaller than the 100 kHz sweep spacing. Even across codes 4–63 the wide-mode edge stays within 22.16–22.29 MHz.
- **Right column.** The exact same 60/60 setting gives a full −3 dB width of 12.27 MHz in narrow mode and 35.69 MHz in wide mode. A code by itself cannot specify bandwidth.

The narrow dip at the center is inside the multitone fixture’s unexcited region. For cutoff measurements we use the two outer slopes. The values below come from saved numeric traces for these settings.

## Identifying the controls

[ESP-SDR documents the S31 receive controls](https://github.com/ESPARGOS/esp-sdr/blob/main/docs/rx-controls.md) at registers 4/5. We tested the **transmit path from RF SRAM**. A preliminary comparison varied 4/5 alone, 12/13 alone, and both pairs. Only changes involving 12/13 improved the measured TX image windows. The ROM calibration path helps explain why the pairs start with similar values.

| Field | What we found |
| --- | --- |
| PHY-I2C host 1, block `0x67`, registers 12 and 13 | Set bits 5:0 of both registers to the same code C, preserving bits 7:6. Hardware range 0–63. |
| RC calibration | On the investigated revision, ROM parameter 232 stores the raw RC reading. Parameter 233 supplies a shared initial code for 4/5 and 12/13. Its factory calculation caps at 40. Code 60 is an experimental override. |
| [ChipCell TX setup](../radio/rf_profile.c) | `apply_tx_operating_point` selects the narrow mode and uses [`RF_TX_FILTER_CODE`](../radio/rf_power_defaults.h) = 60. The separate RX setting needs its own characterization. |

The mode names refer to the three masked fields below. The values are already shifted into position. Preserve bits outside each mask.

| Mode | `0x20100874 & 0x003f0000` | `0x20109c18 & 0x0c` | `0x20107ce4 & 0x1f` |
| --- | ---: | ---: | ---: |
| Narrow (HT20 fields) | 0 | 0 | 0 |
| Wide (HT40 fields) | `0x120000` | 4 | 5 |
| Bit 17 alone | `0x020000` | 0 | 0 |

**Why single out bit 17?** The original comparison changed three fields together. A separate run changed only bit 17 from the narrow baseline. At C = 0, 28 and 63, the one-sided −10 dB edges were 22.219, 22.270 and 22.225 MHz. That reproduced the wide response. The physical switching point, filter order and presence of a bypass remain unknown.

## Configuration table

[Download the complete 34-setting CSV](rf/matrix_bandwidth.csv). All widths and offsets are in MHz. The −3 dB columns give **full width**, the sum of the lower and upper offsets. The −10 and −20 dB columns give the **mean one-sided offset**. A dash marks a missing crossing. Ripple and asymmetry at low codes can shift the first −3 dB crossing considerably.

| C | Full −3 narrow | Full −3 wide | −10 narrow | −10 wide | −20 narrow | −20 wide |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 0 | 39.05 | 34.59 | — | 22.16 | — | 25.88 |
| 4 | 31.10 | 34.00 | 29.04 | 22.28 | 34.19 | 26.05 |
| 8 | 37.99 | 34.92 | 24.29 | 22.28 | 28.42 | 26.01 |
| 12 | 34.06 | 34.28 | 20.60 | 22.25 | 24.22 | 25.96 |
| 16 | 29.26 | 35.22 | 17.43 | 22.25 | 20.72 | 26.02 |
| 20 | 25.70 | 33.67 | 15.38 | 22.17 | 18.12 | 26.00 |
| 24 | 23.42 | 34.36 | 13.70 | 22.24 | 16.03 | 25.90 |
| 28 | 21.54 | 34.57 | 12.34 | 22.27 | 14.45 | 26.17 |
| 32 | 19.79 | 34.79 | 11.47 | 22.25 | 13.33 | 26.05 |
| 36 | 18.30 | 35.65 | 10.59 | 22.29 | 12.20 | 26.15 |
| 40 | 16.86 | 34.07 | 9.64 | 22.17 | 11.32 | 25.85 |
| 44 | 15.59 | 34.80 | 8.93 | 22.25 | 10.55 | 25.77 |
| 48 | 14.70 | 34.11 | 8.32 | 22.28 | 9.68 | 25.97 |
| 52 | 13.58 | 33.84 | 7.80 | 22.16 | 9.14 | 25.98 |
| 56 | 12.83 | 34.10 | 7.33 | 22.25 | 8.50 | 25.88 |
| 60 | 12.27 | 35.69 | 6.93 | 22.18 | 8.09 | 25.84 |
| 63 | 11.78 | 34.65 | 6.63 | 22.20 | 7.71 | 25.89 |

![One-sided cutoff versus paired code for both modes at three thresholds](rf/matrix_bandwidth.png)

The graph uses **one-sided offsets in all three panels**. Double its −3 dB values to compare with the first two bandwidth columns. For intermediate codes from 20 to 63, the narrow-mode fit for this sweep is **full −3 dB width ≈ 941.64 / (C + 16.205) MHz**. Use measured rows where available. This equation does not describe the wide mode.

ChipCell uses 60/60. Moving to 63/63 brought the narrow −10 dB edge in by only 0.30 MHz. A separate 5 MHz OFDM comparison found no clear further improvement in the image windows, so we kept the extra bandwidth margin. The waveform sets the channel allocation. These measurements characterize the effective TX chain under the test conditions. They do not establish an isolated analog transfer function or the spectrum of the live 2500 MHz LTE cell.

## How to check the result

1. The original isolated conducted setup used an 8192-sample loop at an effective 80 Msps, analog index 0 and digital code −29. RBW and VBW were both 100 kHz, with 801 points and eight power averages. Power was measured at the analyzer input with no cable correction.
2. Each code was tested in both modes, alternating which mode ran first. The narrow 28/28 baseline was repeated every three pairs. All 34 settings matched readback at start and after stopping. Stop playback before PHY-I2C access and restore the original fields after the sweep. An earlier ROM-I2C read during playback coincided with a session reset.
3. Average two traces in linear power, convert back to dB, and use the median at absolute offsets of 1–2 MHz as reference. On each side smooth with a five-point moving average, find the first crossing beyond 3 MHz and interpolate between the two surrounding points.

Source archive · `ESP32_FPGA_SDR_LTE` at `176d1df21a462689e2ad2092f01f0667120b6889`, October 2026. Screens, graph and CSV are unchanged files from `experiments/s31_tx80_response/evidence/HARDWARE_BW_CAP_002`. The register isolation and calibration records are in `ANALOG_REPORT_001` and `CHANNEL_FILTER_001` under `experiments/s31_native_power_density/evidence`. The OFDM check is `OFDM_INTERP16_006`. The separate diagnostic firmware is outside this release.
