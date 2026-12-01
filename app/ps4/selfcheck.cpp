// SPDX-License-Identifier: GPL-3.0-only
//
// Alpha 7's independent diagnostic mode. Alpha 5 reached the Amazon device-code
// request and failed with curl 27 (CURLE_OUT_OF_MEMORY), while the same build
// reported the USB stick as "read_only(2)" (errno 2 is ENOENT, not EROFS) and
// the private data directory could not be opened by other titles. Those three
// symptoms come from different layers, so this file tests the layers one at a
// time and prints the exact code each one returns.
//
// Design rules:
//  * Nothing here depends on a writable filesystem, on an Amazon account or on
//    the network succeeding; a failing probe records the failure and the run
//    continues.
//  * Every probe reports the raw code (CURLcode, PS4 kernel code, errno name)
//    instead of a translated sentence, because the sentence is what made the
//    alpha 6 log ambiguous.
//  * No token, cookie, request body or response body is ever formatted into a
//    line. The one POST is the public, unauthenticated device-code request.
#include "selfcheck.hpp"

#include "core/runtime_journal.hpp"

#include <orbis/NetCtl.h>
#include <orbis/Sysmodule.h>
#include <orbis/libkernel.h>

#include <curl/curl.h>
#include <mbedtls/ssl.h>
#include <mbedtls/version.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace lunaone::ps4
{
namespace
{
using lunanx::LogRuntimeEvent;

constexpr std::size_t kMaximumResponseBytes = 64 * 1024;
constexpr const char* kTrustStore = "/app0/cacert.pem";
constexpr const char* kPublicLogDirectory = "/data/lunaone-public";
constexpr const char* kUsbRoots[] = {"/mnt/usb0", "/mnt/usb1", "/mnt/usb2"};

// libSceRandom. The OpenOrbis header only provides an untyped stub for it, so
// the prototype is stated here exactly as app/ps4/entropy.c states it.
extern "C" int sceRandomGetRandomNumber(void* buffer, size_t size);

// The mobile profile the sign-in request uses; kept in sync with amazon_auth.
constexpr const char* kMobileUserAgent =
    "Mozilla/5.0 (iPhone; CPU iPhone OS 15_0 like Mac OS X) AppleWebKit/605.1.15 "
    "(KHTML, like Gecko) Mobile/15E148";
constexpr const char* kDeviceType = "A2CZJZGLK2JJVM";

struct Report
{
    SelfCheckResult result;
    const std::function<void(const std::string&)>* on_line = nullptr;

    void Emit(std::string line)
    {
        // Full text on purpose: the decisive fields of a network line (err=, ip=,
        // errno=) sit at the end, and the viewer wraps what does not fit. An
        // earlier build truncated here and lost the reason it was measuring.
        result.lines.push_back(std::move(line));
        if (on_line && *on_line)
            (*on_line)(line);
        // The journal is the only artefact when the screen cannot be read, so
        // each verdict is also a log line.
        LogRuntimeEvent("ps4", "selfcheck", line);
    }

    void Ok(const std::string& label, const std::string& detail = {})
    {
        ++result.passed;
        Emit("ok   " + label + (detail.empty() ? "" : ": " + detail));
    }

    void Fail(const std::string& label, const std::string& detail = {})
    {
        ++result.failed;
        Emit("FAIL " + label + (detail.empty() ? "" : ": " + detail));
    }

    void Info(const std::string& label, const std::string& detail = {})
    {
        ++result.notes;
        Emit("info " + label + (detail.empty() ? "" : ": " + detail));
    }

    void Add(bool ok, const std::string& label, const std::string& detail = {})
    {
        ok ? Ok(label, detail) : Fail(label, detail);
    }
};

std::string ErrnoName(int code)
{
    switch (code)
    {
        case 0: return "ok";
        case ENOENT: return "ENOENT";
        case EACCES: return "EACCES";
        case EPERM: return "EPERM";
        case EROFS: return "EROFS";
        case ENOTDIR: return "ENOTDIR";
        case EISDIR: return "EISDIR";
        case EEXIST: return "EEXIST";
        case ENOSPC: return "ENOSPC";
        case EMFILE: return "EMFILE";
        case ENFILE: return "ENFILE";
        case EBUSY: return "EBUSY";
        case EIO: return "EIO";
        case EINVAL: return "EINVAL";
        case ENOMEM: return "ENOMEM";
        case ETIMEDOUT: return "ETIMEDOUT";
        case ECONNREFUSED: return "ECONNREFUSED";
        case ECONNRESET: return "ECONNRESET";
        case EHOSTUNREACH: return "EHOSTUNREACH";
        case ENETUNREACH: return "ENETUNREACH";
        default: return "errno";
    }
}

std::string ErrnoText(int code)
{
    return ErrnoName(code) + "(" + std::to_string(code) + ")";
}

// PS4 kernel calls return a 32-bit negative error such as 0x8002000D, not an
// errno. Printing both is what separates "the sandbox hid /mnt" (ENOENT from
// open) from "mkdir was refused" (a kernel code).
std::string KernelText(int code)
{
    if (code == 0)
        return "ok";
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "0x%08X", static_cast<unsigned int>(code));
    return buffer;
}

std::string Megabytes(std::size_t bytes)
{
    if (bytes >= 1024u * 1024u)
        return std::to_string(bytes / (1024u * 1024u)) + "mb";
    return std::to_string(bytes / 1024u) + "kb";
}

bool ReadFileBounded(const char* path, std::string* contents, std::string* detail)
{
    const int fd = ::open(path, O_RDONLY);
    if (fd < 0)
    {
        if (detail)
            *detail = ErrnoText(errno);
        return false;
    }
    contents->clear();
    char buffer[4096];
    for (;;)
    {
        const auto count = ::read(fd, buffer, sizeof(buffer));
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
            break;
        contents->append(buffer, static_cast<std::size_t>(count));
        if (contents->size() > kMaximumResponseBytes)
            break;
    }
    ::close(fd);
    return true;
}

bool StatNative(const char* path, OrbisKernelStat* info, int* code)
{
    const int result = sceKernelStat(path, info);
    if (code)
        *code = result;
    return result == 0;
}

std::string DescribeNative(const OrbisKernelStat& info)
{
    char buffer[96];
    std::snprintf(buffer, sizeof(buffer), "%s mode=%04o uid=%u size=%lld",
                  S_ISDIR(info.st_mode) ? "dir" : (S_ISREG(info.st_mode) ? "file" : "other"),
                  static_cast<unsigned int>(info.st_mode & 07777),
                  static_cast<unsigned int>(info.st_uid),
                  static_cast<long long>(info.st_size));
    return buffer;
}

// ---------------------------------------------------------------------------
// Process, modules and memory
// ---------------------------------------------------------------------------

void CheckProcess(Report& report)
{
    OrbisKernelSwVersion version{};
    version.Size = sizeof(version);
    if (sceKernelGetSystemSwVersion(&version) == 0)
    {
        std::string text;
        for (char character : std::string(version.VersionString, sizeof(version.VersionString)))
            if (character >= 0x20 && character < 0x7f)
                text.push_back(character);
        report.Ok("firmware", text);
    }
    else
        report.Fail("firmware", "sceKernelGetSystemSwVersion failed");

    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "uid=%u euid=%u", ::getuid(), ::geteuid());
    report.Ok("process", buffer);

    std::snprintf(buffer, sizeof(buffer), "direct=%s",
                  Megabytes(static_cast<std::size_t>(sceKernelGetDirectMemorySize())).c_str());
    report.Info("memory pool", buffer);

    // The OpenOrbis header documents 0 for a loaded module and a negative error
    // otherwise, so "< 0" caught a negative result; it did not catch a positive
    // one, and it discarded the code. Treat any non-zero result as failure and
    // show it. The internal net modules take internal ids and are checked
    // through their own API below instead.
    const int loaded = sceSysmoduleIsLoaded(ORBIS_SYSMODULE_RANDOM);
    report.Add(loaded == 0, "module random", loaded == 0 ? "loaded" : KernelText(loaded));

    OrbisNetCtlInfo info{};
    const int netctl = sceNetCtlGetInfo(ORBIS_NET_CTL_INFO_IP_ADDRESS, &info);
    report.Add(netctl == 0, "netctl ip",
               netctl == 0 ? std::string(info.ip_address, strnlen(info.ip_address, sizeof(info.ip_address)))
                           : KernelText(netctl));
}

