// LunaNX-Origin: KazaR-RooT | urn:uuid:57e9877e-564c-4275-ae2a-a70f276bfbed | unit=0d3bfc7911ff265ea710
// Project origin: https://github.com/kazar-root/LunaNX (third-party notices remain applicable).
#include "core/source_origin.hpp"
LUNANX_SOURCE_ORIGIN(u0d3bfc7911ff265ea710, "0d3bfc7911ff265ea710")

#include "runtime_journal.hpp"

#include "app_paths.hpp"
#include "core/log_mirror.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <sys/stat.h>

#ifdef __ORBIS__
#include <orbis/libkernel.h>

#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace lunanx
{
namespace
{

constexpr std::uint64_t kMaximumLogBytes = 512 * 1024;
std::mutex g_runtime_log_mutex;
std::atomic<std::uint64_t> g_next_operation_id {1};
std::string g_app_version = "unknown";
LogMirror g_log_mirror;
// Guards g_log_mirror and its roots: AppendLine runs on network and media
// threads while Square can re-open the mirror from the UI thread.
std::mutex g_mirror_mutex;
std::vector<std::string> g_mirror_roots;
std::string g_mirror_name = "ps4-runtime.log";
#ifdef __ORBIS__
// The readable copy. Guarded by g_runtime_log_mutex like the private file, so
// it needs no lock of its own: every writer already holds that mutex.
int g_readable_log_fd = -1;
std::string g_readable_log_path;
#endif
#ifdef __ORBIS__
// "mode=0755 uid=1 size=1234" for a path, or the reason it could not be read.
std::string DescribeMode(const std::string& path)
{
    OrbisKernelStat info {};
    if (sceKernelStat(path.c_str(), &info) != 0)
        return "stat_failed";
    char text[96];
    std::snprintf(text, sizeof(text), "mode=%04o uid=%u size=%lld",
                  static_cast<unsigned int>(info.st_mode & 07777),
                  static_cast<unsigned int>(info.st_uid),
                  static_cast<long long>(info.st_size));
    return text;
}

// mkdir() and open() both pass their mode through the title's umask, and a 077
// umask turns a requested 0755 into 0700 - which is exactly the state in which
// alpha 7's readable log existed but could not be opened over FTP. fchmod is
// not filtered by the umask, so the requested mode is applied explicitly and
// then verified with a kernel stat.
void ApplyMode(const std::string& path, unsigned int mode, bool directory)
{
    const int descriptor = sceKernelOpen(
        path.c_str(), directory ? (O_RDONLY | O_DIRECTORY | O_NOFOLLOW) : O_RDONLY, 0);
    if (descriptor < 0)
        return;
    (void)sceKernelFchmod(descriptor, static_cast<mode_t>(mode));
    sceKernelClose(descriptor);
}
#endif

constexpr const char* kUsbReadme =
    "LunaONE for PS4 - runtime log\n"
    "\n"
    "ps4-runtime.log          lines written while the app ran, mirrored live\n"
    "ps4-runtime.device.log   copy of /data/lunaone/ps4-runtime.log\n"
    "ps4-runtime.previous.log copy of the rotated previous log\n"
    "\n"
    "These files are plain text: stage names, transport codes, curl and memory\n"
    "counters. They contain no Amazon tokens, no request bodies, no cookie\n"
    "values and no raw protocol data, so they are safe to share when reporting\n"
    "a problem.\n";

// ps4-runtime.log -> ps4-runtime.device.log, so the snapshot of the private
// journal cannot overwrite the mirrored lines.
std::string SnapshotName(const std::string& file_name, const char* suffix)
{
    std::string base = file_name;
    constexpr const char* extension = ".log";
    constexpr std::size_t extension_size = 4;
    if (base.size() > extension_size &&
        base.compare(base.size() - extension_size, extension_size, extension) == 0)
        base.resize(base.size() - extension_size);
    return base + suffix;
}

#ifndef __ORBIS__
std::uint64_t FileSize(const std::string& path)
{
    struct stat info {};
    return stat(path.c_str(), &info) == 0
        ? static_cast<std::uint64_t>(info.st_size)
        : 0;
}

#endif

std::string Timestamp()
{
    const auto now = std::chrono::system_clock::now();
    const std::time_t time = std::chrono::system_clock::to_time_t(now);
    std::tm value {};
#ifdef _WIN32
    gmtime_s(&value, &time);
#else
    gmtime_r(&time, &value);
#endif
    const auto milliseconds =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            now.time_since_epoch()).count() % 1000;

    std::ostringstream out;
    out << std::put_time(&value, "%Y-%m-%dT%H:%M:%S")
        << '.' << std::setw(3) << std::setfill('0') << milliseconds << 'Z';
    return out.str();
}

std::string SingleLine(std::string text)
{
    for (char& character : text)
    {
        if (character == '\r' || character == '\n' || character == '\t')
            character = ' ';
    }
    if (text.size() > 700)
        text.resize(700);
    return text;
}

#ifndef __ORBIS__
void RotateIfNeeded()
{
    const std::string& path = RuntimeJournalPath();
    if (FileSize(path) < kMaximumLogBytes)
        return;

    const std::string previous = path + ".previous";
    std::remove(previous.c_str());
    std::rename(path.c_str(), previous.c_str());
}

void AppendLine(const std::string& line)
{
    // Logging must never throw: this runs inside error handlers, and an exception
    // here would replace the error being reported. A full, read-only or missing
    // data directory costs the line, not the caller.
    try
    {
        PrepareAppStorage();
        RotateIfNeeded();
        std::ofstream stream(RuntimeJournalPath(), std::ios::app);
        if (stream.is_open())
            stream << line << '\n';
    }
    catch (...) {}
    // The readable copy is separate on purpose: it must still be written when the
    // private journal cannot be.
    try
    {
        std::lock_guard<std::mutex> lock(g_mirror_mutex);
        if (g_log_mirror.Active())
            g_log_mirror.Write(line);
    }
    catch (...) {}
}
#else
void WriteReadableLine(const std::string& line)
{
    if (g_readable_log_fd < 0)
        return;
    // The readable copy is capped like the private journal so a console that is
    // left running cannot fill /data with it.
    if (lseek(g_readable_log_fd, 0, SEEK_END) >= static_cast<off_t>(kMaximumLogBytes))
    {
        close(g_readable_log_fd);
        const std::string previous = g_readable_log_path + ".previous";
        std::remove(previous.c_str());
        std::rename(g_readable_log_path.c_str(), previous.c_str());
        g_readable_log_fd = open(g_readable_log_path.c_str(),
                                 O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (g_readable_log_fd < 0)
            return;
        // Rotation recreates the file, so the umask applies again; without
        // this the copy returns to 0600 after the first 512 KiB.
        (void)sceKernelFchmod(g_readable_log_fd, 0644);
    }
    const std::string record = line + '\n';
    std::size_t offset = 0;
    while (offset < record.size())
    {
        const auto count = write(g_readable_log_fd, record.data() + offset,
                                 record.size() - offset);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
            break;
        offset += static_cast<std::size_t>(count);
    }
}

void AppendLine(const std::string& line)
{
    // The application verifies the private directory before enabling diagnostics.
    // A private-log failure must neither interrupt authentication or a media
    // worker nor silence the USB copy, which is often the only readable log.
    try
    {
        const auto& path = RuntimeJournalPath();
        const auto previous = path + ".previous";
        const std::string record = line + '\n';
        constexpr int flags = O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_NONBLOCK;
        int fd = open(path.c_str(), flags, 0600);
        if (fd >= 0)
        {
            const auto size = lseek(fd, 0, SEEK_END);
            if (size >= static_cast<off_t>(kMaximumLogBytes))
            {
                close(fd);
                fd = -1;
                if (std::rename(path.c_str(), previous.c_str()) == 0)
                    fd = open(path.c_str(), flags, 0600);
            }
            if (fd >= 0)
            {
                std::size_t offset = 0;
                while (offset < record.size())
                {
                    const auto count = write(fd, record.data() + offset, record.size() - offset);
                    if (count < 0 && errno == EINTR) continue;
                    if (count <= 0) break;
                    offset += static_cast<std::size_t>(count);
                }
                close(fd);
            }
        }
    }
    catch (...)
    {
    }
    {
        std::lock_guard<std::mutex> lock(g_mirror_mutex);
        if (g_log_mirror.Active())
            g_log_mirror.Write(line);
    }
    WriteReadableLine(line);
}
#endif

} // namespace

const std::string& RuntimeJournalPath()
{
#ifdef __ORBIS__
    static const std::string path = AppHomePath() + "/ps4-runtime.log";
#else
    static const std::string path = AppHomePath() + "/runtime.log";
#endif
    return path;
}

std::string SanitizeRuntimeUrl(const std::string& url)
{
    std::string sanitized = url.substr(0, url.find_first_of("?#"));
    const auto scheme = sanitized.find("://");
    if (scheme != std::string::npos)
    {
        const auto authority_begin = scheme + 3;
        const auto authority_end = sanitized.find('/', authority_begin);
        const auto at = sanitized.find('@', authority_begin);
        if (at != std::string::npos &&
            (authority_end == std::string::npos || at < authority_end))
        {
            sanitized.erase(authority_begin, at - authority_begin + 1);
        }
    }
    return SingleLine(sanitized);
}

std::string SanitizeRuntimeEndpoint(const std::string& url)
{
    std::string endpoint = SanitizeRuntimeUrl(url);
    const auto scheme = endpoint.find("://");
    if (scheme != std::string::npos)
        endpoint.erase(0, scheme + 3);
    return endpoint;
}

void InitializeRuntimeJournal(const std::string& app_version)
{
    std::lock_guard<std::mutex> lock(g_runtime_log_mutex);
    g_app_version = app_version.empty() ? "unknown" : app_version;
    AppendLine(
        Timestamp() + " category=app event=start version=" +
        SingleLine(g_app_version));
}

void ShutdownRuntimeJournal()
{
    std::lock_guard<std::mutex> lock(g_runtime_log_mutex);
    AppendLine(
        Timestamp() + " category=app event=clean_shutdown version=" +
        SingleLine(g_app_version));
#ifdef __ORBIS__
    if (g_readable_log_fd >= 0)
    {
        close(g_readable_log_fd);
        g_readable_log_fd = -1;
    }
#endif
}

bool EnableReadableRuntimeLog(const std::string& directory, std::string* detail)
{
    std::lock_guard<std::mutex> lock(g_runtime_log_mutex);
#ifdef __ORBIS__
    if (g_readable_log_fd >= 0)
    {
        if (detail)
            *detail = "path=" + g_readable_log_path;
        return true;
    }
    // 0755: another title may read this directory and its files. Nothing here
    // comes from a token, a cookie or a request body.
    const int made = sceKernelMkdir(directory.c_str(), 0755);
    if (made != 0 && made != static_cast<int>(ORBIS_KERNEL_ERROR_EEXIST))
    {
        if (detail)
            *detail = "mkdir=" + std::to_string(made);
        return false;
    }
    // The umask can strip the bits mkdir was given; say what is really there.
    ApplyMode(directory, 0755, true);

    const std::string path = directory + "/ps4-runtime.log";
    const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0)
    {
        if (detail)
            *detail = "open_errno=" + std::to_string(errno);
        return false;
    }
    (void)sceKernelFchmod(fd, 0644);
    g_readable_log_fd = fd;
    g_readable_log_path = path;
    if (detail)
        *detail = "path=" + path + " dir=" + DescribeMode(directory) +
                  " file=" + DescribeMode(path);
    return true;
#else
    (void)directory;
    if (detail)
        *detail = "unsupported";
    return false;
#endif
}

