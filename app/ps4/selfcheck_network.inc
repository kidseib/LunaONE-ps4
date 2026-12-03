// ---------------------------------------------------------------------------
// DNS, TCP, HTTP, HTTPS and the TLS stack
// ---------------------------------------------------------------------------

void CheckDns(Report& report)
{
    struct Lookup
    {
        const char* name;
        bool expected;
    };
    const Lookup lookups[] = {
        {"api.amazon.com", true},
        {"www.amazon.com", true},
        {"luna.amazon.com", true},
    };
    for (const auto& lookup : lookups)
    {
        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* result = nullptr;
        const auto started = std::chrono::steady_clock::now();
        const int code = ::getaddrinfo(lookup.name, "443", &hints, &result);
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - started).count();
        std::string address;
        if (code == 0 && result)
        {
            char text[32] = {};
            if (result->ai_addr)
                ::inet_ntop(AF_INET,
                            &reinterpret_cast<sockaddr_in*>(result->ai_addr)->sin_addr,
                            text, sizeof(text));
            address = text;
        }
        if (result)
            ::freeaddrinfo(result);
        const std::string label = std::string("dns ") + lookup.name;
        if (code == 0 && !address.empty())
            report.Add(true, label, address + " " + std::to_string(elapsed) + "ms");
        else
            report.Add(!lookup.expected, label,
                       "code=" + std::to_string(code) + " " + std::to_string(elapsed) + "ms");
    }
}

struct HttpProbe
{
    CURLcode code = CURLE_FAILED_INIT;
    long status = 0;
    long verify = 0;
    long socket_error = 0;
    long long elapsed_ms = 0;
    std::string ip;
    std::string error;
    std::size_t bytes = 0;
};

// Every option the probe sets is checked. The boot path proves that a rejected
// option is exactly the kind of failure that used to be invisible, and the
// self-check reports the count so a console log answers the question directly.
int g_probe_setopt_failures = 0;
std::string g_probe_setopt_last;

template <typename T>
void SetProbeOption(CURL* curl, CURLoption option, T value, const char* name)
{
    const CURLcode code = curl_easy_setopt(curl, option, value);
    if (code != CURLE_OK)
    {
        ++g_probe_setopt_failures;
        g_probe_setopt_last = std::string(name) + "=" +
                              std::to_string(static_cast<int>(code));
    }
}

std::size_t DiscardBody(char* data, std::size_t size, std::size_t count, void* userdata)
{
    auto* body = static_cast<std::string*>(userdata);
    const std::size_t bytes = size * count;
    if (body->size() < kMaximumResponseBytes)
        body->append(data, std::min(bytes, kMaximumResponseBytes - body->size()));
    return bytes;
}

// The error text libcurl hands back can repeat a URL. Only the shape of the
// failure is kept: no host, no path, no query.
std::string SanitizeError(const char* text)
{
    if (!text || !*text)
        return {};
    std::string value(text);
    if (value.find("://") != std::string::npos)
        return "url_redacted";
    while (!value.empty() && (value.back() == '\n' || value.back() == '\r'))
        value.pop_back();
    if (value.size() > 60)
        value.resize(60);
    return value;
}

