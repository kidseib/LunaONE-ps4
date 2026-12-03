# PS4 console checklist (alpha 8, historical)

> **Alpha 11 uses [`ALPHA11-CONSOLE-CHECKLIST.md`](ALPHA11-CONSOLE-CHECKLIST.md).**
> This page is kept for the alpha 8 build and its package names; its install and
> activation steps do not describe the current package.

One session, one package, as many subsystems as possible. The first section is
new and is the important one: alpha 8 can diagnose itself on screen, without an
account, a USB stick or a readable filesystem, and it tests the transport that
replaces libcurl when libcurl cannot start. Nothing below is verified until a
log or a photograph from your console says so.

## Before you start

- Package: `LunaONE-PS4-alpha.8.pkg` from the `ps4-alpha.8` GitHub release, with
  its `.sha256` next to it.
- A USB stick formatted **FAT32 or exFAT** (not the PS4 extended-storage
  format), plugged in **before** the app starts. On a normally sandboxed title
  `/mnt/usb*` is not visible and the app will say so; that is expected and not a
  fault of the stick.
- The console on the same network as a phone or PC you can open a browser on.
- GoldHEN (or another enabler) running, as for any homebrew PKG.

## Install

1. Copy the `.pkg` to the stick, open **Settings › Debug Settings › Package
   Installer**, choose it, install.
2. Start **LunaONE** from the home screen.

Expected: a 720p screen with four lines:

```
LunaONE alpha.8
Cross: sign in to Amazon
Square: run self-check (no account needed)
Circle: exit
```

If the app exits immediately, the log was still written first — see "After the
session".

## 0. Self-check (do this first)

| # | Do | Expected | Where the result is |
| - | -- | -------- | ------------------- |
| 0.1 | Press **Square** on the first screen | "Running self-check...", then a summary page | on screen, and one `selfcheck_<label>` event line per verdict in the log |
| 0.2 | Read page 1 | It lists only the `FAIL` lines, or "No failures recorded." | photograph this page |
| 0.3 | Press **Cross** | Next page: the full log, one line per probe | — |
| 0.4 | Press **Triangle** | Runs again (a second run takes another minute) | — |
| 0.5 | Press **Circle** | Back to the first screen | — |

The self-check makes the same public device-code request as sign-in (it creates
a code that expires in ten minutes and discards it). It uses no account, writes
only `.lunaone-selfcheck` in the two LunaONE directories and deletes it, and
never removes user data.

### What each group means

| Lines | Group | Reading it |
| --- | --- | --- |
| `firmware`, `process`, `memory pool`, `module random`, `netctl ip` | runtime | `module random` must be `loaded`; `netctl ip` must be your console's address. |
| `malloc ...`, `mmap ...`, `vector 8mb`, `thread create` | allocator | `malloc 256x4k: 256/256` and `malloc 16mb: ok` mean the `curl 27` is not general memory exhaustion. |
| `stat ...`, `stat abi ...` | filesystem + ABI | `/data/lunaone` is `mode=0700 uid=1` by design; `/data/lunaone-public` must be `mode=0755`. `stat abi` must say `ok`. |
| `private dir write+read`, `public dir write+read`, `mkdir+rmdir public`, `journal` | persistence | `ok` means the app can store the Amazon token, create and remove a directory on internal storage, and write the log. |
| `pipe`, `socketpair af_unix`, `loopback tcp` | curl's wakeup primitives | These are the three ways curl 8.23 can create the wakeup pair its multi handle needs. A `FAIL` here names the primitive the sandbox denies, which is what a targeted curl patch or rebuild needs. |
| `curl multi init` | libcurl's multi handle | `ok` means curl can start. `null` reproduces alpha 5–7 in one line: `curl_easy_perform` reports that failure as `CURLE_OUT_OF_MEMORY` (27) in 0 ms, before any socket. |
| `native tcp api.amazon.com:443` | raw socket, no libcurl, no TLS | Proves the console can open the connection at all. If this fails, nothing above it can work. |
| `native https api.amazon.com`, `native amazon codepair` | the new transport | `status=200` on `native amazon codepair` means sign-in can proceed through the native transport even if every `curl=` line still says 27. `tls=0` is a verified certificate and host name. |
| `public log file` | readable copy | Opened the way FTP would: `file_mode=0644`, `dir_mode=0755`, `lines=1`, `url=0`, `secret=0`. A non-zero `url` or `secret` is a bug worth reporting before sharing the file. |
| `usb /mnt/usbN ...` | removable storage | `not visible: 0x80020002` on a normal title means `/mnt` is not in this process's namespace — expected, and the line that explains the alpha 6 USB report. When a stick is reachable, the line is its `write+read` result instead. |
| `libcurl`, `curl features`, `curl_easy_init` | libcurl | `curl features` must print `ssl=1`; `0` means the packaged curl has no TLS. |
| `mbedtls`, `tls records`, `psa_crypto_init`, `entropy 32b`, `trust store`, `cipher suites` | TLS stack | `tls records: in=16384 out=4096` is required; `trust store parse` must give 7 certificates. |
| `dns ...` | DNS | Each line is an address and a time; `code=-3` is EAI_AGAIN. |
| `tcp api.amazon.com:443`, `http www.amazon.com` | transport | `curl=0` means the socket path works; a status of 301 on the HTTP line is fine. |
| `https www.amazon.com`, `https api.amazon.com` | TLS end to end | `curl=0` plus any HTTP status proves the handshake and trust store. |
| `amazon codepair` | the failing request | `OK curl=0 status=200` means sign-in should work; `OUT_OF_MEMORY curl=27` reproduces alpha 5/6 with the detail on the same line. |

