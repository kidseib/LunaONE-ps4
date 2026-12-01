# LunaONE for PS4

This is an unofficial native Amazon Luna client for a PS4 that already runs homebrew. It connects directly to Amazon over the console's network. The first build uses software H.264 decoding and a 720p display buffer.

Install the release package with the console's homebrew package installer. Open LunaONE, pick the country of your Amazon account, and enter the displayed sign-in code on the Amazon page using your phone. Use Left and Right to choose a game and Cross to launch. Hold L3, R3, and R1 together to return to the game list.

## Build on Linux

Install Clang/LLVM, CMake 3.25 or newer, Ninja, Make, GCC, ImageMagick 7, curl, OpenSSL 1.1 for the SDK package tool, and OpenOrbis. Use the Linux `toolchain-llvm-18.tar.gz` archive from [OpenOrbis v0.5.4](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/releases/tag/v0.5.4). Its SHA-256 is `3c7cd5bb593ca74fa1c13fd59f3938dc0fc07985167f7275063019e63abe4526`. Set `OO_PS4_TOOLCHAIN` to the extracted `OpenOrbis/PS4Toolchain` directory.

`PkgTool.Core` runs on Linux and needs OpenSSL 1.1 on the build host. On systems without it, point `LD_LIBRARY_PATH` at a private directory with compatible host libraries from the distribution. The app's HTTPS implementation uses the separately built PS4 Mbed TLS library.

From the repository root, run the following commands.

```sh
app/ps4/build-https-deps.sh build/ps4-https
app/ps4/build-video-deps.sh build/ps4-video
cmake -S . -B build/ps4 -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=cmake/PS4-openorbis.cmake \
  -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF \
  "-DLUNAONE_PS4_DEPENDENCIES=$PWD/build/ps4-https/stage;$PWD/build/ps4-video/stage"
cmake --build build/ps4 --target lunaone_ps4
app/ps4/fetch-ca-bundle.sh build/ps4/cacert.pem
app/ps4/package.sh build/ps4/lunaone_ps4 build/ps4/cacert.pem build/ps4
```

`-DLUNAONE_PS4_VERSION` (default `alpha.8`) sets the build label once: it is compiled into the app, written to `build/ps4/lunaone-version.txt`, and read by `package.sh` for the SFO version and the package name. The output is `build/ps4/LunaONE-PS4-alpha.8.pkg`. Reconfigure from a clean build directory after editing `cmake/PS4-openorbis.cmake` or `app/ps4/ps4_abi.h`: the compiler flags are only read when a build directory is first configured, and `app_paths.cpp` fails its `static_assert` if the careful ABI header is missing.

