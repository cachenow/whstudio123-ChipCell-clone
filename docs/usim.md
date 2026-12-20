# Set up a physical test USIM

**English** · [简体中文](usim.zh-CN.md) · [ChipCell home](../README.md)

**Tested path** · A physical test USIM in a vivo S17t registered and fetched the local page. The following labels come from the Windows utility supplied with our reader. Other card models and writers have **not been verified**. ChipCell runs on the S31. It does not write a card.

## Do I need a writer?

| What you have | Next step |
| --- | --- |
| A lab USIM already set up for `00101`, with the matching IMSI, K, OPc and sequence state | Leave the card alone. Go to [provision the S31](subscriber.md). |
| A programmable lab USIM and its issuer’s admin credentials | Follow the steps below with its supported writer and a compatible USB reader. |
| A regular carrier SIM, only a phone number, or only a PIN/PUK | These do not supply a matching lab profile. You can still [run the board without a SIM](getting-started.md). |
| An eSIM or a NoModem board | Read [compatibility and unverified tests](interop.md) first. |

## Which number goes where?

Use **one matched test profile** for the card and the S31. Keep the original field lengths and leading zeros. Here is a made-up identity for learning the format.

| Field in the writer | Example or value | Where it matters |
| --- | --- | --- |
| MCC / MNC | `001` / `01` | Test country and network codes. MNC has **two** digits. |
| PLMN / HPLMN | `00101` | Five digits. If AD offers an MNC length, choose 2. If it asks for MCC+MNC length, choose 5. |
| IMSI | `001010000000001` | 15 digits, `00101` plus a ten-digit test subscriber suffix. Use the issuer’s actual assigned test identity on both ends. |
| K / Ki | 32 hex digits | The same 16 bytes on the card and S31. |
| OPc | 32 hex digits | Use **OPc** mode and the matching personalized value. Never paste OP into this field. |
| Algorithm / AMF | Milenage / `8000` | Use the matching lab profile. Some writers leave AMF to the network. |
| ICCID | Keep the assigned card identifier | ChipCell does not compare it. |
| MSISDN / phone number | Leave unchanged or empty if optional | No phone number is needed for this data demo. No calls or SMS. |
| FPLMN | Keep `00101` out of this list | The phone treats entries here as forbidden networks. |
| SQN | Obtain the next unused value for this test profile | Used on the S31. Keep it in sync with the USIM. Do not reset it on each boot. |

## Write once, then check

1. With the S31 still in receive-only mode, insert the dedicated test USIM into the reader as shown by its manufacturer. Keep only the intended reader and card connected. Open the matching writer and select **Read Card**. Verify the card identifier before editing.
2. Check the **LTE / WCDMA** or **USIM** page. If admin authentication is required, use only the ADM supplied for this card. Stop on an error. Guessing can exhaust the retry counter. Keep any backups outside the repository.
3. Fill in the table above. Set the home network and any required preferred LTE network entry to `00101`. Preserve unrelated roaming lists and other applications. If the utility requires a phone number or ICCID, use the values assigned by the issuer. Do not invent identifiers.
4. Check the selected card, two-digit MNC and OPc mode again. Select **Write Card** once. Wait for completion before removing it. Reinsert the card, select **Read Card**, and verify the readable fields. Secret fields can be write-only. A successful write alone does not prove authentication.
5. [Provision the S31](subscriber.md) with the same profile. Insert the USIM into the phone and select it for cellular data. If an APN is required use `babylte`, IPv4. Leave username and password empty. Continue with the [shielded phone demo](getting-started.md).

## Check the result

| Observation | Meaning and next check |
| --- | --- |
| The phone lists `00101` | It can see the cell. Check that the test SIM is selected and the network is not forbidden. |
| `EPS vectors=0` | The board could not prepare the profile. Check NVS before touching the card. |
| `EPS vectors=8` but no completed attach | Check the last PRACH, MSG3 and EPS reports. For an authentication error, check IMSI, K, OPc and sequence state with the issuer. Do not repeatedly rewrite the card. |
| `registered=1` | A protected attach completed. With Wi-Fi off, visit `http://172.16.0.1/` on the phone. |

Never post a card screenshot, ADM, PIN, PUK, K, OPc or provisioning export.