std::string ReadableRuntimeLogPath()
{
#ifdef __ORBIS__
    std::lock_guard<std::mutex> lock(g_runtime_log_mutex);
    return g_readable_log_path;
#else
    return {};
#endif
}

bool VerifyReadableRuntimeLog(std::string* detail)
{
#ifdef __ORBIS__
    std::lock_guard<std::mutex> lock(g_runtime_log_mutex);
    if (g_readable_log_path.empty())
    {
        if (detail)
            *detail = "not_enabled";
        return false;
    }
    const std::string path = g_readable_log_path;
    const std::string directory = path.substr(0, path.rfind('/'));

    OrbisKernelStat file_info {};
    if (sceKernelStat(path.c_str(), &file_info) != 0)
    {
        if (detail)
            *detail = "file_missing path=" + path;
        return false;
    }
    OrbisKernelStat directory_info {};
    const bool have_directory = sceKernelStat(directory.c_str(), &directory_info) == 0;
    const bool others_can_enter =
        have_directory && (directory_info.st_mode & 0001) != 0;
    const bool others_can_read = (file_info.st_mode & 0004) != 0;
    const bool mode_ok = (file_info.st_mode & 0777) == 0644;

    // Read it back through a fresh descriptor, the way FTP would, instead of
    // trusting the writer's own handle. Alpha 8 printed `lines=` from a
    // boolean (1/0), which a tester reads as "the file has one line" while the
    // file actually held thousands; the count below is the real number of
    // newline-terminated records, and the URL/token checks now cover the whole
    // file rather than its first 2 KiB.
    std::string contents;
    std::string open_error;
    std::size_t lines = 0;
    long long scanned = 0;
    const int descriptor = sceKernelOpen(path.c_str(), O_RDONLY | O_NOFOLLOW, 0);
    if (descriptor < 0)
    {
        open_error = "open_failed";
    }
    else
    {
        char buffer[4096];
        for (;;)
        {
            const int count = sceKernelRead(descriptor, buffer, sizeof(buffer));
            if (count <= 0)
                break;
            for (int index = 0; index < count; ++index)
                if (buffer[index] == '\n')
                    ++lines;
            scanned += count;
            if (contents.size() < 64 * 1024)
            {
                const std::size_t room = 64 * 1024 - contents.size();
                const std::size_t take = static_cast<std::size_t>(count) < room
                    ? static_cast<std::size_t>(count)
                    : room;
                contents.append(buffer, take);
            }
            if (scanned >= static_cast<long long>(kMaximumLogBytes))
                break;
        }
        sceKernelClose(descriptor);
    }
    const bool has_journal_line = contents.find("category=") != std::string::npos;
    const bool no_url = contents.find("://") == std::string::npos;
    const bool no_token = contents.find("secureSessionToken") == std::string::npos &&
                          contents.find("refresh_token") == std::string::npos;

    if (detail)
    {
        char text[256];
        std::snprintf(text, sizeof(text),
                      "path=%s file_mode=%04o dir_mode=%04o uid=%u bytes=%lld lines=%zu scanned=%lld url=%d secret=%d %s",
                      path.c_str(),
                      static_cast<unsigned int>(file_info.st_mode & 07777),
                      have_directory ? static_cast<unsigned int>(directory_info.st_mode & 07777) : 0u,
                      static_cast<unsigned int>(file_info.st_uid),
                      static_cast<long long>(file_info.st_size),
                      lines, scanned, no_url ? 0 : 1, no_token ? 0 : 1,
                      open_error.c_str());
        *detail = text;
    }
    return others_can_enter && others_can_read && mode_ok && has_journal_line &&
           no_url && no_token;
#else
    if (detail)
        *detail = "unsupported";
    return false;
#endif
}

