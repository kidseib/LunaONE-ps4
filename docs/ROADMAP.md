# LunaONE PS4 roadmap

Status per subsystem. The only status that counts as done is **physically verified**;
`host-tested` means automated tests pass on a PC, `cross-compiled` means the PS4
binary and package were built and validated. Alpha 6 is a diagnostics milestone.

Current build: **alpha.6** (`LUNAONE_PS4_VERSION`), package `LunaONE-PS4-alpha.6.pkg`.

The `ps4-port` branch builds itself: every push runs the host suite and the
staged cross-build (`tools`, `deps`, `build`, `package`), and a green run
publishes the release `ps4-alpha.6` with the package and its checksum and
commits both to `ps4-builds`. The console checklist that goes with a package is
`docs/CONSOLE-CHECKLIST.md`.

| Subsystem | Status | Evidence / next action |
| --- | --- | --- |
| Boot, video out, 8×8 UI | physically verified (alpha 5) | 720p framebuffer and text render on hardware |
| Private storage `/data/lunaone` | physically verified (alpha 5) | permissions repaired and checked with `sceKernelFstat` |
| DualShock 4 input | physically verified (alpha 5) | dpad/Cross/Circle/Triangle used in the picker |
| Network init (`sceNetInit`, NetCtl) | physically verified (alpha 5) | country picker reached, `net_init`/`netctl_init` logged |
| Entropy / `psa_crypto_init` | physically verified (alpha 5) | alpha 4 added the random-module budget workaround |
| HTTPS sign-in (`api.amazon.com`) | **fails on hardware** (alpha 5) | first request returns curl 27 (out of memory); alpha 6 instruments it |
| USB diagnostics mirror | host-tested | `tests/log_mirror_test.cpp`: writes, fsync path, read-only root, late insertion, README |
| Error screens / paging | host-tested (text only) | wrapping at 71 columns, 15 lines fit 720 px; needs one console screenshot |
| CA bundle trimming | host-tested | 8,622 B / 7 roots; chains verified for 10 Amazon endpoints; `ca_bundle_check` test |
| TLS record sizing | host-tested | outgoing 4 KiB only; incoming stays 16 KiB after measuring `-0x7200` on www.amazon.com |
| Firmware/IP/heap diagnostics | cross-compiled | `boot_env`, `heap_report`, `memory_probe`, `curl_env` lines |
| Device-code sign-in | cross-compiled, never run on hardware | needs alpha 6 log |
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
| Release publication | automated (alpha.6 published) | workflow publishes the release `ps4-<label>` with `.pkg` and `.sha256`, and commits both to `ps4-builds/builds/ps4-<label>/` |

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
- **Upstream LunaONE** (`kazar-root/LunaONE`): the PS4 entry point uses a subset
  of the shared core. Everything under `app/src/ui` (library scene, virtual
  keyboard) is not wired on PS4 yet.

## Known risks

1. **Flexible memory** is the binding constraint; alpha 6 measures it instead of
   assuming. The 64 MB probe and the heap line decide B3 of the alpha 6 brief.
2. **Streaming has never run on hardware.** Assume nothing about DTLS, frame
   pacing, audio latency or input forwarding until a stream is observed.
3. **CA bundle scope**: only Amazon/DigiCert roots ship. If Luna starts using a
   CDN with another CA, sign-in still works but artwork/API calls could fail
   with `curl 60`; the log line `ca_bundle` plus `https_request_failed verify=`
   identifies it in one run.
4. **TLS record sizing**: never reduce `MBEDTLS_SSL_IN_CONTENT_LEN`; the
   `tls_config_check` test enforces this.
