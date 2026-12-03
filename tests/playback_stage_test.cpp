// SPDX-License-Identifier: GPL-3.0-only
//
// Crash-stage recovery: a marker that survives a native fault must name the
// step, count consecutive deaths at the same step, and be cleared by every
// orderly path so a clean run does not look like a crash. This is the mechanism
// that lets the next boot select software decoding after the decoder killed
// Alpha 11.
#include "core/app_paths.hpp"
#include "core/playback_stage.hpp"

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

namespace
{
std::string ReadRaw(const std::string& path)
{
    std::ifstream stream(path);
    return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}
} // namespace

int main()
{
    const std::filesystem::path home = std::filesystem::temp_directory_path() / "lunaone-playback-stage-test";
    std::filesystem::remove_all(home);
    std::filesystem::create_directories(home);
    std::filesystem::permissions(home,
        std::filesystem::perms::owner_all, std::filesystem::perm_options::replace);
    setenv("LUNAONE_DATA_DIR", home.c_str(), 1);
    lunanx::SetPlaybackBuildIdentity("alpha.12-test");

    // A clean start has nothing to report.
    assert(lunanx::ConsumePlaybackCrash().stage.empty());
    assert(lunanx::PlaybackCrashCount() == 0);

    // A marker that was not cleared is a crash at that stage; the file carries
    // the build identity so a report names the binary that died.
    lunanx::MarkPlaybackStage("decoder_create");
    const auto marker = ReadRaw((home / "playback-stage.txt").string());
    assert(marker.find("stage=decoder_create") != std::string::npos);
    assert(marker.find("build=alpha.12-test") != std::string::npos);

    const auto first = lunanx::ConsumePlaybackCrash();
    assert(first.stage == "decoder_create");
    assert(first.consecutive == 1);
    assert(lunanx::IsDecoderInitStage(first.stage));
    assert(lunanx::PlaybackCrashCount() == 1);
    assert(lunanx::PlaybackCrashStage() == "decoder_create");
    // Consuming removes the marker, so the same crash is not counted twice.
    assert(lunanx::ConsumePlaybackCrash().stage.empty());
    assert(lunanx::PlaybackCrashCount() == 1);

    // The same stage again escalates.
    lunanx::MarkPlaybackStage("decoder_create");
    const auto second = lunanx::ConsumePlaybackCrash();
    assert(second.stage == "decoder_create");
    assert(second.consecutive == 2);

    // A different stage is a new fault, not a repeat of the previous one.
    lunanx::MarkPlaybackStage("audio");
    const auto other = lunanx::ConsumePlaybackCrash();
    assert(other.stage == "audio");
    assert(other.consecutive == 1);
    assert(!lunanx::IsDecoderInitStage(other.stage));

    // An orderly playback start clears the marker; a later clean exit leaves no
    // trace even though the crash record still exists.
    lunanx::MarkPlaybackStage("decoder_frames");
    lunanx::ClearPlaybackStage();
    assert(lunanx::ConsumePlaybackCrash().stage.empty());
    assert(lunanx::PlaybackCrashCount() == 1);

    // Reaching a running stream resets the record, so one old crash does not
    // force software decoding forever.
    lunanx::ResetPlaybackRecovery();
    assert(lunanx::PlaybackCrashCount() == 0);
    assert(lunanx::PlaybackCrashStage().empty());

    // Only decoder names select the decoder fallback; a session crash must not.
    assert(lunanx::IsDecoderInitStage("decoder"));
    assert(lunanx::IsDecoderInitStage("decoder_module"));
    assert(!lunanx::IsDecoderInitStage("session_thread"));
    assert(!lunanx::IsDecoderInitStage("playback"));

    // Names are normalised, so a stage with separators still round-trips as one
    // token and cannot inject a second key into the file.
    lunanx::MarkPlaybackStage("decoder\nstage=evil");
    const auto normalised = lunanx::ConsumePlaybackCrash();
    assert(normalised.stage == "decoderstageevil");
    assert(ReadRaw((home / "playback-stage.txt").string()).empty());

    // A step that does not own the whole playback lifetime must not overwrite
    // another step's marker, and must not clear one written after its own.
    lunanx::MarkPlaybackStage("session");
    assert(!lunanx::MarkPlaybackStageIfIdle("decoder_first_decode"));
    lunanx::ClearPlaybackStageIf("decoder_first_decode");
    assert(lunanx::ConsumePlaybackCrash().stage == "session");
    assert(lunanx::MarkPlaybackStageIfIdle("decoder_first_decode"));
    lunanx::ClearPlaybackStageIf("decoder_first_decode");
    assert(lunanx::ConsumePlaybackCrash().stage.empty());

    // A marker written by another build is reported and dropped, not counted:
    // alpha.11's decoder crash must not force software decoding in alpha.12.
    lunanx::MarkPlaybackStage("decoder_create");
    lunanx::SetPlaybackBuildIdentity("alpha.13-test"); // the marker came from alpha.12
    const auto stale = lunanx::ConsumePlaybackCrash();
    assert(stale.stage.empty());
    assert(lunanx::PlaybackCrashCount() == 0);
    assert(lunanx::PlaybackCrashStage().empty());
    assert(ReadRaw((home / "playback-stage.txt").string()).empty());

    // A session stage may replace another session stage but never a decoder
    // stage: a retry that began while the first decode was still pending must
    // not hide the one crash that selects software decoding.
    lunanx::MarkPlaybackStage("session_sdp");
    assert(lunanx::MarkPlaybackStageUnlessDecoder("session_provision"));
    assert(lunanx::PlaybackStageOwner() == "session_provision");
    lunanx::MarkPlaybackStage("decoder_first_decode");
    assert(!lunanx::MarkPlaybackStageUnlessDecoder("session_sdp"));
    assert(lunanx::PlaybackStageOwner() == "decoder_first_decode");
    lunanx::ClearPlaybackStageIf("session_sdp");
    assert(lunanx::PlaybackStageOwner() == "decoder_first_decode");
    lunanx::ClearPlaybackStage();
    assert(lunanx::PlaybackStageOwner().empty());

    std::filesystem::remove_all(home);
    std::printf("playback_stage: crash marker, counting, staleness and recovery verified\n");
    return 0;
}
