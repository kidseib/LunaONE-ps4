# Alpha 8 findings: what `curl 27` actually is, and the transport that replaces it

This document records what the alpha 7 console run proved, what libcurl does
that makes every transfer fail in zero milliseconds, why that failure is
reported as "out of memory" although no allocation fails, and what alpha 8 ships
in response. Hardware results and assumptions are kept apart at the end.

## What the console reported (alpha 7)

| Probe | Result |
| --- | --- |
| Direct memory | 4608 MB |
| `malloc 256x4k`, 128 MB, 16 MB, `mmap` 1/16/64 MB, 8 MB vector, thread | all passed |
| libcurl / Mbed TLS | 8.23.0 / 3.6.7 |
| `curl_easy_init` | passed |
| `psa_crypto_init`, entropy, CA parse (7 certificates), cipher suites | passed (0, ok, 7, 170) |
| DNS for `api.amazon.com`, `www.amazon.com`, `luna.amazon.com` | passed |
| TCP connect-only to `api.amazon.com:443` | **`curl=27`, status 0, 0 ms, no error text** |
| Plain HTTP `www.amazon.com` | **`curl=27`, status 0, 0 ms, no error text** |
| HTTPS `www.amazon.com`, HTTPS `api.amazon.com`, `create/codepair` | **`curl=27`, status 0, 0 ms, no error text** |
| Private and public directories | exist, write/read pass |
| `/data/lunaone-public/ps4-runtime.log` over FTP | **not visible** |
| `/mnt/usb0..2` | not visible (`0x80020002`, ENOENT — the sandbox has no `/mnt`) |

The decisive shape is the same for all four network probes: **27, status 0,
zero milliseconds, empty error buffer, no primary IP**. A real allocation
failure inside a connection attempt cannot behave that way — DNS is already
proven to work, the connect-only probe never reaches TLS, and a failure after a
socket existed would show a non-zero elapsed time and usually a socket errno.

## What curl 8.23.0 does before it touches the network

`curl_easy_perform` (lib/easy.c) creates an implicit multi handle for every
single transfer:

```c
  if(data->multi_easy)
    multi = data->multi_easy;
  else {
    /* this multi handle will only ever have a single easy handle attached to
       it, so make it use minimal hash sizes */
    multi = Curl_multi_handle(16, 1, 3, 7, 3);
    if(!multi)
      return CURLE_OUT_OF_MEMORY;
  }
```

That `return CURLE_OUT_OF_MEMORY` is the mapping this release is about: **any**
failure to build the multi handle is reported as OOM, with no error text and no
I/O. `Curl_multi_handle` (lib/multi.c) allocates a handful of small tables —
which the console's allocator can serve — and then does this:

```c
#ifdef ENABLE_WAKEUP
  if(Curl_wakeup_init(multi->wakeup_pair, TRUE) < 0)
    goto error;
#endif
#ifdef ENABLE_INTERNAL_WAKEUP
  if(Curl_wakeup_init(multi->wakeup_internal, TRUE) < 0)
    goto error;
#endif
  if(Curl_probeipv6(multi))
    goto error;
```

- `Curl_probeipv6` compiles to `CURLE_OK` when IPv6 is disabled, and this build
  passes `-DENABLE_IPV6=OFF`, so it is not the cause.
- `Curl_wakeup_init` is the pair curl uses so another thread can interrupt
  `curl_multi_poll` through `curl_multi_wakeup`. This application never calls
  that function, and it never uses one easy handle from two threads.
- `ENABLE_INTERNAL_WAKEUP` is unconditional in 8.23.0, so a failure there is
  fatal for **every** easy handle, including a connect-only one, which is
  exactly what the console shows.

The wakeup backend is chosen when curl is configured, from three primitives:

| Backend | Primitive | Note |
| --- | --- | --- |
| `wakeup_eventfd` | `eventfd()` | Linux only |
| `wakeup_pipe` | `pipe()` + `fcntl(O_NONBLOCK)` | used when `HAVE_PIPE` was detected |
| `wakeup_socketpair` | `socketpair(AF_UNIX, SOCK_STREAM)` | needs `USE_UNIX_SOCKETS`, which this build disables, so `HAVE_SOCKETPAIR` must stay 0 |
| `wakeup_inet` | listener + connect on `127.0.0.1` | used when neither of the above was detected — the likely case for a cross-configured build whose `check_function_exists` cannot link a PS4 executable |

