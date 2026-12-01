# LunaONE PS4 roadmap

Status legend: **unimplemented**, **implemented** (code exists, not built),
**host-tested** (assertions run on a desktop), **cross-compiled** (PS4 binary
and package produced), **physically verified** (confirmed on a console).
No subsystem is physically verified yet: every console line below is either
cross-compiled or a hypothesis that still needs a log.

| Subsystem | Status | Evidence / next step |
| --- | --- | --- |
| Build and packaging | cross-compiled | `app/ps4/ci-build.sh`, PKG validates, sha256 published |
| Autostart / application lifecycle | cross-compiled | FreeBSD entry point, `sceSystemServiceLoadExec` on restart |
| Networking (TCP, DNS) | cross-compiled | `app/ps4/dns.c`, `sceNetCtlInit` before any request |
| TLS (Mbed TLS + curl) | cross-compiled | 7-root CA bundle, outgoing records capped at 4 KiB |
| HTTP client | host-tested | retries, timeouts, redacted trace lines |
| Authentication (device code) | host-tested | device sign-in flow, token refresh |
| Catalog | host-tested | library scene, sections, recent games |
| WebRTC signalling (SDP/ICE/DTLS) | host-tested | Luna SDP, peer connection |
| Video (FFmpeg decode → SceVideoOut) | cross-compiled | H.264 path, frame pacing |
| Audio (Opus → SceAudioOut) | cross-compiled | 48 kHz stereo, ring buffer |
| Controller input (ScePad) | cross-compiled | stick mapping, rumble off |
| UI (bitmap font, ASCII) | host-tested | `AsciiText`, `WrapText` |
| Diagnostics (journal, USB mirror) | cross-compiled | `/data/lunaone/live.log`, USB `LunaONE/live.log` |
| Recorder / capture | unimplemented | not required for playback |
| Physical console verification | unimplemented | needs the checklist run on a PS4 |

## Device-only checks

A console run is the only way to confirm the following; each is written so a
single session can cover all of them:

1. The package installs and the app starts from the home screen.
2. `LunaONE/live.log` appears on a FAT32 or exFAT stick.
3. Sign-in completes and the catalog renders game art.
4. A game starts: video, audio and controller input all work.
5. Restarting the app reuses the saved session.
