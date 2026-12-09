// SPDX-License-Identifier: GPL-3.0-only
#include "playback_stage.hpp"

#include "app_paths.hpp"
#include "atomic_file_replace.hpp"
#include "runtime_journal.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>

namespace lunanx
{
namespace
{
std::mutex g_stage_mutex;
std::string g_build = "unknown";

std::string StagePath() { return AppHomePath() + "/playback-stage.txt"; }
std::string CrashPath() { return AppHomePath() + "/playback-recovery.txt"; }

// Stage names travel from code into a file that is read back on the next boot,
// so only a small alphabet is kept: no spaces, no newlines, no separators that
// the reader would have to guess about.
std::string NormalizeStage(const std::string& stage)
{
    std::string clean;
    for (unsigned char character : stage)
    {
        if (clean.size() >= 48)
            break;
        if (std::isalnum(character) || character == '_' || character == ':' || character == '-')
            clean.push_back(static_cast<char>(std::tolower(character)));
    }
    return clean.empty() ? "unknown" : clean;
}

// Reads the first "stage=" line. Anything else in the file is ignored, so a
// marker written by a newer build still yields its stage.
std::string ReadStageFile(const std::string& path)
{
    std::ifstream stream(path);
    if (!stream.is_open())
        return {};
    std::string line;
    while (std::getline(stream, line))
    {
        if (line.rfind("stage=", 0) != 0)
            continue;
        std::string value = line.substr(6);
        const auto end = value.find_first_of("\r\n\t ");
        if (end != std::string::npos)
            value.resize(end);
        return NormalizeStage(value);
    }
    return {};
}

// The build identity that wrote a marker. A marker from another binary does
// not describe this one, so it is reported and dropped instead of escalated.
std::string ReadBuildFile(const std::string& path)
{
    std::ifstream stream(path);
    if (!stream.is_open())
        return {};
    std::string line;
    while (std::getline(stream, line))
    {
        if (line.rfind("build=", 0) != 0)
            continue;
        std::string value = line.substr(6);
        const auto end = value.find_first_of("\r\n\t ");
        if (end != std::string::npos)
            value.resize(end);
        return value;
    }
    return {};
}

int ReadCount(const std::string& path)
{
    std::ifstream stream(path);
    if (!stream.is_open())
        return 0;
    std::string line;
    while (std::getline(stream, line))
    {
        if (line.rfind("count=", 0) != 0)
            continue;
        try
        {
            return std::clamp(std::stoi(line.substr(6)), 0, 1000);
        }
        catch (...)
        {
            return 0;
        }
    }
    return 0;
}

void RemoveFile(const std::string& path)
{
    std::remove(path.c_str());
}

// Unlocked variant: every writer below already holds g_stage_mutex. Opened with
// truncation and closed explicitly: a marker still inside a stream buffer when
// the process dies is the one line this mechanism cannot afford to lose.
bool WriteStageFile(const std::string& stage)
{
    std::ofstream stream(StagePath(), std::ios::binary | std::ios::trunc);
    if (!stream.is_open())
        return false;
    stream << "stage=" << NormalizeStage(stage) << "\nbuild=" << g_build << "\n";
    stream.flush();
    stream.close();
    return true;
}

// Unlocked variants: ConsumePlaybackCrash already holds g_stage_mutex.
std::string ReadCrashStageUnlocked()
{
    std::ifstream stream(CrashPath());
    if (!stream.is_open())
        return {};
    std::string line;
    while (std::getline(stream, line))
        if (line.rfind("stage=", 0) == 0)
            return NormalizeStage(line.substr(6));
    return {};
}
} // namespace

void SetPlaybackBuildIdentity(const std::string& build)
{
    std::lock_guard lock(g_stage_mutex);
    g_build = build.empty() ? "unknown" : build;
}

void MarkPlaybackStage(const std::string& stage)
{
    try
    {
        std::lock_guard lock(g_stage_mutex);
        WriteStageFile(stage);
    }
    catch (...)
    {
    }
}

void ClearPlaybackStage()
{
    try
    {
        std::lock_guard lock(g_stage_mutex);
        RemoveFile(StagePath());
    }
    catch (...)
    {
    }
}

bool MarkPlaybackStageIfIdle(const std::string& stage)
{
    try
    {
        std::lock_guard lock(g_stage_mutex);
        if (!ReadStageFile(StagePath()).empty())
            return false;
        return WriteStageFile(stage);
    }
    catch (...)
    {
        return false;
    }
}

bool MarkPlaybackStageUnlessDecoder(const std::string& stage)
{
    try
    {
        std::lock_guard lock(g_stage_mutex);
        const std::string owner = ReadStageFile(StagePath());
        if (!owner.empty() && IsDecoderInitStage(owner))
            return false;
        return WriteStageFile(stage);
    }
    catch (...)
    {
        return false;
    }
}

std::string PlaybackStageOwner()
{
    try
    {
        std::lock_guard lock(g_stage_mutex);
        return ReadStageFile(StagePath());
    }
    catch (...)
    {
        return {};
    }
}

void ClearPlaybackStageIf(const std::string& stage)
{
    try
    {
        std::lock_guard lock(g_stage_mutex);
        if (ReadStageFile(StagePath()) != NormalizeStage(stage))
            return;
        RemoveFile(StagePath());
    }
    catch (...)
    {
    }
}

PlaybackRecovery ConsumePlaybackCrash()
{
    PlaybackRecovery recovery;
    try
    {
        std::lock_guard lock(g_stage_mutex);
        recovery.stage = ReadStageFile(StagePath());
        if (recovery.stage.empty())
            return recovery;

        const std::string marker_build = ReadBuildFile(StagePath());
        if (!marker_build.empty() && marker_build != "unknown" && g_build != "unknown" &&
            marker_build != g_build)
        {
            // Alpha 12 changes the decoder path, so an alpha.11 crash record must
            // not force software decoding forever. The fault is still reported,
            // and the record is dropped rather than counted.
            LogRuntimeEvent("ps4", "playback_crash_stale",
                "stage=" + recovery.stage + " build=" + marker_build + " current=" + g_build);
            RemoveFile(StagePath());
            RemoveFile(CrashPath());
            recovery = PlaybackRecovery{};
            return recovery;
        }

        // The count belongs to the stage: a different stage is a new fault, not
        // a repeat, and must not inherit the escalation of the previous one.
        const int previous =
            ReadCrashStageUnlocked() == recovery.stage ? ReadCount(CrashPath()) : 0;
        recovery.consecutive = previous + 1;
        std::ostringstream record;
        record << "stage=" << recovery.stage << "\ncount=" << recovery.consecutive << "\n";
        WriteFileAtomically(CrashPath(), record.str());
        RemoveFile(StagePath());
    }
    catch (...)
    {
    }
    return recovery;
}

int PlaybackCrashCount()
{
    try
    {
        std::lock_guard lock(g_stage_mutex);
        return ReadCount(CrashPath());
    }
    catch (...)
    {
        return 0;
    }
}

std::string PlaybackCrashStage()
{
    try
    {
        std::lock_guard lock(g_stage_mutex);
        return ReadCrashStageUnlocked();
    }
    catch (...)
    {
        return {};
    }
}

void ResetPlaybackRecovery()
{
    try
    {
        std::lock_guard lock(g_stage_mutex);
        RemoveFile(CrashPath());
        RemoveFile(StagePath());
    }
    catch (...)
    {
    }
}

bool IsDecoderInitStage(const std::string& stage)
{
    return stage.rfind("decoder", 0) == 0;
}

} // namespace lunanx
