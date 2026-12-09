Automated build from the `ps4-port` branch with the pinned OpenOrbis
toolchain, validated with PkgTool and checksummed below.

## Alpha 12: the game-launch crash is staged, attributed and recoverable

Alpha 11's console session (firmware 14.020.001, GoldHEN) passed installation,
startup, the US marketplace, authentication, registration, credential saving,
the Luna token, player login and the 74-game catalog. Selecting a game ended
the process. **Alpha 12 has not been run on a console yet**; nothing here is a
claim that streaming works.

### What the Alpha 11 log proves

The journal ends at

```
04:11:15.449 playback_start height=720 fps=30 mbps=5
04:11:15.450 audio_ready enabled=1
```

and the next statement in `app/ps4/playback.hpp` is `CreateVideoDecoder`. No
`decoder_ready`, no error, no shutdown line: the process died inside decoder
initialization, before Luna negotiation. A native fault in a firmware call
cannot be caught by C++, which is why the log simply ends. The audio worker was
still running in that window, so Alpha 12 creates the decoder *before* the
audio device: from now on a marker in that window names decoder code only.

Request 31 in the same journal ran 04:09:32.635 to 04:10:47.655 - 75.0 s - and
reported `elapsed_ms=11`: the console's `CLOCK_MONOTONIC` / `steady_clock` does
not advance with real time. Alpha 11 repaired authentication only, so every
streaming deadline (connect, provisioning, keyframe retry, queue age, audio
hold) was still measured with a clock that barely moves.

### Fixed in this build

- **Decoder bring-up now matches PSBox.** libSceVideodec2 needs its sysmodule
  (`ORBIS_SYSMODULE_VIDEODEC2`, 0x00CF) and its internal worker module
  (`ORBIS_SYSMODULE_INTERNAL_VDECCORE`, 0x80000015) loaded before the first
  call, with an sprx fallback; CPU-visible pools go to Onion memory and only the
  GPU pool to Garlic; frame buffers honour the firmware's alignment and a
  minimum coded-frame size; direct memory is unmapped before it is released;
  five compute pipes are tried. Adapted from PSBox (GPL-3.0-or-later), credited
  in the file header.
- **Every step is named before it runs.** `playback-stage.txt` plus
  `video/decoder_stage` journal lines bracket `decoder_module`,
  `decoder_compute_query`, `decoder_compute_alloc`, `decoder_compute_queue`,
  `decoder_query`, `decoder_memory`, `decoder_create`, `decoder_inputs` and
  `decoder_frames`. The first firmware decode is bracketed as
  `decoder_first_decode` and the marker stays until a picture comes out, so the
  worker call after creation is covered too. A step that does not own the whole
  playback lifetime never overwrites or clears another step's marker.
- **The media worker's own startup is staged.** `Start()` returns as soon as
  the thread is spawned, so `session_stage` now brackets `session_worker`,
  `session_eligibility`, `session_transport` (libpeer's threads and sockets),
  `session_regions`, `session_sdp`, `session_provision` and `session_answer`,
  with `session_media` held only until the transport completes. A crash there
  is named on the next boot, and it never steals the decoder's marker: a
  session retry that began before the first picture cannot hide the decoder
  crash that selects software decoding.
- **A crash no longer repeats, and an old one no longer counts.** The next start
  logs `playback_crash_recovered stage=... count=N` and switches the install to
  software decoding, which never loads libSceVideodec2. A marker carrying a
  different build identity is reported as `playback_crash_stale` and dropped, so
  Alpha 11's crash cannot force software mode in this build.
- **Selectable modes and local self-tests.** Square on the catalog cycles
  automatic / hardware-only / software-only and saves the choice. The self-check
  adds clock, render, software-decoder, hardware-decoder and audio verdicts that
  need no Amazon connectivity.
- **The clock is repaired at the libc boundary.** `--wrap=clock_gettime` serves
  the whole monotonic family from `CLOCK_REALTIME` with a non-decreasing clamp,
  so every existing deadline advances in real time without touching
  authentication code. `clock platform` and `clock monotonic` measure a 250 ms
  sleep and report it.
- **A reset asks for a keyframe.** A decoder reset (queue overflow, decode
  error, dropped oversized unit) now re-arms the IDR gate, so recovery does not
  burn the error budget on delta frames that have no reference.
- **Recoverable failures return to the catalog.** Renderer, decoder, audio,
  session and start run as stages with reverse cleanup; a throw logs
  `playback_stage ... phase=failed` and the screen comes back.

### Verification

Host build and 24 tests (including new `playback_startup`, `playback_stage` and
`platform_clock` tests) pass in CI; the PS4 cross-compile with the pinned
OpenOrbis toolchain, PkgTool validation and the checksum below all pass.
Hardware behaviour is unverified.

`docs/ALPHA12-CONSOLE-CHECKLIST.md` in the repository lists the exact journal
lines to collect on the console.