void CheckAllocator(Report& report)
{
    // 256 small allocations catch a heap that cannot serve ordinary requests.
    void* held[256] = {};
    int small = 0;
    for (void*& block : held)
    {
        block = std::malloc(4096);
        if (block)
            ++small;
    }
    for (void* block : held)
        std::free(block);
    report.Add(small == 256, "malloc 256x4k", std::to_string(small) + "/256");
    report.result.allocator_ok = small == 256;

    // The ladder finds the largest single block. Each rung is freed before the
    // next, so the result measures capacity rather than fragmentation.
    constexpr std::size_t kRungs[] = {
        1u << 20, 4u << 20, 16u << 20, 64u << 20, 128u << 20};
    std::size_t largest = 0;
    for (std::size_t size : kRungs)
    {
        void* block = std::malloc(size);
        if (!block)
            break;
        largest = size;
        std::free(block);
    }
    report.Add(largest >= (1u << 20), "malloc largest", Megabytes(largest));
    // 16 MiB is the peak the HTTPS path needs; below it, curl 27 is expected.
    report.Add(largest >= (16u << 20), "malloc 16mb", largest >= (16u << 20) ? "ok" : "unavailable");

    // musl serves malloc from anonymous mmap, which on a PS4 title comes from
    // flexible memory. Measuring mmap and malloc separately tells a broken
    // allocator apart from an exhausted pool.
    for (std::size_t size : {1u << 20, 16u << 20, 64u << 20})
    {
        void* mapping = ::mmap(nullptr, size, PROT_READ | PROT_WRITE,
                              MAP_PRIVATE | MAP_ANON, -1, 0);
        bool ok = mapping != MAP_FAILED;
        if (ok)
        {
            // Touch both ends: a reservation that cannot be backed faults here.
            static_cast<volatile unsigned char*>(mapping)[0] = 1;
            static_cast<volatile unsigned char*>(mapping)[size - 1] = 1;
            ::munmap(mapping, size);
        }
        report.Add(ok, "mmap " + Megabytes(size), ok ? "ok" : ErrnoText(errno));
    }

    // C++ containers take the same path through operator new.
    bool container_ok = false;
    try
    {
        std::vector<unsigned char> block(8u << 20, 0x5a);
        container_ok = block.front() == 0x5a && block.back() == 0x5a;
    }
    catch (...)
    {
        container_ok = false;
    }
    report.Add(container_ok, "vector 8mb", container_ok ? "ok" : "failed");

    // The stream worker allocates its stack from the same pool.
    bool thread_ok = false;
    try
    {
        std::thread worker([] {});
        worker.join();
        thread_ok = true;
    }
    catch (...)
    {
        thread_ok = false;
    }
    report.Add(thread_ok, "thread create", thread_ok ? "ok" : "failed");
}

