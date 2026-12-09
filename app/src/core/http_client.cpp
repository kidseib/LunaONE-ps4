// LunaNX-Origin: KazaR-RooT | urn:uuid:57e9877e-564c-4275-ae2a-a70f276bfbed | unit=48d4781612355cd4f4c6
// Project origin: https://github.com/kazar-root/LunaNX (third-party notices remain applicable).
#include "core/source_origin.hpp"
LUNANX_SOURCE_ORIGIN(u48d4781612355cd4f4c6, "48d4781612355cd4f4c6")

#include "http_client.hpp"

#include "runtime_journal.hpp"

#ifdef __ORBIS__
#include "core/native_https.hpp"
#endif

#include <curl/curl.h>

#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <memory>
#include <mutex>
#include <cstdio>
#include <sstream>
#include <stdexcept>
#include <string>

#ifdef __ORBIS__
#include <fcntl.h>
#include <unistd.h>
#endif

namespace lunanx
{
namespace
{

#ifdef __ORBIS__
// Media downloads are buffered in memory on the console, so the transport is
// given an explicit bound: the clips fetched here are a few megabytes, and a
// hostile or mistaken URL must not be able to exhaust the heap.
constexpr std::size_t kNativeDownloadLimit = 128u << 20;

// libcurl's informational trace is the only view of where setup fails on the
// console. Only CURLINFO_TEXT lines reach the journal: headers, bodies and
// cookies are never passed to it.
int TraceText(CURL*, curl_infotype type, char* data, size_t size, void*)
{
    if (type != CURLINFO_TEXT || !data || size == 0)
        return 0;
    std::string text(data, size);
    while (!text.empty() && (text.back() == '\0' || text.back() == '\n' || text.back() == '\r'))
        text.pop_back();
    // libcurl prints full URLs when it follows a redirect; they can carry
    // signed query parameters, so the line is replaced before it is logged.
    if (text.find("://") != std::string::npos)
        text = "url_redacted";
    for (char& character : text)
        if (character == '\r' || character == '\n')
            character = ' ';
    if (text.size() > 200)
        text.resize(200);
    LogRuntimeEvent("ps4", "curl_text", text);
    return 0;
}

void SetOption(CURL* curl, CURLoption option, long value, const char* name)
{
    const CURLcode result = curl_easy_setopt(curl, option, value);
    if (result != CURLE_OK)
        LogRuntimeEvent("ps4", "curl_setopt_failed",
            "option=" + std::string(name) + " code=" + std::to_string(result));
}

void SetOption(CURL* curl, CURLoption option, const char* value, const char* name)
{
    const CURLcode result = curl_easy_setopt(curl, option, value);
    if (result != CURLE_OK)
        LogRuntimeEvent("ps4", "curl_setopt_failed",
            "option=" + std::string(name) + " code=" + std::to_string(result));
}

// The package ships a reduced CA bundle. A missing or unreadable file is the
// difference between a trust failure and a silent one.
void ProbeCaBundle()
{
    static std::once_flag once;
    std::call_once(once, [] {
        constexpr const char* path = "/app0/cacert.pem";
        const int descriptor = ::open(path, O_RDONLY);
        long long size = -1;
        if (descriptor >= 0)
        {
            const auto end = ::lseek(descriptor, 0, SEEK_END);
            if (end >= 0)
                size = static_cast<long long>(end);
            ::close(descriptor);
        }
        LogRuntimeEvent("ps4", "ca_bundle",
            "path=" + std::string(path) +
            " open=" + (descriptor >= 0 ? "ok" : "fail") +
            " size=" + std::to_string(size));
    });
}
#endif

void ConfigureTls(CURL* curl, bool trace)
{
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
#if defined(_WIN32) && defined(CURLSSLOPT_NATIVE_CA)
    curl_easy_setopt(curl, CURLOPT_SSL_OPTIONS, CURLSSLOPT_NATIVE_CA);
#elif defined(__ORBIS__)
    SetOption(curl, CURLOPT_CAINFO, "/app0/cacert.pem", "CAINFO");
    SetOption(curl, CURLOPT_PROTOCOLS_STR, "https", "PROTOCOLS_STR");
    SetOption(curl, CURLOPT_REDIR_PROTOCOLS_STR, "https", "REDIR_PROTOCOLS_STR");
    SetOption(curl, CURLOPT_NOSIGNAL, 1L, "NOSIGNAL");
    // The trace is a setup aid for the requests we journal. Artwork and session
    // polls run during a stream: tracing them would fsync a line per curl
    // message onto the USB stick and stall the media thread.
    if (trace)
    {
        curl_easy_setopt(curl, CURLOPT_DEBUGFUNCTION, &TraceText);
        SetOption(curl, CURLOPT_VERBOSE, 1L, "VERBOSE");
    }
    ProbeCaBundle();
#else
    (void)trace;
#endif
}

size_t WriteBody(char* ptr, size_t size, size_t nmemb, void* userdata)
{
    const size_t bytes = size * nmemb;
    auto* body         = static_cast<std::string*>(userdata);
    body->append(ptr, bytes);
    return bytes;
}

bool IsArtworkRequest(const std::string& url)
{
    return url.find("media-amazon.com") != std::string::npos ||
           url.find("images-amazon.com") != std::string::npos;
}

bool IsSessionPollRequest(
    const std::string& method, const std::string& url)
{
    return method == "POST" &&
           url.find("/getGameSessionJob") != std::string::npos;
}

struct DownloadProgressContext
{
    const std::function<void(long long, long long)>* on_progress = nullptr;
    const std::function<bool()>* is_cancelled = nullptr;
};

int DownloadProgress(
    void* userdata,
    curl_off_t total,
    curl_off_t downloaded,
    curl_off_t,
    curl_off_t)
{
    auto* context = static_cast<DownloadProgressContext*>(userdata);
    if (context->is_cancelled && *context->is_cancelled &&
        (*context->is_cancelled)())
        return 1;
    if (context->on_progress && *context->on_progress)
        (*context->on_progress)(
            static_cast<long long>(downloaded),
            static_cast<long long>(total));
    return 0;
}

size_t CollectErrorHeader(char* buffer, size_t size, size_t count, void* user_data)
{
    const size_t length = size * count;
    std::string line(buffer, length);
    std::string lower = line;
    for (auto& c : lower)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (lower.rfind("x-amzn-errortype:", 0) == 0)
    {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
            line.pop_back();
        *static_cast<std::string*>(user_data) = line.substr(line.find(':') + 1);
    }
    return length;
}

} // namespace

HttpResponse HttpClient::Request(
    const std::string& method,
    const std::string& url,
    const std::string& user_agent,
    const std::vector<std::string>& headers,
    const std::string& body,
    long connect_timeout_seconds,
    long timeout_seconds) const
{
    const bool artwork_request = IsArtworkRequest(url);
    const bool session_poll_request = IsSessionPollRequest(method, url);
    const bool journal_request = !artwork_request && !session_poll_request;
    const auto started_at = std::chrono::steady_clock::now();
    const std::string safe_url = SanitizeRuntimeUrl(url);
    // Journal detail must stay scheme-free: VerifyReadableRuntimeLog rejects
    // the readable copy if it contains "://" at all. The message still uses
    // safe_url so a person sees the full endpoint.
    const std::string journal_url = SanitizeRuntimeEndpoint(url);
    const std::uint64_t operation_id = journal_request
        ? BeginRuntimeOperation("http", method, "url=" + journal_url)
        : 0;

#ifdef __ORBIS__
    // Alpha 8 hardware evidence: `curl_multi_init()` returns null and every
    // curl transfer fails with 27 in 0 ms, while the native transport answered
    // the real `create/codepair` request (status 200) with certificate and
    // host-name verification on. On the console the native transport is
    // therefore the transport: libcurl is not invoked at all, so a broken
    // legacy path cannot add delay, duplicate a request or mask a working one.
    // The curl code below stays for desktop builds and for a future curl fix.
    if (NativeHttpsAvailable())
    {
        const auto native = NativeHttpRequest(
            method, url, user_agent, headers, body, timeout_seconds);
        if (!native.ok)
        {
            const std::string detail =
                std::string("transport=native") + " url=" + journal_url +
                " error=" + native.error +
                " elapsed_ms=" + std::to_string(native.elapsed_ms);
            if (journal_request)
                EndRuntimeOperation(operation_id, "http", method, "error", detail);
            else if (artwork_request)
                LogRuntimeEvent("http", "artwork_error", detail);
            else
                LogRuntimeEvent("http", "session_poll_error", detail);
            throw std::runtime_error(
                "HTTP " + method + " failed for " + safe_url + ": " + native.error);
        }
        if (journal_request)
            EndRuntimeOperation(
                operation_id, "http", method, "ok",
                std::string("transport=native") + " url=" + journal_url +
                    " status=" + std::to_string(native.status) +
                    " bytes=" + std::to_string(native.bytes) +
                    " tls=" + std::to_string(native.verify) +
                    " elapsed_ms=" + std::to_string(native.elapsed_ms));
        return HttpResponse{
            static_cast<long>(native.status),
            std::move(native.body),
            std::move(native.error_type)};
    }
#endif

    CURL* raw = curl_easy_init();
    if (!raw)
    {
        if (journal_request)
            EndRuntimeOperation(operation_id, "http", method, "error", "curl_easy_init_failed");
        throw std::runtime_error("curl_easy_init failed");
    }

    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(raw, &curl_easy_cleanup);
    std::string response_body;
    std::string error_type;
    std::array<char, CURL_ERROR_SIZE> error_buffer {};

    curl_slist* raw_headers = nullptr;
    for (const auto& header : headers)
        raw_headers = curl_slist_append(raw_headers, header.c_str());

    std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> header_list(
        raw_headers,
        &curl_slist_free_all);
    curl_easy_setopt(curl.get(), CURLOPT_HEADERFUNCTION, CollectErrorHeader);
    curl_easy_setopt(curl.get(), CURLOPT_HEADERDATA, &error_type);

    curl_easy_setopt(curl.get(), CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_USERAGENT, user_agent.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_FOLLOWLOCATION, 1L);
#ifdef __ORBIS__
    SetOption(curl.get(), CURLOPT_CONNECTTIMEOUT, connect_timeout_seconds, "CONNECTTIMEOUT");
    SetOption(curl.get(), CURLOPT_TIMEOUT, timeout_seconds, "TIMEOUT");
#else
    curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT, connect_timeout_seconds);
    curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, timeout_seconds);
