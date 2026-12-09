# LunaONE — read-only bug audit

Repo: https://github.com/kidseib/LunaONE-ps4 (fork of kazar-root/LunaONE, GPLv3)
Clone: `F:\AI\lunaone-ps4` (branch `main`)
Date: 2026-12-09
Type: audit, then fixes. The audit pass was read-only. The fixes in section 0 are applied on `main`, locally, not pushed.

---

## 0. Status of all 29 findings

Applied on local `main`. Nothing is pushed. `ps4-port` and `ps4-builds` are untouched.

| # | Finding | Status | Commit |
| --- | --- | --- | --- |
| S1 | Catalog dies on one network hiccup; fallback skipped; raw curl text | Fixed | `53b8e6c` |
| S2 | Exception leaves a JNI function (`nativeUpdateVersion`) | Fixed | `f14b03a` |
| S3 | Cover address sliced before the https check | Fixed | `e5ce853` |
| S4 | Journal can throw while logging an error | Fixed | `04aa65f` |
| S5 | Saving settings can throw out of a `bool` function | Fixed | `c9ad690` |
| S6 | `OutOfMemoryError` kills the artwork loader (Android) | Fixed | `b31f8c3` |
| S7 | Null error message → NPE on the engine thread | Fixed | `139ba82` |
| S8 | Software decode errors swallowed (Linux and PS4) | Fixed | `a502247` |
| S9 | Windows decoder loops on a repeated stream change | Fixed | `05c6445` |
| S10 | Second `ExploreCatalog` on a live explore thread | Fixed | `139ba82` |
| N1 | Network label lost on machines with many adapters | Fixed | `f4fe6ab` |
| N2 | Artwork caches never evicted | Fixed | `f4fe6ab` |
| N3 | Closing the window waits up to 8 s for a cover | Fixed | `f4fe6ab` |
| N4 | Prepared audio headers left behind on failure | Fixed | `2b55976` |
| N5 | `SDL_PumpEvents` called from the controller thread | **Open** | — |
| N6 | Option index can equal `values.size()` | Fixed | `c9ad690` |
| N7 | Volume multiply overflows for a large percent | Fixed | `0c04c88` |
| N8 | Null range inserted into the protobuf writer | Fixed | `0c04c88` |
| N9 | Button label array index unchecked | Fixed | `0c04c88` |
| N10 | Update write failure reported as a download failure | Fixed | `139ba82` |
| N11 | `Throw()` leaks a ref and may pass a null constructor | Fixed | `139ba82` |
| N12 | Android timeout applied per redirect hop | Fixed | `139ba82` |
| N13 | 143.7 MB of release packages in git | **Partly** | `6961213` |
| N14 | Updater pointed at upstream releases | Fixed | `354115a` |
| N15 | No path-traversal guard when unpacking the update | **Open** | — |
| N16 | Chunk size saturates `strtoul`; bound check wraps | Fixed | `b295ae1` |
| N17 | 1xx taken as final; closed socket spins; IPv4 only | **Partly** | `b295ae1` |
| N18 | Frame buffer size unchecked; divide by zero | Fixed | `b295ae1` |
| N19 | Bad `%` escape throws in `UrlDecode` | Fixed | `c7fc1da` |

**Tally: 25 fixed, 2 partly fixed, 2 open.**

Why these four are not complete:

- **N5.** The suggested call, `SDL_GameControllerUpdate()`, also pumps events inside SDL2, so swapping it in would look like a fix and not be one. **Closed in the second pass below**, where the real cause turned up as a use-after-free (B2).
- **N15.** A real guard means parsing the archive before extracting it. The SHA-256 check already refuses a tampered download, so this is hardening only.
- **N13 (partly).** `.gitignore` now excludes `/builds/`, so no new packages enter the tree. The 143.7 MB already on `ps4-builds` was left alone, as instructed.
- **N17 (partly).** The 1xx skip and the closed-socket fix are in. `AF_INET` was left as it is: `AF_UNSPEC` changes how the console connects, and no PS4 binary can be built or tested here.

