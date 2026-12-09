# Changelog

Every entry states what was verified and where. A package that has not run on a
console is not "working"; it is "builds and validates".

## alpha.12 — the playback crash is staged, recoverable, and no longer timed by a broken clock

Package `LunaONE-PS4-alpha.12.pkg`, built by CI from `ps4-port`. **Not yet run on
a console.** Alpha 11 *was*: firmware 14.020.001 with GoldHEN, installation,
startup, the US marketplace, authentication, registration, credential saving, the
Luna token, player login and the 74-game catalog all passed. Selecting a game
ended the process.

### Diagnosis

- **The last step that completed was the audio device; the next statement is
  decoder creation, and nothing from it appeared.** The journal's last two lines
  are `playback_start` and `audio_ready`; in the Alpha 11 order the following
  statement in `app/ps4/playback.hpp` is `CreateVideoDecoder`, and neither
  `decoder_ready` nor any error followed. A native fault in a firmware call or a
  thread it starts cannot be caught by C++, which is why the log ends without an
  exception or a shutdown line. This does not by itself exclude an asynchronous
  fault in the audio worker, which Alpha 11 started before the decoder; Alpha 12
  creates the decoder first, so the same window now contains decoder code only.
- **LunaONE was missing two things PSBox does before its first decoder call.**
  PSBox (`src/media/hw_decoder_ps4.cpp`, GPL-3.0-or-later, adapted under
  GPL-3.0) loads the VIDEODEC2 sysmodule and its internal worker module first,
  and allocates the CPU-visible decoder pools in Onion memory, keeping Garlic
  only for the GPU pool. LunaONE called `sceVideodec2QueryComputeMemoryInfo`
  with no module bring-up and mapped every pool write-combined. Both are now
  adopted, with PSBox's notice kept in the file header.
- **The console's `std::chrono::steady_clock` does not advance with real time.**
  Request 31 in the Alpha 11 journal began at 04:09:32.635 and ended at
  04:10:47.655 - 75.0 s - and reported `elapsed_ms=11`. The journal's own
  timestamps come from `std::chrono::system_clock` and advanced correctly.
  This is the same fault that stalled Alpha 10's poll loop; Alpha 11 removed it
  from authentication only. Every streaming deadline was still written against
  it: TLS/connect timeouts, region latency ranking, session provisioning,
  keyframe retries, decoder queue age and the audio jitter hold.

### Fixed

- **Playback is a staged sequence with before/after breadcrumbs.**
  `stream/PlaybackStartup.hpp` runs renderer, decoder, audio (then session and
  start) in order, logs `playback_stage stage=... phase=begin|end|failed|cleanup`
  and, on failure, undoes every completed step in reverse. The console cannot
  catch a native fault, so each risky decoder call also writes its name to
  `playback-stage.txt` before it and clears it after; `decoder_module`,
  `decoder_compute_query`, `decoder_compute_alloc`, `decoder_compute_queue`,
  `decoder_query`, `decoder_memory`, `decoder_create`, `decoder_inputs`,
  `decoder_frames` are all named in the journal (`decoder_stage`) and on disk.
  The first firmware decode is bracketed the same way as
  `decoder_first_decode`, and the marker stays until a picture comes out: the
  call after creation is the next place that can kill the process, and a marker
  that was cleared as soon as the call returned would learn nothing.
- **A crash no longer repeats forever, and an old one no longer counts.** On
  the next start the marker is read, logged as
  `playback_crash_recovered stage=... count=N`, and a decoder-stage crash
  switches the install to software decoding
  (`playback_safe_mode decoder=software`), so the console can play without a
  menu the tester cannot reach. The record is reset when the first video frame
  is presented. A marker that carries a different build identity is reported as
  `playback_crash_stale` and dropped instead of escalated, so Alpha 11's decoder
  crash cannot force software decoding in this build - which changed that path.
- **Selectable diagnostic modes.** Square on the catalog cycles automatic /
  hardware-only / software-only and saves it. Software never loads
  libSceVideodec2, so a console whose hardware path is the fault can still play;
  hardware-only reports a clear failure instead of quietly using software.
