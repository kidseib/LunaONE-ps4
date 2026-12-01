// SPDX-License-Identifier: GPL-3.0-only
#include "core/runtime_journal.hpp"

#include "core/log_mirror.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <mutex>
#include <sstream>
#include <vector>

namespace lunanx
{

namespace
{

std::mutex g_mirror_mutex;
LogMirror g_mirror;
std::string g_mirror_directory;
bool g_initialized = false;
std::FILE* g_file = nullptr;
bool g_first_line = true;
uint64_t g_next_operation = 1;

const char* kReadme =
    "LunaONE PS4 diagnostics\n"
    "========================\n\n"
    "live.log      Current launch. Written as it happens, flushed per line.\n"
    "previous.log  The launch before this one, copied at startup. A crash\n"
    "              leaves the ending of the failed session here.\n"
    "snapshot.log  Copy of live.log refreshed during startup stages.\n\n"
    "Each line is: <timestamp> <thread> <area> <event> <detail>.\n"
    "URLs are reduced to scheme, host and path; tokens, cookies and response\n"
    "bodies are never written. If a file is missing the console could not\n"
    "write to this stick: check that it is FAT32 or exFAT and not read-only.\n";

std::string Timestamp()
{
    const auto now = std::chrono::system_clock::now();
    const auto seconds = std::chrono::system_clock::to_time_t(now);
    const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(
                            now.time_since_epoch())
                            .count() %
                        1000;
    std::tm parts {};
#ifdef _WIN32
    localtime_s(&parts, &seconds);
#else
    localtime_r(&seconds, &parts);
#endif
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%02d:%02d:%02d.%03d",
        parts.tm_hour, parts.tm_min, parts.tm_sec, static_cast<int>(millis));
    return buffer;
}

void WriteRecord(const std::string& line)
{
    std::lock_guard<std::mutex> lock(g_mirror_mutex);
    if (g_file)
    {
        // Line buffering is not enough here: the console can lose power, so
        // every record is flushed before the call returns.
        std::fputs(line.c_str(), g_file);
        std::fputc('\n', g_file);
        std::fflush(g_file);
    }
    if (g_mirror.Active())
        g_mirror.Write(line);
}

std::string Sanitize(const std::string& value)
{
    std::string out;
    out.reserve(value.size());
    for (char character : value)
    {
        if (character == '\r' || character == '\n' || character == '\t')
            out.push_back(' ');
        else
            out.push_back(character);
    }
    if (out.size() > 400)
        out.resize(400);
    return out;
}

} // namespace

std::string SanitizeRuntimeUrl(const std::string& url)
{
    const std::size_t scheme = url.find("://");
    if (scheme == std::string::npos)
        return Sanitize(url);
    const std::size_t authority = scheme + 3;
    const std::size_t path = url.find_first_of("/?", authority);
    if (path == std::string::npos)
        return Sanitize(url);
    const std::size_t query = url.find('?', path);
    return Sanitize(url.substr(0, query));
}

void LogRuntimeEvent(
    const std::string& area,
    const std::string& event,
    const std::string& detail)
{
    std::ostringstream line;
    line << Timestamp() << ' ' << area << ' ' << event;
    if (!detail.empty())
        line << ' ' << Sanitize(detail);
    WriteRecord(line.str());
}

uint64_t BeginRuntimeOperation(
    const std::string& area,
    const std::string& name,
    const std::string& detail)
{
    uint64_t id = 0;
    {
        std::lock_guard<std::mutex> lock(g_mirror_mutex);
        id = g_next_operation++;
    }
    LogRuntimeEvent(area, "begin", (detail.empty() ? name : name + " " + detail) +
                                             " id=" + std::to_string(id));
    return id;
}

void EndRuntimeOperation(
    uint64_t id,
    const std::string& area,
    const std::string& name,
    const std::string& outcome,
    const std::string& detail)
{
    LogRuntimeEvent(area, "end", name + " id=" + std::to_string(id) + " " + outcome +
                                        (detail.empty() ? "" : " " + detail));
}

void InitializeRuntimeJournal(const std::string& root_directory)
{
    std::lock_guard<std::mutex> lock(g_mirror_mutex);
    if (g_initialized)
        return;
    g_initialized = true;

    if (!root_directory.empty())
    {
        const std::string live = root_directory + "/live.log";
        ::CopyFileBounded(live, root_directory + "/previous.log");
    }

    std::vector<std::string> roots;
    if (!root_directory.empty())
        roots.push_back(root_directory);
    // Removable media is mounted under /mnt; usb0 covers the common layout and
    // usb1..usb7 the remaining ports of a retail console.
    for (int index = 0; index < 8; ++index)
        roots.push_back("/mnt/usb" + std::to_string(index));

    std::string detail;
    if (g_mirror.Open(roots, "live.log", &detail))
    {
        g_mirror_directory = g_mirror.Directory();
        g_mirror.WriteFile("README.txt", kReadme);
    }
    else
    {
        g_mirror_directory.clear();
    }

    g_file = std::fopen(
        (root_directory.empty() ? std::string("live.log")
                                : root_directory + "/live.log")
            .c_str(),
        "a");
    if (g_file)
        std::fputs("\n===== launch =====\n", g_file);

    LogRuntimeEvent("ps4", "journal_ready",
        "file=" + std::string(g_file ? "ok" : "fail") +
            " mirror=" + (g_mirror_directory.empty() ? "none" : g_mirror_directory) +
            " detail=" + detail);
}

bool RuntimeJournalMirrored()
{
    std::lock_guard<std::mutex> lock(g_mirror_mutex);
    return !g_mirror_directory.empty();
}

std::string RuntimeJournalMirrorDirectory()
{
    std::lock_guard<std::mutex> lock(g_mirror_mutex);
    return g_mirror_directory;
}

void ShutdownRuntimeJournal()
{
    std::lock_guard<std::mutex> lock(g_mirror_mutex);
    if (g_file)
    {
        std::fflush(g_file);
        std::fclose(g_file);
        g_file = nullptr;
    }
    g_mirror.Close();
    g_mirror_directory.clear();
}

} // namespace lunanx