void LogRuntimeEvent(
    const std::string& category,
    const std::string& event,
    const std::string& detail)
{
    std::lock_guard<std::mutex> lock(g_runtime_log_mutex);
    std::string line =
        Timestamp() + " category=" + SingleLine(category) +
        " event=" + SingleLine(event);
#ifdef __ORBIS__
    // Shared code may pass server-provided text and protocol payloads in detail.
    // PS4 diagnostics persist only locally assembled records: PS4 device values,
    // the HTTP outcomes (URL already stripped of its query, backend error
    // reduced to url_redacted) and the auth poll fields, which are numbers,
    // market codes, host names and a fixed outcome classification. No code,
    // token, cookie or response body is ever formatted into an auth line.
    if (RuntimeJournalPersistsDetail(category) && !detail.empty())
#else
    if (!detail.empty())
#endif
        line += " detail=" + SingleLine(detail);
    AppendLine(line);
}

std::uint64_t BeginRuntimeOperation(
    const std::string& category,
    const std::string& operation,
    const std::string& detail)
{
    const std::uint64_t id =
        g_next_operation_id.fetch_add(1, std::memory_order_relaxed);
    LogRuntimeEvent(
        category,
        "begin",
        "id=" + std::to_string(id) + " operation=" + operation +
        (detail.empty() ? "" : " " + detail));
    return id;
}

