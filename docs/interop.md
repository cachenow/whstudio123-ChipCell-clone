# eSIM and NoModem compatibility

**English** · [简体中文](interop.zh-CN.md) · [ChipCell home](../README.md)

**Both paths are unverified with ChipCell.** For the demonstrated setup, use a [physical lab USIM](usim.md). If you already have that card, skip this page.

## What number do I enter for an eSIM?

There are two different steps. Your phone downloads a profile from its provider. The S31 needs the matching lab subscriber data. The built-in web page cannot issue an eSIM or download a carrier profile.

| Where you see the field | What goes there |
| --- | --- |
| Phone number / MSISDN / My number | No number is needed for the ChipCell data demo. Leave optional fields unchanged. If a provider requires a number for account verification, use its assigned number. |
| Phone asks for a QR code or activation code | Use the code supplied for that specific eSIM. If asked for an SM-DP+ address, activation code or confirmation code, enter the corresponding provider values. |
| EID / ICCID | Device eUICC identifier / installed profile identifier. Neither is the S31 subscriber identity. |
| Lab profile editor asks for MCC, MNC and IMSI | Use a provider that supports your test network. For ChipCell the MCC is `001`, MNC is `01`, and a 15-digit test IMSI starts with `00101`. See the [field table](usim.md). |
| S31 subscriber storage | Matching lab IMSI, K, OPc and next SQN. Neither a QR code nor a telephone number supplies these fields. |

**Before ordering a profile**, check that the issuer supports the phone’s eUICC, lets you use this test PLMN, and provides matching Milenage parameters and sequence state for your lab network. An ordinary travel eSIM with only an activation QR code is insufficient. A test certificate may require a matching test eUICC. The [sysmocom eSIM Manager manual](https://esim.sysmocom.de/manual/) describes these distinctions. We have not tested its profiles.

1. Use a separate internet connection for installation. Check the model and region for eSIM support. Follow [Apple’s eSIM instructions](https://support.apple.com/en-us/118669) or [Google’s Pixel instructions](https://support.google.com/pixelphone/answer/16115470?hl=en). Other Android menus vary.
2. Use **Add eSIM** and the provider’s QR code. If entering details manually, use the values above. Never include the QR code, EID, activation code or profile export in an issue.
3. With a compatible lab profile installed, [configure a dedicated S31](subscriber.md). Select the lab line for mobile data, disable automatic data switching, then turn off Wi-Fi. Use IPv4 APN `babylte` if required.
4. Run the [shielded demo](getting-started.md). Count it as validated only when the board shows a protected registration and the phone receives the correct page over LTE. Installing the profile alone tests the download step.

## Can a second ESP32 running NoModem be the phone?

**Not with the reviewed stock configurations.** [NoModem](https://github.com/jonathanmuller/NoModem/tree/c47d28d62d4e1b0a96826e987c8fd857d81acecb) runs the UE side on an ESP32-S3. Its SoftSIM is a software profile used by the UE. A handset eSIM download code and ChipCell’s NVS image cannot be used as NoModem SoftSIM files.

| Check | ChipCell | NoModem at `c47d28d` |
| --- | --- | --- |
| Role | Base station on ESP32-S31 | Scanner or UE on ESP32-S3 |
| Radio | B41, 2500 MHz, TDD config 1, 5 MHz, 25 RB | Documented UE examples use FDD B1 at 10 MHz or experimental B7 at 20 MHz |
| Discovery | PCI 42, PLMN `00101` | The default scan omits 2500 MHz. TDD detection can be reported without MIB or SIB1 decoding. |
| Registration | Single lab subscriber | No matching B41 TDD 5 MHz attach path documented |

### Proposed receive-only check · unverified

Keep the existing shielded setup. Use a **second** board with NoModem’s [cell scanner](https://github.com/jonathanmuller/NoModem/blob/c47d28d62d4e1b0a96826e987c8fd857d81acecb/docs/getting-started.md), not its transmitting sockets app. At its `lte>` prompt try the explicit range below once with ChipCell off and once during the authorized broadcast.

```text
scan 2499 2501
```

Record whether the hardware tunes the range and a TDD candidate with PCI 42 appears near 2500 MHz only while ChipCell is on. No result is also possible. The [command parser](https://github.com/jonathanmuller/NoModem/blob/c47d28d62d4e1b0a96826e987c8fd857d81acecb/apps/cell_scan/main/app_main.c) accepts two MHz limits. The [scanner](https://github.com/jonathanmuller/NoModem/blob/c47d28d62d4e1b0a96826e987c8fd857d81acecb/apps/cell_scan/main/scan.c) skips detail decoding for TDD and can discard weak candidates. A PCI match alone proves neither PLMN decoding nor attachment.

Full interoperation would require TDD system information, 25 RB processing, compatible random access and feedback timing, and a lab SoftSIM matched to the S31. Changing the APN or frequency alone cannot supply those features. See the [upstream roadmap](https://github.com/jonathanmuller/NoModem/blob/c47d28d62d4e1b0a96826e987c8fd857d81acecb/docs/roadmap.md) and [ChipCell roadmap](../ROADMAP.md). See [changing the center frequency](settings.md).
