# Alpha 7 findings: why sign-in, USB logging and `/data/lunaone` failed

This document records what the alpha 6 console session actually proved, what
each message meant, which of the three failures share a cause (two do not), and
what alpha 7 changes so the next session produces an answer instead of a
symptom. Nothing here is a claim of console verification: only the alpha 7
self-check output from your PS4 can confirm the fixes.

## What the console reported

| Observation | Literal meaning |
| --- | --- |
| Sign-in fails at `https://api.amazon.com/auth/create/codepair` with `Out of memory` | `curl_easy_strerror(CURLE_OUT_OF_MEMORY)`, code **27**: an allocation inside libcurl or its TLS backend returned NULL. Not a certificate, DNS, TLS-version, timeout or Amazon rejection. |
| `detail=/mnt/usb0:read_only(2) /mnt/usb1:read_only(2) /mnt/usb2:read_only(2)` | The open of `<root>/LunaONE/.lunaone-probe` failed with **errno 2 = ENOENT**, and the label was hard-coded to `read_only`. Two things were lost: the real cause and the `mkdir` result. |
| GoldHEN FTP shows `/mnt/usb0` as `rwxrwxrwx` | True for the FTP server's own process; says nothing about a title's namespace. |
| Creating `LunaONE/` manually does not help | Consistent with the directory not being visible in the title's namespace, not with a permission bit. |
| `/data/lunaone` exists, `rwx------`, owner 1 | Exactly what the app asks for (`sceKernelMkdir(path, 0700)`). The private directory holds `amazon_device.json`, i.e. the refresh token. |
| WinSCP: "Argument is not a directory"; PS4-Xplorer crashes on it | Both are other processes failing to enter a `0700` directory owned by uid 1. Not evidence that the directory is malformed. |

## The three failures, separated

### 1. `/mnt/usb*` — sandbox namespace, not a read-only stick

Alpha 6's `LogMirror::Open` called `sceKernelMkdir()` and **discarded its return
value**, then opened a probe file and reported `errno` from that open under the
literal text `read_only(...)`. Two independent mistakes followed from that:

- A sandboxed fake-PKG title has no `/mnt` in its mount namespace. Its
  `stat("/mnt/usb0")` and `open()` fail with **ENOENT**, because the path does
  not resolve here at all. EROFS (30) is what a genuinely read-only mount
  returns, and it never appeared.
- Because the `mkdir` code was dropped, a title that *can* see the stick but is
  refused the subdirectory produced the same sentence.

Other PS4 homebrew measured the same split: an unprivileged title sees
`/mnt/usb*` as ENOENT; after a uid-0 jailbreak the same paths list `usb0..usb7`
(`OrbisDesk`, `docs/HARDWARE_W228.md`, firmware 12.50). Nothing in the app can
change which namespace the system gave the process, so alpha 7 stops pretending
it can: it reports what it observed, per root, and explains the sandbox case on
screen.

**Alpha 7 changes**

- The failure detail now carries `mkdir=<PS4 kernel code> probe=<errno name>(n)
  at=<path> root_stat=<code or dir/mode>`, so ENOENT, EACCES and EROFS are
  distinguishable in one line.
- The self-check has a line for every root it tried, including the ones it
  cannot see: `usb /mnt/usb0: not visible: 0x80020002`. Alpha 6 printed nothing
  at all for an invisible root, which is why this session had no USB line.
- If the subdirectory cannot be created but the stick's **root** accepts a file,
  the log is written there instead of giving up. That recovers USB logging on
  mounts that refuse `mkdir` but accept writes.
- `logs`/`readable_log_*` (below) give a copy that needs no stick at all.

### 2. `/data/lunaone` — a deliberate 0700 directory, and a readability problem

The mode is not a bug: the directory holds the Amazon device token, so the app
creates it `0700` and verifies owner and mode with the native kernel stat
before writing. PS4's PFS does enforce those bits, and a uid-0 jailbreak does
not necessarily bypass them (`OrbisDesk` measured exactly that for a `0700`
uid-1 directory). GoldHEN's FTP server and file managers therefore cannot open
it, which is the "Argument is not a directory"/crash pair you saw. Xplorer's
crash belongs to Xplorer.