HttpProbe RunHttpProbe(
    const std::string& url,
    bool trust_store,
    bool connect_only,
    const std::vector<std::string>& headers = {},
    const std::string& post_body = {})
{
    HttpProbe probe;
    CURL* raw = curl_easy_init();
    if (!raw)
        return probe;

    std::string body;
    std::array<char, CURL_ERROR_SIZE> error{};
    curl_slist* list = nullptr;
    for (const auto& header : headers)
        list = curl_slist_append(list, header.c_str());

    SetProbeOption(raw, CURLOPT_URL, url.c_str(), "URL");
    SetProbeOption(raw, CURLOPT_USERAGENT, kMobileUserAgent, "USERAGENT");
    SetProbeOption(raw, CURLOPT_NOSIGNAL, 1L, "NOSIGNAL");
    SetProbeOption(raw, CURLOPT_CONNECTTIMEOUT, 8L, "CONNECTTIMEOUT");
    SetProbeOption(raw, CURLOPT_TIMEOUT, 15L, "TIMEOUT");
    // A redirect is a result, not a failure: the status line reports it.
    SetProbeOption(raw, CURLOPT_FOLLOWLOCATION, 0L, "FOLLOWLOCATION");
    SetProbeOption(raw, CURLOPT_ACCEPT_ENCODING, "", "ACCEPT_ENCODING");
    SetProbeOption(raw, CURLOPT_ERRORBUFFER, error.data(), "ERRORBUFFER");
    SetProbeOption(raw, CURLOPT_SSL_VERIFYPEER, 1L, "SSL_VERIFYPEER");
    SetProbeOption(raw, CURLOPT_SSL_VERIFYHOST, 2L, "SSL_VERIFYHOST");
    SetProbeOption(raw, CURLOPT_WRITEFUNCTION, DiscardBody, "WRITEFUNCTION");
    SetProbeOption(raw, CURLOPT_WRITEDATA, &body, "WRITEDATA");
    if (connect_only)
        SetProbeOption(raw, CURLOPT_CONNECT_ONLY, 1L, "CONNECT_ONLY");
    if (list)
        SetProbeOption(raw, CURLOPT_HTTPHEADER, list, "HTTPHEADER");
    if (!post_body.empty())
    {
        SetProbeOption(raw, CURLOPT_POST, 1L, "POST");
        SetProbeOption(raw, CURLOPT_POSTFIELDS, post_body.c_str(), "POSTFIELDS");
        SetProbeOption(raw, CURLOPT_POSTFIELDSIZE,
                       static_cast<long>(post_body.size()), "POSTFIELDSIZE");
    }
#if defined(__ORBIS__)
    if (trust_store)
        SetProbeOption(raw, CURLOPT_CAINFO, kTrustStore, "CAINFO");
#else
    (void)trust_store;
#endif

    const auto started = std::chrono::steady_clock::now();
    probe.code = curl_easy_perform(raw);
    probe.elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started).count();
    curl_easy_getinfo(raw, CURLINFO_RESPONSE_CODE, &probe.status);
    curl_easy_getinfo(raw, CURLINFO_SSL_VERIFYRESULT, &probe.verify);
    curl_easy_getinfo(raw, CURLINFO_OS_ERRNO, &probe.socket_error);
    char* ip = nullptr;
    curl_easy_getinfo(raw, CURLINFO_PRIMARY_IP, &ip);
    if (ip && *ip)
        probe.ip = ip;
    probe.error = SanitizeError(error.data());
    probe.bytes = body.size();

    if (list)
        curl_slist_free_all(list);
    curl_easy_cleanup(raw);
    return probe;
}

std::string Describe(const HttpProbe& probe)
{
    std::string text = "curl=" + std::to_string(static_cast<int>(probe.code));
    text += " status=" + std::to_string(probe.status);
    text += " ms=" + std::to_string(probe.elapsed_ms);
    if (probe.verify != 0)
        text += " verify=" + std::to_string(probe.verify);
    if (probe.socket_error != 0)
        text += " errno=" + std::to_string(probe.socket_error);
    if (!probe.ip.empty())
        text += " ip=" + probe.ip;
    if (!probe.error.empty())
        text += " err=" + probe.error;
    return text;
}

const char* CurlName(CURLcode code)
{
    switch (code)
    {
        case CURLE_OK: return "OK";
        case CURLE_UNSUPPORTED_PROTOCOL: return "UNSUPPORTED_PROTOCOL";
        case CURLE_COULDNT_RESOLVE_HOST: return "COULDNT_RESOLVE_HOST";
        case CURLE_COULDNT_CONNECT: return "COULDNT_CONNECT";
        case CURLE_OPERATION_TIMEDOUT: return "OPERATION_TIMEDOUT";
        case CURLE_SSL_CONNECT_ERROR: return "SSL_CONNECT_ERROR";
        case CURLE_PEER_FAILED_VERIFICATION: return "PEER_FAILED_VERIFICATION";
        case CURLE_SSL_CACERT_BADFILE: return "SSL_CACERT_BADFILE";
        case CURLE_OUT_OF_MEMORY: return "OUT_OF_MEMORY";
        case CURLE_WRITE_ERROR: return "WRITE_ERROR";
        case CURLE_GOT_NOTHING: return "GOT_NOTHING";
        case CURLE_SEND_ERROR: return "SEND_ERROR";
        case CURLE_RECV_ERROR: return "RECV_ERROR";
        default: return "curl";
    }
}