- **Local playback self-tests, with no Amazon involved.** The self-check now
  runs, after its existing network probes, `playback render` (colour bars
  through VideoOut), `playback decoder software` and `playback decoder
  hardware` (both decode a bundled 128x72 red IDR and verify the picture and a
  pixel) and `playback audio` (200 ms tone on the same device and grain size the
  stream uses). Each stage writes the crash marker first, so a fault inside one
  is named on the next boot. The stream is generated for LunaONE
  (`stream/SelfTestStream.hpp`), not copied, and the hardware stage is skipped
  in software safe mode rather than re-entering the path that crashed.
- **The console's broken monotonic clock is repaired at the libc boundary.**
  `app/ps4/dns.c` now provides `__wrap_clock_gettime` (linked with
  `--wrap=clock_gettime`): the monotonic family - `CLOCK_MONOTONIC`,
  `_RAW`, `_PRECISE`, `_FAST` and `CLOCK_UPTIME*` where the headers define
  them - is served from `CLOCK_REALTIME`, clamped so it never moves backwards,
  with `EINVAL` for a null result pointer instead of a silent `-1`. TLS/connect
  timeouts, region latency, session provisioning, keyframe retries, decoder
  queue age, the audio jitter hold and UI animation are all written against
  `std::chrono::steady_clock`, so repairing the symbol repairs every one of them
  at once, instead of relying on each call site being found.
- **One clock, also as a type.** `core/platform_clock.hpp` applies the same rule
  explicitly: the wall clock on PS4, clamped, and `steady_clock` on the host.
  Playback progress, the decoder queue age and the self-tests name it directly,
  and its host tests cover monotonic advance, expiry and sub-millisecond
  resolution.
- **The self-check says which clock moved.** `clock platform` (a 250 ms sleep
  measured by `PlatformClock`, verdict) and `clock monotonic` (the same sleep
  measured by `std::chrono::steady_clock`, evidence) sit next to the existing
  `clock steady` probe, so the console report shows whether the wrapper took
  effect without needing the journal.
- **A reset asks for a keyframe.** A decoder reset (queue overflow, decode
  error) used to leave the keyframe gate closed, so the next unit was a delta
  frame that failed and reset again; it now requests an IDR, and an access unit
  larger than the input slot is counted and named once
  (`decoder_unit_too_large`) instead of disappearing.
- **A failing play returns to the catalog with the reason.** The message names
  the stage (`Playback could not start (decoder): ...`), the journal records
  `playback_init_failed stage=... reason=...`, and all partially created objects
  are released by the sequencer's reverse cleanup.

### Verified here

- Host: 24/24 `ctest` pass, including three new tests:
  `playback_startup` (decoder-before-audio order, failure isolation, reverse
  cleanup, thread-start failure, throwing undo, observer events),
  `playback_stage` (marker survives, consecutive count, stage change, stale-build
  drop, reset, normalisation) and `platform_clock` (monotonic advance,
  expired/future deadlines, sub-millisecond resolution).
- PS4: CI cross-compiles the app and builds the PKG; that is a build result,
  not gameplay.

### Not verified

No physical console ran Alpha 12. The root cause of the Alpha 11 crash is a set
of evidence-backed candidates (missing module bring-up, write-combined decoder
memory), not a reproduced fault: the staged markers are what will name the exact
call on the next run. Gameplay, catalog-to-stream transition and audio are only
claimed after `first_video_presented` appears on hardware.

## alpha.11 — activation polling starts with the code, independent of the console clock

Package `LunaONE-PS4-alpha.11.pkg`, built by CI from `ps4-port`. **Not yet run on
a console:** Alpha 10 installed and launched on firmware 14.020.001, but its
activation screen stalled.

### Fixed

- **The poll never started because its clock never reached the first
  deadline.** Alpha 10 waited for a `std::chrono::steady_clock` deadline before
  its first `/auth/register` request. The console journal shows zero polls and
  no HTTP request between `device_code_received` at 02:17:47 and
  `device_code_cancelled` at 02:21:14, while Circle was still detected inside
  that wait. Every poll delay is capped at 60 s, so a clock that advanced
  normally would have produced a request; the clock was frozen or advancing at
  the wrong rate. The wait is now counted in 100 ms sleeps
  (`device_code_pacing.hpp`), checks cancellation each tick, and never reads a
  clock.
