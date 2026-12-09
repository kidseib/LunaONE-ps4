// SPDX-License-Identifier: GPL-3.0-only
//
// Native HTTPS client: BSD sockets plus the Mbed TLS that is already linked
// into the PS4 build. No libcurl, no multi handle, no wakeup pipe.
//
// Why this exists: every libcurl transfer on the target - including a plain TCP
// connect-only request - returned CURLE_OUT_OF_MEMORY (27) with status 0, 0 ms
// elapsed and no socket, while malloc(128 MB), mmap, DNS, the TLS primitives
// and the CA parse all succeeded; `curl_multi_init()` also returns null there.
// In curl 8.23.0 `curl_easy_perform` creates an implicit multi handle and
// returns CURLE_OUT_OF_MEMORY when that fails (lib/easy.c), and it fails on
// `Curl_wakeup_init()`, a pipe this application never needs. Alpha 8 hardware
// evidence: this transport returned the real codepair (200, 415 bytes) with
// certificate and host-name verification on.
#include "core/native_https.hpp"

#if defined(__ORBIS__) || defined(LUNACORE_NATIVE_HTTP_HOST_TEST)

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
// Defines MBEDTLS_ERR_NET_SEND_FAILED / MBEDTLS_ERR_NET_RECV_FAILED, which the
// BIO callbacks return for a socket error.
#include <mbedtls/net_sockets.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <unistd.h>