// The public device-code request is the exact call that fails in sign-in. It
// needs no account: Amazon answers with a code pair that expires in ten
// minutes and the app discards it.
std::string DeviceCodeBody()
{
    // A probe serial, not the device's stored one, so a run cannot be confused
    // with a real registration attempt.
    return "{\"code_data\":{\"device_serial\":\"lunaone-selfcheck\","
           "\"device_type\":\"" + std::string(kDeviceType) + "\","
           "\"domain\":\"Device\"},"
           "\"code_properties\":{\"code_duration\":\"600\",\"code_length\":\"5\"}}";
}

// libcurl is not the PS4 transport any more. A working curl is still a pass,
// but its known console failure is a compatibility note about a library the
// application does not use, never a failure of working native networking.
void LegacyOutcome(Report& report, bool ok, const std::string& label,
                   const std::string& detail)
{
    if (ok)
        report.Ok(label, detail);
    else
        report.Info(label + " (libcurl)",
                    "legacy unavailable, app uses transport native - " + detail);
}

// The primitives curl uses to wake its multi handle. `Curl_multi_handle` fails
// when `Curl_wakeup_init` cannot create its pair, and `curl_easy_perform`
// reports that failure as CURLE_OUT_OF_MEMORY before any socket is opened.
// Which primitive is missing decides whether curl itself can be repaired; none
// of them is needed by the transport the application uses.
void CheckNetworkPrimitives(Report& report)
{
    int pipe_descriptors[2] = {-1, -1};
    const int piped = ::pipe(pipe_descriptors);
    const int pipe_error = errno;
    bool pipe_ok = piped == 0;
    if (pipe_ok)
    {
        const char sent = 'p';
        char received = 0;
        pipe_ok = ::write(pipe_descriptors[1], &sent, 1) == 1 &&
                  ::read(pipe_descriptors[0], &received, 1) == 1 && received == sent;
        ::close(pipe_descriptors[0]);
        ::close(pipe_descriptors[1]);
    }
    LegacyOutcome(report, pipe_ok, "pipe",
                  piped == 0 ? (pipe_ok ? "ok" : "read/write failed") : ErrnoText(pipe_error));

    int pair[2] = {-1, -1};
    const int paired = ::socketpair(AF_UNIX, SOCK_STREAM, 0, pair);
    const int pair_error = errno;
    bool pair_ok = paired == 0;
    if (pair_ok)
    {
        const char sent = 'p';
        char received = 0;
        pair_ok = ::write(pair[1], &sent, 1) == 1 &&
                  ::read(pair[0], &received, 1) == 1 && received == sent;
        ::close(pair[0]);
        ::close(pair[1]);
    }
    LegacyOutcome(report, pair_ok, "socketpair af_unix",
                  paired == 0 ? (pair_ok ? "ok" : "read/write failed") : ErrnoText(pair_error));

    // The third wakeup backend: a listener on 127.0.0.1. When neither pipe nor
    // socketpair was found at configure time, curl uses exactly this, so a
    // sandbox that refuses loopback sockets would explain curl 27 on its own.
    bool loopback_ok = false;
    int loopback_error = 0;
    const int listener = ::socket(AF_INET, SOCK_STREAM, 0);
    if (listener >= 0)
    {
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = 0;
        if (::bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0 &&
            ::listen(listener, 1) == 0)
        {
            socklen_t length = sizeof(address);
            if (::getsockname(listener, reinterpret_cast<sockaddr*>(&address), &length) == 0)
            {
                const int client = ::socket(AF_INET, SOCK_STREAM, 0);
                if (client >= 0)
                {
                    if (::connect(client, reinterpret_cast<sockaddr*>(&address),
                                  sizeof(address)) == 0)
                    {
                        const int server = ::accept(listener, nullptr, nullptr);
                        loopback_ok = server >= 0;
                        if (server >= 0)
                            ::close(server);
                    }
                    else
                        loopback_error = errno;
                    ::close(client);
                }
                else
                    loopback_error = errno;
            }
            else
                loopback_error = errno;
        }
        else
            loopback_error = errno;
        ::close(listener);
    }
    else
        loopback_error = errno;
    LegacyOutcome(report, loopback_ok, "loopback tcp",
                  loopback_ok ? "ok" : ErrnoText(loopback_error));

    // The public call curl_easy_perform makes internally. A null here explains
    // why every libcurl line below reads 27; it does not affect the transport
    // the application uses.
    CURLM* multi = curl_multi_init();
    LegacyOutcome(report, multi != nullptr, "curl multi init",
                  multi ? "ok" : "null: easy_perform reports 27 before any socket");
    if (multi)
        curl_multi_cleanup(multi);

    // Raw sockets, no libcurl and no Mbed TLS: if this fails, the transport is
    // the fault; if it passes, only the HTTP stack above it can be.
    {
        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* list = nullptr;
        const auto started = std::chrono::steady_clock::now();
        const int resolved = ::getaddrinfo("api.amazon.com", "443", &hints, &list);
        int descriptor = -1;
        int connect_error = 0;
        if (resolved == 0 && list)
        {
            for (addrinfo* item = list; item; item = item->ai_next)
            {
                descriptor = ::socket(item->ai_family, item->ai_socktype, item->ai_protocol);
                if (descriptor < 0)
                    continue;
                timeval timeout{};
                timeout.tv_sec = 8;
                (void)::setsockopt(descriptor, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
                if (::connect(descriptor, item->ai_addr, item->ai_addrlen) == 0)
                    break;
                connect_error = errno;
                ::close(descriptor);
                descriptor = -1;
            }
            ::freeaddrinfo(list);
        }
        else
            connect_error = EINVAL;
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - started).count();
        if (descriptor >= 0)
        {
            ::close(descriptor);
            report.Ok("native tcp api.amazon.com:443",
                      "ok ms=" + std::to_string(elapsed));
        }
        else
            report.Fail("native tcp api.amazon.com:443",
                        ErrnoText(connect_error) + " ms=" + std::to_string(elapsed));
    }
}