#endif
    curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, WriteBody);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &response_body);
#ifdef __APPLE__
    // LunaCore 2026-11-18. macOS SDK libcurl reports CURLE_WRITE_ERROR when
    // Luna's proxy sends a compressed HTTP/2 response. HTTP/1.1 keeps compression.
    curl_easy_setopt(curl.get(), CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
#endif
    curl_easy_setopt(curl.get(), CURLOPT_ACCEPT_ENCODING, "");
    ConfigureTls(curl.get(), journal_request);
    curl_easy_setopt(curl.get(), CURLOPT_ERRORBUFFER, error_buffer.data());

    if (header_list)
        curl_easy_setopt(curl.get(), CURLOPT_HTTPHEADER, header_list.get());

    if (method == "POST")
    {
        curl_easy_setopt(curl.get(), CURLOPT_POST, 1L);
        curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDS, body.c_str());
        curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));
    }
    else if (method != "GET")
    {
        curl_easy_setopt(curl.get(), CURLOPT_CUSTOMREQUEST, method.c_str());
        if (!body.empty())
        {
            curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDS, body.c_str());
            curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));
        }
    }

    const CURLcode result = curl_easy_perform(curl.get());
    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started_at).count();
    if (result != CURLE_OK)
    {
        long verify_result = 0;
        char* primary_ip = nullptr;
        curl_easy_getinfo(curl.get(), CURLINFO_SSL_VERIFYRESULT, &verify_result);
        curl_easy_getinfo(curl.get(), CURLINFO_PRIMARY_IP, &primary_ip);
#ifdef __ORBIS__
        long socket_error = 0;
        curl_easy_getinfo(curl.get(), CURLINFO_OS_ERRNO, &socket_error);
        LogRuntimeEvent("ps4", "https_request_failed", "curl=" + std::to_string(result) +
            " verify=" + std::to_string(verify_result) + " socket=" + std::to_string(socket_error));
#endif
        std::ostringstream detail;
        detail << "url=" << journal_url
               << " curl_code=" << static_cast<int>(result)
               << " curl_error=" << curl_easy_strerror(result)
               << " ssl_verify=" << verify_result
               << " elapsed_ms=" << elapsed_ms;
        if (error_buffer[0] != '\0')
        {
            // libcurl's error text can repeat the full URL, query included.
            std::string backend = error_buffer.data();
            if (backend.find("://") != std::string::npos)
                backend = "url_redacted";
            detail << " backend_error=" << backend;
        }
        if (primary_ip && *primary_ip)
            detail << " primary_ip=" << primary_ip;

        if (journal_request)
            EndRuntimeOperation(operation_id, "http", method, "error", detail.str());
        else if (artwork_request)
            LogRuntimeEvent("http", "artwork_error", detail.str());
        else
            LogRuntimeEvent("http", "session_poll_error", detail.str());
        throw std::runtime_error(
            "HTTP " + method + " failed for " + safe_url + ": " +
            curl_easy_strerror(result));
    }

    long status_code = 0;
    curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &status_code);