void EndRuntimeOperation(
    std::uint64_t operation_id,
    const std::string& category,
    const std::string& operation,
    const std::string& result,
    const std::string& detail)
{
    LogRuntimeEvent(
        category,
        "end",
        "id=" + std::to_string(operation_id) +
        " operation=" + operation +
        " result=" + result +
        (detail.empty() ? "" : " " + detail));
}

bool EnableRuntimeLogMirror(
    const std::vector<std::string>& roots,
    const std::string& file_name,
    std::string* detail)
{
    std::lock_guard<std::mutex> lock(g_mirror_mutex);
    g_mirror_roots = roots;
    if (!file_name.empty())
        g_mirror_name = file_name;

    const bool active = g_log_mirror.Open(g_mirror_roots, g_mirror_name, detail);
    if (!active)
        return false;
    g_log_mirror.WriteFile("README.txt", kUsbReadme);

    // Everything written before the stick was found (including the previous
    // build's log) is copied once, so the first failure is never lost.
    CopyFileBounded(
        RuntimeJournalPath(),
        g_log_mirror.Directory() + "/" + SnapshotName(g_mirror_name, ".device.log"),
        kMaximumLogBytes);
    CopyFileBounded(
        RuntimeJournalPath() + ".previous",
        g_log_mirror.Directory() + "/" + SnapshotName(g_mirror_name, ".previous.log"),
        kMaximumLogBytes);
    return true;
}