If that primitive is unavailable to a PS4 title, curl cannot create a multi
handle, and therefore cannot make any request at all — with the exact symptom
the console printed. Patching `Curl_multi_handle` alone would not be enough:
`curl_multi_poll` adds `multi->wakeup_pair[0]` to its poll set unguarded, so a
"BAD" pair has to be handled there too. No public curl option avoids the handle.

Alpha 8 therefore (a) measures which primitive the console lacks, and (b) stops
depending on the whole path.

## The fix: an independent transport for the PS4 build

`app/src/core/native_https.cpp` is a small HTTPS client built from BSD sockets
and the Mbed TLS already linked into the application:

- DNS through `getaddrinfo`, IPv4, non-blocking `connect` with `select` and a
  deadline.
- Mbed TLS 3.6.7 with `MBEDTLS_SSL_VERIFY_REQUIRED` and
  `mbedtls_ssl_set_hostname`, so an untrusted chain **or** a certificate for
  another host ends the handshake. The CA bundle is the one in the package.
- HTTP/1.1 with `Connection: close` and `Accept-Encoding: identity` (no
  compression), `Content-Length` and chunked responses, up to three redirects.
- No URL, header, body or token is ever written to a log line; the journal gets
  a transport verdict, a status, a duration and a short error name.

`HttpClient::Request` keeps using libcurl first — a working curl is the better
client — and on the PS4 build, when `curl_easy_perform` fails **before the
request can reach Amazon** (out of memory, init, name resolution, proxy,
connect or TLS-handshake failures), records the curl code and retries the same
request on the native transport. A timeout or a receive error is not retried:
the request may already have been served, and the callers POST non-idempotent
operations (device code, player login, game session). When the native request
answers, the response is returned as if curl had produced it, so sign-in,
registration and catalog code are unchanged. Every request writes one
`https_curl_failed_native_used` line naming both results.

Redirects are handled more strictly than a browser would: a redirect that would
take an `https` request to `http` is refused (`redirect:downgrade`), and
`Authorization` and `Cookie` are dropped when the redirect changes host, so a
request aimed at `api.amazon.com` cannot carry credentials to whatever host the
response names.

### Verified locally, before this release

The transport source was compiled against Mbed TLS 3.6.7 (the exact version the
package links) and run from a Linux host against the live endpoints:

```
https api.amazon.com   ok=1 status=403 verify=0 ip=98.82.x.x ms=74 hs=5 bytes=521
https www.amazon.com   ok=1 status=200 verify=0 ip=3.170.x.x ms=79 hs=5 bytes=7947
http  www.amazon.com   ok=1 status=200 verify=0 ip=18.165.x.x ms=64 hs=5 bytes=7947
amazon codepair        ok=1 status=200 verify=0 ip=98.82.x.x ms=131 hs=6 bytes=415
  body: {"polling_interval_in_seconds":3,"secureSessionToken":"Sst1|...
bad host (must fail)   ok=0 status=0 verify=-1 err=tls:-0x2700
```

The codepair request — the one that fails on the console — returned a real
device code, and a certificate for the wrong host was refused, so verification
is not weakened to make the connection work. What this proves is the
implementation and the protocol; it does **not** prove the PS4's socket path, so
alpha 8 asks the console to confirm it (next section).

## Compared with proven PS4 homebrew

GMCA (Gamepad Media Center Aggregator, `thcolin/gamepad-media-center-aggregator`,
Apache-2.0) is a native client that runs on the PS4 among other consoles, and its
release notes are a record of what actually breaks on Orbis:

- "A closed connection no longer kills the app (SIGPIPE)" — a write to a socket
  the peer had already closed terminated the process. The native transport sets
  `SO_NOSIGPIPE` on every socket (FreeBSD, and therefore Orbis, has that option)
  and passes `MSG_NOSIGNAL` to `send` where the platform defines it, so a peer
  that hangs up becomes a `send:` error instead of an exit.
- "Network timeouts fire again: they counted CPU time" — a server that did not
  answer kept their app waiting. This transport never relies on
  `SO_RCVTIMEO`/`SO_SNDTIMEO`: every wait is `select()` with a `timeval` derived
  from `std::chrono::steady_clock` and the request's own deadline.
- Its packaging path (a PKG installed with GoldHEN) matches what
  `app/ps4/package.sh` already produces, so nothing about the install step
  needed to change.

