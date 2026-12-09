# Alpha 9 findings: the application now uses the transport that works

## What the hardware established (firmware 14.020.001, alpha 8)

The alpha 8 self-check reported **46 passed, 6 failed, 4 info**. Every failure
belonged to libcurl: `curl_multi_init()` returned null and every curl transfer
failed with code 27 in 0 ms. Everything that does not use curl passed:

| Probe | Hardware result |
| --- | --- |
| `native http www.amazon.com` | status 200 |
| `native https api.amazon.com` | status 403, `tls=0` (certificate and host verified) |
| `native amazon codepair` | status 200, `tls=0`, 415 bytes |
| memory, DNS, certificates, public log (`0755`/`0644`) | passed |

So the console can reach Amazon over verified TLS, and the only broken piece was
the library the application was still asking to do it. **Complete login
(activation code, token, catalog) has not been verified on hardware.**

## What alpha 9 changes

1. **Native transport is the PS4 transport.** `HttpClient::Request` returns the
   native response on the console and never calls `curl_easy_perform`. Because
   `Get`, `Post`, sign-in (`amazon_auth.cpp`), registration polling, token
   refresh, catalog and session creation all go through `Request`, they all use
   the working path. `DownloadToFile` writes a bounded native body (128 MiB cap,
   cancel check, no file left behind on failure) and
   `MeasureTcpHandshakeLatencyMs` is a native TCP connect. Desktop keeps libcurl.
2. **Response handling.** `x-amzn-errortype` is parsed and returned in
   `HttpResponse::error_type`; a body shorter than `Content-Length` fails with
   `body:short` instead of being reported as success; chunked framing stays
   strict (`parse:chunk`); transfers are bounded by `max_body_bytes`; redirects
   refuse an `https` to `http` downgrade and drop `Authorization`/`Cookie` on a
   host change; `SO_NOSIGPIPE`/`MSG_NOSIGNAL` keep a closed peer from ending the
   process.
3. **Self-check verdicts.** libcurl is an optional compatibility probe. A
   working curl passes; its known console failure is an `info` line, so the six
   failures above become information about a library the app does not use.
   `transport native` is printed first, and an `auth stages` line states how far
   sign-in can go (codepair → activation code → poll → token → catalog).
4. **Readable log count.** Alpha 8 printed `lines=` from
   `has_journal_line ? 1 : 0`, so a 13 KB file with thousands of records
   reported "1". The verifier now counts newline-terminated records over the
   whole 512 KiB cap, scans the entire file (not the first 2 KiB) for URLs and
   token fields, and prints `lines=` and `scanned=`.

## Verified here, before the release

- Transport compiled against Mbed TLS 3.6.7 and run on a Linux host: live
  `create/codepair` **200**, `www.amazon.com` 200 over HTTP and HTTPS, a
  wrong-host certificate refused (`tls:-0x2700`).
- New response rules against a local server: `body:short`, `parse:chunk`,
  chunked 200 decoded, `errtype=InvalidParameter` on a 400.
- `NativeTcpLatencyMs` returns a millisecond value for `api.amazon.com`.
- CI: host suite and the PS4 cross-build, `pkg_validate`, package and checksum.

## Not verified

- No part of alpha 9 has run on a PS4. The console claims above are alpha 8's.
- Complete login, activation code display, token storage and catalog loading
  remain unverified on hardware. The next console run decides them, and the
  journal (`category=auth`, `category=http`, `transport=native`) is the record.
