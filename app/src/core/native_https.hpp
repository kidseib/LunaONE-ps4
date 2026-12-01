// SPDX-License-Identifier: GPL-3.0-only
//
// A small HTTPS client for the PS4 build that uses only BSD sockets and the
// Mbed TLS already linked into the application. Alpha 8 hardware evidence: the
// console's libcurl cannot create its multi handle (curl_multi_init returns
// null, every transfer fails with 27 in 0 ms), while this transport answered
// the real create/codepair with 200 and a verified certificate. It is the PS4
// transport; desktop builds keep libcurl.
//
// The interface is deliberately plain C++ so the same source can be compiled
// against a host Mbed TLS for testing (LUNACORE_NATIVE_HTTP_HOST_TEST).
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace lunanx
{

struct NativeHttpResult
{
    // True when a complete HTTP response was received. |status| then carries
    // the HTTP status; Amazon's 4xx JSON answers are normal results.
    bool ok = false;
    int status = 0;
    std::string body;
    // Short, secret-free reason: "connect:ECONNREFUSED", "tls:-0x2700",
    // "timeout", "body:short". Never a URL, a header or a body.
    std::string error;
    // 0 means the certificate chain and host name verified. -1 means the
    // connection was not TLS at all.
    long verify = -1;
    std::string ip;
    long long elapsed_ms = 0;
    int handshake_ms = 0;
    std::size_t bytes = 0;
    bool chunked = false;
    // Amazon's `x-amzn-errortype` header, value only. The caller needs it to
    // report why a 4xx happened; it never contains a token or a URL.
    std::string error_type;
};

// One request/response exchange, following up to three redirects. |ca_path|
// defaults to the CA bundle shipped inside the package.
NativeHttpResult NativeHttpRequest(
    const std::string& method,
    const std::string& url,
    const std::string& user_agent,
    const std::vector<std::string>& headers = {},
    const std::string& body = {},
    long timeout_seconds = 20,
    const std::string& ca_path = "/app0/cacert.pem",
    // 0 keeps the 4 MiB request cap. Media downloads pass their own bound.
    std::size_t max_body_bytes = 0);

// TCP connect time only: a close estimate of one network round trip, with no
// DNS-lookup or TLS-negotiation component. -1 when no connection was made.
// Used where libcurl's CURLINFO_CONNECT_TIME used to be read.
int NativeTcpLatencyMs(const std::string& url, long timeout_ms = 3000);

// False on hosts without the implementation (desktop builds keep libcurl).
bool NativeHttpsAvailable();

} // namespace lunanx
