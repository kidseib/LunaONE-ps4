# Progress report - decoder, stacks, reconnect (post-alpha.9)

Source at the time of writing: `7d46a0b` (decoder + reconnect), `cdf9bd3`
(changelog history), `2b97f6b` (1 MB thread stacks, CI green).

## Landed

### 1 MB worker-thread stacks (PS4)

`app/ps4/dns.c` defines `__wrap_pthread_create`; `cmake/PS4-openorbis.cmake`
links with `--wrap=pthread_create`. Threads created without their own attribute
set get a 1 MB stack - which covers libpeer's and FFmpeg's internal threads - and
a caller that sets attributes keeps them. The first attempt used the GNU driver
spelling `-Wl,--wrap=...` against `ld.lld` directly; `2b97f6b` corrects it and
**CI builds and packages that commit successfully**. Desktop builds are
unaffected because the wrapper lives in the PS4-only source.

### Hardware H.264 decode (PS4)

`lunanx::video::VideoDecoder` is the interface playback now holds
(`Submit`/`TakeFrame`/`Backend`). `CreateVideoDecoder(fps)` tries
`CreatePs4VideoDecoder(fps)` and falls back to the software decoder, logging
`decoder_selected backend=...` either way; the software path is still the
desktop default and still the PS4 fallback.

`app/src/stream/Ps4VideoDecoder.cpp` implements the hardware path: libSceVideodec2
compute queue, decoder memory, four profile/level presets (High 4.2, High 5.1,
High at a 1080 coded height, then Constrained Baseline 3.1 - the profile
LunaONE actually offers first), depth-2 pipeline, direct-memory input and frame
rings, reset-and-wait-for-IDR on a bad unit, and NV12 to RGBA through the same
sws call the software decoder uses. Adapted from PSBox with its notice kept.

What Luna negotiates: `luna_stream_session.cpp` offers Constrained Baseline by
default (High only when the preference asks for it) and parses
`profile-level-id` from the answer into the journal (`video_codec` line), so the
console log states the negotiated profile. The preset list decodes either
profile; the coded size covers 720p and 1080p without a re-create.

### Bounded reconnect

`lunanx::stream::ReconnectDelay(attempt)` = 1, 2, 4, 8, 15 s; five attempts.
`Play()` re-creates the whole `LunaStreamSession` between attempts - the peer
connection is the unit that died - and logs `stream_reconnect attempt=...
 delay_ms=... reason=...`. The user's exit chord and an audio failure stop
immediately. Verified on the host as a pure function; the policy is header-only
so a desktop driver can adopt it without linking new code.

## Documentation

`docs/CHANGELOG.md` again carries alpha.5 through alpha.9; the alpha.9 section is
unchanged and the earlier sections are restored verbatim.

## Verified

- Host: decoder interface and factory compile (the FFmpeg headers needed by the
  software decoder are not installed on the build host, so only the PS4 job
  compiles those two files); `ReconnectDelay` prints 1000/2000/4000/8000/15000.
- CI: `2b97f6b` green (link + package with the wrap). CI for `7d46a0b` is the
  build that compiles `Ps4VideoDecoder.cpp` for the first time.

## Not verified

- No console run: `sceVideodec2` opening, decoding and presenting is unproven on
  hardware until the log shows `decoder_selected backend=sceVideodec2` and
  `first_video_presented` with that backend.
- Whether the OpenOrbis SDK used by CI ships `libSceVideodec2`; if it does not,
  the build compiles the stub and the log says
  `decoder_fallback reason=libSceVideodec2_unavailable` - visible, not silent.
- Reconnect on a real dropped session (the trigger needs a server-side drop).