The real defect is that the *diagnostic* log lived only there. Fixing that by
widening the directory's mode would expose the token, and you asked not to
change permissions.

**Alpha 7 changes**

- A second, independent log: `/data/lunaone-public/ps4-runtime.log`, directory
  `0755`, file `0644`, containing the same already-redacted journal lines (the
  journal never receives tokens, cookies, bodies or query strings). It can be
  read over GoldHEN FTP, in a file manager or by another title.
- The private directory keeps its `0700` and its owner check, unchanged.
- The self-check reports both paths, their modes and a write/read/delete probe
  on each, so "can the app write?" and "can another process read?" stop being
  the same question.
- Directory creation is probed on the internal storage itself
  (`mkdir+rmdir public`: `sceKernelMkdir`, a stat, then `sceKernelRmdir`), not
  only on a stick. On this console `/mnt` is invisible, so the USB loop could
  never have tested it.

### 3. `CURLE_OUT_OF_MEMORY` — an allocator question, not exhausted RAM

`curl 27` means a `malloc`/`calloc` returned NULL inside libcurl or Mbed TLS.
The console has multiple gigabytes of direct memory; it is not out of RAM. On a
PS4 title, `malloc` is served by the OpenOrbis musl allocator, which grows the
heap with anonymous `mmap`, and anonymous `mmap` comes from the **flexible
memory** pool, not from direct memory. Published measurements put that pool at
roughly 384–450 MiB for the standard OpenOrbis package layout, and note that
exhausting it usually blocks rather than returning ENOMEM.

A first HTTPS request needs on the order of hundreds of kilobytes. A NULL from
that request therefore means one of: the pool is far smaller than expected on
this package, `mmap` is failing, the heap is corrupted, or a size computation
overflowed. Alpha 6 could not tell those apart, and one of its own probes (a
64 MiB allocation at boot) added avoidable pressure to the very measurement.

**Alpha 7 changes**

- An independent self-check that measures, in order: 256 × 4 KiB held at once,
  the largest single `malloc` (1/4/16/64/128 MiB ladder), three raw `mmap`
  mappings (1/16/64 MiB, both ends touched), an 8 MiB `std::vector`, and a
  `std::thread`. Peak TLS need is 16 MiB, so the ladder answers the question
  directly instead of by inference.
- The boot probe is reduced to 1 MiB and 16 MiB, so a diagnostic build does not
  perturb the request it is measuring. If 1 MiB cannot be allocated at boot,
  the app draws an allocation-free screen saying so and offers the self-check
  (`event=heap_unusable`).
- Every network step now reports its own `CURLcode`, HTTP status, SSL verify
  result, socket errno, primary IP, elapsed time and the first line of
  libcurl's error buffer (redacted if it contains a URL). The report keeps the
  full line and the viewer wraps it, so the `err=` tail is never cut.
- `sceSysmoduleIsLoaded()` is documented as returning 0 for a loaded module and
  a negative error code otherwise, so alpha 6's `< 0` test *did* catch a
  negative result — and its log reaching the device-code request proves the
  random module was loaded on that console. What was wrong is narrower: the
  test accepted a positive value and threw the code away. Alpha 7 treats any
  non-zero result as a failure, logs the code, and the self-check prints it.
  This is hardening, not the cause of the alpha 6 `curl 27`.

#### Why not simply "reserve a big heap"?

The published workaround for flexible-memory pressure is to map a dedicated
arena (`sceKernelMapNamedSystemFlexibleMemory`, with direct memory as a
fallback) and route `mmap` to it. That is a large, invasive change that cannot
be validated without the console, and it fixes exhaustion — which the numbers
above suggest is unlikely at the first request. Alpha 7 measures first and
keeps the change small; the arena is the next step if the ladder shows a small
ceiling.

### 4. The stat ABI defect (found while auditing, fixed in alpha 7)