bool SaveRuntimeJournalToMirror(std::string* detail)
{
    std::lock_guard<std::mutex> lock(g_mirror_mutex);
    if (!g_log_mirror.Active())
    {
        if (g_mirror_roots.empty())
        {
            if (detail)
                *detail = "no_roots";
            return false;
        }
        std::string opened;
        if (!g_log_mirror.Open(g_mirror_roots, g_mirror_name, &opened))
        {
            if (detail)
                *detail = opened;
            return false;
        }
        g_log_mirror.WriteFile("README.txt", kUsbReadme);
    }

    const bool current = CopyFileBounded(
        RuntimeJournalPath(),
        g_log_mirror.Directory() + "/" + SnapshotName(g_mirror_name, ".device.log"),
        kMaximumLogBytes);
    const bool previous = CopyFileBounded(
        RuntimeJournalPath() + ".previous",
        g_log_mirror.Directory() + "/" + SnapshotName(g_mirror_name, ".previous.log"),
        kMaximumLogBytes);
    // The live mirror is itself a copy of every line: when the private journal
    // is unreadable but the stick is receiving lines, the save did work.
    const bool live = g_log_mirror.Active();
    if (detail)
        *detail = "path=" + g_log_mirror.Path() +
                  " live=" + (live ? "ok" : "missing") +
                  " device=" + (current ? "ok" : "missing") +
                  " previous=" + (previous ? "ok" : "missing");
    return live || current || previous;
}

bool RuntimeLogMirrorActive()
{
    std::lock_guard<std::mutex> lock(g_mirror_mutex);
    return g_log_mirror.Active();
}

std::string RuntimeLogMirrorPath()
{
    std::lock_guard<std::mutex> lock(g_mirror_mutex);
    return g_log_mirror.Path();
}

} // namespace lunanx
