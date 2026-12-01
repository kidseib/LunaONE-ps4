# Changelog

Every entry states what was verified and where. A package that has not run on a
console is not "working"; it is "builds and validates".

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