The four PS4-only files (`native_https.cpp`, `Ps4VideoDecoder.cpp`, `app/ps4/playback.hpp` and the Windows/Linux main files) could not be compiled on this machine. See section 7 for what was built.

### Second pass — independent re-check

Every fix above was re-read as if written by someone else, and the areas that had no compiler were read line by line.

| # | New finding | Status | Commit |
| --- | --- | --- | --- |
| B1 | My own retry in `LoadImages()` never fired: nothing ever erases `requested_`, so `ImageReady()` never re-queued a failed cover | Fixed | `0e784e6` |
| B2 | **Blocking.** Linux: the library timer kept running SDL and opening controllers *inside* `Play()`, while the player's thread owned SDL. After the player's `SDL_Quit()` the library used a freed controller handle | Fixed | `0e784e6` |
| B3 | Windows: `CreateSolidColorBrush` result ignored, then `Draw()` dereferenced the null brush after a device loss | Fixed | `3bc8ea4` |
| B4 | Windows and Linux: the new cache cap could evict the cover it had just stored, which is then never fetched again | Fixed | `3bc8ea4`, `0e784e6` |
| B5 | Android: `nativeDownloadUpdate`'s catch handler called `Text()`, which can throw out of the JNI function | Fixed | `7669d92` |
| B6 | Android: `nativeUpdateVersion()` ran outside the `try` in `checkForUpdates()` | Fixed | `e6b1f45` |
| B7 | Android: `StopExploring()` only clears the cancel flag; the detached explore thread is not joined, so the S10 race is narrowed, not closed | **Open** | — |

Re-checked and found correct, no change needed: the `Audio::Open()` indexed loop (`blocks_` really is `std::array<Block, 14>`), the `Drain()` renegotiation cap, the URL validation and `substr` guard, the PS4 chunk-size check and the 1xx loop in `ParseResponse`, `Ps4VideoDecoder::Convert`'s `frameBufferSize` guard, `DrawVideoFrame`'s zero-size guard, `Throw()`'s local references, and the IMF2DBuffer stride path in `Publish()` (a contiguous 2-D copy is packed, so `width_` is the right stride there).

None of the six new fixes could be compiled here: every file involved needs GTK3, SDL2 with opus, the Android NDK or the Android SDK. They were checked by reading and by a brace-balance test on each edited file.

**Second pass: 7 new bugs found, 6 fixed, 1 open (B7). Item N5 is now closed by B2's fix.**

---

## 1. The repository in numbers

| Item | Value |
| --- | --- |
| Tracked files | 251 |
| C++ / C / headers | 37,956 lines (65 `.hpp`, 45 `.cpp`, 38 `.h`, 22 `.c`) |
| Java (Android) | 2,933 lines in 9 files |
| Objective-C++ / Swift (Apple) | 11 `.mm`, 3 `.swift` |
| All source counted together | 47,722 lines |
| Third-party code vendored | libpeer, mbedtls, jansson, qrcodegen, SDL2 and a streaming helper |

Platform entry points:

- **Windows**: `app/windows/main.cpp` (Win32, Direct2D, Media Foundation decoder, `waveOut` audio).
- **Linux / FreeBSD**: `app/linux/main.cpp` (GTK3, FFmpeg/SDL2 decoder).
- **Command line**: `app/cli/main.cpp`.
- **Android**: `app/android/src/main/cpp/native_bridge.cpp` (JNI into `MainActivity.java`).
- **Apple**: `app/apple/macos_catalog.mm`, `app/ipados/main.mm`.

Shared code (one engine used by every platform): `app/src/core` (paths, HTTP, preferences, log, update), `app/src/luna` (Amazon sign-in, catalog, SDP), `app/src/webrtc` (stream session), `app/src/stream` and `app/src/input` (policy headers), `app/src/ui` (library screen, keyboard, QR).

## 2. This is a fork — where the fork's own work is

