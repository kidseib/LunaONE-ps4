// SPDX-License-Identifier: GPL-3.0-only
#include "core/log_mirror.hpp"

#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef __ORBIS__
#include <orbis/libkernel.h>
#endif

namespace lunanx
{

namespace
{

void EnsureDirectory(const std::string& path)
{
    // FAT and exFAT ignore the mode. A failure here is reported by the open
    // that follows, which keeps this helper free of error-code translation.
#ifdef __ORBIS__
    sceKernelMkdir(path.c_str(), 0777);
#else
    ::mkdir(path.c_str(), 0777);
#endif
}

} // namespace

LogMirror::~LogMirror()
{
    Close();
}

void LogMirror::Close()
{
    if (descriptor_ >= 0)
    {
        ::close(descriptor_);
        descriptor_ = -1;
    }
    directory_.clear();
    path_.clear();
}

bool LogMirror::Open(
    const std::vector<std::string>& roots,
    const std::string& file_name,
    std::string* detail)
{
    Close();
    std::string failures;

    for (const auto& root : roots)
    {
        if (root.empty())
            continue;
        std::string directory = root;
        if (directory.back() != '/')
            directory += '/';
        directory += "LunaONE";
        EnsureDirectory(directory);

        // Prove the directory really accepts writes before relying on it: the
        // log open alone can succeed on a stick that is already full.
        const std::string probe = directory + "/.lunaone-probe";
        const int probe_descriptor =
            ::open(probe.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (probe_descriptor < 0)
        {
            failures += root + ":read_only(" + std::to_string(errno) + ") ";
            continue;
        }
        (void)::write(probe_descriptor, "1", 1);
        ::close(probe_descriptor);
        ::unlink(probe.c_str());

        const std::string path = directory + "/" + file_name;
        const int descriptor =
            ::open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0600);
        if (descriptor < 0)
        {
            failures += root + ":open_failed(" + std::to_string(errno) + ") ";
            continue;
        }

        descriptor_ = descriptor;
        directory_ = directory;
        path_ = path;
        if (detail)
            *detail = "root=" + root + " path=" + path;
        return true;
    }

    if (detail)
        *detail = roots.empty() ? "no_roots" : "unavailable " + failures;
    return false;
}

bool LogMirror::Write(const std::string& line)
{
    if (descriptor_ < 0)
        return false;

    const std::string record = line + '\n';
    std::size_t offset = 0;
    while (offset < record.size())
    {
        const auto count = ::write(
            descriptor_, record.data() + offset, record.size() - offset);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
        {
            Close();
            return false;
        }
        offset += static_cast<std::size_t>(count);
    }

    // Some removable filesystems reject fsync; the line is already written and
    // the next launch's snapshot copy covers a cache that is lost.
    (void)::fsync(descriptor_);
    return true;
}

bool LogMirror::WriteFile(const std::string& name, const std::string& contents)
{
    if (directory_.empty())
        return false;

    const std::string path = directory_ + "/" + name;
    const int descriptor =
        ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (descriptor < 0)
        return false;

    std::size_t offset = 0;
    while (offset < contents.size())
    {
        const auto count =
            ::write(descriptor, contents.data() + offset, contents.size() - offset);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
        {
            ::close(descriptor);
            return false;
        }
        offset += static_cast<std::size_t>(count);
    }

    (void)::fsync(descriptor);
    ::close(descriptor);
    return true;
}

bool CopyFileBounded(
    const std::string& source,
    const std::string& destination,
    std::size_t maximum_bytes)
{
    const int input = ::open(source.c_str(), O_RDONLY);
    if (input < 0)
        return false;
    const int output =
        ::open(destination.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (output < 0)
    {
        ::close(input);
        return false;
    }

    bool complete = true;
    std::size_t total = 0;
    char buffer[8192];
    while (total < maximum_bytes)
    {
        const auto count = ::read(input, buffer, sizeof(buffer));
        if (count < 0 && errno == EINTR)
            continue;
        if (count < 0)
        {
            complete = false;
            break;
        }
        if (count == 0)
            break;

        const auto wanted = std::min(
            static_cast<std::size_t>(count), maximum_bytes - total);
        std::size_t offset = 0;
        while (offset < wanted)
        {
            const auto written =
                ::write(output, buffer + offset, wanted - offset);
            if (written < 0 && errno == EINTR)
                continue;
            if (written <= 0)
            {
                complete = false;
                break;
            }
            offset += static_cast<std::size_t>(written);
        }
        total += wanted;
        if (!complete)
            break;
    }

    (void)::fsync(output);
    ::close(input);
    ::close(output);
    return complete;
}

} // namespace lunanx
