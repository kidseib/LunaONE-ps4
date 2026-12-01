# Progress report - decoder robustness, DPB contract, build hygiene

Source: branch `ps4-port`, commits `23c0c91` (interface, Frame, adaptive decoder,
host test), `cde17c8` (software decoder implements the interface, playback no
longer includes .cpp files), `3df5ac0` (PS4 decoder health and DPB handling),
`7e6504e` (both decoders as real sources in `CMakeLists.txt`).

## What changed

### Decode-time fallback, once, never back

`app/src/stream/AdaptiveVideoDecoder.hpp` runs the stream on the hardware decoder
until `FailureReason()` returns non-null, then swaps to a freshly built
`SoftwareDecoder` inside `Submit`/`TakeFrame`. It logs one line
(`decoder_switch from=sceVideodec2 to=software reason=...`) and `Backend()`
reports `software` from then on. Frames already handed to playback own their
pixels, so destroying the hardware decoder cannot leave a dangling buffer, and
the software decoder starts with `needs_idr` set so `Submit()` returns false
until a keyframe arrives and the session asks for one.

Failure reasons, all latched in `Ps4VideoDecoder.cpp`:

- `decode_errors=3` - three consecutive decode errors,
- `reset_loop resets=3` - three resets with no picture in between,
- `no_output after 90 units` - about three seconds at 30 fps,
- `frame_format=N` - anything but NV12.

If `sceVideodec2` cannot open at all, `CreatePs4VideoDecoder` returns null and
the adaptive decoder starts on software directly (`decoder_fallback` line).

### Buffers and the DPB contract

The frame ring is `kDpbFrames + kPipelineDepth` = 6 slots with
`maxDpbFrameCount = 4` and `decodePipelineDepth = 2`, the same arithmetic PSBox
uses. A frame slot is retired only when `Vdec2Frame::isAccepted` says the decoder
took the access unit: a refused unit writes nothing, and rotating anyway would
hand the DPB a buffer it may still reference. The reported `frameFormat` is
logged once and NV12 is the only accepted layout; conversion targets
`AV_PIX_FMT_BGRA`, matching `SoftwareDecoder`, where the previous version
converted to RGBA and would have swapped red and blue.

### Which profile Luna actually negotiates

`app/src/webrtc/luna_stream_session.cpp` offers Constrained Baseline first
(`kOfferHighProfile`/preferences can raise it to High), parses
`profile-level-id` from the answer and journals it (`video_codec`). The decoder
presets cover High 4.2, High 5.1, High at a 1080 coded height and Constrained
Baseline 3.1, so the negotiated answer is inside the preset set; the coded size
covers 720p and 1080p without re-creating the decoder.

### Build

`VideoDecoder.cpp` and `Ps4VideoDecoder.cpp` are real sources of `lunaone_ps4`;
no header includes a `.cpp` any more. `Frame` moved to `stream/VideoFrame.hpp`,
so `stream/VideoDecoder.hpp` no longer depends on libavcodec. The toolchain keeps
`--wrap=pthread_create` (1 MB stacks) and `-lSceVideodec2`.

## Verified in this pass

- `tests/decoder_fallback_test.cpp`, added to the host suite: two hardware units,
a reported failure, then every later unit decoded by software, `Backend()`
reporting `software`, hardware not used again, and frames still flowing. Runs on
CI's host job (`ctest`).
- Locally the same assertions with a stub logger: all pass; the first attempt at
this harness failed because it read counters through the destroyed backend - the
fix is the shared `Counters` object now in the test.
- Backup: earlier CI runs of this branch (through `5c1bbfd`) are green; this
pass's final commit is verified after push.

## Not verified

- No console run: `sceVideodec2` opening, decoding, the DPB ring and the fallback
are unproven on hardware. The fallback is proven by the host test, not by a real
failing decoder.
- The negotiated profile depends on the answer Luna sends; the presets cover the
profiles LunaONE can offer, not an arbitrary one.