void CheckNetwork(Report& report)
{
    // The transport the application actually uses on this platform. It is
    // printed first so every later line is read against it.
    report.Ok("transport native", "primary for http and https, tls=verify_required host=verified");

    CheckDns(report);

    // TCP only: an http:// scheme on port 443 makes curl connect and stop
    // before any TLS, so a TLS failure cannot be reported as a connect failure.
    {
        const auto probe = RunHttpProbe("http://api.amazon.com:443/", false, true);
        LegacyOutcome(report, probe.code == CURLE_OK, "tcp api.amazon.com:443",
                      "curl=" + std::to_string(static_cast<int>(probe.code)) +
                          " ms=" + std::to_string(probe.elapsed_ms) +
                          (probe.error.empty() ? "" : " err=" + probe.error));
    }

    // Plain HTTP: proves the resolver, socket and HTTP parser without TLS.
    {
        const auto probe = RunHttpProbe("http://www.amazon.com/robots.txt", false, false);
        LegacyOutcome(report, probe.code == CURLE_OK, "http www.amazon.com",
                      "curl=" + std::to_string(static_cast<int>(probe.code)) +
                          " status=" + std::to_string(probe.status));
    }

    // HTTPS to a well-known host, then to the API host the app uses. These two
    // isolate the trust store and the certificate chain from the request.
    {
        const auto probe = RunHttpProbe("https://www.amazon.com/robots.txt", true, false);
        LegacyOutcome(report, probe.code == CURLE_OK, "https www.amazon.com", Describe(probe));
    }
    {
        const auto probe = RunHttpProbe("https://api.amazon.com/", true, false);
        // Any HTTP status is fine: the TLS handshake is what is being tested.
        LegacyOutcome(report, probe.code == CURLE_OK, "https api.amazon.com", Describe(probe));
    }

    // The real thing: the device-code request sign-in performs first.
    {
        const std::vector<std::string> headers = {
            "Content-Type: application/json",
            "Accept: application/json",
            "x-amzn-identity-auth-domain: api.amazon.com",
        };
        const auto probe = RunHttpProbe(
            "https://api.amazon.com/auth/create/codepair", true, false,
            headers, DeviceCodeBody());
        const bool ok = probe.code == CURLE_OK && probe.status == 200;
        LegacyOutcome(report, ok, "amazon codepair",
                      std::string(CurlName(probe.code)) + " " + Describe(probe));
    }

    // The application's own transport: BSD sockets plus Mbed TLS, no libcurl.
    // This is the transport every application request now uses, so the probes
    // below are the ones that decide whether sign-in can work.
    {
        const auto native = lunanx::NativeHttpRequest(
            "GET", "http://www.amazon.com/robots.txt", kMobileUserAgent, {}, {}, 15);
        report.Add(native.ok && native.status == 200, "native http www.amazon.com",
                   "status=" + std::to_string(native.status) +
                       " ms=" + std::to_string(native.elapsed_ms) +
                       " bytes=" + std::to_string(native.bytes) +
                       (native.error.empty() ? "" : " error=" + native.error));
    }
    {
        const auto native = lunanx::NativeHttpRequest(
            "GET", "https://api.amazon.com/", kMobileUserAgent, {}, {}, 15);
        report.Add(native.ok, "native https api.amazon.com",
                   "status=" + std::to_string(native.status) +
                       " tls=" + std::to_string(native.verify) +
                       " ms=" + std::to_string(native.elapsed_ms) +
                       (native.ip.empty() ? "" : " ip=" + native.ip) +
                       (native.error.empty() ? "" : " error=" + native.error));
    }
    {
        const std::vector<std::string> headers = {
            "Content-Type: application/json",
            "Accept: application/json",
            "x-amzn-identity-auth-domain: api.amazon.com",
        };
        const auto native = lunanx::NativeHttpRequest(
            "POST", "https://api.amazon.com/auth/create/codepair",
            kMobileUserAgent, headers, DeviceCodeBody(), 15);
        const bool staged = native.ok && native.status == 200;
        report.Add(staged, "native amazon codepair",
                   "status=" + std::to_string(native.status) +
                       " tls=" + std::to_string(native.verify) +
                       " ms=" + std::to_string(native.elapsed_ms) +
                       " bytes=" + std::to_string(native.bytes) +
                       (native.error.empty() ? "" : " error=" + native.error));
        // The sign-in stages that follow, so a console log shows how far the
        // real application path can go: code pair, activation, token, catalog.
        report.Info("auth stages",
                    staged ? "codepair ok; next: activation code, poll, token, catalog"
                           : "codepair failed; activation, token and catalog cannot start");
    }

    LegacyOutcome(report, g_probe_setopt_failures == 0, "curl setopt",
                  g_probe_setopt_failures == 0
                      ? "all accepted"
                      : g_probe_setopt_last + " failed=" +
                            std::to_string(g_probe_setopt_failures));
    report.Info("libcurl", "optional compatibility probe; the application uses transport native");
}