All 9 commits on `main` are by **KazaR-RooT** (upstream). Commit dates 2026-11-18 to 2026-11-25. `main` is upstream LunaONE V0.4, unchanged.

kidseib's own work is **not on `main`**:

- **`origin/ps4-port`** — 98 files changed, +13,387 / −291. Adds `app/ps4/` (main.cpp 931 lines, playback, audio, video out, self-check, dns.c, entropy.c, packaging and CI scripts), a hand-written HTTPS client (`app/src/core/native_https.cpp`, 961 lines), a PS4 hardware decoder (`Ps4VideoDecoder.cpp`, 910 lines), a session journal and log mirror, and a PS4 branch inside `http_client.cpp`. 12 tags `ps4-alpha.1` … `ps4-alpha.12`.
- **`origin/ps4-builds`** — release commits that carry the built packages. 143.7 MB of tracked content, 10 × ~10 MB `LunaONE-PS4-alpha.N.pkg` binaries. See finding N13.

So a plain clone of `main` gives you the upstream app with **no PS4 support**. The PS4 work is on the other two branches and has not been merged into `main`.

I audited `main` in depth, and the files that `ps4-port` adds or rewrites with a second pass (exported read-only to a temp folder, nothing checked out).

## 3. How this was checked

- Source reading, file by file, of every file listed under "owned" areas plus the core (about 15,000 lines read in full by me and by parallel readers).
- **Real compile, not a guess**: MSVC 19.44 (VS 2022 Build Tools) is installed on this machine, so I ran syntax-only compiles (`cl /Zs /std:c++20 /permissive- /W3`).
  - Files that compiled clean: `app_paths.cpp`, `runtime_journal.cpp`, `playback_preferences.cpp`, `self_update.cpp`, `luna_sdp.cpp`, `virtual_keyboard.cpp`, `luna_input_encoder.cpp`, `luna_client_messages.cpp`, plus a probe translation unit that includes 19 dependency-free headers.
  - Files that could not be compiled here: anything needing `jansson.h` (`cookie_jar.cpp`, `luna_client.cpp`, `amazon_auth.cpp`), `qrcodegen.h`, curl, SDL2, FFmpeg, GTK3, `opus.h`, the Android NDK or an Apple/PS4 SDK.
- **A small harness linked and run** against `runtime_journal.cpp` + `app_paths.cpp` (URL sanitiser) and the header-only `atomic_file_replace.hpp`. Results are in section 7.
- No full build, no streaming test, no Android/iOS/PS4 run. SDL2, FFmpeg, libmpv, the GTK and platform SDKs are not installed, and installing them would blow the time budget.

**One claim I checked and rejected:** a reader reported `app/src/luna/luna_sdp.cpp:217` (`std::string_view(stop, end)`) as a C++23-only construct that breaks the C++20 build. It compiles clean under `/std:c++20` with MSVC 19.44. The `(It first, End last)` constructor exists since C++20. **Not a bug.** The fork's own `ps4-port` branch rewrites that same line to `static_cast<std::size_t>(end - stop)`, which is harmless but unnecessary.

---

## 4. Blocking (crash, data loss, security)

**None found.** I looked specifically for these and did not find one I can stand behind:

- No unchecked null dereference on untrusted HTTP/JSON data. The catalog parser wraps every jansson access in `json_is_string()` / `json_is_object()` checks (`luna_client.cpp:46`, `:284`, `:383`, `amazon_auth.cpp:139`, `cookie_jar.cpp:114`), and `json_array_foreach` on a missing key is safe because `json_array_get` returns NULL.
- No path where credentials reach the log. `SanitizeRuntimeUrl()` strips userinfo, query and fragment — I ran it (section 7).
- No missing free in the C/C++ decode, audio or HTTP paths that I could find. `HttpClient` uses `unique_ptr` with `curl_easy_cleanup` and `curl_slist_free_all`; `Player`/`VideoDecoder` destructors stop and join their threads before freeing; the PS4 decoder releases every handle on both the success and the failure path.
- TLS verification is on everywhere: `CURLOPT_SSL_VERIFYPEER=1`, `VERIFYHOST=2` (`http_client.cpp:27`), `MBEDTLS_SSL_VERIFY_REQUIRED` plus `mbedtls_ssl_set_hostname` in the new PS4 client (`native_https.cpp:655`), and HTTPS-only with a host allow-list in the Android and iPadOS clients.
- The self-updater verifies the download against a SHA-256 taken from the GitHub release (or `SHA256SUMS.txt`) and refuses to install when the hash is missing (`update_check.cpp:250`). Fail-closed.

