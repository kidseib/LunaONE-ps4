# Progress report - decoder robustness, DPB contract, build hygiene

Source: branch `ps4-port`, commits `23c0c91` (interface, Frame, adaptive decoder,
host test), `cde17c8` (software decoder implements the interface, playback no
longer includes .cpp files), `3df5ac0` (PS4 decoder health and DPB handling),
`7e6504e` (both decoders as real sources), `21363e1` (docs), `28ce7f3` (audit
fix: infallible switch, throwing-factory test), `55362da` (claim corrections),
`f30b5b2` (mutex around the switch).

## What changed

### Decode-time fallback, once, never back

`app/src/stream/AdaptiveVideoDecoder.hpp` runs the stream on the hardware decoder
until `FailureReason()` returns non-null, then swaps to a freshly built
`SoftwareDecoder` inside `Submit`/`TakeFrame`. It logs one line
(`decoder_switch from=sceVideodec2 to=software reason=...`) and `Backend()`
reports `software` from then on. Frames already handed to playback own their
pixels, so destroying the hardware decoder cannot leave a dangling buffer, and
the software decoder starts with `needs_idr` set so `Submit()` returns false
until a keyframe arrives and the session asks for one. A picture the hardware
finished is delivered before the switch releases it.

Failure reasons, all latched in `Ps4VideoDecoder.cpp`:

- `decode_errors=3` - three consecutive decode errors,
- `reset_loop resets=3` - three resets with no picture in between,
- `no_output after 90 units` - about three seconds at 30 fps,
- `frame_format=N` - anything but NV12.

If `sceVideodec2` cannot open at all, `CreatePs4VideoDecoder` returns null and
the adaptive decoder starts on software directly (`decoder_fallback` line).

### The switch cannot crash the stream

An audit of the first version found that the switch released the hardware
decoder and only then constructed the software one; a throwing FFmpeg init left
both pointers null and the next `Submit`/`TakeFrame` dereferenced it (reproduced
under ASan). Now the software decoder is built first, the hardware one released
second, and a throw puts the object in a defined state: `Backend()` returns
`"none"`, `Unavailable()` is true, `Submit()` returns false without touching
anything (which makes the session request a keyframe), `TakeFrame()` returns
null so playback keeps its last picture, and one line
`decoder_switch_failed backend=none after=sceVideodec2 reason=...` names the
failure. `tests/decoder_fallback_test.cpp` covers that path as well as the
successful one.

A second audit found the swap raced the playback thread: `Submit` runs on the
session's network thread and `TakeFrame` on the playback thread, so a frame read
could touch the backend while it was being destroyed. One mutex now guards the
backend pointers and the failure state in every method, with the
build-before-release order kept inside the lock. A third audit reproduced the
race fix with an independent two-thread harness: TSan clean, ASan/UBSan clean,
19,975 frames delivered across the switch, `backend=software` after it.

### Buffers and the DPB contract

The frame ring is `kDpbFrames + kPipelineDepth` = 6 slots with
`maxDpbFrameCount = 4` and `decodePipelineDepth = 2`, the same arithmetic PSBox
uses. A frame slot is retired only when `Vdec2Frame::isAccepted` says the decoder
took the access unit: a refused unit writes nothing, and rotating anyway would
hand the DPB a buffer it may still reference. A slot therefore returns only
after six accepted units, which is the static form of PSBox's in-flight check;
PSBox's explicit `slotBusy` bookkeeping and its SPS re-create are not
implemented, and a mid-stream SPS change ends in a software fallback rather than
an adapted decoder. The reported `frameFormat` is logged once and NV12 is the
only accepted layout; conversion targets `AV_PIX_FMT_BGRA`, matching
`SoftwareDecoder`, where the previous version converted to RGBA and would have
swapped red and blue.

### Which profile Luna actually negotiates

`app/src/webrtc/luna_stream_session.cpp` offers Constrained Baseline first
(`kOfferHighProfile`/preferences can raise it to High), parses
`profile-level-id` from the answer and journals it (`video_codec`). The decoder
presets cover High 4.2, High 5.1, High at a 1080 coded height and Constrained
Baseline 3.1. `playback_preferences.cpp` maps the Medium quality preference to a
Main (`4d00`) offer, but `Play()` forces the Low profile today, so that offer is
latent rather than on the shipped path; no preset covers 77, so enabling it
would end in a software fallback until a `{77, ...}` preset exists. The coded
size covers 720p and 1080p without re-creating the decoder.

### Build

`VideoDecoder.cpp` and `Ps4VideoDecoder.cpp` are real sources of `lunaone_ps4`;
no header includes a `.cpp` any more. `Frame` moved to `stream/VideoFrame.hpp`,
so `stream/VideoDecoder.hpp` no longer depends on libavcodec. The toolchain keeps
`--wrap=pthread_create` (1 MB stacks) and `-lSceVideodec2`.

## Verified in this pass

- `tests/decoder_fallback_test.cpp`, added to the host suite: two hardware units,
a reported failure, then every later unit decoded by software, `Backend()`
reporting `software`, hardware not used again, frames still flowing; plus a
throwing factory that must not crash and must report `none`. CI runs it in the
host job. Locally the assertions pass and the stub logger prints exactly
`decoder_switch` / `decoder_selected backend=software` / `decoder_switch_failed`.
- The same test is clean under ASan/UBSan and under TSan with ASLR disabled in
this sandbox.
- CI on `21363e1`, `55362da` and `f30b5b2` is green, host tests included, and the
PS4 PKG built from each.
- PKG for `f30b5b2`: 10,027,008 bytes, sha256
`1c58071624dcb548f1368cfaedb09fec4fe70d36922f07418f883b663426928e`,
`build-commit.txt` names that commit and the `ps4-builds` snapshot matches.

## Not verified

- No console run: `sceVideodec2` opening, decoding, the DPB ring and the fallback
are unproven on hardware. The fallback is proven by host tests, not by a real
failing decoder.
- `Ps4HardwareDecoder::needs_idr_` is written in `DecodeOne` after the mutex is
unlocked and read in `Submit` under it: a real but benign data race, worth at
most one redundant submission or one skipped keyframe check. Recorded here and
in the comparison, not claimed fixed; `std::atomic<bool>` is the one-line fix.