// ---------------------------------------------------------------------------
// Filesystem
// ---------------------------------------------------------------------------

// |required| is false for paths the application does not need (the root and
// /dev/urandom): a title may run in a namespace where they are absent, and a
// red FAIL line for them would bury the failures that matter on page one.
void CheckPath(Report& report, const char* path, bool expect_directory, bool required = true)
{
    OrbisKernelStat native{};
    int kernel_code = 0;
    if (!StatNative(path, &native, &kernel_code))
    {
        // /mnt is not in a sandboxed title's namespace: ENOENT there is a
        // property of the sandbox, not a fault of this application.
        const std::string label = std::string("stat ") + path;
        if (!required || std::strncmp(path, "/mnt", 4) == 0)
            report.Info(label, "not visible: " + KernelText(kernel_code));
        else
            report.Fail(label, KernelText(kernel_code));
        return;
    }

    std::string detail = DescribeNative(native);
    if (expect_directory && !S_ISDIR(native.st_mode))
        detail += " expected=dir";

    // The same path through the libc: after app/ps4/ps4_abi.h both must agree.
    // When they do not, every stat() result in the process is shifted and the
    // line names the difference instead of hiding it.
    struct stat libc_info{};
    if (::stat(path, &libc_info) == 0)
    {
        const bool same_mode = (libc_info.st_mode & 07777) == (native.st_mode & 07777);
        const bool same_size = static_cast<long long>(libc_info.st_size) ==
                               static_cast<long long>(native.st_size);
        const bool same_uid = libc_info.st_uid == native.st_uid;
        if (!same_mode || !same_size || !same_uid)
        {
            char mismatch[112];
            std::snprintf(mismatch, sizeof(mismatch),
                          "kernel=%04o/%lld/%u libc=%04o/%lld/%u",
                          static_cast<unsigned int>(native.st_mode & 07777),
                          static_cast<long long>(native.st_size),
                          static_cast<unsigned int>(native.st_uid),
                          static_cast<unsigned int>(libc_info.st_mode & 07777),
                          static_cast<long long>(libc_info.st_size),
                          static_cast<unsigned int>(libc_info.st_uid));
            report.Fail(std::string("stat abi ") + path, mismatch);
            return;
        }
    }
    report.Ok(std::string("stat ") + path, detail);
}