OpenOrbis 0.5.4's musl declares `mode_t` as a 32-bit `unsigned int`, but the
PS4 kernel is FreeBSD 9 derived and stores a 16-bit `st_mode` in a 120-byte
`struct stat`. libc's `stat()`/`fstat()` pass the kernel structure through
unconverted, so with the wide type **every field after `st_mode` is read eight
bytes late**: `st_size` reads `st_blocks`, `st_uid` reads `st_gid`.
`Ship of Harkinian`'s PS4 port documents this from hardware (`ZIP_ER_NOZIP` on
every archive because the seek used the wrong size) and fixes it by narrowing
`mode_t` before any system header.

Alpha 6's `app_paths.cpp` worked around it locally with a hand-rolled 120-byte
struct for one call site and left the rest of the program (including
`std::filesystem`) using the 128-byte type.

**Alpha 7 changes**

- `app/ps4/ps4_abi.h` is force-included into **every** C and C++ translation
  unit of the PS4 build (app, shared core, and the separately built HTTPS and
  video dependencies) by `cmake/PS4-openorbis.cmake`. `struct stat` is 120 bytes
  with `st_mode` at 8, `st_uid` at 12 and `st_size` at 72.
- `app_paths.cpp` now uses `OrbisKernelStat` directly with
  `static_assert`s on size and offsets, instead of a private duplicate.
- The self-check calls `sceKernelStat()` and `stat()` on the same paths and
  prints `kernel=<mode>/<size>/<uid> libc=<mode>/<size>/<uid>`, so the console
  proves the layout in one line.
- A build directory configured before this change fails the `static_assert`
  instead of producing a silently wrong binary; delete the CMake cache and
  reconfigure.

### 5. Linkage and compiler compatibility (audited, no defect found)

The alpha 7 binary was inspected rather than assumed:

- `lunaone_ps4` is an ELF64 x86-64 position-independent executable with three
  `LOAD` segments.
- Its dynamic section lists exactly ten `NEEDED` entries — `libkernel.so` and the
  nine Sce modules (`SceAudioOut`, `SceNet`, `SceNetCtl`, `ScePad`, `SceRandom`,
  `SceSysmodule`, `SceSystemService`, `SceUserService`, `SceVideoOut`) — and no
  curl, Mbed TLS or FFmpeg library. All three are linked statically: 1,316
  symbols with the `curl_`, `mbedtls_`/`psa_` and `avcodec_`/`sws_` prefixes are
  defined inside the binary.
- Compiler: the pinned clang 18.1.8 targeting `x86_64-unknown-freebsd12`, C++20,
  `-O3 -DNDEBUG`, with `-fPIC -nostdlibinc -D_GNU_SOURCE -D__ORBIS__` and the
  forced `-include app/ps4/ps4_abi.h`; the link is `ld.lld -pie --script link.x`
  with `--start-group … -lc++ -lc++abi -lc -lkernel -lSceNet`.
- The forced include is applied through `CMAKE_C_FLAGS_INIT` and
  `CMAKE_CXX_FLAGS_INIT`, so it also reaches the separately built HTTPS (curl and
  Mbed TLS) and video (FFmpeg) dependencies: one `struct stat` layout for the
  whole binary, not just the app's own code.

Nothing had to change here; the audit is recorded because "it links" is not the
same claim as "it links the way the kernel expects".

## Do the three failures share a cause?

| Pair | Shared cause? | Evidence |
| --- | --- | --- |
| USB vs `/data/lunaone` | Partly: both are **PS4 process isolation**, not corruption. They are different mechanisms (missing `/mnt` in the namespace vs enforced `0700` ownership). | ENOENT vs EACCES, and `/data/lunaone` is exactly what the app created. |
| Either vs `curl 27` | No. The filesystem probes run before the first request and their failures are recorded, not acted on; a missing USB stick cannot make `malloc` fail. | The allocator probes and the per-step CURLcode will show which one fails. |
| All three vs memory corruption | Not supported by the evidence, and now testable: if a 1 MiB `malloc` and an 8 MiB `mmap` succeed while the device-code request still returns 27, the fault is inside the TLS/curl setup, not in general memory. | Alpha 7 ladder + per-step codes. |