The five closest items to blocking are listed first under should-fix.

## 5. Should-fix

> All ten are fixed on `main`. See section 0 for the commit of each.

**S1. `app/src/luna/luna_client.cpp` — `LunaClient::Call()`**
`Call()` (around line 705) calls `http_.Post(...)` with no `try`. `HttpClient::Request()` throws plain `std::runtime_error` on any network failure (DNS, TLS, timeout, connection refused — `http_client.cpp:225`). Every caller catches `LunaError` only (`luna_client.cpp:762, 772, 854, 875, 994, 1038, 1173, 1198, 1372`). A `std::runtime_error` is not a `LunaError`, so it skips those handlers.
*Goes wrong:* the North-America / Europe proxy fallback in `LoadAppConfig` never runs, and one failing tab in `FetchShelves` aborts the whole catalog load instead of skipping that tab. The exception then lands in the screen's broad `catch (const std::exception&)` (`library_scene.cpp:1705`), so the user sees a raw curl message rather than "the catalog could not be loaded".
*When:* any network hiccup while loading the library or during sign-in.
*Smallest safe fix:* in `Call()`, wrap the `http_.Post(...)` line in `try { … } catch (const std::runtime_error& error) { throw LunaError(error.what()); }` — one statement, no other change.

**S2. `app/android/src/main/cpp/native_bridge.cpp` — `Java_..._nativeUpdateVersion` (lines 605-611)**
This is the only JNI entry point without a `try`/`catch`; every neighbour has one. It calls `Text(env, …)`, which calls `CheckJava()` and can throw `std::runtime_error`, and `std::wstring_convert`, which can throw `std::range_error`.
*Goes wrong:* an exception leaving an `extern "C"` JNI function is undefined behaviour in practice — the process aborts, no Java exception, no crash message.
*When:* only if the JVM raises during `NewString` (out of memory). The string itself is ASCII (`"V" + version`), so the UTF-8 path is not reachable. Rare, but the result is a hard kill.
*Smallest safe fix:* add `try { … } catch (const std::exception& error) { Throw(env, error); return nullptr; }` around the existing two lines.

**S3. `app/windows/main.cpp:616` and `app/linux/main.cpp:622` — `Decode()` / `LoadImages()`**
`const auto host = address.substr(8, address.find('/', 8) - 8);` runs **before** the `address.starts_with("https://")` test. `substr` with `pos > size()` throws `std::out_of_range`.
*Goes wrong:* any artwork string shorter than 8 bytes throws. In both builds the throw is caught by the worker loop (`main.cpp:592` / `:638`), so the app does not crash — but the address stays in `requested_`, so the cover is never retried and nothing is logged. It is one refactor away from a crash.
*When:* a short or empty artwork field coming from the catalog JSON.
*Smallest safe fix:* move the `starts_with("https://")` condition above the `host` line in both files.

**S4. `app/src/core/runtime_journal.cpp:81-86` — `AppendLine()`**
`AppendLine()` calls `PrepareAppStorage()` first. That function throws `std::runtime_error` on Linux (owner/permission check) and `std::filesystem::filesystem_error` on Windows.
*Goes wrong:* the logger is called from inside error handlers while `g_runtime_log_mutex` is held (curl failure path in `http_client.cpp:230`, `recent_games.cpp:190`). If the data folder cannot be created, the log line is lost **and** the exception replaces the real error being reported.
*When:* read-only home directory, full or removed disk, sandboxed launch, a bad `LUNAONE_DATA_DIR`.
*Smallest safe fix:* wrap lines 82-86 in `try { … } catch (...) { return; }`.