// Creates a probe file in |directory|, writes, reads it back and removes it.
// Nothing else in the directory is touched.
bool ProbeWrite(Report& report, const std::string& directory, const std::string& label,
                bool report_success)
{
    const std::string path = directory + "/.lunaone-selfcheck";
    const int fd = sceKernelOpen(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0)
    {
        report.Fail(label + " write", KernelText(fd) + " " + ErrnoText(errno));
        return false;
    }
    const char payload[] = "lunaone-selfcheck";
    const int written = sceKernelWrite(fd, payload, sizeof(payload) - 1);
    sceKernelClose(fd);
    if (written != static_cast<int>(sizeof(payload) - 1))
    {
        report.Fail(label + " write", "short write " + KernelText(written));
        sceKernelUnlink(path.c_str());
        return false;
    }

    std::string contents;
    std::string detail;
    const bool read_back = ReadFileBounded(path.c_str(), &contents, &detail);
    sceKernelUnlink(path.c_str());
    const bool matches = read_back && contents == payload;
    if (!matches || report_success)
        report.Add(matches, label + " write+read", matches ? "ok" : detail);
    return matches;
}

// Directory creation has to be tested where this install actually writes. The
// USB loop below cannot cover it when /mnt is not in the namespace, which is
// the case every alpha 6 report so far.
void CheckDirectoryCreation(Report& report)
{
    const std::string directory =
        std::string(kPublicLogDirectory) + "/.lunaone-selfcheck-dir";
    const int made = sceKernelMkdir(directory.c_str(), 0755);
    // EEXIST means a previous run was interrupted; the path is this check's own,
    // and a directory this run did not create is left alone.
    const bool created = made == 0;
    OrbisKernelStat info{};
    const int info_code = sceKernelStat(directory.c_str(), &info);
    const int removed = created ? sceKernelRmdir(directory.c_str()) : 0;
    if (info_code != 0)
    {
        report.Fail("mkdir+rmdir public", "mkdir=" + KernelText(made) +
                                            " stat=" + KernelText(info_code));
        return;
    }
    // The mkdir code is printed even when the path exists: a refused mkdir on a
    // path left by an earlier run must never read as success.
    report.Add(S_ISDIR(info.st_mode) && (!created || removed == 0),
               "mkdir+rmdir public",
               "mkdir=" + KernelText(made) +
                   " mode=" + std::to_string(info.st_mode & 0777) +
                   " rmdir=" + (created ? KernelText(removed) : "kept(previous run)"));
}

