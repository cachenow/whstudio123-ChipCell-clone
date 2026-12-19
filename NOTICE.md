# ChipCell sources

ChipCell is a standalone extraction of the ESP32-S31 firmware from the author's babyLTE experiments, revision `12fdb501db5fb23a827743861d267c279c21087c`. The original repository and its Git history are unnecessary for building the firmware. This edition removes benchmark workloads and host control, isolates the 128-point receive FFT and adds a wired IPv4 interface.

- ChipCell sources use [GPL version 3 or later](LICENSE), following the firmware's original SPDX headers.
- [ESPARGOS/esp-sdr](https://github.com/ESPARGOS/esp-sdr/tree/e74f2a470972ec163c247f1fe88d32e08579242a) contributed the PLL recovery algorithm and receive setup used in `radio/rx_pll_cal.h`, `radio/rf_profile.c` and `main/cal_radio.c`. The upstream project uses GPL version 3 or later.
- The fixed waveform in `main/waveform/dl.h` is numeric signal data generated offline with [srsRAN 4G](https://github.com/srsran/srsRAN_4G/tree/6bcbd9e5bf8686aa7085202cd847c5ddd64a9c16) and the author's resampling and packing tools. It contains 1,024 PBCH frame variants, FIR coefficients, 128-sample IQ pages and an 80 ms page schedule. The matching bank digests check memory before playback. The host programs and srsRAN libraries are outside this distribution.
- The board-specific Ethernet setup follows the author's YT8531 measurements. PHY identification follows the [Linux Motorcomm device IDs](https://github.com/torvalds/linux/blob/master/drivers/net/phy/motorcomm.c).
- [ESP-IDF](https://github.com/espressif/esp-idf/tree/624ded6069c4399e190d62b39ea67d2789ea496f) and its vendor PHY libraries are external build dependencies. Their respective notices and terms apply separately. This source repository ships no SDK, vendor libraries or firmware binary.