- **The first poll is immediate.** The code on screen and the first registration
  request now happen together, then each Amazon interval; approval can no longer
  sit unseen behind a delay. A `slow_down` reply is classified as a retry with a
  longer delay instead of a refusal, so a server that wants the first poll later
  does not abort an otherwise valid sign-in.
- **The screen shows liveness.** Elapsed seconds and the attempt number update
  every second while waiting, and the remaining minutes count down; a long
  backoff no longer looks like the Alpha 10 freeze.
- **Cancellation and expiry are explicit.** Circle wins before a request, no
  new poll starts once the code's lifetime is used up, and transport failures
  are journalled (`device_code_poll_error`) instead of disappearing. The
  lifetime is reduced by the tick waits and by wall-clock time spent inside a
  request, so a slow request cannot silently overrun it. The poll request now
  times out in 5 s connect / 10 s total (was 10/20), so a dead connection
  cannot freeze the code screen for 20 s before the heartbeat resumes.
- **Every self-check verdict has its own event name** (`selfcheck_<label>`),
  ending the bare `event=selfcheck` lines. A repeated label gets a numeric
  suffix instead of merging two checks under one event. Two probes were added:
  `clock steady` (`steady_ms` vs `wall_s`) and `poll pacing` (the real 100 ms
  sleep path, one second of wall time and the per-second callback). A frozen or
  wrong-rate clock, and a broken sleep, now show up in the self-check instead of
  being inferred from a stalled sign-in.
- **The poll evidence survives the PS4 journal.** PS4 diagnostics previously
  persisted detail only for the `ps4` and `http` categories; every `auth` line
  would have been written as a bare event name with no attempt, status or
  timing. `auth` is now an explicit safe category in one shared policy, and the
  transport-error line records only `error=transport`, never exception or
  server text. A host test pins the category policy.
- **The public-log self-check agrees with HTTP logging.** The readable journal
  rejects any `://`, but every HTTP operation line wrote `url=https://...`, so
  a self-check run after a request reported `public log file ... url=1` and
  failed. HTTP detail now uses a scheme-free host and path
  (`SanitizeRuntimeEndpoint`), and a host test pins the shape. The readable
  copy still keeps the endpoint and status while containing no URL.

### Verified here

- Host tests: 22/22, including a no-clock sign-in orchestration test that
  displays the challenge, polls immediately, crosses a 60 s interval as 600
  injected ticks, and returns the approved registration, plus pacing tests for
  tick counts, cancellation and the once-a-second countdown. This exercises
  `AmazonAuth::SignInWithCode`, the function the PS4 sign-in screen calls. The
  screen and controller predicate are not host-testable. `Save`/`Load` and the
  Luna catalog fetch have separate host tests, but their end-to-end sequence
  after this approval callback remains part of the console checklist.
- No authentication, catalog or gameplay success is claimed from these mocked
  tests, and the timing probes are the only proof of the console clock and
  sleep until hardware runs. `docs/ALPHA11-CONSOLE-CHECKLIST.md` is the
  hardware procedure.
- Amazon device identity audit: the inherited flow presents an Audible iOS
  device type and is not an officially supported Luna client; it does not
  bypass Amazon's approval, but it is unofficial and may be prohibited. See
  `docs/AUTH-IDENTITY.md`.

## alpha.10 — the Amazon country is chosen, United States by default

Package `LunaONE-PS4-alpha.10.pkg`, built by CI from `ps4-port`; the release
names the exact source commit and ships it as `build-commit.txt`. Alpha 9
launched on firmware 14.020.001 and reproduced the French default.

### Fixed

- **A fresh install signed in to Amazon France.** The market table lists France
  first, the country picker started at index 0 and `FindAmazonMarket("")`
  returned the first row, so a US player got `amazon.fr/code` and a French
  device registration. `DefaultAmazonMarket()` is amazon.com, the picker opens
  on the saved device's country, then the saved preference, then the United
  States, and an unknown value no longer falls back to France.
- **The country is kept and changeable.** The first screen offers a country
  change before an account exists, the saved-account screen offers it after;
  the choice is written to the playback settings and reused on the next
  launch, so a wrong country does not need a reinstall. Circle in the picker
  backs out without saving anything, and a saved account's country change is
  non-destructive: the working device is only replaced after the new sign-in
  is approved and saved, so a cancelled or failed change keeps it.
