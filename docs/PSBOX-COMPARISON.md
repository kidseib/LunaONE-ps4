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
| Hardware video decoder | `src/media/hw_decoder_ps4.cpp`: `sceVideodec2` compute queue, decoder memory, depth-2 pipeline, four profile/level presets, reset-and-wait-for-IDR | **New** `app/src/stream/Ps4VideoDecoder.cpp` behind `lunanx::video::VideoDecoder` (`Submit`/`TakeFrame`/`Backend`), selected by `CreateVideoDecoder(fps)` in `app/src/stream/VideoDecoder.cpp`; NV12 to RGBA through the existing sws path | **Implemented, build-verified only**: compiled and linked into the PS4 executable (the sources compile through `playback.hpp`, since `main.cpp` is the only inclusion; `-DLUNAONE_PS4_VIDEODEC2` and `-lSceVideodec2` are unconditional in the toolchain). Not yet run on a console | build done, runtime open |
| Stream recovery | `src/stream/stream_session.cpp` reconnect/backoff | `app/src/stream/ReconnectPolicy.hpp` (1/2/4/8 s, five attempts) applied in `app/ps4/playback.hpp` around a whole `LunaStreamSession`, which is now stopped with `Stop(true)` before a retry so the abandoned remote session cannot collide with the new one | **Implemented in the PS4 driver only**: `LunaStreamSession` itself is unchanged, so the Windows/macOS/Android/GTK drivers do not inherit it. Exposed by the audit and stated here rather than implied | PS4 done, shared driver open |
| Native HTTP/Mbed TLS | `src/net/http.cpp`: sockets + Mbed TLS, `setNoSigpipe`, bounded bodies, TLS session reuse, keep-alive | `app/src/core/native_https.cpp`: sockets + Mbed TLS 3.6.7, verify-required, `x-amzn-errortype`, `body:short`, chunked, redirect rules | **Keep ours as primary** (hardware-verified, carries Amazon semantics). Still worth adopting: HTTP keep-alive for catalog bursts and TLS session reuse | next |
| Pipe/socketpair limits | `ps4/patches/libjuice.patch`: `pipe()` unusable, so libjuice binds an optional UDP loopback interrupt socket with `bind_address = NULL` and caps its poll at 50 ms | `native_https.cpp` never needs a pipe; curl 27 was traced to `Curl_wakeup_init` | **Reference only**: confirms the diagnosis. Any future poll loop must cap its timeout and tolerate a missing interrupt socket | reference |
| libdatachannel / libjuice | `ps4/patches/libdatachannel.patch`, `libjuice.patch` | LunaONE uses libpeer + Mbed TLS for DTLS/SRTP | **Not applicable**: patching a library we do not link would be a rewrite | n/a |
| WebRTC transport | `src/stream/stream_session.cpp`, `h264_receiver.cpp`, `rtcp_reporter.cpp`, `wifi_filler.cpp` | `app/src/webrtc/luna_stream_session.cpp`, `third_party/libpeer` | **Keep ours** (Amazon signaling is ours); borrow RTCP pacing ideas only after a playable stream | next |
| Audio output | `src/media/audio_out_ps4.cpp`: `sceAudioOut`, 512-frame granularity, silence on underrun | `app/ps4/audio.hpp` uses `sceAudioOut` too | **Keep ours**, adopt the underrun-silence buffer sizing | low |
| Controller input | `src/input/controller_ps4.cpp`: `scePadReadState`, deadzone | `app/ps4/controller.hpp` (DualShock 4 verified in alpha 5) | **Keep ours**; PSBox's deadzone table is a small UX improvement | low |
| Rendering | 720p/1080p `sceVideoOut` path | `app/ps4/video_out.hpp` 720p BGRA text UI | **Keep ours** | n/a |
| Compatibility headers | `ps4/compat` shims for missing socket/poll symbols | `app/ps4/ps4_abi.h`, `app/ps4/dns.c`, direct libkernel calls | **Keep ours**: no shim set needed; add a fallback only for a symbol that is actually missing | low |
| Packaging | `tools/ps4`, PKG with SFO version | `app/ps4/package.sh`, `PkgTool.Core pkg_validate`, CI release pipeline | **Keep ours** | done |

## Open items, in order

1. Verify the hardware decoder on a console. The log lines are
   `decoder_selected backend=sceVideodec2`, `decoder_hardware profile=... level=...`,
   or `decoder_fallback reason=...` when it cannot open. If a title negotiates a
   format other than NV12, `Convert()` has no path for it yet.
2. Fall back to the software decoder after a successful open if every unit keeps
   erroring: today the hardware path resets and waits for an IDR instead of
   switching, so a decoder that opens but cannot decode leaves a frozen picture.
3. Frame-ring depth: the ring has four buffers while `maxDpbFrameCount` is four;
   PSBox keeps six and tracks in-flight buffers. Worth doing with (2).
4. Move stream reconnect into `LunaStreamSession` so every driver inherits it.
5. HTTP keep-alive and TLS session reuse on the native transport.