#ifdef __ORBIS__
    if (journal_request || status_code >= 400)
        LogRuntimeEvent("ps4", "https_response", "status=" + std::to_string(status_code) +
            " elapsed_ms=" + std::to_string(elapsed_ms));
#endif
    if (journal_request)
    {
        EndRuntimeOperation(
            operation_id, "http", method, "ok",
            "url=" + journal_url +
            " status=" + std::to_string(status_code) +
            " bytes=" + std::to_string(response_body.size()) +
            " elapsed_ms=" + std::to_string(elapsed_ms));
    }

    return HttpResponse{
        .status_code = status_code,
        .body        = std::move(response_body),
        .error_type  = std::move(error_type),
    };
}

HttpResponse HttpClient::Get(
    const std::string& url,
    const std::string& user_agent,
    const std::vector<std::string>& headers,
    long connect_timeout_seconds,
    long timeout_seconds) const
{
    return Request(
        "GET", url, user_agent, headers, {},
        connect_timeout_seconds, timeout_seconds);
}

HttpResponse HttpClient::Post(
    const std::string& url,
    const std::string& user_agent,
    const std::vector<std::string>& headers,
    const std::string& body) const
{
    return Request("POST", url, user_agent, headers, body);
}

void HttpClient::DownloadToFile(
    const std::string& url,
    const std::string& destination,
    const std::string& user_agent,
    const std::vector<std::string>& headers,
    const std::function<void(long long, long long)>& on_progress,
    const std::function<bool()>& is_cancelled) const
{
#ifdef __ORBIS__
    // The console's curl cannot make a request, so the download uses the same
    // native transport as every other PS4 request: bounded body, cancel check
    // before the write and no file left behind on failure.
    if (NativeHttpsAvailable())
    {
        if (is_cancelled && is_cancelled())
            throw std::runtime_error("Advertisement download cancelled");
        const auto native = NativeHttpRequest(
            "GET", url, user_agent, headers, {}, 120, "/app0/cacert.pem",
            kNativeDownloadLimit);
        if (!native.ok || native.status < 200 || native.status >= 300)
            throw std::runtime_error(
                "Advertisement download failed (HTTP " +
                std::to_string(native.status) + "): " +
                (native.error.empty() ? "status" : native.error));
        if (on_progress)
            on_progress(0, static_cast<long long>(native.bytes));
        FILE* native_file = std::fopen(destination.c_str(), "wb");
        if (!native_file)
            throw std::runtime_error("Could not create the advertisement media file");
        const std::size_t written =
            std::fwrite(native.body.data(), 1, native.body.size(), native_file);
        std::fclose(native_file);
        if (written != native.body.size() || (is_cancelled && is_cancelled()))
        {
            std::remove(destination.c_str());
            if (is_cancelled && is_cancelled())
                throw std::runtime_error("Advertisement download cancelled");
            throw std::runtime_error("Advertisement download was incomplete");
        }
        if (on_progress)
            on_progress(static_cast<long long>(native.bytes),
                        static_cast<long long>(native.bytes));
        return;
    }
#endif

    FILE* output = std::fopen(destination.c_str(), "wb");
    if (!output)
        throw std::runtime_error("Could not create the advertisement media file");
    std::unique_ptr<FILE, decltype(&std::fclose)> file(output, &std::fclose);

    CURL* raw = curl_easy_init();
    if (!raw)
        throw std::runtime_error("curl_easy_init failed for media download");
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(raw, &curl_easy_cleanup);

    curl_slist* raw_headers = nullptr;
    for (const auto& header : headers)
        raw_headers = curl_slist_append(raw_headers, header.c_str());
    std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> header_list(
        raw_headers, &curl_slist_free_all);
    std::array<char, CURL_ERROR_SIZE> error_buffer {};
    DownloadProgressContext progress {&on_progress, &is_cancelled};

    curl_easy_setopt(curl.get(), CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_USERAGENT, user_agent.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT, 12L);
    curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, 120L);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, file.get());