- **The whole US flow follows the country.** codepair and registration use
  `api.amazon.com`, the activation page is `www.amazon.com/code`, cookies are
  for `.amazon.com`, and token refresh, deregistration, the Luna origin and the
  proxy region derive from the same market row; only the codepair URL was
  never the problem.
- **A saved device Amazon refuses is recoverable.** `SignInRequired` from the
  stored account erases the device data and returns to the country picker
  instead of ending the app with `application_error`.
- **Sign-in errors are actionable and in English.** Cancellation, expiry,
  refusal and an incomplete response each say what happened and what to do,
  then return to the saved account or the country picker instead of ending the
  app; `SetUiLanguage("en")` now runs before the first request.

### Added

- Sanitised auth diagnostics: `codepair_ready` (market and hosts),
  `device_code_poll` (attempt, outcome, status), `device_code_expired`,
  `device_code_cancelled`, `device_signin_failed` and `saved_signin_rejected`,
  and `market_selected` now also records `saved=1|0`. No code, token or cookie
  is formatted into a line.
- Self-check lines `auth default market`, `auth markets` and `auth us
  endpoints`, next to the `native amazon codepair` probe.
- `tests/amazon_market_test.cpp`: default region, unknown-value fallback,
  marketplace switching, the US endpoints end to end, polling progress, polling
  classification and token persistence through `Save`/`Load`/`Erase`.

### Unchanged on purpose

- Native HTTPS with mandatory certificate and host-name verification, the
  hardware H.264 decoder, the software fallback and the stream driver are not
  touched.
- `/data/lunaone` stays `0700`; no credential is written to a log or a public
  file.

### Verification

- Host suite (including the new market test), PS4 cross-build, `pkg_validate`,
  package and checksum run in CI.
- **Not verified on a PS4.** Authentication and gameplay are unverified until
  the Alpha 10 console run.

## alpha.9 — the application uses the verified transport

Package `LunaONE-PS4-alpha.9.pkg`, built by CI from `ps4-port`; the release
names the exact source commit and ships it as `build-commit.txt`. Alpha 8's
hardware results (firmware 14.020.001) are in `docs/ALPHA9-FINDINGS.md`.

### Fixed

- **libcurl is no longer in the application's request path on PS4.** Hardware
  showed `curl_multi_init()` returning null and every curl transfer failing
  with 27 in 0 ms, while the native transport answered the real codepair (200,
  415 bytes, `tls=0`). `HttpClient::Request` now returns the native response and
  never calls `curl_easy_perform`; `Get`, `Post`, sign-in, registration polling,
  token refresh, catalog, artwork and session creation all travel that path.
  Desktop builds keep libcurl untouched.
- **Native response fidelity.** `x-amzn-errortype` is preserved; a body shorter
  than `Content-Length` is `body:short` rather than a successful partial JSON;
  chunked and redirect handling stay strict; bodies are bounded per caller;
  `DownloadToFile` and `MeasureTcpHandshakeLatencyMs` are implemented on the
  native transport with a cancel check and no leftover file.
- **The self-check stopped calling libcurl failures networking failures.**
  `curl_multi_init`, the wakeup primitives, the transfers and the setopt codes
  are informational when they fail and pass when they work; `transport native`
  is printed first and `auth stages` names how far sign-in can go.
- **`lines=` was a boolean.** The readable-log verifier printed
  `has_journal_line ? 1 : 0`, which read as "one line" on a 13 KB file. It now
  counts records over the whole 512 KiB cap, scans the entire file for URLs and
  token fields, and reports `lines=` with `scanned=`.

### Unchanged on purpose

- Certificate and host-name verification stay mandatory in the native transport.
- `/data/lunaone` stays `0700`; the public copy stays `0755`/`0644`, carries no
  token, URL query or body, and nothing is deleted.
- Streaming, decoding, audio and input are untouched.

### Verification

- Host: live codepair 200, HTTP/HTTPS 200, wrong-host certificate refused,
  `body:short`/`parse:chunk`/`errtype` against a local server.
- CI: host suite, PS4 cross-build, `pkg_validate`, package and checksum.
- **Not verified on a PS4.**

## alpha.8 — native HTTPS transport