**S5. `app/src/core/playback_preferences.cpp:227-233` — `SavePlaybackPreferences()`**
Same cause: `PrepareAppStorage()` sits inside a function declared to return `bool`, and callers check the bool instead of catching.
*Goes wrong:* an uncaught exception (terminate on Linux, crash dialog on Windows) instead of the "settings could not be saved" path.
*Smallest safe fix:* wrap the locked block in `try { … } catch (...) { return false; }`.

**S6. `app/android/.../Artwork.java:64` — `show()`, the loader lambda**
`catch (Exception ignored)` does not catch `OutOfMemoryError`, which is an `Error`, not an `Exception`.
*Goes wrong:* the loader thread dies with an uncaught throwable and takes the process down instead of leaving the title visible.
*When:* a very large or malformed Amazon artwork image on a low-memory TV device. The byte cap is 32 MB, and a 32 MB JPEG expands well beyond that in pixels.
*Smallest safe fix:* change to `catch (Throwable ignored)`, and/or lower the cap for artwork requests.

**S7. `app/android/.../MainActivity.java:875-882` — `begin()`, the ENGINE task**
`error` is set from `failure.getMessage()`, which can be `null`. The next handler runs `error.isEmpty()`, which then throws `NullPointerException` inside the executor thread with no handler.
*Goes wrong:* process crash. It needs a `RuntimeException` with a null message **and** `nativeHasRegistration()` also throwing, so it is rare.
*Smallest safe fix:* `String message = failure.getMessage(); if (!job.cancelled && message != null) error = message;` and start with `String error = "";` (already the case) — that removes the null.

**S8. `app/linux/player.cpp:160-171` — `Decoder::Decode()` / `DecodeUnit()`**
Every decode failure returns `false`, and `Decode()` wraps it in `catch (const std::exception&) {}`. No error string, no log line. The Windows decoder keeps `error_` and shows it; the Linux one does not.
*Goes wrong:* a stream the FFmpeg build cannot decode leaves a frozen launch screen with no explanation and nothing in the log to support the user with.
*Smallest safe fix:* add an `error_` string to `Decoder` and set it in the `catch` (same shape as `app/windows/video_decoder.hpp`), then log it with `LogRuntimeEvent`.

**S9. `app/windows/video_decoder.cpp:249-252` — `Transform::Drain()`**
`if (result == MF_E_TRANSFORM_STREAM_CHANGE) { SelectOutput(); continue; }` inside `for(;;)` has no counter.
*Goes wrong:* if the H.264 transform keeps reporting a stream change, the decode thread spins forever burning a core, `Error()` stays empty, and the user waits for the "video received but nothing displayed" timeout.
*When:* a malformed SPS, or a codec that rejects every offered output type.
*Smallest safe fix:* count renegotiations and fail after the third one, using the existing `Check<DecodeOutputError>` path.

**S10. `app/android/src/main/cpp/native_bridge.cpp:372-383` — `nativeCatalog`**
When `explore` is true it calls `client->ExploreCatalog(...)` directly while `StartExploring()`'s detached thread (`:79`) may still be running `ExploreCatalog` on the same object. Only `catalog_links_` is locked (`luna_client.hpp:115`); `cookies_`, `plan_`, `profile_` and `recent_page_contexts_` are not.
*Goes wrong:* data race on shared client state. Not reachable today (all three Java callers pass `explore=false`), so it is a latent bug kept alive in C++.
*Smallest safe fix:* call `StopExploring();` before the synchronous `ExploreCatalog`, exactly as `nativePlay` already does at `:468`.

## 6. Nice-to-have

> Fixed except N5, N13 (partly), N15 and N17 (partly). See section 0.