#ifdef __APPLE__
    curl_easy_setopt(curl.get(), CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
#endif
    curl_easy_setopt(curl.get(), CURLOPT_ACCEPT_ENCODING, "");
    ConfigureTls(curl.get(), false);
    curl_easy_setopt(curl.get(), CURLOPT_ERRORBUFFER, error_buffer.data());
    curl_easy_setopt(curl.get(), CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl.get(), CURLOPT_XFERINFOFUNCTION, DownloadProgress);
    curl_easy_setopt(curl.get(), CURLOPT_XFERINFODATA, &progress);
    if (header_list)
        curl_easy_setopt(curl.get(), CURLOPT_HTTPHEADER, header_list.get());

    const CURLcode result = curl_easy_perform(curl.get());
    long status = 0;
    curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &status);
    file.reset();
    if (result != CURLE_OK || status < 200 || status >= 300)
    {
        std::remove(destination.c_str());
        if (result == CURLE_ABORTED_BY_CALLBACK && is_cancelled && is_cancelled())
            throw std::runtime_error("Advertisement download cancelled");
        const std::string detail = error_buffer[0] != '\0'
            ? std::string(error_buffer.data())
            : std::string(curl_easy_strerror(result));
        throw std::runtime_error(
            "Advertisement download failed (HTTP " + std::to_string(status) +
            "): " + detail);
    }
}