For a fully pinned build (toolchain, LLVM, dependencies, CA bundle, package and
validation in one step), run `app/ps4/ci-build.sh build/ci`. It downloads the
OpenOrbis toolchain and LLVM 18.1.8 by URL with a recorded SHA-256, builds the
HTTPS and video dependencies, packages, runs `PkgTool.Core pkg_validate` and
writes the `.sha256`. On a host that only has OpenSSL 3, point
`LUNAONE_LIBSSL11_DIR` at a directory holding `libssl.so.1.1` and
`libcrypto.so.1.1`; the script sets the runtime variables `PkgTool.Core` needs.
`.github/workflows/ps4.yml` runs the same script on every push to `ps4-port`
(the stages also run on their own: `app/ps4/ci-build.sh tools|deps|build|package
build/ci`), then publishes a GitHub Release `ps4-alpha.N` and commits the
package and its checksum to `ps4-builds/builds/ps4-alpha.N/`. The release for
the current source is
[ps4-alpha.8](https://github.com/kidseib/LunaONE-ps4/releases/tag/ps4-alpha.8). The build script records the exact source versions and SHA-256 hashes of [curl](https://curl.se/download/curl-8.23.0.tar.xz), [FFmpeg](https://ffmpeg.org/releases/ffmpeg-7.1.3.tar.xz), and the vendored TLS dependencies. FFmpeg is built with its default LGPL licensing. The 8×8 bitmap font is public-domain [font8x8](https://github.com/dhepper/font8x8).

## Console validation

The single-session checklist that matches this package is
[`docs/CONSOLE-CHECKLIST.md`](../../docs/CONSOLE-CHECKLIST.md): install, USB
mirror, boot diagnostics, sign-in, catalog, stream and the error screens, each
with the log line that proves it.

If the package opens, check that it displays an Amazon activation code, lists games after activation, and shows live video and plays audio when a game starts. Verify that DualShock 4 input reaches the game and that the return chord ends the stream. These checks require a PS4 and a Luna account with a playable game.

## Self-check

The first screen has **Square: run self-check**. It is an independent diagnostic
test run that needs no Amazon account, no writable directory and no network:
process and loaded modules, the allocator (256 small allocations, a
1/4/16/64/128 MiB `malloc` ladder, raw `mmap`, an 8 MiB `std::vector`, a thread),
filesystem access and directory creation with both `sceKernelStat` and libc
`stat` (including a `mkdir`/`rmdir` probe on internal storage), the journal, DNS,
TCP, plain HTTP, HTTPS against the shipped trust store,
the TLS stack, curl's three wakeup primitives plus `curl_multi_init`, and finally the
exact `https://api.amazon.com/auth/create/codepair` request - first through libcurl
and then through the native transport that does not use it. Each line carries the raw code (`CURLcode`,
PS4 kernel code, errno name); the viewer pages with Cross and Square, reruns with
Triangle and leaves with Circle, wraps long lines instead of cutting them, and
draws entirely from memory. The analysis behind it is in
[`docs/ALPHA8-FINDINGS.md`](../../docs/ALPHA8-FINDINGS.md).

## Diagnostics

The journal has two destinations.

The private one, `/data/lunaone/ps4-runtime.log`, is `0700` because
`amazon_device.json` (the Amazon device token) lives in the same directory. It is
appended across launches and rotated at 512 KiB. Another title, GoldHEN's FTP
server or a file manager cannot open it — that is the directory's owner and mode
at work, not a damaged directory.

The readable one, `/data/lunaone-public/ps4-runtime.log`, is `0755` with `0644`
files and holds the same journal lines, which never contain a token, a cookie, a
request body, a query string or a response body. Copy this file, or the
`ps4-runtime.log.previous` next to it, to report a problem. Alpha 8 applies
those modes with `sceKernelFchmod` (the title's umask was turning them into
`0700`/`0600`, which is why alpha 7's file could not be opened over FTP) and the
self-check reopens the file to prove another process can read it.

Alpha 7 also writes the same lines to a USB stick while the app runs, so the log
survives a crash and needs no file manager. At startup it probes `/mnt/usb0`,
`/mnt/usb1` and `/mnt/usb2`, creates `LunaONE/` on the first stick it can write
and appends every journal line to `LunaONE/ps4-runtime.log` with `fsync`; when
`mkdir` is refused but the stick's root accepts files, the log goes to the root
instead. It copies the private log and its rotated predecessor as
`LunaONE/ps4-runtime.device.log` and `LunaONE/ps4-runtime.previous.log`, and
writes `LunaONE/README.txt` describing the files. A stick that cannot be used
at startup is logged as `usb_log_unavailable` with the `mkdir` code, the errno
name and the root's own state, and never interrupts startup. On a normally
sandboxed title `/mnt` is not in the process namespace at all, so that line reads
`probe=ENOENT(2)` — the stick is not read-only and nothing can be done about it
from inside the app. On an error screen, Square retries the USB copy after the
stick is inserted and shows the path it wrote.

## Alpha 5 verification status

- Physical PS4 testing reached the storage permission error on alpha 2 and
  reached HTTPS initialization on alpha 3. Alpha 4 addresses the PS4 entropy
  request limit implicated in the HTTPS startup error.
- Alpha 5 adds stage and media diagnostics, uses a 720p30 software-decoding
  profile, and sets native socket address lengths for WebRTC.
- The catalog's Triangle button saves the audio setting. On startup, Cross
  uses the saved sign-in and Triangle starts an account sign-in.
- The current package still needs console confirmation of device-code
  activation, catalog loading, persisted login and settings, stream startup,
  sustained video/audio/input, and clean exit.
- After the first successful stream, test a return to the game list, a
  second launch, and recovery from a temporary network disconnect. The quality
  ceiling should be revisited after obtaining frame and packet counters
  from a physical PS4.

## Alpha 6 verification status

- Alpha 5 reached the country picker and failed the first HTTPS request with
  `HTTP POST failed for https://api.amazon.com/auth/create/codepair: Out of`.
  That string is `curl_easy_strerror(CURLE_OUT_OF_MEMORY)` (code 27): libcurl
  could not allocate memory on the console before any response existed. It is
  not a certificate, DNS, TLS, timeout or Amazon rejection.
- Alpha 6 is a diagnostics build. It adds no feature, no performance work and
  no changes to streaming, playback, decoding, video/audio output or
  controller code.
- The single test is one sign-in attempt after choosing the country. The log
  was expected to land on the USB stick; the alpha 7 report shows `/mnt` is not
  in this title's namespace, so that assumption was wrong and the USB line in
  this build measures it instead of assuming it.
- Before the request, the journal records the build label, console firmware,
  local IP, direct memory size, TLS record sizes, curl version and TLS
  backend, the CA bundle path and size, the return code of each TLS-related
  `curl_easy_setopt`, a memory report with 1/4/16/64 MB allocation probes, and
  libcurl's informational trace lines (text only; no headers or bodies).
- Two memory reductions ship in this build: the package CA bundle is reduced
  from curl.se's full bundle to the seven Amazon and DigiCert roots the Luna
  endpoints chain to, and Mbed TLS sends 4 KiB TLS records instead of 16 KiB.
  The receive buffer stays at the 16 KiB default: Amazon sends records larger
  than 4 KiB (www.amazon.com answers with a 7.6 KB record, and a 4 KiB receive
  buffer fails with `-0x7200 invalid SSL record`). `tls_config_check` keeps it
  that way.
- Error screens wrap at the 71-column limit and page with Cross instead of
  clipping, show the build label, and offer Square to save the log to USB.
- The country picker shows each country in its own language, transliterated to
  ASCII, with the Amazon store it signs in to ("United States (amazon.com)").
- Console behaviour is unverified until a log from a physical PS4 says so.
  The line to read first is `event=https_request_failed curl=27 ...`; the
  matching `operation=http` end line carries `curl_code`, `backend_error` and
  `primary_ip`. `event=application_error` only repeats the short message that
  was on screen. Read `event=memory_probe` and `event=curl_text` just before
  that failure.

## Alpha 7 verification status

- Alpha 7 answers the alpha 6 console report with measurements instead of
  guesses. Three findings are recorded in
  [`docs/ALPHA7-FINDINGS.md`](../../docs/ALPHA7-FINDINGS.md): the USB message
  `read_only(2)` was errno 2 (ENOENT) for a sandbox-hidden `/mnt`; the `0700`
  `/data/lunaone` directory is intentional and unreadable by other titles; and
  `curl 27` is an allocation failure inside libcurl/Mbed TLS that the self-check
  now isolates.
- One real ABI defect is fixed: OpenOrbis 0.5.4 declares a 32-bit `mode_t`, so
  its `struct stat` is 128 bytes while the PS4 kernel fills in 120, and every
  field after `st_mode` was read eight bytes late. `app/ps4/ps4_abi.h` narrows
  `mode_t` and is force-included into every translation unit of the PS4 build;
  `app_paths.cpp` asserts the 120-byte layout at compile time, and the
  self-check compares `sceKernelStat` with libc `stat` at runtime.
- The random-module check is tightened: `sceSysmoduleIsLoaded` documents 0 for
  a loaded module and a negative code otherwise, so alpha 6's `< 0` did catch a
  negative result (its log reaching the device-code request proves the module
  loaded on that console), but it accepted a positive value and discarded the
  code. Any non-zero result now stops boot, and the self-check prints it.
- Two misleading reports are fixed: the USB reason now carries the `mkdir` code,
  the errno name and the root state, and the boot memory probe is small (1 MiB,
  16 MiB) so the diagnostic does not add pressure to the request it measures.
- A second, readable journal (`/data/lunaone-public`) is written, so the log can
  be collected even when `/data/lunaone` cannot be opened by another process.
- Console behaviour of alpha 7 is **unverified**. The package builds, passes
  `pkg_validate` and the host suite; the self-check itself has only been
  cross-compiled. Start it first and send page 1 of its summary.

## Alpha 8 verification status

- Alpha 7's hardware self-check separated the failures: the heap (128 MB, mmap,
  vector, thread), DNS, entropy, the CA parse and TLS primitives all pass, while
  **every** libcurl transfer - including a connect-only socket test - returns
  `CURLE_OUT_OF_MEMORY` (27), status 0, in 0 ms, with an empty error buffer.
- That signature is `curl_easy_perform` failing to create its implicit multi
  handle. In curl 8.23.0 that path is
  `Curl_multi_handle` -> `Curl_wakeup_init` (a pipe or socketpair used only by
  `curl_multi_wakeup`), and the failure is reported as OOM before any socket is
  opened. `docs/ALPHA8-FINDINGS.md` walks the source and ranks the three wakeup
  backends; the self-check now prints `pipe`, `socketpair af_unix`,
  `loopback tcp` and `curl multi init` to identify the one the sandbox denies.
- Sign-in no longer depends on that path: `app/src/core/native_https.cpp` is an
  HTTPS client built from BSD sockets and the packaged Mbed TLS, with
  `MBEDTLS_SSL_VERIFY_REQUIRED` and host-name verification. `HttpClient` keeps
  libcurl first and retries a failed request on it, logging
  `https_curl_failed_native_used`.
- The readable log now has its intended modes applied with `sceKernelFchmod`
  (the umask was turning `0755`/`0644` into `0700`/`0600`, which is why FTP
  could not see it) and is verified by reopening it and reading journal lines
  back.
- Console behaviour of alpha 8 is **unverified**. The package builds, passes
  `pkg_validate`, the host suite passes, and the native transport performed the
  live codepair request from a host against Amazon; the PS4 lines to read first
  are `native tcp`, `curl multi init` and `native amazon codepair`.