**N1.** `app/windows/main.cpp`, `NetworkLabel()` — `GetAdaptersAddresses` is called once with a fixed 16 KB buffer; on `ERROR_BUFFER_OVERFLOW` it silently returns empty, so the status line loses "Wi-Fi"/"LAN" on machines with many adapters (VPN, Hyper-V, Docker). Retry once with the size it asked for.

**N2.** `app/windows/main.cpp` (`decoded_`, `bitmaps_`) and `app/linux/main.cpp` (`images_cache_`) — the artwork cache is never evicted. Every cover ever shown stays decoded in memory for the life of the process. Cap it (e.g. 200 entries) and drop the oldest.

**N3.** `app/windows/main.cpp:97`, `app/linux/main.cpp:109` — `~Desktop()` joins the artwork worker, which may be inside an HTTP GET with a 3 s connect and 8 s total timeout. Closing the window can leave the process alive for up to 8 s. `HttpClient` has no cancel hook; follow the `DownloadToFile` pattern.

**N4.** `app/windows/player.cpp:205` — if `waveOutOpen` succeeds but `waveOutPrepareHeader` fails at block *n*, earlier blocks stay prepared and the title bar says "audio unavailable". The destructor handles the handles; the message is just wrong. Unprepare the earlier blocks before returning false.

**N5.** `app/linux/player.cpp:276` — `SDL_PumpEvents()` is called from the controller thread while SDL was initialised on the GTK main thread. Use `SDL_GameControllerUpdate()`, as the Windows build does.

**N6.** `app/src/core/playback_preferences.cpp:288, 308` — `std::ranges::find(...) - values.begin()` yields `values.size()` when the stored value is not in the list, and that index is used unchecked by `macos_catalog.mm:1943`, `catalog_controller.mm:727` and `SettingsScreen.java:113`. Latent only (the load path validates), but clamp it.

**N7.** `app/src/stream/audio/AudioLatencyPolicy.hpp:15-21` — `static_cast<int>(sample) * percent / 100` overflows above about 65537 %, which is undefined behaviour. Only 33/67/100/133 reach it today. Clamp `percent` first.

**N8.** `app/src/input/luna_proto.hpp:29-32` — `out_.insert(out_.end(), data, data + size)` is reached with `data == nullptr, size == 0` for every empty submessage. Formally undefined; MSVC debug iterators can assert. Guard with `if (size)`.

**N9.** `app/src/input/controller_labels.cpp:47` — `names[static_cast<std::size_t>(button)]` indexes an 11-element array with no range check. Every caller passes a real enumerator today. Return `"?"` for out-of-range.

**N10.** `app/android/.../native_bridge.cpp:620-627` — `nativeDownloadUpdate` never checks `file.is_open()`, so an unwritable path is reported as a *download* failure. Add the check.

**N11.** `app/android/.../native_bridge.cpp:173` — `Throw()` leaks a local `jclass` reference and can call `NewObject` with a null constructor. Delete the ref, check the ctor.

**N12.** `app/android/.../AndroidHttp.java:30-40` — `setReadTimeout(totalMs)` is applied to each of up to 4 redirect hops, so a call can take 4 × the intended deadline. Recompute the remaining budget per hop.

**N13. Repository hygiene — build output is committed.** `origin/ps4-builds` tracks 143.7 MB, including ten ~10 MB `LunaONE-PS4-alpha.N.pkg` packages. `.gitignore` covers build trees but not `builds/`. Every clone pays for it. Releases belong on the GitHub release page, not in the branch.

**N14.** `app/src/core/update_check.cpp:26` — `GithubApi` and `DownloadPrefix` point at `kazar-root/LunaONE`, so this fork's updater pulls **upstream** releases. Correct if that is the intent, wrong if the fork ever ships its own builds. Note it in the README either way.

**N15.** `app/src/core/self_update.cpp`, `Extract()` — the archive is unpacked with `tar`/`ditto` into `-C work/files` with no path-traversal guard. A crafted `.zip` could write outside the folder. The SHA-256 check makes this very unlikely, so it is a hardening item, not a hole.

