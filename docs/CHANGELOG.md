# Changelog

Every entry states what was verified and where. A package that has not run on a
console is not "working"; it is "builds and validates".

## alpha.7 — runtime diagnostics

Package `LunaONE-PS4-alpha.7.pkg` (built by CI from `ps4-port`), checksum next to
it in the release as `LunaONE-PS4-alpha.7.pkg.sha256`. The locally built package
for this source hashes to
`fe6d53e4e32d91ea30d1c7ced07d45bcff00b09ac9c849d189791a9ac9c8476b` in the first
build of this source; the build that fixed the self-check's line truncation and
the dead-heap screen hashes to
`98224450f389d9ae01e9550b2ccfa84d55ca6da944e80c2d326736d8f6352b54`. The CI
package is rebuilt from the same sources and its own `.sha256` is authoritative.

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

Boot, 720p text UI, `/data/lunaone`, DualShock 4 input, `sceNetInit`, NetCtl and
`psa_crypto_init` verified on hardware. The first HTTPS request failed with
`curl 27`.
