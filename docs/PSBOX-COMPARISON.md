# PSBox comparison: what LunaONE reuses, adapts and keeps its own

Reference: [RafaelNGP/psbox-cloud-gaming](https://github.com/RafaelNGP/psbox-cloud-gaming),
a working native PS4 cloud-gaming client. Read at source level for this
comparison; every entry names the file examined and the decision taken.

## Notice and licensing

PSBox is GPL-3.0-or-later. LunaONE is GPL-3.0-only. GPLv3 is one of the
licenses PSBox offers, so using adapted portions under GPL-3.0 is permitted and
the two choices are compatible. Adapted code keeps its notice:

- `app/src/stream/Ps4VideoDecoder.cpp` - libSceVideodec2 ABI and the
  create/query/decode sequence adapted from PSBox `src/media/hw_decoder_ps4.cpp`.
  The file header states the origin and the license.
- `cmake/PS4-openorbis.cmake` - the `alltypes.h` pthread-attribute correction,
  credited to PSBox's `cmake/ps4.toolchain.cmake`.
- `app/ps4/dns.c` - the 1 MB default thread stack, credited to PSBox's
  `src/platform/ps4/platform_ps4.cpp`.

Corresponding source: LunaONE publishes its complete source at
`github.com/kidseib/LunaONE-ps4` (`ps4-port`), which is the GPL corresponding
source for every packaged build; the release names the exact commit. No PSBox
dependency is added to LunaONE's tree, so PSBox's own third-party notices
(libdatachannel, libjuice, FFmpeg, Mbed TLS) are not inherited.

| Area | PSBox (file) | LunaONE equivalent | Decision | Priority |
| --- | --- | --- | --- | --- |
| Toolchain, ABI patches | `cmake/ps4.toolchain.cmake` rewrites `pthread_*attr_t` in OpenOrbis `alltypes.h` from `unsigned __attr` to `void *__attr` | `cmake/PS4-openorbis.cmake`; `app/ps4/ps4_abi.h` already corrects 32-bit `mode_t`/`struct stat` | **Implemented** (alpha 9): same idempotent rewrite at configure time | done |
| Threads and stacks | `src/platform/ps4/platform_ps4.cpp` wraps `pthread_create`, defaulting new threads to a **1 MB** stack | `app/ps4/dns.c` `__wrap_pthread_create`, linked with `--wrap=pthread_create`; CI builds and packages that link | **Implemented**: every thread created without its own attributes - including libpeer's and FFmpeg's - gets 1 MB | done |
| Native HTTP/Mbed TLS | `src/net/http.cpp`: sockets + Mbed TLS, `setNoSigpipe`, bounded bodies, TLS session reuse, keep-alive | `app/src/core/native_https.cpp`: sockets + Mbed TLS 3.6.7, verify-required, `x-amzn-errortype`, `body:short`, chunked, redirect rules | **Keep ours as primary** (hardware-verified, carries Amazon semantics). Still worth adopting: HTTP keep-alive for catalog bursts and TLS session reuse | next |
| Pipe/socketpair limits | `ps4/patches/libjuice.patch`: `pipe()` unusable, so libjuice binds an optional UDP loopback interrupt socket with `bind_address = NULL` and caps its poll at 50 ms | `native_https.cpp` never needs a pipe; curl 27 was traced to `Curl_wakeup_init` | **Reference only**: confirms the diagnosis. Any future poll loop must cap its timeout and tolerate a missing interrupt socket | reference |
| libdatachannel / libjuice | `ps4/patches/libdatachannel.patch`, `libjuice.patch` | LunaONE uses libpeer + Mbed TLS for DTLS/SRTP | **Not applicable**: patching a library we do not link would be a rewrite | n/a |

## Video decoding

| PSBox | LunaONE | Decision |
| --- | --- | --- |
| `src/media/hw_decoder_ps4.cpp`: compute queue, decoder memory, depth-2 pipeline, profile/level presets, a frame ring with in-flight tracking | `app/src/stream/Ps4VideoDecoder.cpp`, behind `lunanx::video::VideoDecoder` (`Submit`/`TakeFrame`/`Backend`/`FailureReason`), built as a normal source in `CMakeLists.txt`; the preset table lives in `app/src/stream/H264PresetTable.hpp` | **Implemented and covered**. The builder advertises Baseline, Main and High; the level follows the coded size (720p30 `42e01f`, 720p60 `42e020`, 1080p30 `42e028`, 1080p60 `42e02a`), and the table backs every one of them - High 4.2, High 5.1, High 4.2 at a 1080 coded height, Main 4.2 and Constrained Baseline 4.2. `Ps4OfferedHeight()` clamps the request to 1080 before the offer is built, because the presets cap the coded height at 1088 and 1440p/2160p would ask for level 5.0-5.2 that nothing backs. Ring is `kDpbFrames + kPipelineDepth` = 6 with `maxDpbFrameCount = 4`, and a slot is only retired when `Vdec2Frame::isAccepted` (a refused unit writes nothing). The ring is a **static** guarantee: a slot returns only after six accepted access units, which is more than the DPB and the two-deep pipeline can still reference. PSBox's explicit per-slot `slotBusy` bookkeeping and its `reconfigureForSps` are **not** implemented - a mid-stream SPS change therefore degrades to software instead of being adapted |
| `tests` in PSBox's tree | `tests/h264_preset_coverage_test.cpp`: for every `PlaybackHeights` x `PlaybackFrameRates` pair, after the driver's clamp, it builds all three offers with the real `BuildLunaOffer`, extracts each `profile-level-id` and requires a preset whose profile matches and whose level is at least the advertised one (40 adverts today); `H264PresetTable.hpp` also `static_assert`s that profiles 66, 77 and 100 each have a preset | **Implemented and host-tested**: a change to the profile mapping, the SDP level rule, the height clamp or the table fails the suite instead of degrading on a console |
| PSBox resets and waits for an IDR after a decode error | Same reset-and-wait-for-IDR, **plus a one-way runtime fallback**: `AdaptiveVideoDecoder` (`app/src/stream/AdaptiveVideoDecoder.hpp`) moves the live stream to `SoftwareDecoder` on three consecutive decode errors, three resets without a picture, 90 units without output, or a non-NV12 format, logging `decoder_switch from=sceVideodec2 to=software reason=...`; `Backend()` then reports `software` and hardware is never used again for that session. The software decoder is built before the hardware is released, so a throwing factory leaves `Backend() == "none"`, `Submit()` false (which makes the session request a keyframe) and the last picture on screen rather than one null dereference. One mutex serialises `Submit` (session thread), `TakeFrame` (playback thread) and `Backend`, and the decoder's own `needs_idr_` gate is `std::atomic<bool>`, so no unlocked state is shared between the worker and `Submit` | **Implemented and host-tested** (`tests/decoder_fallback_test.cpp`, also clean under ASan/UBSan and TSan, and re-tested by an independent two-thread harness). Frames already handed to playback own their pixels, so releasing the hardware decoder cannot leave a dangling buffer, and a picture the hardware finished is delivered before the switch |
| NV12 to frame conversion | `Convert()` uses the software path's `sws_getCachedContext` with `AV_PIX_FMT_BGRA`, so both backends hand playback the same packed layout | **Implemented**: the earlier hardware path emitted RGBA, which would have swapped red and blue |

## Other components

| PSBox | LunaONE | Decision |
| --- | --- | --- |
| `src/stream/stream_session.cpp` reconnect/backoff | `app/src/stream/ReconnectPolicy.hpp`: five attempts with four backoff delays (1, 2, 4, 8 s; a fifth failure is final), applied in `app/ps4/playback.hpp` around a whole `LunaStreamSession`, stopped with `Stop(true)` before a retry | **Implemented in the PS4 driver only.** `LunaStreamSession` itself is unchanged, so the Windows/macOS/Android/GTK drivers do **not** inherit the retry; moving it into the session is the next step, not a claimed win |
| `src/stream/stream_session.cpp`, `h264_receiver.cpp`, `rtcp_reporter.cpp`, `wifi_filler.cpp` | `app/src/webrtc/luna_stream_session.cpp`, `third_party/libpeer` | **Keep ours** (Amazon signaling is ours); borrow RTCP pacing ideas only after a playable stream |
| `src/media/audio_out_ps4.cpp`: `sceAudioOut`, 512-frame granularity, silence on underrun | `app/ps4/audio.hpp` uses `sceAudioOut` too | **Keep ours**, adopt the underrun-silence buffer sizing |
| `src/input/controller_ps4.cpp`: `scePadReadState`, deadzone | `app/ps4/controller.hpp` (DualShock 4 verified in alpha 5) | **Keep ours**; PSBox's deadzone table is a small UX improvement |
| 720p/1080p `sceVideoOut` path | `app/ps4/video_out.hpp` 720p BGRA text UI | **Keep ours** |
| `ps4/compat` shims for missing socket/poll symbols | `app/ps4/ps4_abi.h`, `app/ps4/dns.c`, direct libkernel calls | **Keep ours**: no shim set needed; add a fallback only for a symbol that is actually missing |
| `tools/ps4`, PKG with SFO version | `app/ps4/package.sh`, `PkgTool.Core pkg_validate`, CI release pipeline | **Keep ours** |

## Open items, in order

1. Console evidence. The log lines are `decoder_selected backend=sceVideodec2`,
   `decoder_hardware profile=... level=... dpb=4 frame_slots=6`,
   `decoder_frame format=...`, and `decoder_switch ... reason=...` if it falls back.
   Without a console run, none of the hardware path is runtime-verified.
2. Re-create the decoder on an SPS change (`reconfigureForSps` in PSBox), so a
   resolution change does not have to end in a software fallback.
3. Move stream reconnect into `LunaStreamSession` so every driver inherits it.
4. HTTP keep-alive and TLS session reuse on the native transport.
5. The two decoders still duplicate the queue/generation/needs-IDR worker; a
   shared `DecodeQueue` would remove about eighty lines.