void CheckTlsStack(Report& report)
{
    report.Ok("mbedtls", MBEDTLS_VERSION_STRING);
    char record[72];
    std::snprintf(record, sizeof(record), "in=%d out=%d",
                  static_cast<int>(MBEDTLS_SSL_IN_CONTENT_LEN),
                  static_cast<int>(MBEDTLS_SSL_OUT_CONTENT_LEN));
    report.Ok("tls records", record);

    const psa_status_t psa = psa_crypto_init();
    report.Add(psa == PSA_SUCCESS, "psa_crypto_init", "code=" + std::to_string(psa));

    // Entropy is a separate failure mode: libSceRandom accepts at most 64 bytes
    // per call, and a rejected request makes every handshake fail.
    unsigned char random[32];
    const int random_code = sceRandomGetRandomNumber(random, sizeof(random));
    report.Add(random_code == 0, "entropy 32b", KernelText(random_code));

    std::string bundle;
    std::string detail;
    if (!ReadFileBounded(kTrustStore, &bundle, &detail))
    {
        report.Fail("trust store", std::string(kTrustStore) + " " + detail);
        return;
    }
    report.Ok("trust store", std::string(kTrustStore) + " " + std::to_string(bundle.size()) + "b");

    mbedtls_x509_crt chain;
    mbedtls_x509_crt_init(&chain);
    const int parsed = mbedtls_x509_crt_parse(
        &chain, reinterpret_cast<const unsigned char*>(bundle.c_str()), bundle.size() + 1);
    int certificates = 0;
    for (const mbedtls_x509_crt* item = &chain; item; item = item->next)
        if (item->raw.len)
            ++certificates;
    mbedtls_x509_crt_free(&chain);
    char code[32];
    std::snprintf(code, sizeof(code), "-0x%04X", static_cast<unsigned int>(-parsed));
    report.Add(parsed == 0, "trust store parse",
               parsed == 0 ? std::to_string(certificates) + " certificates" : code);

    int suites = 0;
    const int* list = mbedtls_ssl_list_ciphersuites();
    while (list && list[suites])
        ++suites;
    report.Add(suites > 0, "cipher suites", std::to_string(suites));
}

