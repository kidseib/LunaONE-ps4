# Progress report - preset coverage and the last decoder race

Source: branch `ps4-port`, commits `2b6cc31` (preset table, Main and Baseline
4.2, atomic IDR gate, coverage test), `5e37d3f` (height clamp, wider coverage
test) and the restore commit that follows it (the driver loop is unchanged from
`c4bf449`).

## What the session actually offers

`luna::BuildLunaOffer` derives the level from the coded size, so the offer
depends on what the PS4 driver asks for. `Play()` pins the quality profile to
`Low` (`app/ps4/playback.hpp`), which resolves to 720p30, and that is what a
console sends today:

| requested | profile-level-id | read as |
| --- | --- | --- |
| 720p30 (shipped default) | `42e01f` / `4d001f` / `64001f` | profile 66 / 77 / 100, level 31 (3.1) |
| 720p60 | `42e020` / `4d0020` / `640020` | level 32 (3.2) |
| 1080p30 | `42e028` / `4d0028` / `640028` | level 40 (4.0) |
| 1080p60 | `42e02a` / `4d002a` / `64002a` | level 42 (4.2) |
| 1440p / 2160p | `...32` / `...33` / `...34` | level 50-52, **clamped to 1080 before the offer is built** |

`Ps4OfferedHeight()` (`app/src/stream/H264PresetTable.hpp`) applies the clamp in
`Play()`, because the decoder presets cap the coded height at 1088 and no preset
covers levels 5.0-5.2. Without it a 1440p or 2160p setting would ask Luna for a
stream the hardware decoder cannot honour and end in the software fallback.

## What changed

### Preset table

`app/src/stream/H264PresetTable.hpp` owns the preset list; `Ps4VideoDecoder::Open()`
tries the entries in order and keeps the first one `libSceVideodec2` accepts, and
the host test reads the same table.

| # | profile | level | coded height | backs |
| --- | --- | --- | --- | --- |
| 1 | 100 (High) | 42 (4.2) | 1088 | 720p-1080p answers |
| 2 | 100 (High) | 51 (5.1) | 1088 | a 5.1 answer if the firmware refuses the first |
| 3 | 100 (High) | 42 (4.2) | 1080 | firmware that rejects a 1088 coded height |
| 4 | 77 (Main) | 42 (4.2) | 1088 | the `4d00...` offers |
| 5 | 66 (Baseline) | 42 (4.2) | 1080 | the `42e0...` offers |

Two gaps closed: there was no Main preset at all, and the Baseline preset was
level 3.1 while the offer can reach 4.2. `H264PresetTable.hpp` also
`static_assert`s that profiles 66, 77 and 100 each have a preset, so deleting one
fails compilation rather than a console session.

### Proof, not assertion

`tests/h264_preset_coverage_test.cpp` walks every `PlaybackHeights` x
`PlaybackFrameRates` pair (720/1080/1440/2160 x 30/60), applies the same
`Ps4OfferedHeight()` clamp the driver uses, builds all three offers with the real
`BuildLunaOffer` and requires a preset whose profile matches and whose level is at
least the advertised one: 40 adverts today, all backed. It is registered as
`lunaone_test(h264_preset_coverage)` and runs in CI's host job. Mutation-checked
locally: dropping the Main preset fails the `static_assert`, and an offer whose
level the table cannot reach fails the runtime assertion.

### The race

`Ps4HardwareDecoder::needs_idr_` was a plain `bool` written by the decode worker
after it released the queue mutex and read by `Submit` under it. It is now
`std::atomic<bool>`. Behaviour is unchanged: `Submit` still refuses a non-keyframe
until the first IDR, the worker clears the gate when it accepts one, and a decode
error re-arms it, so at most one redundant unit is submitted. `SoftwareDecoder`'s
`needs_idr_` was already only touched under its own mutex, so nothing changed
there.

## Unchanged on purpose

The 6-slot ring against `maxDpbFrameCount = 4`, the acceptance-flag retirement
rule, the one-way fallback, the truthful `decoder_selected backend=...` line,
BGRA conversion, both decoders as ordinary sources of `lunaone_ps4`, the desktop
software default with its libcurl path, the PS4 reconnect loop
(`Stop(true)`/`session.reset()`, `kMaximumStreamReconnects`, `stream_reconnect`)
and `--wrap=pthread_create` with 1 MB stacks are all untouched. A mid-pass
attempt to edit `playback.hpp` from fragments replaced that loop; it was caught
before release and the file was restored from `c4bf449` with only the clamp added.

## Verified here

- `h264_preset_coverage` passes locally (normal and ASan/UBSan); it prints the 40
  adverts it checked, and the `static_assert` fires when a profile is removed.
- `decoder_fallback` still passes, including its throwing-factory scenario and the
  TSan run with ASLR disabled.
- `app/ps4/playback.hpp` differs from `c4bf449` only by the include and the
  four-line clamp (checked with `diff` against the previous commit).
- CI result, PKG size and checksum for the final commit are in the release
  `ps4-alpha.9`: the PKG is 10,027,008 bytes and its `.sha256` sits beside it and
  in the `ps4-builds` snapshot, while `build-commit.txt` names the exact commit.

## Not verified - needs a console

- Opening `sceVideodec2` with the new Main and Baseline 4.2 presets, ring reuse
  and a real `decoder_switch` remain host-simulated only. On a console, look for
  `decoder_hardware profile=100 level=42 dpb=4 frame_slots=6` at start (or
  profile 77/66 if the firmware refuses High), then `decoder_frame format=0`, and
  `decoder_switch` only if the hardware path gives up.
- SPS re-create and the shared decode queue/allocator remain follow-ups.