Package `LunaONE-PS4-alpha.8.pkg`, built by CI from `ps4-port`; the `.sha256`
next to it in the release identifies it. The alpha 7 hardware results (firmware
14.02) and the reasoning are in `docs/ALPHA8-FINDINGS.md`.

### Fixed

- **`curl 27` is not an allocation.** Every libcurl transfer - including a
  connect-only socket test - returned `CURLE_OUT_OF_MEMORY`, status 0, in 0 ms,
  with an empty error buffer, while `malloc` (128 MB), `mmap`, DNS, entropy, the
  CA parse and 170 cipher suites all passed. In curl 8.23.0
  `curl_easy_perform` returns that code when it cannot create its implicit multi
  handle, and `Curl_multi_handle` fails on `Curl_wakeup_init()` - a pipe or
  socketpair it needs for `curl_multi_wakeup`, which this application never
  calls. The reported "out of memory" was an initialisation failure mapped to
  OOM, before any socket existed.
- **Sign-in has a transport that does not use libcurl.**
  `app/src/core/native_https.cpp` speaks HTTPS over BSD sockets with the Mbed TLS
  already in the package, with `MBEDTLS_SSL_VERIFY_REQUIRED` and host-name
  verification against the shipped CA bundle. `HttpClient` keeps curl first and,
  on the PS4 build, retries a failed request on the native transport, logging
  `https_curl_failed_native_used` with both results.
- **The readable log is really readable now.** Alpha 7 asked for `0755`/`0644`,
  but both modes pass through the title's umask and a `077` umask produces
  `0700`/`0600` - a directory no other process can enter, which is why FTP could
  not see the file. The intended modes are applied with `sceKernelFchmod`, and
  the file is verified by reopening it, checking mode and owner, and reading
  journal lines back (the self-check line `public log file`). The 512 KiB
  rotation recreates the file, so the new descriptor is `fchmod`-ed too.
- **A redirect cannot downgrade or carry credentials.** The native transport
  refuses an `https` to `http` redirect and drops `Authorization`/`Cookie` when
  the host changes.
- **A closed connection no longer ends the process.** Sockets are opened with
  `SO_NOSIGPIPE` and written with `MSG_NOSIGNAL` where the platform defines it,
  the PS4 crash mode GMCA's release notes record.

### Added

- Self-check lines that identify the failing curl initialisation on the console:
  `pipe`, `socketpair af_unix`, `loopback tcp` (the three wakeup backends) and
  `curl multi init` (the public call that returns null).
- Self-check lines for the new transport, independent of libcurl:
  `native tcp api.amazon.com:443` (raw socket), `native https api.amazon.com`
  and `native amazon codepair` - the exact sign-in request.

### Unchanged on purpose

- TLS verification is not relaxed anywhere: the native transport requires a
  verified chain and a matching host name, and libcurl keeps
  `CURLOPT_SSL_VERIFYPEER`/`VERIFYHOST` at 1/2.
- `/data/lunaone` stays `0700`; nothing is deleted and no permission is widened.
- Streaming, decoding, audio and input are untouched.

### Verification

- The native transport, compiled against Mbed TLS 3.6.7 (the packaged version)
  and run on a Linux host, performed the live `create/codepair` request: HTTP
  200 with a device code. `www.amazon.com` returned 200 over HTTPS and over
  plain HTTP, and a certificate for another host was refused (`tls:-0x2700`).
- PS4 cross-build, `pkg_validate` and the host suite run in CI.
- **Not verified on a PS4.** The new self-check lines are the measurement.

## alpha.7 — runtime diagnostics

Package `LunaONE-PS4-alpha.7.pkg`, built by CI from `ps4-port`, with
`LunaONE-PS4-alpha.7.pkg.sha256` next to it in the release. That checksum is the
one to compare: it is generated from the uploaded package and both are also
committed to `ps4-builds/builds/ps4-alpha.7/`. A local rebuild of the same
sources is a different file (the packaging embeds a build time), so compare a
local build against its own `.pkg.sha256`, not against the release's.

### Fixed

