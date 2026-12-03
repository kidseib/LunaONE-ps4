# Alpha 10 console checklist - Amazon country and sign-in

Install `LunaONE-PS4-alpha.10.pkg`, run LunaONE on firmware 14.020.001, and keep
the USB stick inserted: the journal is mirrored to it as `ps4-runtime.log`.
`build-commit.txt` in the release names the exact source commit and
`LunaONE-PS4-alpha.10.pkg.sha256` is the checksum to compare.

## 1. The default is the United States

Do this on a fresh install, before an account is saved: the Alpha 9 default was
France, and a stored account keeps its own country by design. If an account is
already stored, press **Cross**, then **Triangle** on the saved-account screen;
its picker opens on that account's country (section 3 changes it).

On the first screen press **Triangle: choose Amazon country**. The picker must
open on `United States (amazon.com)`, not France.

Check that the choice is stored: move once to Canada, press **Cross**, then
**Circle** at the activation screen. The picker must reopen on Canada and the
journal must carry `market_selected market=ca saved=1`. Choose United States
and press **Cross**; at the activation screen press **Circle** again. The
picker must reopen on `United States (amazon.com)` with
`market_selected market=com saved=1`. Press **Circle** to leave the picker.
Do not start section 2 until the picker shows the United States.

Now run the self-check: press **Square** on the first screen, let it finish, and
press **Circle** to return. It needs no account; its lines are in the journal
and in the table below.

| Line | Expected |
| --- | --- |
| `boot_env` | `build=alpha.10 firmware=14.020.001` |
| self-check `auth default market` | `market=com store=amazon.com` |
| self-check `auth markets` | `14 countries complete` |
| self-check `auth us endpoints` | `api.amazon.com www.amazon.com luna.amazon.com` |
| self-check `native amazon codepair` | `status=200 tls=0` |

## 2. Sign in with the US store

From the first screen press **Cross**. The picker opens on the stored
preference, which section 1 left on United States; if it shows any other
country, move to `United States (amazon.com)` before pressing **Cross**. If
Cross opens a saved account instead of the picker, this console already signed
in: use section 3 to change its country, or press **Circle** and read section 2
as the account's own country. The activation screen must show
`https://www.amazon.com/code`, a five-character code and `expires in 10 min`.
Open that address, approve the code, and watch the screen change on each poll.

| Line | Expected |
| --- | --- |
| `market_selected` | `market=com` |
| `codepair_ready` | `market=com api=api.amazon.com verify=https://www.amazon.com/code` |
| `device_code_received` | `market=com expires_min=10` |
| `device_code_poll` | `attempt=1 outcome=pending status=401`, then `outcome=success status=200` |
| `registered` | `market=com cookies=N` |
| `device_signin_saved` | `market=com` |
| `account_signin_start` | `market=com` |
| `account_signin_ok`, `catalog_received` | `games=N` with N > 0 |

If the code expires instead, the screen must say so and the journal must carry
`device_code_expired market=com attempts=N`. **Circle** during the wait must log
`device_code_cancelled market=com`, show the reason, and return to the country
picker (Circle there leaves to the first screen); the app must not stop.

## 3. Change country without reinstalling

Exit to the first screen, start the app again and press **Cross** to open the
saved account (the first screen has no country choice once an account is
stored), then press **Triangle**. The picker must open on the account's own
country (United States after section 2). Press **Circle**: the saved account
must still be offered, because backing out of the picker changes nothing.

Press **Triangle** again, choose another country, press **Cross**, then
**Circle** at the activation screen. The saved account must still load and the
journal must carry `device_signin_failed` with the cancellation. A replacement
country only overwrites the account after its sign-in is approved and saved,
so a failed or cancelled change never destroys the working one.

## 4. Streaming and decoder (unchanged from Alpha 9)

Play one game and let it run for 30 seconds:

| Line | Expected |
| --- | --- |
| `quality_profile` | `profile=0` (Low) |
| `video_codec` | `payload=96 ... fallback_offered=no` |
| `playback_start` | `height=720 fps=30` |
| `decoder_selected`, `decoder_ready` | `backend=sceVideodec2` |
| `decoder_hardware` | `dpb=4 frame_slots=6` |
| `first_video_presented` | width/height/backend |
| `audio_ready` | `enabled=1` |
| `playback_progress` | every 5 s with `video_dropped=` and `backend=` |
| `controller_connected` | present when the pad is on |

A `decoder_switch from=sceVideodec2 to=software reason=...` means the stream
continued on the software decoder; send the reason either way.

## Failure lines to send

- `application_error <reason>` - the app stopped; the reason is on screen.
- `playback_failed <reason>` - the stream driver threw.
- `session_error` followed by `stream_reconnect attempt=N delay_ms=...`.
- `saved_signin_rejected` - the stored device was refused and sign-in restarted.
- `device_signin_failed <reason>` - sign-in was cancelled, expired or refused;
  the reason is on screen and the previous account was kept.

Collect the log with **Square** on any message screen, or from the USB stick
(`ps4-runtime.log`), and send it with a photo of the activation and error
screens. Authentication and gameplay are unverified until this run.
