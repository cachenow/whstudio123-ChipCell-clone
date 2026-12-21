# What can I change?

**English** · [简体中文](settings.zh-CN.md) · [ChipCell home](../README.md)

For a first run, keep **2500 MHz** and change only the page heading. Start with the [build guide](getting-started.md). The S31 has no runtime configuration server. The local page is read-only.

## Where to edit

| I want to change… | Where | What else matters |
| --- | --- | --- |
| Run time, TX, rehearsal, holdover or Ethernet | `idf.py --preview menuconfig` → **ChipCell** · [options](../main/Kconfig.projbuild) | Save and rebuild. [Defaults](../sdkconfig.defaults) initialize a new configuration. Check the local `sdkconfig` when reusing a build. |
| Saved calibration | `CONFIG_CHIPCELL_HOLDOVER` | Enabled for new shielded builds. Check older sdkconfig files. [How fallback works](architecture.md) |
| Uplink IQ pipeline | `CONFIG_CHIPCELL_IQ_PIPE` | On for local HTTP. Uses BitScrambler and an AXI GDMA pair, borrowing idle decoder memory. Turn off for CPU-only extraction. Disabled with Ethernet. [Timing and tradeoffs](performance.md) |
| Serial details | `CONFIG_CHIPCELL_VERBOSE` | Off by default. Enable for individual MIBs, RF register settings and full timing counters. Keep `CONFIG_CHIPCELL_UL_TRACE` off unless debugging the uplink. |
| Page text | [main/page.c](../main/page.c) · `BODY` | Try replacing `Welcome to ChipCell.` with `Welcome to MyLabLTE.` Both have the same byte count. For a different size, update `Content-Length` and the size assertion to the new byte length of the entire HTML body. |
| Subscriber | [Test USIM](usim.md) → [S31 NVS](subscriber.md) | Keep credentials out of source. An app-only update preserves the subscriber counter. |
| Cell center | [radio/rf_channel.h](../radio/rf_channel.h) · `RF_CARRIER_MHZ` | Whole MHz at build time. Read the example below. |
| TX filter | [RC filter measurements](esp32s31-rc-filter.md) | Check the mode before selecting the code for registers 12 and 13. |
| Reference signal | [main/cal_radio.c](../main/cal_radio.c) and [main/startup.h](../main/startup.h) | The receiver searches 2330.0 and 2624.6 MHz. Startup checks the saved reference too. These are calibration inputs. |
| Local DNS | [Name and A record](../main/local_dns.h) · [gateway](../main/gateway.c) | The bearer advertises the board address. Keep the DNS answer, UE source check and bearer settings in sync when changing IPs. |
| APN or IP | [main/eps.c](../main/eps.c) · `send_nas`, [gateway](../main/gateway.c), [bearer](../main/bearer.c), [IP filter](../main/ip_filter.h) | The APN `babylte` and UE address `172.16.0.2` are encoded in the default bearer message. Changing lengths affects its binary encoding. Keep addressing and filtering consistent. |
| Band, PLMN, PCI, channel width or TDD pattern | [Waveform tables](../main/waveform/) and [firmware architecture](architecture.md) | The shipped tables and access timing implement one cell. A new profile requires regenerating and verifying the affected waveforms, signaling and timing. The offline generators are separate. |

The default **5 minutes (300 seconds)** is an idle timeout. With `CONFIG_CHIPCELL_EXTEND_ON_UE=y`, a registered UE can keep the transmitter on indefinitely. The timer resets on registration, service restoration or a scheduled uplink reply with valid CRC and MAC framing. Even a reply without user data counts. Random access preambles and downlink transmissions alone do not count. Disable this option for a fixed test duration (`timer=fixed`).

If you kept an older `sdkconfig`, select 300 seconds in the menu and rebuild. Set `CONFIG_CHIPCELL_LAB_SECONDS` to 60–3,600 in the ChipCell menu. Longer sessions have a [known stability issue](results.md). Keep `CONFIG_ETH_DMA_USE_PSRAM` off. Ethernet DMA in PSRAM caused a misaligned access in `Cache_WriteBack_Addr` during an RF run.

## Example · move the center by 1 MHz within B41

**2500 MHz is the only demonstrated center.** The following 2501 MHz example is a build check. RF performance, discovery and registration at this setting are unverified. Use only an authorized, isolated test setup with room for the entire channel. Keep the board unplugged during preparation and disable holdover.

1. In [radio/rf_channel.h](../radio/rf_channel.h) change just this line.

   ```diff
   -#define RF_CARRIER_MHZ 2500u
   +#define RF_CARRIER_MHZ 2501u
   ```

2. Leave `RF_CHANNEL 14u` alone. It selects a vendor calibration tone. [The PLL setup](../radio/rf_profile.c) uses the center above for both directions. The calibration code scales the measured error to that center and rounds to 200 Hz steps. A stored correction from another center fails the [holdover check](../main/holdover.h).
3. Run `idf.py --preview build`. A successful build or a PLL status cannot verify the radiated frequency.
4. For authorized RF validation, follow the [shielded demo](getting-started.md) and update only the application with the same partition layout. Check `phase=broadcast` for `MHz=2501`, independently measure the carrier, then check phone discovery, registration and page delivery separately. Restore `2500u` and rebuild to return to the tested profile.

**Trying NoModem?** First change the scanner’s search range. Keep ChipCell at 2500 MHz. Moving the center leaves TDD and 25 RB unchanged. See the [receive-only experiment and limitations](interop.md).
