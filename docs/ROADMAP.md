# LunaONE PS4 roadmap

Status per subsystem. The only status that counts as done is **physically
verified**; `host-tested` means automated tests pass on a PC, `cross-compiled`
means the PS4 binary and package were built and validated. Alpha 8 is the networking
fix: alpha 7's hardware self-check proved the heap, DNS and TLS primitives are
fine and that every libcurl transfer fails with `CURLE_OUT_OF_MEMORY` in 0 ms,
which is curl's multi-handle wakeup failing, not an allocation. Alpha 8 adds a
native socket + Mbed TLS transport, retries failed requests on it, and makes the
readable log verifiably readable.

Current build: **alpha.8** (`LUNAONE_PS4_VERSION`), package `LunaONE-PS4-alpha.8.pkg`.

The `ps4-port` branch builds itself: every push runs the host suite and the
staged cross-build (`tools`, `deps`, `build`, `package`), and a green run
publishes the release `ps4-alpha.8` with the package and its checksum and
commits both to `ps4-builds`. The console checklist that goes with a package is
`docs/CONSOLE-CHECKLIST.md`; the analysis is in `docs/ALPHA8-FINDINGS.md` and
`docs/ALPHA7-FINDINGS.md`.

| Subsystem | Status | Evidence / next action |
| --- | --- | --- |
| Boot, video out, 8×8 UI | physically verified (alpha 5) | 720p framebuffer and text render on hardware |
| Private storage `/data/lunaone` | physically verified (alpha 5) | permissions repaired and checked with `sceKernelFstat` |
| DualShock 4 input | physically verified (alpha 5) | dpad/Cross/Circle/Triangle used in the picker |
| Network init (`sceNetInit`, NetCtl) | physically verified (alpha 5) | country picker reached, `net_init`/`netctl_init` logged |
| Entropy / `psa_crypto_init` | physically verified (alpha 5) | alpha 4 added the random-module budget workaround |
| HTTPS sign-in (`api.amazon.com`) | **fails on hardware** (alpha 5-7); alpha 8 adds a native transport, console verification pending | curl 27 is curl's implicit multi handle failing (`Curl_wakeup_init`), not an allocation; `HttpClient` retries on sockets + Mbed TLS |
| Allocator (musl over flexible memory) | cross-compiled, measured on the console by the self-check | `malloc`/`mmap`/`vector`/`thread` ladder, 4 KiB to 128 MiB |
| libc `struct stat` ABI | cross-compiled; published hardware report of the same defect | `app/ps4/ps4_abi.h` narrows `mode_t`; 120-byte layout asserted at build time and compared at runtime |
| USB diagnostics mirror | host-tested; **hardware shows ENOENT** | `/mnt` is not in a sandboxed title's namespace; alpha 7 names the errno, falls back to the stick's root when `mkdir` is refused, and stops calling ENOENT "read-only" |
| Readable log copy | cross-compiled; alpha 7 file was invisible to FTP (umask) | `/data/lunaone-public/ps4-runtime.log`: modes applied with `sceKernelFchmod`, reopened and verified (self-check `public log file`) |
| Self-check mode + paged viewer | cross-compiled, host-tested formatting | first screen, Square; no account, no filesystem, no network required |
| Error screens / paging | host-tested (text only) | wrapping at 71 columns, 15 lines fit 720 px; needs one console screenshot |
| CA bundle trimming | host-tested | 8,622 B / 7 roots; chains verified for 10 Amazon endpoints; `ca_bundle_check` test |
| TLS record sizing | host-tested | outgoing 4 KiB only; incoming stays 16 KiB after measuring `-0x7200` on www.amazon.com |
| Firmware/IP/heap diagnostics | physically verified (alpha 5) | `boot_env`, `heap_report`, `memory_probe`, `curl_env` lines |
| Native HTTPS transport (no libcurl) | host-verified against Amazon; console pending | sockets + Mbed TLS, `VERIFY_REQUIRED` + host name; live `create/codepair` 200 from a host, wrong host refused `-0x2700` |
| Device-code sign-in | cross-compiled, never run on hardware | needs an alpha 7 self-check page 1 |
| Catalog fetch | cross-compiled, never run on hardware | depends on sign-in |
| Playback preferences | host-tested | `preferences_storage` test, `playback_preferences.txt` |
| WebRTC session (DTLS/SRTP, RTP) | never run on hardware | `lunaone_stream` builds; PSBox's PS4 notes warn about DTLS re-injection, TWCC flooding and MTU 1200 |
| H.264 decode (FFmpeg software) | never run on hardware | FFmpeg 7.1.3 h264-only build; frame timing unknown |
| Video present (VideoOut) | never run on hardware | 720p buffer path exists |
| Audio out | never run on hardware | `sceAudioOut` path exists; no latency measurement |
| Controller in-stream | never run on hardware | reports forwarded to the data channel |
| Catalog UI (library, search) | not implemented on PS4 | upstream has `library_scene`, PS4 uses a simple list |
| Settings/UI language | not implemented on PS4 | fixed English, `SetUiLanguage("en")` |
| Update check / self-update | not implemented on PS4 | upstream has `update_check`; PS4 packages are manual |
| Reproducible build + CI | implemented (host tests and cross-build green in CI) | `app/ps4/ci-build.sh` stages (`tools`, `deps`, `build`, `package`), `.github/workflows/ps4.yml`, pinned toolchain/LLVM/CA |
| Release publication | automated (alpha.8) | workflow publishes the release `ps4-<label>` with `.pkg` and `.sha256`, and commits both to `ps4-builds/builds/ps4-<label>/` |