Page 1 shows `FAIL` lines only and prints "(N more failure lines; Cross shows the
report)" when there are more than fit. If it shows `amazon codepair: OK`,
continue with section C; the sign-in failure is gone.

## A. Storage, journal and the readable copy

| # | Do | Expected | Log evidence |
| - | -- | -------- | ------------ |
| A1 | Start the app with the stick inserted | Main screen appears; a stick failure is reported but never blocks | `usb_log_ready` with `detail=root=/mnt/usbN path=...`, or `usb_log_unavailable` with `mkdir=... probe=ENOENT(2) ...` |
| A2 | Read the reason on an unavailable stick | It names the errno and the `mkdir` code; `ENOENT` means the sandbox, `EROFS` means a read-only mount | the `detail=` of `usb_log_unavailable` |
| A3 | Open `/data/lunaone-public/ps4-runtime.log` over FTP | Readable, same lines as the private log | `readable_log_ready` with `path=... dir=mode=0755 ... file=mode=0644 ...`, then the self-check line `public log file` with the same modes, the owner and a byte count |

`/data/lunaone` itself stays `0700` because `amazon_device.json` lives there;
another title cannot open it, and that is intended. The `-public` copy contains
only journal lines, which never include a token, a cookie, a request body or a
query string.

## B. Boot diagnostics

The first lines of the journal must contain:

```
category=app event=start version=alpha.8
category=ps4 event=readable_log_ready path=/data/lunaone-public/ps4-runtime.log dir=mode=0755 uid=1 ... file=mode=0644 uid=1 ...
category=ps4 event=boot_env build=alpha.8 firmware=... ip=... direct_memory=... tls_in=16384 tls_out=4096
category=ps4 event=curl_env version=... ssl=... ssl_feature=1
category=ps4 event=heap_report ...
category=ps4 event=memory_probe 1mb=ok 16mb=ok
category=ps4 event=net_init code=...
category=ps4 event=netctl_init code=...
```

- `tls_in` **must** be 16384. 4096 means the 4 KiB incoming-record mistake is
  back and Amazon will fail with `-0x7200`.
- `memory_probe` is deliberately short in alpha 8; the full ladder is in the
  self-check. A failure at **1 MB** at this point shows the allocation-free
  "heap could not give 1 MB" screen with `event=heap_unusable` in the log.
- `ssl_feature=0` means the curl in the package was built without TLS.

## C. Sign-in

| # | Do | Expected | Log evidence |
| - | -- | -------- | ------------ |
| C1 | Cross on the first screen, then choose a country | Native name in ASCII plus `(amazon.xx)` | `market_selected market=<store code>` |
| C2 | Wait for the code screen | Address and code readable, nothing clipped | `device_code_received` |
| C3 | Open the address, enter the code, approve | App continues by itself | `device_signin_saved` |
| C4 | Press Circle on the code screen | The app stops with a message instead of hanging | `application_error` carrying `Connexion annulée.` |

Circle on the code screen still ends the app instead of returning to the picker
(deliberately unchanged in a diagnostics build). Relaunch to try again.

If C2 never appears, the self-check's `amazon codepair` line is the same failure
with more detail; send both.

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
time to first frame, and whether the picture freezes while the log is mirrored.

## F. Error screens

| # | Do | Expected |
| - | -- | -------- |
| F1 | Turn the network off, then press Cross on a game | A message screen with a readable reason |
| F2 | Cross | Next page, if the text has more than one |
| F3 | Square | `Saved: ...` or the exact reason it failed, with the errno name |
| F4 | Circle | Returns without losing the picked game position |

The footer (`Square: save log to USB  Circle: back`) must always be visible.

## After the session

Send, in one message:

1. A photograph of self-check **page 1** (and page 2 if a failure needs context).
2. `LunaONE/ps4-runtime.log` if the stick was visible, otherwise
   `/data/lunaone-public/ps4-runtime.log`.
3. The sections above with `pass` / `fail` and one line of what happened.
4. Firmware version and connection type (wired or Wi-Fi).

The log is plain text and contains no token, cookie or response body. If you
prefer, replace the `ip=` value before sending it.