int HttpClient::MeasureTcpHandshakeLatencyMs(
    const std::string& url,
    long timeout_ms) const noexcept
{
#ifdef __ORBIS__
    // A measured TCP connect on the native transport, which is what the
    // console actually uses. No TLS and no request, so the value is one RTT.
    if (NativeHttpsAvailable())
        return NativeTcpLatencyMs(url, timeout_ms);
#endif
    CURL* raw = curl_easy_init();
    if (!raw)
        return -1;

    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(raw, &curl_easy_cleanup);
    curl_easy_setopt(curl.get(), CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_CONNECT_ONLY, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT_MS, timeout_ms);
    curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT_MS, timeout_ms);
    curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_FRESH_CONNECT, 1L);
    ConfigureTls(curl.get(), false);

    if (curl_easy_perform(curl.get()) != CURLE_OK)
        return -1;

    // A region estimate should reflect the network path, not DNS lookup or
    // variable TLS negotiation. TCP connect is approximately one network RTT.
    double lookup_seconds = 0.0;
    double connect_seconds = 0.0;
    if (curl_easy_getinfo(curl.get(), CURLINFO_NAMELOOKUP_TIME, &lookup_seconds) != CURLE_OK)
        return -1;
    if (curl_easy_getinfo(curl.get(), CURLINFO_CONNECT_TIME, &connect_seconds) != CURLE_OK)
        return -1;
    const double handshake_seconds = connect_seconds - lookup_seconds;
    if (handshake_seconds <= 0.0)
        return -1;

    return static_cast<int>(std::lround(handshake_seconds * 1000.0));
}

} // namespace lunanx
