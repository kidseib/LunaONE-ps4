# PSBox comparison: what LunaONE reuses, adapts and keeps its own

Reference: [RafaelNGP/psbox-cloud-gaming](https://github.com/RafaelNGP/psbox-cloud-gaming),
a working native PS4 cloud-gaming client. Read at source level for this
comparison; every entry names the file examined and the decision taken.

**Licensing.** PSBox is GPL-3.0-or-later (`cmake/ps4.toolchain.cmake` header),
LunaONE is GPL-3.0-only. GPLv3 is one of the licenses PSBox offers, so a
GPL-3.0-only combined work is permitted; the choices are compatible. Any copied
or adapted code keeps its copyright notice and is recorded in
`THIRD_PARTY_NOTICES.md`; PSBox's own dependencies (libdatachannel, libjuice,
FFmpeg, Mbed TLS) are checked separately below and are not inherited by reading
PSBox.

| Area | PSBox (file) | LunaONE equivalent | Decision | Priority |
| --- | --- | --- | --- | --- |
| Toolchain, ABI patches | `cmake/ps4.toolchain.cmake`: rewrites `pthread_*attr_t` in OpenOrbis `alltypes.h` from `unsigned __attr` to `void *__attr` | `cmake/PS4-openorbis.cmake`, `app/ps4/ps4_abi.h` already corrects 32-bit `mode_t`/`struct stat` | **Adapted and shipped in alpha 9**: same idempotent rewrite at configure time. Same class of bug, same fix | done |
| Compatibility headers | `ps4/compat` shims for missing sockets/poll symbols | `app/ps4/ps4_abi.h`, `app/ps4/dns.c`, direct libkernel calls | **Keep ours**: LunaONE does not need the shim set; borrow individual fallbacks only if a symbol is missing | low |
| Native HTTP/Mbed TLS | `src/net/http.cpp` (37 KB): sockets + Mbed TLS, `setNoSigpipe`, bounded bodies, TLS session reuse, HTTP/1.1 keep-alive | `app/src/core/native_https.cpp` (31 KB): sockets + Mbed TLS 3.6.7, verify-required, `x-amzn-errortype`, `body:short`, chunked, redirect rules | **Keep ours as primary** (it is hardware-verified on this firmware and carries Amazon semantics). Adopt two PSBox ideas next: HTTP keep-alive for catalog bursts and TLS session reuse | high |
| Pipe/socketpair limits | `ps4/patches/libjuice.patch`: `pipe()` is unusable, so libjuice's poll registry binds an optional UDP loopback socket with `bind_address = NULL` and caps the poll timeout at 50 ms | `native_https.cpp` never needs a pipe; curl 27 was traced to exactly this (`Curl_wakeup_init`) | **Reference only**: confirms the diagnosis. Any future WebRTC poll loop must cap its timeout and tolerate a missing interrupt socket | reference |
| libdatachannel / libjuice | `ps4/patches/libdatachannel.patch`, `libjuice.patch` | LunaONE uses libpeer + Mbed TLS for DTLS/SRTP, not libdatachannel | **Not applicable**: patching a library we do not link would be a rewrite. The patches are a checklist if LunaONE ever moves to libdatachannel | n/a |
| WebRTC transport | `src/stream/stream_session.cpp`, `h264_receiver.cpp`, `rtcp_reporter.cpp`, `wifi_filler.cpp` | `app/src/webrtc/luna_stream_session.cpp`, `third_party/libpeer` | **Keep ours** (Amazon signaling + SDP are ours); borrow `wifi_filler`/RTCP pacing ideas only after first playable stream | medium |
| Hardware video decoder | `src/media/hw_decoder_ps4.cpp` (29 KB): `sceVideodec` H.264 path with explicit queue depth and DMA buffers | LunaONE has a software decoder path (`app/src/stream/SoftwareDecoder.hpp`) | **Adapt next**: the decoder API sequence (create → attribute → queue → output) is exactly what LunaONE needs for a hardware path; GPL-3.0-or-later, so either adapt with attribution or implement from the SDK headers | high (after playable stream) |
| Audio output | `src/media/audio_out_ps4.cpp` (3.6 KB): `sceAudioOut`, 512-frame granularity, silence on underrun | `app/ps4/audio.hpp` uses `sceAudioOut` too | **Keep ours**, adopt the underrun-silence buffer sizing | low |
| Controller input | `src/input/controller_ps4.cpp` (10 KB): `scePadReadState`, per-controller handles, deadzone | `app/ps4/input` (DualShock 4 verified in alpha 5) | **Keep ours**; PSBox's deadzone table is a small UX improvement | low |
| Threads and stacks | `src/platform/ps4/platform_ps4.cpp`: wraps `pthread_create`, defaults new threads to a **1 MB** stack, tries libkernel `pthread_create` via `dlsym` before `scePthreadCreate` | LunaONE uses `std::thread` with the toolchain default throughout (`library_scene`, `SoftwareDecoder`, `luna_stream_session`, `audio`) | **Adapt next**: set an explicit 1 MB stack for worker threads, because the default is small on Orbis and decode/WebRTC threads are the largest stacks | high |
| Rendering | PSBox draws with the same 720p/1080p video-out path | `app/ps4/render.*` uses `sceVideoOut` with a 720p text UI | **Keep ours** | n/a |
| Connection recovery | `src/stream/stream_session.cpp` reconnect/backoff, `net_diag.cpp` counters | LunaONE has catalog/search retries; stream recovery is minimal | **Adapt medium term** | medium |
| Packaging | `tools/ps4` scripts, PKG with SFO version | `app/ps4/package.sh`, `PkgTool.Core pkg_validate`, CI release pipeline | **Keep ours** (already automates release, checksum, commit id) | done |

## What this comparison changed in alpha 9

- **Shipped:** the OpenOrbis pthread-attribute ABI correction in
  `cmake/PS4-openorbis.cmake`, credited to PSBox.
- **Shipped earlier in alpha 9:** native transport as the PS4 transport for
  every call site, response fidelity (`x-amzn-errortype`, `body:short`, strict
  chunked/redirect), native download and latency, self-check verdicts.
- **Recorded, not yet implemented:** 1 MB worker-thread stacks; hardware H.264
  decoder via `sceVideodec`; HTTP keep-alive/TLS session reuse; stream recovery
  backoff. Each has a named PSBox file above and a LunaONE insertion point.

## Reuse rules applied

1. Platform behaviour is learned from PSBox; Amazon protocol code stays ours.
2. Nothing Xbox-specific is imported: no endpoints, tokens, signaling or
   session semantics.
3. Adapted code keeps the upstream notice and is listed in
   `THIRD_PARTY_NOTICES.md`.
4. Certification (Sony) and GPL corresponding-source obligations are unaffected
   because PSBox adds no new dependency to LunaONE's tree.