void CheckCurl(Report& report)
{
    const curl_version_info_data* info = curl_version_info(CURLVERSION_NOW);
    if (!info)
    {
        report.Fail("libcurl", "curl_version_info returned null");
        return;
    }
    report.Ok("libcurl", std::string(info->version ? info->version : "?") +
                             " ssl=" + (info->ssl_version ? info->ssl_version : "none"));
    char features[48];
    std::snprintf(features, sizeof(features), "features=0x%08X ssl=%d",
                  static_cast<unsigned int>(info->features),
                  (info->features & CURL_VERSION_SSL) != 0 ? 1 : 0);
    report.Ok("curl features", features);

    // Alpha 7 verified this only at boot, so the report the tester sends never
    // carried its code. It is idempotent and cheap; ask it here too.
    const CURLcode global = curl_global_init(CURL_GLOBAL_DEFAULT);
    LegacyOutcome(report, global == CURLE_OK, "curl_global_init",
                  "code=" + std::to_string(static_cast<int>(global)));

    CURL* raw = curl_easy_init();
    LegacyOutcome(report, raw != nullptr, "curl_easy_init", raw ? "ok" : "null");
    if (raw)
        curl_easy_cleanup(raw);
}

// A country mistake must be visible before an account is touched. These lines
// read the static market table only: no saved device, no token, no request.
void CheckAuthMarket(Report& report)
{
    const auto& markets = lunanx::luna::AmazonMarkets();
    const auto& fallback = lunanx::luna::FindAmazonMarket("");
    const auto& default_market = lunanx::luna::DefaultAmazonMarket();
    bool complete = !markets.empty();
    for (const auto& market : markets)
        if (market.code.empty() || market.domain.empty() || market.identity_code.empty() ||
            market.marketplace_id.empty() || market.country.size() != 2 || market.locale.empty())
            complete = false;
    report.Add(default_market.code == "com" && fallback.code == "com",
               "auth default market",
               "market=" + default_market.code + " store=amazon." + default_market.domain);
    report.Add(complete, "auth markets",
               std::to_string(markets.size()) + " countries complete");
    report.Add(default_market.identity_code == "com" && default_market.domain == "com",
               "auth us endpoints",
               "api.amazon.com www.amazon.com luna.amazon.com");
}
} // namespace

SelfCheckResult RunSelfCheck(const std::function<void(const std::string&)>& on_line)
{
    Report report;
    report.on_line = &on_line;

    LogRuntimeEvent("ps4", "selfcheck_begin", "build=" LUNAONE_PS4_BUILD);
    CheckProcess(report);
    CheckAllocator(report);
    CheckStorage(report);
    CheckCurl(report);
    CheckNetworkPrimitives(report);
    CheckTlsStack(report);
    CheckNetwork(report);
    CheckAuthMarket(report);

    const std::string summary =
        "self-check: " + std::to_string(report.result.passed) + " ok, " +
        std::to_string(report.result.failed) + " failed, " +
        std::to_string(report.result.notes) + " info";
    LogRuntimeEvent("ps4", "selfcheck_end", summary);
    report.result.lines.push_back(summary);
    if (on_line)
        on_line(summary);
    return report.result;
}

} // namespace lunaone::ps4