namespace lunanx
{
namespace
{

using Clock = std::chrono::steady_clock;

constexpr std::size_t kMaximumBodyBytes = 4u << 20;
constexpr int kMaximumRedirects = 3;
constexpr std::size_t kMaximumCertificateBytes = 256u << 10;

struct ParsedUrl
{
    bool tls = false;
    std::string host;
    std::string port;
    std::string target;
};

struct RawResponse
{
    int status = 0;
    std::string body;
    std::string location;
    bool chunked = false;
    std::string error_type;
};

std::string Lower(std::string text)
{
    for (char& character : text)
        character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
    return text;
}

std::string Trim(const std::string& text)
{
    const auto first = text.find_first_not_of(" \t");
    if (first == std::string::npos)
        return {};
    const auto last = text.find_last_not_of(" \t\r");
    return text.substr(first, last - first + 1);
}

std::string ErrnoName(int code)
{
    switch (code)
    {
        case 0: return "ok";
        case ENOENT: return "ENOENT";
        case EACCES: return "EACCES";
        case EPERM: return "EPERM";
        case ECONNREFUSED: return "ECONNREFUSED";
        case ECONNRESET: return "ECONNRESET";
        case ETIMEDOUT: return "ETIMEDOUT";
        case EHOSTUNREACH: return "EHOSTUNREACH";
        case ENETUNREACH: return "ENETUNREACH";
        case EADDRNOTAVAIL: return "EADDRNOTAVAIL";
        case EMFILE: return "EMFILE";
        case ENFILE: return "ENFILE";
        case EAGAIN: return "EAGAIN";
        case EINVAL: return "EINVAL";
        case EPIPE: return "EPIPE";
        default: return "errno" + std::to_string(code);
    }
}

// Mbed TLS returns negative codes; the hexadecimal form is what its own error
// table prints and what a bug report needs.
std::string MbedError(int code)
{
    if (code == 0)
        return "ok";
    char text[16];
    std::snprintf(text, sizeof(text), "-0x%04X",
                  static_cast<unsigned int>(-code));
    return text;
}

bool ParseUrl(const std::string& url, ParsedUrl* out)
{
    const std::size_t scheme_end = url.find("://");
    if (scheme_end == std::string::npos)
        return false;
    const std::string scheme = Lower(url.substr(0, scheme_end));
    if (scheme == "https")
        out->tls = true;
    else if (scheme == "http")
        out->tls = false;
    else
        return false;

    const std::size_t authority_begin = scheme_end + 3;
    const std::size_t path_begin = url.find('/', authority_begin);
    const std::string authority = url.substr(
        authority_begin,
        path_begin == std::string::npos ? std::string::npos : path_begin - authority_begin);
    if (authority.empty())
        return false;
    out->target = path_begin == std::string::npos ? std::string("/") : url.substr(path_begin);

    const std::size_t colon = authority.rfind(':');
    if (colon != std::string::npos && authority.find(']') == std::string::npos)
    {
        out->host = authority.substr(0, colon);
        out->port = authority.substr(colon + 1);
    }
    else
    {
        out->host = authority;
        out->port = out->tls ? "443" : "80";
    }
    return !out->host.empty() && !out->port.empty();
}

std::string ResolveRedirect(const ParsedUrl& base, const std::string& location)
{
    if (location.rfind("https://", 0) == 0 || location.rfind("http://", 0) == 0)
        return location;
    if (location.empty() || location[0] != '/')
        return {};
    const bool default_port = (base.tls && base.port == "443") || (!base.tls && base.port == "80");
    return std::string(base.tls ? "https://" : "http://") + base.host +
           (default_port ? "" : ":" + base.port) + location;
}

long long MillisecondsLeft(const Clock::time_point& deadline)
{
    const auto now = Clock::now();
    if (now >= deadline)
        return 0;
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        deadline - now).count();
}

// 1 ready, 0 timed out, -1 failed.
int WaitDescriptor(int descriptor, bool for_write, long long milliseconds)
{
    if (milliseconds <= 0)
        return 0;
    fd_set ready;
    FD_ZERO(&ready);
    FD_SET(descriptor, &ready);
    timeval timeout {};
    timeout.tv_sec = static_cast<long>(milliseconds / 1000);
    timeout.tv_usec = static_cast<long>((milliseconds % 1000) * 1000);
    const int result = ::select(descriptor + 1, for_write ? nullptr : &ready,
                                for_write ? &ready : nullptr, nullptr, &timeout);
    if (result < 0)
        return errno == EINTR ? 1 : -1;
    return result > 0 ? 1 : 0;
}

int ConnectTcp(const ParsedUrl& url, long long milliseconds, std::string* ip,
               std::string* error)
{
    addrinfo hints {};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* list = nullptr;
    const int resolved =
        ::getaddrinfo(url.host.c_str(), url.port.c_str(), &hints, &list);
    if (resolved != 0 || !list)
    {
        *error = "dns:" + std::to_string(resolved);
        return -1;
    }

    int descriptor = -1;
    std::string last = "connect:unavailable";
    for (addrinfo* item = list; item; item = item->ai_next)
    {
        descriptor = ::socket(item->ai_family, item->ai_socktype, item->ai_protocol);
        if (descriptor < 0)
        {
            last = "socket:" + ErrnoName(errno);
            continue;
        }
        if (ip && item->ai_addr)
        {
            char text[32] = {};
            if (::inet_ntop(AF_INET,
                            &reinterpret_cast<sockaddr_in*>(item->ai_addr)->sin_addr,
                            text, sizeof(text)))
                *ip = text;
        }
#ifdef SO_NOSIGPIPE
        // A write to a socket the peer already closed raises SIGPIPE, whose
        // default action ends the process. GMCA's PS4 notes record exactly
        // that crash; FreeBSD, and therefore Orbis, has this option.
        int no_sigpipe = 1;
        (void)::setsockopt(descriptor, SOL_SOCKET, SO_NOSIGPIPE, &no_sigpipe,
                           sizeof(no_sigpipe));
#endif
        const int flags = ::fcntl(descriptor, F_GETFL, 0);
        if (flags >= 0)
            ::fcntl(descriptor, F_SETFL, flags | O_NONBLOCK);

        int connected = ::connect(descriptor, item->ai_addr, item->ai_addrlen);
        if (connected != 0 && errno == EINPROGRESS)
        {
            const int ready = WaitDescriptor(descriptor, true, milliseconds);
            if (ready != 1)
            {
                last = ready == 0 ? "connect:timeout" : "connect:select";
                ::close(descriptor);
                descriptor = -1;
                continue;
            }
            int pending = 0;
            socklen_t length = sizeof(pending);
            if (::getsockopt(descriptor, SOL_SOCKET, SO_ERROR, &pending, &length) != 0 ||
                pending != 0)
            {
                last = "connect:" + ErrnoName(pending);
                ::close(descriptor);
                descriptor = -1;
                continue;
            }
        }
        else if (connected != 0)
        {
            last = "connect:" + ErrnoName(errno);
            ::close(descriptor);
            descriptor = -1;
            continue;
        }
        break;
    }
    ::freeaddrinfo(list);
    if (descriptor < 0)
    {
        *error = last;
        return -1;
    }
    return descriptor;
}

bool SendAll(int descriptor, const std::string& data,
             const Clock::time_point& deadline, std::string* error)
{
    std::size_t offset = 0;
    while (offset < data.size())
    {
#ifdef MSG_NOSIGNAL
        const auto written = ::send(descriptor, data.data() + offset,
                                   data.size() - offset, MSG_NOSIGNAL);
#else
        const auto written =
            ::send(descriptor, data.data() + offset, data.size() - offset, 0);
#endif
        if (written > 0)
        {
            offset += static_cast<std::size_t>(written);
            continue;
        }
        if (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
        {
            if (WaitDescriptor(descriptor, true, MillisecondsLeft(deadline)) != 1)
            {
                *error = "send:timeout";
                return false;
            }
            continue;
        }
        if (written < 0 && errno == EINTR)
            continue;
        *error = "send:" + ErrnoName(written < 0 ? errno : EPIPE);
        return false;
    }
    return true;
}

bool ReceiveAll(int descriptor, std::string* out,
                const Clock::time_point& deadline, std::string* error,
                std::size_t limit)
{
    char buffer[4096];
    for (;;)
    {
        const auto count = ::recv(descriptor, buffer, sizeof(buffer), 0);
        if (count > 0)
        {
            out->append(buffer, static_cast<std::size_t>(count));
            if (out->size() >= limit)
                return true;
            continue;
        }
        if (count == 0)
            return true;
        if (errno == EAGAIN || errno == EWOULDBLOCK)
        {
            if (WaitDescriptor(descriptor, false, MillisecondsLeft(deadline)) != 1)
            {
                *error = "recv:timeout";
                return false;
            }
            continue;
        }
        if (errno == EINTR)
            continue;
        *error = "recv:" + ErrnoName(errno);
        return false;
    }
}

bool DecodeChunked(const std::string& input, std::string* out, std::string* error)
{
    std::size_t position = 0;
    for (;;)
    {
        const std::size_t line_end = input.find("\r\n", position);
        if (line_end == std::string::npos)
        {
            *error = "parse:chunk";
            return false;
        }
        std::string size_text = input.substr(position, line_end - position);
        const std::size_t extension = size_text.find(';');
        if (extension != std::string::npos)
            size_text.resize(extension);
        size_text = Trim(size_text);
        char* end = nullptr;
        errno = 0;
        const unsigned long size = std::strtoul(size_text.c_str(), &end, 16);
        // A huge chunk size saturates to ULONG_MAX instead of failing.
        if (end == nullptr || *end != '\0' || errno == ERANGE)
        {
            *error = "parse:chunk_size";
            return false;
        }
        position = line_end + 2;
        if (size == 0)
            return true;
        // Compare without adding: position + size wraps for a very large chunk.
        if (size > input.size() - position)
        {
            *error = "parse:chunk_short";
            return false;
        }
        out->append(input, position, size);
        position += size;
        if (input.compare(position, 2, "\r\n") == 0)
            position += 2;
    }
}

bool ParseResponse(const std::string& raw, RawResponse* out, std::string* error)
{
    // A proxy may answer "100 Continue" before the real response. Step over an
    // interim header block instead of taking it for the answer.
    std::size_t header_begin = 0;
    std::size_t header_end = raw.find("\r\n\r\n");
    while (header_end != std::string::npos)
    {
        const auto first_end = raw.find("\r\n", header_begin);
        const auto stop = first_end == std::string::npos || first_end > header_end ? header_end : first_end;
        const std::string first = raw.substr(header_begin, stop - header_begin);
        const std::size_t space = first.find(' ');
        const int code = space == std::string::npos ? 0 : std::atoi(first.c_str() + space + 1);
        if (code < 100 || code >= 200)
            break;
        header_begin = header_end + 4;
        header_end = raw.find("\r\n\r\n", header_begin);
    }
    if (header_end == std::string::npos)
    {
        *error = "parse:no_headers";
        return false;
    }
    const std::string head = raw.substr(header_begin, header_end - header_begin);
    std::size_t line_end = head.find("\r\n");
    const std::string status_line = head.substr(0, line_end);
    const std::size_t space = status_line.find(' ');
    if (space == std::string::npos)
    {
        *error = "parse:status";
        return false;
    }
    out->status = std::atoi(status_line.c_str() + space + 1);
    if (out->status <= 0)
    {
        *error = "parse:status";
        return false;
    }

    long long content_length = -1;
    std::size_t position = line_end == std::string::npos ? head.size() : line_end + 2;
    while (position < head.size())
    {
        std::size_t end = head.find("\r\n", position);
        if (end == std::string::npos)
            end = head.size();
        const std::string line = head.substr(position, end - position);
        position = end + 2;
        const std::size_t colon = line.find(':');
        if (colon == std::string::npos)
            continue;
        const std::string name = Lower(line.substr(0, colon));
        const std::string value = Trim(line.substr(colon + 1));
        if (name == "content-length")
            content_length = std::atoll(value.c_str());
        else if (name == "transfer-encoding" &&
                 Lower(value).find("chunked") != std::string::npos)
            out->chunked = true;
        else if (name == "location")
            out->location = value;
        else if (name == "x-amzn-errortype")
            out->error_type = value;
    }

    std::string payload = raw.substr(header_end + 4);
    if (out->chunked)
        return DecodeChunked(payload, &out->body, error);
    if (content_length >= 0 && out->status != 204 && out->status != 304)
    {
        const std::size_t declared = static_cast<std::size_t>(content_length);
        // A body cut short — by a closed peer, a deadline or the transport cap —
        // used to be reported as success with the missing bytes silently
        // clipped. The caller then parsed half a JSON document and blamed the
        // protocol. A short body is a transport failure.
        if (payload.size() < declared)
        {
            *error = "body:short";
            return false;
        }
        payload.resize(declared);
    }
    out->body = std::move(payload);
    return true;
}

std::string BuildRequest(const std::string& method, const ParsedUrl& url,
                         const std::string& user_agent,
                         const std::vector<std::string>& headers,
                         const std::string& body)
{
    const bool default_port = (url.tls && url.port == "443") ||
                              (!url.tls && url.port == "80");
    std::string request;
    request.reserve(256 + body.size());
    request += method + " " + url.target + " HTTP/1.1\r\n";
    request += "Host: " + url.host + (default_port ? "" : ":" + url.port) + "\r\n";
    request += "User-Agent: " + user_agent + "\r\n";
    // Compression is refused on purpose: it keeps this client to bytes it can
    // verify, and Amazon honours it.
    request += "Accept-Encoding: identity\r\n";
    request += "Connection: close\r\n";

    bool has_length = false;
    for (const auto& header : headers)
    {
        const std::string lower = Lower(header);
        // These are owned by the transport; a caller copy would duplicate them.
        if (lower.rfind("host:", 0) == 0 || lower.rfind("connection:", 0) == 0 ||
            lower.rfind("accept-encoding:", 0) == 0)
            continue;
        if (lower.rfind("content-length:", 0) == 0)
            has_length = true;
        request += header + "\r\n";
    }
    if (!body.empty() || method == "POST" || method == "PUT")
        if (!has_length)
            request += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    request += "\r\n";
    request += body;
    return request;
}

bool ReadCertificateBundle(const std::string& path, std::string* contents,
                           std::string* error)
{
    const int descriptor = ::open(path.c_str(), O_RDONLY);
    if (descriptor < 0)
    {
        *error = "ca:" + ErrnoName(errno);
        return false;
    }
    contents->clear();
    char buffer[4096];
    for (;;)
    {
        const auto count = ::read(descriptor, buffer, sizeof(buffer));
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
            break;
        contents->append(buffer, static_cast<std::size_t>(count));
        if (contents->size() > kMaximumCertificateBytes)
            break;
    }
    ::close(descriptor);
    if (contents->empty())
    {
        *error = "ca:empty";
        return false;
    }
    return true;
}

// One TLS session, freed whatever happens. The BIO callbacks use the socket
// descriptor directly so the transport never needs an Mbed TLS socket type.
struct TlsSession
{
    mbedtls_ssl_context ssl {};
    mbedtls_ssl_config conf {};
    mbedtls_x509_crt chain {};
    mbedtls_entropy_context entropy {};
    mbedtls_ctr_drbg_context drbg {};
    bool chain_ready = false;
    bool entropy_ready = false;
    bool drbg_ready = false;
    bool ssl_ready = false;
    bool conf_ready = false;

    TlsSession() = default;
    TlsSession(const TlsSession&) = delete;
    TlsSession& operator=(const TlsSession&) = delete;

    ~TlsSession()
    {
        if (ssl_ready)
            mbedtls_ssl_free(&ssl);
        if (conf_ready)
            mbedtls_ssl_config_free(&conf);
        if (chain_ready)
            mbedtls_x509_crt_free(&chain);
        if (drbg_ready)
            mbedtls_ctr_drbg_free(&drbg);
        if (entropy_ready)
            mbedtls_entropy_free(&entropy);
    }

    static int Send(void* context, const unsigned char* data, std::size_t size)
    {
        const int descriptor = *static_cast<int*>(context);
#ifdef MSG_NOSIGNAL
        const auto written = ::send(descriptor, data, size, MSG_NOSIGNAL);
#else
        const auto written = ::send(descriptor, data, size, 0);
#endif
        if (written > 0)
            return static_cast<int>(written);
        // Zero means the peer closed: report the failure instead of spinning on
        // WANT_WRITE against a dead socket until the deadline.
        if (written == 0)
            return MBEDTLS_ERR_NET_SEND_FAILED;
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
            return MBEDTLS_ERR_SSL_WANT_WRITE;
        return MBEDTLS_ERR_NET_SEND_FAILED;
    }

    static int Receive(void* context, unsigned char* data, std::size_t size)
    {
        const int descriptor = *static_cast<int*>(context);
        const auto count = ::recv(descriptor, data, size, 0);
        if (count >= 0)
            return static_cast<int>(count);
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
            return MBEDTLS_ERR_SSL_WANT_READ;
        return MBEDTLS_ERR_NET_RECV_FAILED;
    }
};

// |descriptor| is owned by the caller and outlives the session: the BIO
// callbacks hold its address for every later read and write, so it must not be
// a copy that dies when this function returns.
bool StartTls(TlsSession* session, int* descriptor, const std::string& host,
              const std::string& ca_path, const Clock::time_point& deadline,
              std::string* error, int* handshake_ms, long* verify)
{
    std::string bundle;
    if (!ReadCertificateBundle(ca_path, &bundle, error))
        return false;
    session->chain_ready = true;
    mbedtls_x509_crt_init(&session->chain);
    const int parsed = mbedtls_x509_crt_parse(
        &session->chain, reinterpret_cast<const unsigned char*>(bundle.c_str()),
        bundle.size() + 1);
    if (parsed != 0)
    {
        *error = "ca_parse:" + MbedError(parsed);
        return false;
    }

    mbedtls_entropy_init(&session->entropy);
    session->entropy_ready = true;
    mbedtls_ctr_drbg_init(&session->drbg);
    session->drbg_ready = true;
    static const unsigned char kPersonalization[] = "lunaone-native-https";
    const int seeded = mbedtls_ctr_drbg_seed(
        &session->drbg, mbedtls_entropy_func, &session->entropy,
        kPersonalization, sizeof(kPersonalization) - 1);
    if (seeded != 0)
    {
        *error = "drbg:" + MbedError(seeded);
        return false;
    }

    mbedtls_ssl_config_init(&session->conf);
    session->conf_ready = true;
    const int configured = mbedtls_ssl_config_defaults(
        &session->conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
        MBEDTLS_SSL_PRESET_DEFAULT);
    if (configured != 0)
    {
        *error = "tls_config:" + MbedError(configured);
        return false;
    }
    // Certificate validation is never optional: a chain that does not verify,
    // or a certificate that does not match the host, ends the handshake.
    mbedtls_ssl_conf_authmode(&session->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_rng(&session->conf, mbedtls_ctr_drbg_random, &session->drbg);
    mbedtls_ssl_conf_ca_chain(&session->conf, &session->chain, nullptr);

    mbedtls_ssl_init(&session->ssl);
    session->ssl_ready = true;
    const int setup = mbedtls_ssl_setup(&session->ssl, &session->conf);
    if (setup != 0)
    {
        *error = "tls_setup:" + MbedError(setup);
        return false;
    }
    const int named = mbedtls_ssl_set_hostname(&session->ssl, host.c_str());
    if (named != 0)
    {
        *error = "tls_hostname:" + MbedError(named);
        return false;
    }
    mbedtls_ssl_set_bio(&session->ssl, descriptor, TlsSession::Send,
                        TlsSession::Receive, nullptr);

    const auto started = Clock::now();
    for (;;)
    {
        const int step = mbedtls_ssl_handshake(&session->ssl);
        if (step == 0)
            break;
        if (step != MBEDTLS_ERR_SSL_WANT_READ &&
            step != MBEDTLS_ERR_SSL_WANT_WRITE)
        {
            *error = "tls:" + MbedError(step);
            return false;
        }
        const bool for_write = step == MBEDTLS_ERR_SSL_WANT_WRITE;
        if (WaitDescriptor(*descriptor, for_write,
                           MillisecondsLeft(deadline)) != 1)
        {
            *error = "tls:timeout";
            return false;
        }
    }
    if (handshake_ms)
        *handshake_ms = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                Clock::now() - started).count());
    if (verify)
        *verify = static_cast<long>(mbedtls_ssl_get_verify_result(&session->ssl));
    return true;
}

long long Elapsed(const Clock::time_point& started)
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        Clock::now() - started).count();
}

} // namespace