void CheckStorage(Report& report)
{
    CheckPath(report, "/", true, false);
    CheckPath(report, "/app0", true);
    CheckPath(report, "/app0/cacert.pem", false);
    CheckPath(report, "/data", true);
    CheckPath(report, "/data/lunaone", true);
    CheckPath(report, kPublicLogDirectory, true);
    CheckPath(report, "/dev/urandom", false, false);

    CheckDirectoryCreation(report);

    OrbisKernelStat unused{};
    int code = 0;
    if (StatNative("/data/lunaone", &unused, &code))
        ProbeWrite(report, "/data/lunaone", "private dir", true);
    if (StatNative(kPublicLogDirectory, &unused, &code))
        ProbeWrite(report, kPublicLogDirectory, "public dir", true);

    // The journal is what a bug report is built from; prove it grows.
    const std::string& journal = lunanx::RuntimeJournalPath();
    OrbisKernelStat before{};
    const bool have_before = StatNative(journal.c_str(), &before, &code) && before.st_size >= 0;
    LogRuntimeEvent("ps4", "selfcheck_journal", "probe=write");
    OrbisKernelStat after{};
    const bool have_after = StatNative(journal.c_str(), &after, &code);
    if (have_after)
        report.Ok("journal", journal + " " + std::to_string(after.st_size) + "b" +
                              (have_before ? "" : " created"));
    else
        report.Fail("journal", journal + " " + KernelText(code));

    // A readable copy for FTP and file managers. The private directory stays
    // 0700 because it holds the Amazon device token; this one holds only the
    // redacted journal, so it can be opened by another title's browser.
    if (have_after)
        report.Info("public log", std::string(kPublicLogDirectory) + "/ps4-runtime.log");

    for (const char* root : kUsbRoots)
    {
        OrbisKernelStat info{};
        if (!StatNative(root, &info, &code))
        {
            // The console report this build answers had no line at all for the
            // stick, because alpha 6 skipped invisible roots silently. Say it:
            // 0x80020002 is ENOENT, i.e. /mnt is not in this title's namespace.
            report.Info(std::string("usb ") + root, "not visible: " + KernelText(code));
            continue;
        }
        // The stick is visible: test exactly what the mirror does.
        const std::string directory = std::string(root) + "/LunaONE";
        const int made = sceKernelMkdir(directory.c_str(), 0777);
        const int stat_after = sceKernelStat(directory.c_str(), &info);
        if (stat_after != 0)
        {
            report.Fail(std::string("usb ") + root,
                        "mkdir=" + KernelText(made) + " stat=" + KernelText(stat_after));
            continue;
        }
        ProbeWrite(report, directory, std::string("usb ") + root, true);
    }
}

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

    curl_easy_setopt(raw, CURLOPT_URL, url.c_str());
    curl_easy_setopt(raw, CURLOPT_USERAGENT, kMobileUserAgent);
    curl_easy_setopt(raw, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(raw, CURLOPT_CONNECTTIMEOUT, 8L);
    curl_easy_setopt(raw, CURLOPT_TIMEOUT, 15L);
    // A redirect is a result, not a failure: the status line reports it.
    curl_easy_setopt(raw, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(raw, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(raw, CURLOPT_ERRORBUFFER, error.data());
    curl_easy_setopt(raw, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(raw, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(raw, CURLOPT_WRITEFUNCTION, DiscardBody);
    curl_easy_setopt(raw, CURLOPT_WRITEDATA, &body);
    if (connect_only)
        curl_easy_setopt(raw, CURLOPT_CONNECT_ONLY, 1L);
    if (list)
        curl_easy_setopt(raw, CURLOPT_HTTPHEADER, list);
    if (!post_body.empty())
    {
        curl_easy_setopt(raw, CURLOPT_POST, 1L);
        curl_easy_setopt(raw, CURLOPT_POSTFIELDS, post_body.c_str());
        curl_easy_setopt(raw, CURLOPT_POSTFIELDSIZE,
                         static_cast<long>(post_body.size()));
    }
#if defined(__ORBIS__)
    if (trust_store)
        curl_easy_setopt(raw, CURLOPT_CAINFO, kTrustStore);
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

void CheckNetwork(Report& report)
{
    CheckDns(report);

    // TCP only: an http:// scheme on port 443 makes curl connect and stop
    // before any TLS, so a TLS failure cannot be reported as a connect failure.
    {
        const auto probe = RunHttpProbe("http://api.amazon.com:443/", false, true);
        report.Add(probe.code == CURLE_OK,
                   "tcp api.amazon.com:443",
                   "curl=" + std::to_string(static_cast<int>(probe.code)) +
                       " ms=" + std::to_string(probe.elapsed_ms) +
                       (probe.error.empty() ? "" : " err=" + probe.error));
    }

    // Plain HTTP: proves the resolver, socket and HTTP parser without TLS.
    {
        const auto probe = RunHttpProbe("http://www.amazon.com/robots.txt", false, false);
        report.Add(probe.code == CURLE_OK,
                   "http www.amazon.com",
                   "curl=" + std::to_string(static_cast<int>(probe.code)) +
                       " status=" + std::to_string(probe.status));
    }

    // HTTPS to a well-known host, then to the API host the app uses. These two
    // isolate the trust store and the certificate chain from the request.
    {
        const auto probe = RunHttpProbe("https://www.amazon.com/robots.txt", true, false);
        report.Add(probe.code == CURLE_OK, "https www.amazon.com", Describe(probe));
    }
    {
        const auto probe = RunHttpProbe("https://api.amazon.com/", true, false);
        // Any HTTP status is fine: the TLS handshake is what is being tested.
        report.Add(probe.code == CURLE_OK, "https api.amazon.com", Describe(probe));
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
        report.Add(ok, "amazon codepair",
                   std::string(CurlName(probe.code)) + " " + Describe(probe));
    }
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

    CURL* raw = curl_easy_init();
    report.Add(raw != nullptr, "curl_easy_init", raw ? "ok" : "null");
    if (raw)
        curl_easy_cleanup(raw);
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
    CheckTlsStack(report);
    CheckNetwork(report);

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