The honest summary: **two sandbox/permission facts that were reported with the
wrong words, and one allocator failure that has not been diagnosed yet.** Alpha
6 confused them by printing `read_only` for ENOENT and by logging memory only
once, at boot.

## What to do on the console (alpha 7)

1. Install `LunaONE-PS4-alpha.7.pkg`.
2. Start LunaONE. On the first screen press **Square** (self-check). No account
   is used; the run writes and removes probe files, writes journal lines, and
   may create the `LunaONE` folder on a stick it can see. Nothing else is
   touched.
3. Let it finish (up to a minute on a slow network). Page 1 lists failures only
   and says when more follow; **Cross** shows the next page of the full log,
   **Square** the previous, **Triangle** reruns, **Circle** leaves.
4. Photograph page 1 — that page alone answers most of the open questions.
5. If a stick is visible, also send `LunaONE/ps4-runtime.log`; otherwise send
   `/data/lunaone-public/ps4-runtime.log` over FTP, or the photos.

### Reading the result

| Self-check line | Meaning |
| --- | --- |
| `malloc 256x4k: 256/256` and `malloc 16mb: ok` | Ordinary allocation works; a later `curl 27` is inside the TLS/curl setup, not general memory. |
| `malloc 16mb: unavailable` | The heap cannot reach the size a handshake needs; the flexible-memory ceiling is the fault. |
| `mmap 64mb: EINVAL/ENOMEM` | `mmap` itself fails while `malloc` may still work: the pool or the syscall, not the allocator's bookkeeping. |
| `stat abi ...` line | `ok` proves the 120-byte layout on your firmware; `FAIL` prints both structures. |
| `usb /mnt/usb0: not visible: 0x80020002` | The title's sandbox has no `/mnt`; USB logging is impossible for this install and the fallbacks are the public log and the screen. Alpha 6 printed nothing at all for an invisible root. |
| `stat /data/lunaone: dir mode=0700 uid=1` | Expected. The same line for `/data/lunaone-public` should say `mode=0755`. |
| `private dir write+read: ok` | The app can persist the Amazon token; the FTP failure was only cross-process access. |
| `mkdir+rmdir public: mkdir=ok mode=0755 rmdir=ok` | Directory creation and removal work on internal storage, independently of `/mnt`. A non-zero `mkdir=` here is printed even when the path already exists, so a refusal never reads as success. |
| `dns api.amazon.com: <ip> <ms>` | DNS works. `code=-3` is EAI_AGAIN (resolver timeout). |
| `tcp api.amazon.com:443: curl=0 ms=...` | The socket path works. `curl=7` is connection refused/unreachable. |
| `http www.amazon.com: curl=0 status=301` | Plain HTTP works end to end. |
| `https www.amazon.com: curl=0 status=200` | TCP + TLS + trust store + certificate chain are all good. |
| `https api.amazon.com: curl=0 status=4xx` | The same for the exact API host. |
| `amazon codepair: OK curl=0 status=200` | The failing sign-in request now succeeds; sign-in should work. |
| `amazon codepair: OUT_OF_MEMORY curl=27 ...` | Reproduced with the per-step detail next to it: read the memory lines above and `err=` on the same line. |
| `trust store parse: -0x....` | The CA bundle could not be parsed. `-0x2180` is an allocation failure inside Mbed TLS. |

## What is not claimed

- The pkg builds, validates (`PkgTool.Core pkg_validate`, all `[OK]`) and the
  host suite passes; **no part of alpha 7 has run on a PS4**.
- The ABI correction is verified by construction (cross-compiled size/offset
  assertions) and by the published hardware report of another port, not by this
  console.
- The USB root fallback is untested on hardware; the self-check reports which
  path it took.
- Circle on the sign-in code screen still ends the app instead of returning to
  the country picker. It was left alone again: it is a behaviour change, and
  this build is a diagnostics build.