What is not borrowed is GMCA's HTTP stack: the failure this release fixes is
inside libcurl's multi-handle initialisation, so the transport has to be this
project's own BSD-socket + Mbed TLS code. Only the two platform behaviours above
are taken from it, and both are visible in the transport source.

## New self-check lines (alpha 8)

| Line | What it proves |
| --- | --- |
| `pipe` | `pipe()` + a byte each way. This is curl's first wakeup choice. |
| `socketpair af_unix` | `socketpair(AF_UNIX, SOCK_STREAM)`, curl's second choice. |
| `loopback tcp` | listener + connect on `127.0.0.1`, curl's fallback choice. |
| `curl multi init` | `curl_multi_init()` directly. `null` reproduces alpha 5–7 in one line. |
| `curl_global_init` | the global-init code, which alpha 7 checked only at boot. |
| `curl setopt` | whether curl accepted every option the probes set; a rejection names the option and its code. |
| `native tcp api.amazon.com:443` | raw socket connect, no libcurl, no TLS. |
| `native http www.amazon.com` | the new transport over plain HTTP: resolver, socket and parser without TLS. |
| `native https api.amazon.com` | the new transport, TLS verified. |
| `native amazon codepair` | the new transport on the exact sign-in request. |
| `public log file` | the readable copy is reopened like FTP would, with its modes and contents checked. |

Reading them together:

- `native tcp` fails → the console cannot open a socket to that host; nothing
  above it can work, and the error is the network, not the HTTP stack.
- `native tcp` passes but `native https` fails → the fault is in this transport
  (error names the stage: `connect:`, `tls:`, `tls_read:`).
- `native codepair` returns `status=200` → sign-in proceeds through it even if
  every curl line stays at 27. That is the alpha 8 fix working.
- `curl multi init: null` plus a failing `pipe`/`socketpair`/`loopback tcp`
  identifies precisely which wakeup primitive the sandbox denies, which is what
  a future curl rebuild (or a source patch) needs to know.

## The readable log problem

Alpha 7 created `/data/lunaone-public` with `sceKernelMkdir(..., 0755)` and
opened `ps4-runtime.log` with mode `0644`. Both modes pass through the title's
**umask**, and a `077` umask turns those into `0700` and `0600` — a directory
the app can use and no other process can enter, which is exactly "the private
log exists but the public file is not visible over FTP". The self-check reported
the private journal's size, so the two facts were never tested separately.

Alpha 8:

- applies the intended mode with `sceKernelFchmod` after creation, which the
  umask does not filter, and reports the resulting mode in the boot line
  (`readable_log_ready ... dir=mode=0755 uid=1 ... file=mode=0644 ...`);
- verifies with a *fresh* descriptor: the file must exist, the directory must
  allow another process to enter, the file must be `0644`, it must contain
  journal lines, and it must contain no `://` URL and no token field;
- prints that verdict in the self-check as `public log file`, including the
  mode, owner and byte count that were actually observed;
- applies the same `fchmod` after a 512 KiB rotation, which recreates the file
  and would otherwise put it back at `0600`.

The private directory keeps its `0700` and its owner check. Nothing is widened
and no credential file is made readable.

## Verified against assumed

| Claim | Status |
| --- | --- |
| The alpha 7 console results quoted above | **Hardware**, reported by the tester |
| `curl 27` at 0 ms with no error text is `curl_easy_perform` failing to build its multi handle | **Source-level proof** of the code path; the console line `curl multi init` confirms it on the device |
| The failing primitive is the wakeup pipe/socketpair/loopback | **Hypothesis**, ranked by elimination; the three new primitive lines decide it |
| The native transport performs a verified TLS codepair request | **Verified on a host** against the live endpoint, same Mbed TLS version, same source |
| The native transport works on the PS4 | **Not verified yet** — that is what `native tcp`, `native https` and `native amazon codepair` are for |
| The public log is readable by another process after alpha 8 | **Not verified yet** — the self-check line `public log file` reports it |
| `/mnt` is absent from the title namespace | **Hardware**, `0x80020002` on all three roots; unchanged by alpha 8 |

## What alpha 8 deliberately does not do

- It does not patch curl's source in this release. The evidence points at the
  wakeup pair, but a patch would also have to guard `curl_multi_poll`, and
  without the console's primitive lines it would be a guess. The native
  transport restores the feature now; the primitive lines make a targeted curl
  rebuild or patch decidable in the next release.
- It does not widen `/data/lunaone`, and it does not move the device token.
- It does not change the streaming, decoding, audio or input paths.