## References studied

- **PSBox PS4** (`adam72881/psbox-ps4`, GPL-3.0-or-later, a port of
  `RafaelNGP/psbox-cloud-gaming`). Same class of problem: native WebRTC cloud
  gaming on Orbis with GoldHEN. Reusable lessons, not code (different protocol):
  - PS4-specific failure notes: DTLS stalls when SDP munging removed
    `transport-cc`; TWCC feedback must be capped and flushed from the pump; MTU
    1200; re-injecting ICE candidates on DTLS timeout instead of restarting the
    peer connection; no data channel for input (deadlocks when the queue fills).
  - Memory: their 1.8.0 notes report 80–110 MB peak savings from compacting JSON
    and releasing transient buffers. Luna's catalog JSON is small, but artwork
    and FFmpeg frames are the comparable risk on a 4–5 GB direct / few-hundred-MB
    flexible budget.
  - Packaging: same OpenOrbis layout (`paid 0x3800000000000011`, `sce_module`,
    category `gd`) that `app/ps4/package.sh` already produces.
- **Ship of Harkinian PS4** (`alechurri/shipofharkinian-ps4`,
  `docs/TECHNICAL.md`): the `mode_t` width defect described in
  `docs/ALPHA7-FINDINGS.md`, measured on a PS4 Pro (FW 12.02) — every archive
  seek used `st_blocks` instead of `st_size`. Alpha 7 applies the same
  correction from a forced include.
- **nx-on-orbis** (`alechurri/nx-on-orbis`, `docs/TECHNICAL.md`) and
  **WinePS4** (`iHaiDeeZ/WinePS4`, `NOTES.md`): direct vs flexible memory
  measurements for the standard OpenOrbis package layout (~4.4 GiB direct,
  ~384 MiB flexible on 12.02; 4608 MiB / ~442 MiB on 13.52), the 16 KiB
  granularity of direct-memory calls, and the observation that flexible-memory
  exhaustion blocks rather than returning ENOMEM.
- **OrbisDesk** (`jl-casella/OrbisDesk`, `docs/HARDWARE_W228.md`): from a
  sandboxed title `/mnt/usb*` is ENOENT and becomes visible only after a uid-0
  jailbreak; a `0700` uid-1 directory is not openable by another process even as
  uid 0 on that console. Both facts are reflected in alpha 7's diagnostics.
- **Upstream LunaONE** (`kazar-root/LunaONE`): the PS4 entry point uses a subset
  of the shared core. Everything under `app/src/ui` (library scene, virtual
  keyboard) is not wired on PS4 yet.

## Known risks

1. **Flexible memory** is where `malloc` lives. Alpha 7 measures it instead of
   assuming, and the ladder decides whether the fix is an arena
   (`sceKernelMapNamedSystemFlexibleMemory` plus a direct-memory fallback) or a
   change inside the TLS setup.
2. **Streaming has never run on hardware.** Assume nothing about DTLS, frame
   pacing, audio latency or input forwarding until a stream is observed.
3. **CA bundle scope**: only Amazon/DigiCert roots ship. If Luna starts using a
   CDN with another CA, sign-in still works but artwork/API calls could fail
   with `curl 60`; the log line `ca_bundle` plus `https_request_failed verify=`
   identifies it in one run.
4. **TLS record sizing**: never reduce `MBTLS_SSL_IN_CONTENT_LEN`; the
   `tls_config_check` test enforces this.
5. **USB logging may stay unavailable.** On a normally sandboxed title the app
   cannot enter `/mnt`; alpha 7 reports that instead of mislabelling it and gives
   two filesystem-independent fallbacks (the screen and the public log).
6. **curl's wakeup pair is still unknown on hardware.** Alpha 8 does not patch
   curl: the self-check's `pipe`/`socketpair af_unix`/`loopback tcp` lines decide
   which primitive the sandbox denies, and that decides whether the next release
   rebuilds curl with a different backend or patches `multi.c`.
