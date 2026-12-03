# Alpha 9 console checklist - physical PS4, firmware 14.020.001

Install `LunaONE-PS4-alpha.9.pkg` with the usual PKG installer, then run LunaONE
from the home screen. The release's `build-commit.txt` names the exact source
commit the package was built from (this checklist is part of that commit), and
`LunaONE-PS4-alpha.9.pkg.sha256` beside it carries the checksum to compare after
downloading.

The runtime log needs no filesystem access on the console: the app writes
`/data/lunaone/ps4-runtime.log` and offers to copy it to a USB stick
(**Square** on any message screen) as `ps4-runtime.log`,
`ps4-runtime.device.log` and `ps4-runtime.previous.log`. The first screen's
**Square** is the self-check, which draws from memory and works without an
account, a writable directory or a network.

## Expected lines, in order

| Step | On screen | In the log | Meaning if absent |
| --- | --- | --- | --- |
| Boot | `LunaONE alpha.9` menu | `boot_env` with `build=alpha.9 firmware=14.020.001` | app did not start; note firmware and whether the title icon appears |
| Network | sign-in screen | `net_init`, `netctl_init`, `tls_init`, `https_init` with `code=0` | `tls_init`/`https_init` non-zero = Mbed TLS/HTTPS init failed (report the code) |
| Sign-in start | `Cross: sign in to Amazon` | `device_signin_selected`, `device_code_received`, `device_signin_saved`, `account_signin_start`, `account_signin_ok` | the activation code screen means the device-code request worked; a failure before it is the auth transport |
| Sign-in wait | activation code on screen | nothing per poll (open item) | Circle cancel, expiry after `expires_in` (1 h) and a refused code all leave this screen; the next row says how they appear |
| Sign-in failure | `LunaONE stopped` with the reason | `application_error` with `Connexion annulée.`, `Le code de connexion a expiré. Réessaie.` or the Amazon refusal text | that message is what tells cancel, expiry and refusal apart |
| Catalog | game list | `catalog_received games=N` (failures: `application_error`) | `games=0` = account has no entitlement, not a network fault |
| Negotiation | game picture | `quality_profile profile=0 h264=baseline transport_cc=...` and `video_codec payload=96 profile_level_id=42e01f fallback_offered=no` | payload 96 is the shipped `Low` path; a Main/High offer adds payload 98 (and `fallback_offered=yes`), both backed by presets |
| Playback start | game picture | `playback_start height=720 fps=30` | with `Low` this is 720p30, i.e. level 3.1 (`...1f`) |
| Decoder choice | picture, no freeze | `decoder_selected backend=sceVideodec2` and `decoder_ready backend=sceVideodec2` | `backend=software` means the hardware path was not used |
| Decoder init | picture | `decoder_hardware backend=sceVideodec2 profile=100 level=42 pipe=N dpb=4 frame_slots=6 frame_bytes=N` | absent with `decoder_ready` present = decoder creation failed, and the stream fell back |
| First frame | picture | `first_video_presented width=... height=... backend=...` | absent = no frame reached the screen |
| Format | picture | `decoder_frame format=0` | absent after 90 units = no NV12 picture; `frame_format=N` is a fallback |
| Audio | sound | `audio_ready enabled=1` | silence plus `PS4 audio output stopped` = audio path |
| Controller | input moves | `controller_connected` / `controller_disconnected` | repeated disconnects are the input path, not the stream |
| Steady state | video plays | `playback_progress frames=N video_rtp=N video_dropped=N audio_rtp=N gamepad_changes=N backend=...` every 5 s | `video_dropped` climbing with `video_rtp` flat = network; climbing with `video_rtp` rising = decoder |

`video_dropped` counts decoder access units dropped by the session, not
rendered pictures; there is no per-presented-frame counter.

## Failure indicators

- `decoder_switch from=sceVideodec2 to=software reason=...` - the stream
  continues, but report the reason: `decode_errors=3`, `reset_loop resets=3`,
  `no_output after 90 units` or `frame_format=N`.
- `decoder_switch_failed` - no backend at all; playback keeps its last picture.
- `application_error <reason>` - anything that ends the app before or around a
  session: sign-in, cancellation, code expiry, refusal, catalog. The reason text
  is the message shown on the `LunaONE stopped` screen.
- `playback_failed <reason>` - the stream driver itself threw (`Play()`); the
  screen is `Luna stream ended`.
- `session_error <reason>` (Luna layer) - a session attempt ended; it is followed
  by `stream_reconnect attempt=N delay_ms=...` (five attempts, 1/2/4/8 s delays;
  the fifth failure is final).
- `PS4 audio output stopped` - the picture stops on purpose; report the line.

## Collecting diagnostics

1. Reproduce, then leave the console on the error or pause screen.
2. Press **Square** to copy the log to a FAT32/exFAT USB stick; the screen shows
   `Saved: <path>` or `USB save failed: ...`.
3. From the first screen, **Square** runs the self-check: page 1 lists the failing
   lines, **Cross** pages through the full report, **Triangle** reruns it.
4. Send the USB files plus a photo of each screen; the log lines above name the
   failing stage without needing any other file from the console.

## Known limitations for this run

- No hardware evidence exists yet for the Alpha 9 decoder presets: the new Main
  (`4d002a`) and Baseline 4.2 (`42e02a`) rows, the six-slot ring or a real
  fallback are host-tested only. A console run is what verifies them.
- The shipped quality profile is still `Low` (720p30); 1080p, 1440p and 2160p
  settings are clamped to 1080, and 1440p/2160p would fall back anyway.
- Activation is not logged per poll yet: a stuck sign-in is visible only when the
  code expires or the flow is cancelled, both as an `application_error` whose
  message names the case. An `auth` `device_code_poll` line is an open item.