- **libc `struct stat` ABI.** OpenOrbis 0.5.4 declares a 32-bit `mode_t`, so its
  `struct stat` is 128 bytes while the PS4 kernel fills in 120, and every field
  after `st_mode` was read eight bytes late (`st_size` read `st_blocks`).
  `app/ps4/ps4_abi.h` narrows `mode_t` and is force-included into every C and C++
  translation unit of the PS4 build by `cmake/PS4-openorbis.cmake`.
  `app_paths.cpp` asserts size 120 and the `st_uid`/`st_size` offsets at compile
  time, and the self-check compares `sceKernelStat` with libc `stat` at runtime.
- **The USB message.** Alpha 6 discarded the `mkdir` result and then labelled the
  following `open` errno `read_only`. The detail now carries
  `mkdir=<kernel code> probe=<errno name>(n) at=<path> root_stat=...`, a
  non-existent path is no longer called read-only, and a mount that refuses
  `mkdir` but accepts files gets the log at its root.
- **`/data/lunaone` was the only log.** It stays `0700` because
  `amazon_device.json` lives there. A second copy with the same redacted lines is
  written to `/data/lunaone-public/ps4-runtime.log` (`0755`, files `0644`) with
  the same 512 KiB rotation, so it can be read over FTP or by another title.
- **Random-module check.** `sceSysmoduleIsLoaded` documents 0 for a loaded module
  and a negative code otherwise, so alpha 6's `< 0` caught a negative result but
  accepted a positive one and discarded the code. Any non-zero result now stops
  boot and the code is logged.
- **Boot memory probes.** Reduced to 1 MiB and 16 MiB so the diagnostic does not
  add pressure to the request it measures. The full ladder is in the self-check.

### Added

- **Self-check before sign-in.** The first screen offers
  `Square: run self-check`. It needs no Amazon account, no writable directory and
  no reachable network, and it probes, in order: firmware, process, loaded
  modules, network control; the allocator (256 × 4 KiB held at once, a
  1/4/16/64/128 MiB `malloc` ladder, 1/16/64 MiB `mmap` with both ends touched,
  an 8 MiB `std::vector`, a thread); filesystem access with both
  `sceKernelStat` and libc `stat`, directory creation, a write/read/delete probe
  in each LunaONE directory and on each visible stick, and the journal; DNS for
  `api.amazon.com`, `www.amazon.com`, `luna.amazon.com`; a TCP connect to
  `api.amazon.com:443`; plain HTTP; HTTPS to `www.amazon.com` and
  `api.amazon.com` against the shipped trust store; the TLS stack (Mbed TLS
  version, record sizes, `psa_crypto_init`, entropy, CA parse, cipher suites);
  libcurl (version, features, `curl_easy_init`); and the exact
  `https://api.amazon.com/auth/create/codepair` POST that sign-in makes first.
- **Paginated viewer.** Page 1 lists failures only and says when more follow;
  Cross/Square page, Triangle reruns, Circle leaves. It draws from memory and
  wraps long lines, so the `err=`, `ip=` and `errno=` tails are never cut.
- **Dead-heap screen.** If 1 MiB cannot be allocated at boot, a static screen
  (no strings, no vectors) says so and offers the self-check before exiting.

### Unchanged on purpose

- No user data is deleted, no file or directory permission is widened, and TLS
  verification is untouched (`CURLOPT_SSL_VERIFYPEER` and `VERIFYHOST` stay at
  1/2, with the bundled CA file).
- Nothing under `app/src/webrtc`, the decoder, the video path or the audio path
  changed. This is a diagnostics release.

### Verification

- PS4 cross-build and `PkgTool.Core pkg_validate` pass; the host suite passes
  (18 tests, including the log-mirror assertions for `ENOENT(2)` and `mkdir=`).
- Compiled-in ABI assertions, checked with the pinned clang for both C and C++.
- **Not verified on a PS4.** No part of alpha 7 has run on a console; the
  self-check output is what would verify it.

## alpha.6 — diagnostics build

USB log mirror, boot diagnostics (firmware, IP, direct memory, TLS record sizes,
curl backend, CA bundle), a reduced CA bundle (7 roots) and 4 KiB outgoing TLS
records. Console result: sign-in failed at `create/codepair` with
`CURLE_OUT_OF_MEMORY` (27), and the USB line read `read_only(2)`.

## alpha.5 — first console run

Boot, 720p text UI, DualShock 4 input, `/data/lunaone`, `sceNetInit`, NetCtl and
`psa_crypto_init` verified on hardware. The first HTTPS request failed with
`curl 27`.