bool NativeHttpsAvailable()
{
    return true;
}

int NativeTcpLatencyMs(const std::string& url, long timeout_ms)
{
    ParsedUrl parsed;
    if (!ParseUrl(url, &parsed))
        return -1;
    std::string ip;
    std::string error;
    const auto started = Clock::now();
    const int descriptor =
        ConnectTcp(parsed, std::max<long long>(250, timeout_ms), &ip, &error);
    if (descriptor < 0)
        return -1;
    ::close(descriptor);
    return static_cast<int>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            Clock::now() - started).count());
}

NativeHttpResult NativeHttpRequest(
    const std::string& method,
    const std::string& url,
    const std::string& user_agent,
    const std::vector<std::string>& headers,
    const std::string& body,
    long timeout_seconds,
    const std::string& ca_path,
    std::size_t max_body_bytes)
{
    NativeHttpResult result;
    const auto started = Clock::now();
    const long long timeout_ms =
        std::max<long long>(1000, static_cast<long long>(timeout_seconds) * 1000);
    const std::size_t body_limit =
        max_body_bytes > 0 ? max_body_bytes : kMaximumBodyBytes;

    std::string current_url = url;
    std::string current_method = method;
    std::string current_body = body;
    // Authorization and Cookie are dropped when a redirect changes host, so a
    // request the caller aimed at api.amazon.com cannot carry its credentials
    // to whatever host the response names.
    std::vector<std::string> current_headers = headers;

    for (int hop = 0; hop <= kMaximumRedirects; ++hop)
    {
        ParsedUrl parsed;
        if (!ParseUrl(current_url, &parsed))
        {
            result.error = "url";
            break;
        }

        std::string error;
        std::string ip;
        int descriptor = ConnectTcp(parsed, timeout_ms, &ip, &error);
        if (descriptor < 0)
        {
            result.error = error;
            break;
        }
        if (!ip.empty())
            result.ip = ip;

        const auto deadline = Clock::now() + std::chrono::milliseconds(timeout_ms);
        std::string request = BuildRequest(current_method, parsed, user_agent,
                                           current_headers, current_body);

        std::string raw;
        bool sent = false;
        int status = 0;
        std::string location;
        bool chunked = false;
        std::string response_body;

        if (parsed.tls)
        {
            TlsSession session;
            if (!StartTls(&session, &descriptor, parsed.host, ca_path, deadline,
                          &error, &result.handshake_ms, &result.verify))
            {
                ::close(descriptor);
                result.error = error;
                break;
            }
            bool sent_tls = true;
            std::size_t offset = 0;
            while (offset < request.size())
            {
                const int written = mbedtls_ssl_write(
                    &session.ssl,
                    reinterpret_cast<const unsigned char*>(request.data() + offset),
                    request.size() - offset);
                if (written > 0)
                {
                    offset += static_cast<std::size_t>(written);
                    continue;
                }
                if (written != MBEDTLS_ERR_SSL_WANT_READ &&
                    written != MBEDTLS_ERR_SSL_WANT_WRITE)
                {
                    error = "tls_write:" + MbedError(written);
                    sent_tls = false;
                    break;
                }
                const bool for_write = written == MBEDTLS_ERR_SSL_WANT_WRITE;
                if (WaitDescriptor(descriptor, for_write,
                                   MillisecondsLeft(deadline)) != 1)
                {
                    error = "tls_write:timeout";
                    sent_tls = false;
                    break;
                }
            }
            sent = sent_tls;
            if (sent)
            {
                char buffer[4096];
                for (;;)
                {
                    const int count = mbedtls_ssl_read(
                        &session.ssl, reinterpret_cast<unsigned char*>(buffer),
                        sizeof(buffer));
                    if (count > 0)
                    {
                        raw.append(buffer, static_cast<std::size_t>(count));
                        if (raw.size() >= body_limit)
                            break;
                        continue;
                    }
                    if (count == 0 || count == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY)
                        break;
                    if (count != MBEDTLS_ERR_SSL_WANT_READ &&
                        count != MBEDTLS_ERR_SSL_WANT_WRITE)
                    {
                        error = "tls_read:" + MbedError(count);
                        sent = false;
                        break;
                    }
                    const bool for_write = count == MBEDTLS_ERR_SSL_WANT_WRITE;
                    if (WaitDescriptor(descriptor, for_write,
                                       MillisecondsLeft(deadline)) != 1)
                    {
                        error = "tls_read:timeout";
                        sent = false;
                        break;
                    }
                }
                (void)mbedtls_ssl_close_notify(&session.ssl);
            }
        }
        else
        {
            sent = SendAll(descriptor, request, deadline, &error);
            if (sent)
                sent = ReceiveAll(descriptor, &raw, deadline, &error, body_limit);
        }
        ::close(descriptor);

        if (!sent)
        {
            result.error = error;
            break;
        }

        RawResponse response;
        if (!ParseResponse(raw, &response, &error))
        {
            result.error = error;
            break;
        }
        status = response.status;
        location = response.location;
        chunked = response.chunked;
        response_body = std::move(response.body);

        const bool redirect = status == 301 || status == 302 || status == 303 ||
                              status == 307 || status == 308;
        if (redirect && hop < kMaximumRedirects)
        {
            const std::string next = ResolveRedirect(parsed, location);
            if (!next.empty())
            {
                ParsedUrl target;
                if (!ParseUrl(next, &target))
                {
                    result.error = "url:redirect";
                    break;
                }
                // A verified https request never continues in cleartext.
                if (parsed.tls && !target.tls)
                {
                    result.error = "redirect:downgrade";
                    break;
                }
                if (Lower(target.host) != Lower(parsed.host))
                {
                    std::vector<std::string> kept;
                    kept.reserve(current_headers.size());
                    for (const auto& header : current_headers)
                    {
                        const std::string lower = Lower(header);
                        if (lower.rfind("authorization:", 0) == 0 ||
                            lower.rfind("cookie:", 0) == 0)
                            continue;
                        kept.push_back(header);
                    }
                    current_headers.swap(kept);
                }
                current_url = next;
                if (status == 303)
                {
                    current_method = "GET";
                    current_body.clear();
                }
                continue;
            }
        }

        result.ok = true;
        result.status = status;
        result.body = std::move(response_body);
        result.chunked = chunked;
        result.error_type = std::move(response.error_type);
        break;
    }

    result.bytes = result.body.size();
    result.elapsed_ms = Elapsed(started);
    return result;
}

} // namespace lunanx

#else

namespace lunanx
{

bool NativeHttpsAvailable()
{
    return false;
}

int NativeTcpLatencyMs(const std::string&, long)
{
    return -1;
}

NativeHttpResult NativeHttpRequest(
    const std::string&,
    const std::string&,
    const std::string&,
    const std::vector<std::string>&,
    const std::string&,
    long,
    const std::string&,
    std::size_t)
{
    NativeHttpResult result;
    result.error = "unsupported";
    return result;
}

} // namespace lunanx

#endif
