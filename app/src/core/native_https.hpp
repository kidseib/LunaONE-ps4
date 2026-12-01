// SPDX-License-Identifier: GPL-3.0-only
//
// A small HTTPS client for the PS4 build that uses only BSD sockets and the
// Mbed TLS already linked into the application. It exists because libcurl's
// alpha 7 self-check showed CURLE_OUT_OF_MEMORY (27) for every transfer, in
// zero milliseconds, with an empty error buffer and no socket activity: that is
// `curl_easy_perform` failing while it creates its implicit multi handle, and
// `Curl_multi_handle` fails on the wakeup pipe/socketpair, not on an
// allocation. No public curl API can avoid that handle, so the console gets a
// transport it owns end to end.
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
    // "timeout", "parse:status". Never a URL, a header or a body.
    std::string error;
    // 0 means the certificate chain and host name verified. -1 means the
    // connection was not TLS at all.
    long verify = -1;
    std::string ip;
    long long elapsed_ms = 0;
    int handshake_ms = 0;
    std::size_t bytes = 0;
    bool chunked = false;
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
    const std::string& ca_path = "/app0/cacert.pem");

// False on hosts without the implementation (desktop builds keep libcurl).
bool NativeHttpsAvailable();

} // namespace lunanx
