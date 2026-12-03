# Alpha 12 console checklist

Package: `LunaONE-PS4-alpha.12.pkg`. Build label: `alpha.12`. Every line below
is written by the application; nothing here needs a debugger.

Alpha 11's console run passed installation, startup, the US marketplace,
authentication, registration, credential saving, the Luna token, player login
and the 74-game catalog, then ended when a game was selected. Alpha 12 makes
that step observable and recoverable; it does not claim the crash is gone until
it runs.

## 1. Install and identify the build

1. Install the PKG and start LunaONE.
2. In the journal, `boot_env` must carry `build=alpha.12`. A report from another
   build cannot be compared with this checklist.

## 2. Run the local playback self-test first (no account, no Amazon)

On the first screen press **Square**. After the existing network probes, the run
adds five verdicts and one informational line:

| Line | Pass looks like |
| --- | --- |
| `ok clock platform` | `platform_ms` near 250, `wall_s=0` |
| `ok playback render` | `1280x720 colour bars presented` |
| `ok playback decoder software` | `backend=software size=128x72 ... bgra=` with a strong blue |
| `ok playback decoder hardware` | `backend=sceVideodec2 size=128x72 ...` |
| `ok playback audio` | a short 440 Hz tone is audible |

Also send:

- `clock monotonic` — the same 250 ms sleep measured by
  `std::chrono::steady_clock` after the `clock_gettime` wrapper. It should land
  near 250; before alpha 12 this clock barely moved, which is why a 75 s request
  once reported 11 ms. If this line is small, the wrapper did not take effect:
  send it.
- `clock steady` — the older one-second probe, now expected to pass for the
  same reason.

**If the console crashes during the hardware decoder line**, reboot and continue
to step 3. That is the decoder itself failing with no Amazon involved, and it is
the most useful result of this checklist.

## 3. Confirm the crash is now attributed and avoided

After a crash in the decoder path, the next start must log:

```
playback_crash_recovered stage=decoder_...
playback_safe_mode decoder=software stage=decoder_... saved=1
```

Then open a game. The catalog screen shows `Square: decoder software`; software
decoding never loads libSceVideodec2, so playback must get past `decoder_ready`.

## 4. Select a game (the Alpha 11 crash point)

Sign in if needed, wait for `catalog_received games=74`, then press **Cross** on
a game. Send the lines after `playback_start`, in order. A healthy run looks like:

```
playback_start build=alpha.12 height=720 fps=30 mbps=5 decoder=automatic audio=1
playback_stage stage=renderer phase=begin
renderer_ready width=1280 height=720
playback_stage stage=renderer phase=end
playback_stage stage=decoder phase=begin
decoder_stage stage=decoder_module phase=begin
decoder_stage stage=decoder_module phase=end module=0 ...
decoder_stage stage=decoder_compute_query phase=begin
...
decoder_hardware backend=sceVideodec2 profile=100 level=42 ...
decoder_ready backend=sceVideodec2 mode=automatic
playback_stage stage=decoder phase=end
playback_stage stage=audio phase=begin
audio_worker phase=started port=...
audio_ready enabled=1
playback_stage stage=audio phase=end
session_ready attempt=1
playback_stage stage=session phase=end
playback_stage stage=start phase=end
first_video_presented width=... height=... backend=... elapsed_ms=...
```

`session_stage stage=<name> phase=begin|end` brackets the steps of the media
worker itself, which `playback_stage stage=start` does not cover: `Start()`
returns as soon as the thread is spawned, so its marker is gone before this work
begins. A healthy run shows `session_worker`, `session_eligibility`,
`session_transport`, `session_regions`, `session_sdp`, `session_provision` and
`session_answer` each begin and end, then `session_media` begins and ends when
the transport reports `WebRTC completed`. These lines interleave with the app
thread's, so order between the two groups is not a signal; the begin/end pairs
are.

What the stops mean:

- Log ends at `session_stage stage=<name> phase=begin` → the next boot reports
  `playback_crash_recovered stage=<name>`. `session_transport` is libpeer's own
  threads and sockets, `session_provision` the session request and its polling,
  `session_answer` answer validation and DTLS setup. These do not change the
  decoder mode; send the last ten lines.
- `session_stage ... phase=begin owner=decoder_first_decode` → the decoder still
  owned the crash marker because no picture had arrived yet. The session step
  kept its journal line but not the marker, so a crash there is still attributed
  to the decoder and selects software decoding. Send that line.
- Log ends at `decoder_stage stage=<name> phase=begin` → the next boot logs
  `playback_crash_recovered stage=<name>`, and that is the exact firmware call
  to investigate. Send the last ten lines. `stage=decoder_first_decode` means
  creation returned but the first worker decode died, which is the same
  conclusion with a different call to look at.
- `playback_crash_stale stage=... build=... current=...` → the previous death
  was a different build; it is reported and ignored, not escalated.
- `playback_init_failed stage=... reason=...` → a C++ failure the app caught;
  the screen returns to the catalog with the stage in the message.
- `decoder_fallback backend=software reason=...` → the hardware path refused to
  open and automatic mode continued in software. Send the reason.
- `session_error ...` or `video_timeout ...` → signaling or media, not the
  decoder; the existing reconnect lines follow.

## 5. While the stream runs

- `playback_progress` every 5 s with `frames`, `video_rtp`, `video_dropped`,
  `audio_rtp`, `backend`, `elapsed_ms`. `elapsed_ms` must now grow with real
  time; if it does not, send that line, it is a clock finding.
- **Triangle** on the catalog toggles game audio (saved).
- **Square** on the catalog cycles `automatic → hardware → software`.
- **L3 + R3 + R1** exits the stream and must return to the catalog, never exit
  the application.

## 6. What Alpha 12 does not claim

- No gameplay, catalog-to-stream transition or audio success is claimed until
  `first_video_presented` and a `playback_progress` line appear on hardware.
- A native fault cannot be caught in-process; the staged markers name it after
  the next start, they do not prevent it. The software mode is the way to play
  on a console where the hardware path is the fault.
- Alpha 11 authentication, marketplace, account persistence, catalog and native
  HTTPS behaviour is unchanged and must still pass.
