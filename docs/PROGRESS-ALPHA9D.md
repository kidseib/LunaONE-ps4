# Progress report - preset coverage and the last decoder race

Source: branch `ps4-port`, commit `2b6cc31` (preset table, Main and Baseline 4.2,
atomic IDR gate, coverage test) plus the documentation commit that follows it.
This closes the two gaps the previous pass left open; it does not start the
larger refactors.

## What the session actually offers

`luna::BuildLunaOffer` writes three `profile-level-id` values, all at level 4.2
(`0x2a`), for the three offers `Play()` can build:

| `OfferedProfile` | payload 96 | payload 98 | read as |
| --- | --- | --- | --- |
| `ConstrainedBaseline` | - | `42e02a` | profile_idc 66, level_idc 42 |
| `Main` | `4d002a` | `42e02a` | profile_idc 77 and 66, level_idc 42 |
| `High` | `64002a` | `42e02a` | profile_idc 100 and 66, level_idc 42 |

`Play()` still pins the quality profile to `Low` (`app/ps4/playback.hpp`), so the
Main and High rows are latent today - but the decoder must be able to honour
them, and now is.

## What changed

### Preset table

`app/src/stream/H264PresetTable.hpp` now owns the preset list and both users read
it: `Ps4VideoDecoder::Open()` tries the entries in order and keeps the first one
`libSceVideodec2` accepts, and the host test reads the same table.

| preset | profile | level | coded height | backs |
| --- | --- | --- | --- | --- |
| 1 | 100 (High) | 42 (4.2) | 1088 | `64002a` |
| 2 | 100 (High) | 51 (5.1) | 1088 | a 5.1 answer, if firmware refuses the first |
| 3 | 100 (High) | 42 (4.2) | 1080 | firmware that rejects a 1088 coded height |
| 4 | 77 (Main) | 42 (4.2) | 1088 | `4d002a` |
| 5 | 66 (Baseline) | 42 (4.2) | 1080 | `42e02a` |

Two gaps closed: there was **no** Main preset at all, and the Baseline preset was
level 3.1 while the offer advertises 4.2. `H264PresetTable.hpp` also
`static_assert`s that profiles 66, 77 and 100 each have a preset, so deleting one
fails compilation rather than a console session.

### Proof, not assertion

`tests/h264_preset_coverage_test.cpp` builds all three offers with the real
`BuildLunaOffer`, extracts every `profile-level-id`, and requires a preset whose
profile matches and whose `level_idc` is at least the advertised one. It is
registered as `lunaone_test(h264_preset_coverage)` and runs in CI's host job.
Mutation-checked locally: replacing the Main preset with a duplicate High entry
fails the build at the `static_assert`, and changing the offer level without the
table fails the test.

### The race

`Ps4HardwareDecoder::needs_idr_` was a plain `bool` written by the decode worker
after it released the queue mutex and read by `Submit` under it. It is now
`std::atomic<bool>`. Behaviour is unchanged: `Submit` still refuses a non-keyframe
until the first IDR, the worker still clears the gate when it accepts one, and a
decode error still re-arms it, so at most one redundant unit is submitted.
`SoftwareDecoder`'s `needs_idr_` was already only touched under its own mutex, so
nothing changed there; the two workers were not made to diverge further.

## Unchanged on purpose

The 6-slot ring against `maxDpbFrameCount = 4`, the acceptance-flag retirement
rule, the one-way fallback, the truthful `decoder_selected backend=...` line,
BGRA conversion, both decoders as ordinary sources of `lunaone_ps4`, the desktop
software default with its libcurl path, and `--wrap=pthread_create` with 1 MB
stacks are all untouched.

## Verified here

- `h264_preset_coverage` passes locally (normal and ASan/UBSan) and prints the
  five adverts it checked; the `static_assert` fires when a profile is removed.
- `decoder_fallback` still passes, including its throwing-factory scenario.
- The pushed `Ps4VideoDecoder.cpp` is byte-identical to the locally built one
  (`diff` against raw.githubusercontent at commit `2b6cc31`).
- CI and the PHP/PKG figures for this pass are reported in the release notes for
  the final commit; see the hand-off message for the exact SHA, size and
  checksum.

## Not verified - needs a console

- Opening `sceVideodec2` with the new Main and Baseline 4.2 presets, ring reuse
  and a real `decoder_switch` remain host-simulated only. The plan for a console
  run is unchanged: watch `decoder_hardware profile=100 level=42 dpb=4
  frame_slots=6` at start, then `decoder_frame format=0`, and `decoder_switch`
  only if the hardware path gives up.
- SPS re-create and the shared decode queue/allocator remain follow-ups.
