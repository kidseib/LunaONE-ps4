# PS4 console checklist (alpha 6)

One session, one package, as many subsystems as possible. Nothing below is
verified until a log from your console says so; the checklist is written so the
log identifies every failure without a second run.

## Before you start

- Package: `LunaONE-PS4-alpha.6.pkg` from the `ps4-alpha.6` GitHub release (or
  the artifact attached to the build). Its `.sha256` sits next to it.
- A USB stick formatted **FAT32 or exFAT** (not the PS4 extended-storage
  format), with at least 1 MB free, plugged in **before** the app starts.
- The console on the same network as a phone or PC you can open a browser on.
- GoldHEN (or another enabler) running, as for any homebrew PKG.

## Install

1. Copy the `.pkg` to the stick, open **Settings › Debug Settings › Package
   Installer**, choose it, install.
2. Start **LunaONE** from the home screen.

Expected: the app opens on a 720p frame. If it exits immediately, the log is
still written first — see "After the session".

## A. Storage, journal and USB mirror

| # | Do | Expected | Log evidence |
| - | -- | -------- | ------------ |
| A1 | Start the app with the stick inserted | No error, main screen appears | `usb_log_ready` with `detail=root=/mnt/usbN path=/mnt/usbN/LunaONE/ps4-runtime.log` |
| A2 | Open the stick on a PC | `LunaONE/` with `README.txt`, `ps4-runtime.log` | — |
| A3 | Read `README.txt` | It says the log has no tokens, bodies or cookies | — |

If A1 says `usb_log_unavailable`, the reason is in `detail=` (read-only,
missing, full). The private log is still at `/data/lunaone/ps4-runtime.log` and
Square on any error screen copies it once the stick is writable.

## B. Boot diagnostics

The first lines of `ps4-runtime.log` must contain:

```
category=app event=start version=alpha.6
category=ps4 event=boot_env build=alpha.6 firmware=... ip=... direct_memory=... tls_in=16384 tls_out=4096
category=ps4 event=curl_env version=... ssl=... ssl_feature=1
category=ps4 event=heap_report ...
category=ps4 event=memory_probe 1mb=ok 4mb=ok 16mb=... 64mb=...
category=ps4 event=net_init code=...
category=ps4 event=netctl_init code=...
```

- `tls_in` **must** be 16384. 4096 means the 4 KiB incoming-record mistake is
  back and Amazon will fail with `-0x7200`.
- `memory_probe` failing at 16 MB or 64 MB explains a later `curl 27`.
- `ssl_feature=0` means the curl in the package was built without TLS and
  nothing will connect.

## C. Sign-in

| # | Do | Expected | Log evidence |
| - | -- | -------- | ------------ |
| C1 | Choose a country | Label shows the native name in ASCII plus `(amazon.xx)` | `market_selected market=<store code>`, e.g. `market=com` or `market=co.uk` |
| C2 | Wait for the code screen | Address and code are readable, nothing clipped | `device_code_received` |
| C3 | Open the address, enter the code, approve | App continues by itself | `device_signin_saved` |
| C4 | Press Circle on the code screen | The app stops with a message instead of hanging | `application_error` carrying `Connexion annulée.` |

Circle on the code screen is not a soft cancel in alpha 6: it ends the app
rather than returning to the picker. Relaunch to sign in again, and treat the
message as expected rather than as a crash.

If C2 never appears: look for `https_request_failed curl=... verify=...` and
`event=end ... url=https://api.amazon.com/... result=error`. The alpha 6 client
writes the curl code, the SSL verify result, the socket errno, the primary IP
and the sanitized URL for exactly this case.

## D. Catalog

| # | Do | Expected | Log evidence |
| - | -- | -------- | ------------ |
| D1 | Wait after sign-in | "Signing in and loading your games..." is replaced by a game | `account_signin_ok`, `catalog_received games=N` |
| D2 | Left/Right | Title changes, counter `n / N` moves | — |
| D3 | Triangle | Audio line toggles and survives a restart | `playback_preferences.txt` under `/data/lunaone` |

`catalog_received games=0` means the plan filter removed everything: check the
title list, not the network.

## E. Stream

| # | Do | Expected | Log evidence |
| - | -- | -------- | ------------ |
| E1 | Cross on a game | "Launching" screen, then video | `playback_start`, then `first_video_presented` |
| E2 | Watch and listen | Video and audio are in sync within a frame | `playback_progress` keeps advancing while you watch |
| E3 | Play with the DualShock 4 | Input reaches the game | `controller_connected` once the pad is attached to the stream |
| E4 | L3 + R3 + R1 | Returns to the picker, no crash | `stream_exit_requested`, then `playback_stop` |
| E5 | Start the same game again | Second session works | a second `playback_start` after the first `playback_stop` |

Record, in the report: video present y/n, audio present y/n, input present y/n,
time to first frame, and whether the picture freezes when the log is being
mirrored (it should not: artwork and session polls are not traced).

## F. Error screens

| # | Do | Expected |
| - | -- | -------- |
| F1 | Turn the network off, then press Cross on a game | A message screen with a readable reason |
| F2 | Cross | Next page, if the text has more than one |
| F3 | Square | `Saved: /mnt/usbN/LunaONE/ps4-runtime.log` or the reason it failed |
| F4 | Circle | Returns without losing the picked game position |

The footer (`Square: save log to USB  Circle: back`) must always be visible.

## After the session

Send, in one message:

1. `LunaONE/ps4-runtime.log` (and `ps4-runtime.device.log` if present).
2. The sections above with `pass` / `fail` and one line of what happened.
3. Firmware version and connection type (wired or Wi-Fi).

The log is plain text and contains no token, cookie or response body. If you
prefer, replace the `ip=` value before attaching it.