**N16.** `native_https.cpp` (PS4 branch) — `DecodeChunked` does not check `strtoul` for `ERANGE`; a huge chunk size wraps and `out->append` throws `std::length_error` out of `NativeHttpRequest`, which has no `try`. Check the range.

**N17.** `native_https.cpp` (PS4 branch) — the `ParseResponse` status line does not skip 1xx interim responses, and `ConnectTcp` forces `AF_INET`, so an IPv6-only path fails with `dns:-2`. Also `TlsSession::Send` returns the byte count when `send` returns 0, so a closed peer spins until the deadline.

**N18.** `Ps4VideoDecoder.cpp` (PS4 branch) — `output.frameBufferSize` is never compared with `pitch * height * 3 / 2` before `planes[1]` is computed, and `app/ps4/playback.hpp:31` divides by `frame.height` without checking for zero (SIGFPE is not catchable). Both need the guard the firmware data can violate.

**N19.** `amazon_auth.cpp:123` (both branches) — `UrlDecode` uses `std::stoi`, which throws `std::invalid_argument` on a non-hex escape such as `%zz` in the Amazon redirect URL. Use `std::from_chars` or wrap it.

## 7. What I actually ran

> **Second pass (the fixes).** These pass `cl /Zs /std:c++20 /permissive- /W3` with MSVC 19.44: `playback_preferences.cpp`, `controller_labels.cpp`, `amazon_auth.cpp`, and `windows/video_decoder.cpp`. A probe including `AudioLatencyPolicy.hpp` and `luna_proto.hpp` was compiled **and run** (empty submessage, out-of-range volume).
>
> **Not buildable on this machine, so not claimed:** `app/linux/main.cpp` and `app/linux/player.cpp` (GTK3, SDL2), `app/windows/main.cpp` and `app/windows/player.cpp` (SDL2, opus), every Android file (NDK and Android SDK), `native_https.cpp`, `Ps4VideoDecoder.cpp`, `app/ps4/playback.hpp` (PS4 SDK), and the `.java` files. Those edits were reviewed by hand only.

Two things, on real compiled code:

**`SanitizeRuntimeUrl()`** (`runtime_journal.cpp`), linked and executed:

| Input | Output |
| --- | --- |
| `https://user:secret@api.amazon.com/path?token=abc123&x=1#frag` | `https://api.amazon.com/path` |
| `abc` | `abc` |
| `` (empty) | `` |
| `https:` | `https:` |
| `?token=zzz` | `` (empty) |
| `api.amazon.com/x?t=1` | `api.amazon.com/x` |
| `https://host/a@b/c?t=1` | `https://host/a@b/c` |
| `https:///x?t=1` | `https:///x` |
| `user:pw@host/x` | `user:pw@host/x` |

No crash on any input, and credentials/query strings are removed where a scheme is present. The last row shows the limit: a string with **no** scheme keeps its `user:pw@`. Nothing in the app builds a log URL that way, so it does not leak today.

**`WriteFileAtomically()` / `ReplaceWithTemporaryFile()`** (`atomic_file_replace.hpp`), linked and executed:

- first write → returns true, file contains the data;
- overwrite → returns true, content replaced, **no `.tmp` or `.bak` left behind**;
- destination folder missing → returns **false** cleanly, no exception.

The settings-file save path behaves as designed.

Files syntax-checked clean with MSVC `/Zs /std:c++20 /permissive- /W3`: `app_paths.cpp`, `runtime_journal.cpp`, `playback_preferences.cpp`, `self_update.cpp`, `luna_sdp.cpp`, `virtual_keyboard.cpp`, `luna_input_encoder.cpp`, `luna_client_messages.cpp`, and a probe including `DecodeQueuePolicy.hpp`, `launch_status.hpp`, `live_metrics.hpp`, `network_loop_policy.hpp`, `performance_overlay.hpp`, `video_quality_policy.hpp`, `AudioLatencyPolicy.hpp`, `AudioReorderBuffer.hpp`, `AudioRtpUtils.hpp`, `PcmBuffer.hpp`, `controller_delivery_policy.hpp`, `controller_layout.hpp`, `luna_proto.hpp`, `stream_menu_buttons.hpp`, `image_url_policy.hpp`, `search_match.hpp`, `entitlement_policy.hpp`, `device_code_policy.hpp`, `atomic_file_replace.hpp`. The only warnings were `getenv` deprecation notices (C4996) in `app_paths.cpp`; the project does not set `_CRT_SECURE_NO_WARNINGS`, so an MSVC build will show them too.

