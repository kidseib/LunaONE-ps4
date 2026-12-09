// SPDX-License-Identifier: GPL-3.0-only
#include "core/log_mirror.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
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

// Returns 0 on success and exists, or the platform code: a PS4 kernel error
// (0x8002xxxx) on Orbis, -errno elsewhere. The alpha 6 build discarded this
// result and then read errno from the following open, so a stick that could not
// be given a subdirectory was reported as "read_only(2)" — errno 2 is ENOENT.
int EnsureDirectory(const std::string& path)
{
    // FAT and exFAT ignore the mode.
#ifdef __ORBIS__
    const int result = sceKernelMkdir(path.c_str(), 0777);
    if (result == 0 || result == static_cast<int>(ORBIS_KERNEL_ERROR_EEXIST))
        return 0;
    return result;
#else
    if (::mkdir(path.c_str(), 0777) == 0 || errno == EEXIST)
        return 0;
    return -errno;
#endif
}

std::string CodeText(int code)
{
    if (code == 0)
        return "ok";
#ifdef __ORBIS__
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "0x%08X", static_cast<unsigned int>(code));
    return buffer;
#else
    return "errno=" + std::to_string(-code);
#endif
}

const char* ErrnoName(int code)
{
    switch (code)
    {
        case ENOENT: return "ENOENT";
        case EACCES: return "EACCES";
        case EPERM: return "EPERM";
        case EROFS: return "EROFS";
        case ENOTDIR: return "ENOTDIR";
        case EEXIST: return "EEXIST";
        case ENOSPC: return "ENOSPC";
        case EMFILE: return "EMFILE";
        case EBUSY: return "EBUSY";
        default: return "errno";
    }
}

std::string ErrnoText(int code)
{
    return std::string(ErrnoName(code)) + "(" + std::to_string(code) + ")";
}

// What the root looks like from inside this process. A title whose sandbox does
// not contain /mnt sees ENOENT here, while a real read-only mount exists and
// reports its mode.
std::string RootState(const std::string& root)
{
#ifdef __ORBIS__
    OrbisKernelStat info{};
    const int code = sceKernelStat(root.c_str(), &info);
    if (code != 0)
        return "root_stat=" + CodeText(code);
    return std::string("root_dir=") + (S_ISDIR(info.st_mode) ? "1" : "0") +
           " root_mode=" + std::to_string(info.st_mode & 0777);
#else
    (void)root;
    return {};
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
        const int directory_code = EnsureDirectory(directory);

        // The subdirectory is the preferred place, but a mount can refuse
        // mkdir and still accept files; falling back to the root keeps the log
        // available instead of declaring the stick unusable.
        std::vector<std::string> candidates;
        if (directory_code == 0)
            candidates.push_back(directory);
        candidates.push_back(root);

        std::string problem;
        for (const auto& candidate : candidates)
        {
            // Prove the location really accepts writes before relying on it:
            // the log open alone can succeed on a stick that is already full.
            const std::string probe = candidate + "/.lunaone-probe";
            const int probe_descriptor =
                ::open(probe.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
            if (probe_descriptor < 0)
            {
                // Report the mkdir code and the open errno separately, and name
                // the errno: only EROFS means read-only.
                problem = "mkdir=" + CodeText(directory_code) +
                          " probe=" + ErrnoText(errno) +
                          " at=" + candidate;
                continue;
            }
            (void)::write(probe_descriptor, "1", 1);
            ::close(probe_descriptor);
            ::unlink(probe.c_str());

            const std::string path = candidate + "/" + file_name;
            const int descriptor =
                ::open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0600);
            if (descriptor < 0)
            {
                problem = "mkdir=" + CodeText(directory_code) +
                          " log=" + ErrnoText(errno) + " at=" + candidate;
                continue;
            }

            descriptor_ = descriptor;
            directory_ = candidate;
            path_ = path;
            if (detail)
                *detail = "root=" + root + " path=" + path;
            return true;
        }

        failures += "root=" + root + " " + problem + " " + RootState(root) + " ";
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