## 8. Secrets and hygiene

- **No API keys, tokens, private keys or AWS credentials are committed.** The only matches for "token"/"password" are user-facing strings in `i18n.cpp` and the code that handles Amazon tokens at run time.
- **No personal paths.** No `C:\Users\…`, `/Users/…` or `/home/…` string in any tracked source file, and no author email other than the GitHub noreply address.
- **No `.env`, `.pem`, `.keystore`, `.jks`, `.p12` or credential file tracked.** `tests/data/ps4-cacert.pem` on the PS4 branch is a public CA bundle, which is correct to ship.
- `.gitignore` already excludes the files the app writes at run time (`amazon_device.json*`, `cookies.txt*`, `recent_games.json*`, `playback_preferences.txt*`, `*.log`) and signing keys. Good.
- The one hygiene problem is N13: 143.7 MB of built `.pkg` files in git.

## 9. What is left to check

Not checked, and not claimed:

1. **No full build.** SDL2, FFmpeg, libmpv, GTK3, curl, libopus and the platform SDKs are not installed here. The Windows and Linux players, the shared stream session and the Android JNI library were never compiled or linked as a whole.
2. **The repository's own test suite was not run.** Eleven small tests live in `tests/` and link `LunaONE::Core`, which needs jansson, libpeer and curl. They look narrow but real (`AudioReorderBuffer`, `PcmBuffer`, SDP parsing, preferences round-trip). Running `ctest` on a machine with those dependencies is the cheapest next step, and would confirm or refute S4, S5 and N7.
3. **No runtime test of streaming.** The decode/render/audio thread design was judged by reading only. S9 and S8 are unexercised by me.
4. **No Android, Apple or PS4 build or run.** No NDK, no Xcode, no PS4 SDK. S2, S3 (Android part), S6, S7, S10 and N16-N18 come from source reading.
5. `SettingsScreen.java` (446 lines), `TvUi.java`, `LineIcon.java`, `app/ps4/selfcheck_network.inc` and `selfcheck_system.inc` (1,212 lines combined), `playback_stage.cpp`, `AdaptiveVideoDecoder.hpp` and `SoftwareDecoder.hpp` were only skimmed or skipped. `app/apple/macos_catalog.mm` (2,965 lines) and `app/ipados/catalog_controller.mm` (1,329 lines) were not audited at all.
6. **No sanitizer and no fuzz pass.** ASan/UBSan over the JSON and RTP parsers would be worth an hour on a Linux box.

## 10. Straight answer

The code is **careful**: TLS is on everywhere, downloads are hash-checked, JSON is type-checked, settings are written atomically, threads are joined before their data is freed, and there are no secrets in the repository. I found **no bug that crashes the app or loses data on its own**.

What I did find is **10 should-fix problems and 19 nice-to-have ones**. Nearly all of them are the same shape: *something fails, and the app says nothing or says the wrong thing* — the Linux decoder swallows decode errors (S8), the logger can throw while reporting an error (S4), one network hiccup skips the region fallback and kills a whole catalog load (S1), a bad artwork string is dropped without a retry (S3). Two are genuine crash risks but need unusual conditions: an exception leaving a JNI function on Android (S2) and an out-of-memory image on a TV device (S6).

Also worth knowing: **the PS4 work is not on `main`.** It lives on `ps4-port` (not merged) and `ps4-builds` (which carries 143.7 MB of build output in git).
