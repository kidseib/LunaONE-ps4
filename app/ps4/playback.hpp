// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "audio.hpp"
#include "controller.hpp"
#include "core/platform_clock.hpp"
#include "core/playback_stage.hpp"
#include "core/runtime_journal.hpp"
#include "stream/H264PresetTable.hpp"
#include "stream/PlaybackStartup.hpp"
#include "stream/ReconnectPolicy.hpp"
#include "stream/VideoDecoder.hpp"
#include "video_out.hpp"
#include "webrtc/luna_stream_session.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <exception>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

namespace lunaone::ps4
{
inline void DrawVideoFrame(std::span<std::uint32_t> output, const lunanx::video::Frame& frame)
{
    // A frame with no size would divide by zero (SIGFPE is not catchable), and a
    // short pixel buffer would be read past its end.
    if (frame.width < 1 || frame.height < 1 ||
        frame.pixels.size() < static_cast<std::size_t>(frame.width) * frame.height * 4)
        return;
    const int width = std::min(VideoOut::Width, VideoOut::Height * frame.width / frame.height);
    const int height = std::min(VideoOut::Height, VideoOut::Width * frame.height / frame.width);
    const int top = (VideoOut::Height - height) / 2;
    const int left = (VideoOut::Width - width) / 2;
    if (width != VideoOut::Width || height != VideoOut::Height)
        std::fill(output.begin(), output.end(), 0xff000000);
    for (int y = 0; y < height; ++y)
    {
        const auto* source = frame.pixels.data() + (y * frame.height / height) * frame.width * 4;
        auto* dest = output.data() + (top + y) * VideoOut::Width + left;
        if (width == frame.width)
        {
            std::memcpy(dest, source, static_cast<std::size_t>(width) * sizeof(*dest));
            continue;
        }
        for (int x = 0; x < width; ++x)
            std::memcpy(dest + x, source + (x * frame.width / width) * 4, sizeof(*dest));
    }
}

inline const char* DecoderModeLabel(lunanx::PlaybackDecoder decoder)
{
    using lunanx::PlaybackDecoder;
    switch (decoder)
    {
    case PlaybackDecoder::Hardware: return "hardware";
    case PlaybackDecoder::Software: return "software";
    default: return "automatic";
    }
}

// Owns a complete stream session on the app thread. The status callback is
// invoked from the network worker and must not draw directly to VideoOut.
//
// Every initialization step is a named stage (stream/PlaybackStartup.hpp):
// the journal gets a before/after line, and the marker file keeps the name
// when a native fault kills the process before the after-line. Alpha 11's
// console log ended between `audio_ready` and `decoder_ready` with no error,
// which is why the steps are separate, ordered and recoverable now.
inline void Play(const lunanx::luna::LunaClient& client, lunanx::luna::Game game, VideoOut& display,
                 Controller& controller, decltype(lunanx::LunaStreamSession::Callbacks::status) status)
{
    using namespace std::chrono_literals;
    using lunanx::stream::StartupStage;
    using lunanx::stream::StartupStep;

    auto settings = lunanx::LoadPlaybackPreferences();
    // Start with the 720p30 profile until measured playback on hardware supports
    // a higher default. The hardware decoder is sized for 1080p regardless.
    settings.profile = lunanx::QualityProfile::Low;
    // The presets cap the hardware decoder's coded height at 1088, so a taller
    // request would only end in the software fallback: clamp it before the offer
    // is built (the coverage test applies the same clamp).
    settings.height = lunanx::video::Ps4OfferedHeight(settings.height);
    const auto effective = lunanx::ResolvedPlaybackPreferences(settings);
    const auto started = lunanx::PlatformClock::now();
    lunanx::LogRuntimeEvent("ps4", "playback_start", "build=" LUNAONE_PS4_BUILD
        " height=" + std::to_string(effective.height) +
        " fps=" + std::to_string(effective.fps) +
        " mbps=" + std::to_string(effective.mbps) +
        " decoder=" + DecoderModeLabel(effective.decoder) +
        " audio=" + std::to_string(effective.audio ? 1 : 0));
    lunanx::MarkPlaybackStage("playback");

    const auto observe = [](StartupStage stage, const char* phase, const std::string& detail)
    {
        const std::string name = lunanx::stream::StartupStageName(stage);
        std::string extra;
        if (std::strcmp(phase, "begin") == 0)
        {
            // The retry stages must not take the marker away from a decoder
            // that has not produced a picture yet: that marker is what selects
            // software decoding after a crash, and a session retry that began
            // while the first decode was pending used to overwrite it.
            const bool retry = stage == StartupStage::Session || stage == StartupStage::Start;
            if (retry)
            {
                if (!lunanx::MarkPlaybackStageUnlessDecoder(name))
                    extra = " owner=" + lunanx::PlaybackStageOwner();
            }
            else
            {
                lunanx::MarkPlaybackStage(name);
            }
        }
        else if (std::strcmp(phase, "end") == 0)
        {
            // Only when the marker still names this step: a nested step, or the
            // decoder's held first-decode marker, must keep its own.
            lunanx::ClearPlaybackStageIf(name);
        }
        else
        {
            // failed/cleanup: the exception was handled, so nothing died here
            // and no marker may survive to look like a crash on the next boot.
            lunanx::ClearPlaybackStage();
        }
        lunanx::LogRuntimeEvent("ps4", "playback_stage",
            "stage=" + name + " phase=" + phase + extra +
            (detail.empty() ? std::string() : " detail=" + detail));
    };

    std::unique_ptr<Audio> audio;
    std::unique_ptr<lunanx::video::VideoDecoder> decoder;
    std::unique_ptr<lunanx::LunaStreamSession> session;

    // Renderer: VideoOut is opened once at boot, so this step only records the
    // surface the following frames go to. Presenting here would race the flip
    // that the catalog screen may still have pending.
    auto boot = lunanx::stream::RunPlaybackStartup({
        StartupStep{StartupStage::Renderer,
            [&]
            {
                lunanx::LogRuntimeEvent("ps4", "renderer_ready",
                    "width=" + std::to_string(VideoOut::Width) +
                    " height=" + std::to_string(VideoOut::Height));
            },
            {}},
        // The decoder is created before the audio device, not after it. Audio's
        // constructor starts its output thread, and Alpha 11's journal stopped
        // between these two steps, so an audio-worker fault during decoder
        // setup would otherwise be recorded as a decoder crash. With the
        // decoder first, every marker in that window belongs to decoder code.
        StartupStep{StartupStage::Decoder,
            [&]
            {
                decoder = lunanx::video::CreateVideoDecoder(effective.fps, effective.decoder);
                lunanx::LogRuntimeEvent("ps4", "decoder_ready",
                    std::string("backend=") + decoder->Backend() +
                    " mode=" + DecoderModeLabel(effective.decoder));
            },
            [&] { decoder.reset(); }},
        StartupStep{StartupStage::Audio,
            [&]
            {
                audio = std::make_unique<Audio>(effective);
                lunanx::LogRuntimeEvent("ps4", "audio_ready",
                    "enabled=" + std::to_string(effective.audio ? 1 : 0));
            },
            [&] { audio.reset(); }},
    }, observe);

    if (!boot.ok)
    {
        lunanx::LogRuntimeEvent("ps4", "playback_init_failed",
            "stage=" + std::string(lunanx::stream::StartupStageName(boot.failed)) +
            " reason=" + boot.error);
        throw std::runtime_error("Playback could not start (" +
            std::string(lunanx::stream::StartupStageName(boot.failed)) + "): " + boot.error);
    }

    std::uint64_t displayed = 0;
    bool user_exit = false;
    bool recovery_reset = false;
    for (int attempt = 1;; ++attempt)
    {
        try
        {
            const auto attempt_boot = lunanx::stream::RunPlaybackStartup({
                StartupStep{StartupStage::Session,
                    [&]
                    {
                        session = std::make_unique<lunanx::LunaStreamSession>(
                            client, game, lunanx::LunaStreamSession::Callbacks{
                                .video = [&](auto bytes, auto) { return decoder->Submit(bytes); },
                                .audio = [&](auto packet, auto sequence) { audio->Submit(packet, sequence); },
                                .status = status
                            }, settings);
                        lunanx::LogRuntimeEvent("ps4", "session_ready",
                            "attempt=" + std::to_string(attempt));
                    },
                    [&]
                    {
                        if (session)
                        {
                            session->Stop(true);
                            session.reset();
                        }
                    }},
                StartupStep{StartupStage::Start,
                    [&] { session->Start(); },
                    [&]
                    {
                        if (session)
                        {
                            session->Stop(true);
                            session.reset();
                        }
                    }},
            }, observe);

            if (!attempt_boot.ok)
                throw std::runtime_error(std::string(lunanx::stream::StartupStageName(attempt_boot.failed)) +
                                     ": " + attempt_boot.error);

            std::shared_ptr<lunanx::video::Frame> frame;
            std::optional<bool> was_connected;
            auto next_report = lunanx::PlatformClock::now() + 5s;
            while (!session->Finished() && !audio->Failed())
            {
                lunanx::input::GamepadState pad;
                const bool connected = controller.Read(pad);
                if (was_connected != connected)
                {
                    lunanx::LogRuntimeEvent("ps4", connected ? "controller_connected" : "controller_disconnected");
                    was_connected = connected;
                }
                if (lunanx::input::ExitStreamChord(pad))
                {
                    lunanx::LogRuntimeEvent("ps4", "stream_exit_requested");
                    user_exit = true;
                    break;
                }
                session->SetGamepad(pad);

                if (auto latest = decoder->TakeFrame()) frame = std::move(latest);
                if (frame)
                {
                    auto buffer = display.BackBuffer();
                    if (!buffer.empty())
                    {
                        DrawVideoFrame(buffer, *frame);
                        if (!display.Present())
                        {
                            session->Stop(true);
                            throw std::runtime_error("PS4 video output rejected the frame");
                        }
                        if (++displayed == 1)
                        {
                            // The risky initialization is behind us; the next
                            // crash starts a fresh recovery count.
                            if (!recovery_reset)
                            {
                                lunanx::ResetPlaybackRecovery();
                                recovery_reset = true;
                            }
                            lunanx::LogRuntimeEvent("ps4", "first_video_presented",
                                "width=" + std::to_string(frame->width) + " height=" + std::to_string(frame->height) +
                                " backend=" + decoder->Backend() +
                                " elapsed_ms=" + std::to_string(lunanx::ElapsedMilliseconds(started)));
                        }
                        frame.reset();
                    }
                }
                const auto now = lunanx::PlatformClock::now();
                if (now >= next_report)
                {
                    const auto stats = session->Stats();
                    // Dropped picture units and the backend are what separates a
                    // network stall from a decoder stall in a console log.
                    lunanx::LogRuntimeEvent("ps4", "playback_progress", "frames=" + std::to_string(displayed) +
                        " video_rtp=" + std::to_string(stats.video_rtp_packets) +
                        " video_dropped=" + std::to_string(stats.video_units_dropped) +
                        " audio_rtp=" + std::to_string(stats.audio_packets) +
                        " gamepad_changes=" + std::to_string(stats.gamepad_changes) +
                        " backend=" + decoder->Backend() +
                        " elapsed_ms=" + std::to_string(lunanx::ElapsedMilliseconds(started)));
                    next_report = now + 5s;
                }
                std::this_thread::sleep_for(2ms);
            }
            session->Stop(true);
            // Read before the session goes away: the error is what decides whether
            // this attempt is retried.
            const auto error = session->Error();
            session.reset();
            lunanx::LogRuntimeEvent("ps4", "playback_stop", "frames=" + std::to_string(displayed) +
                " audio_failed=" + std::to_string(audio->Failed()) +
                " elapsed_ms=" + std::to_string(lunanx::ElapsedMilliseconds(started)));
            if (audio->Failed())
                throw std::runtime_error("PS4 audio output stopped");
            if (!error.empty())
                throw std::runtime_error(error);
            break;
        }
        catch (const std::exception& failure)
        {
            // End the session that died before the next one starts, or Luna sees
            // two and refuses the retry with a concurrent-session error.
            if (session)
            {
                session->Stop(true);
                session.reset();
            }
            // A dropped cloud session is retried with an increasing delay, up to
            // kMaximumStreamReconnects: dying or hot-looping both strand the user.
            if (user_exit || audio->Failed() || attempt >= lunanx::stream::kMaximumStreamReconnects)
                throw;
            const auto delay = lunanx::stream::ReconnectDelay(attempt);
            lunanx::LogRuntimeEvent("ps4", "stream_reconnect", "attempt=" + std::to_string(attempt) +
                " delay_ms=" + std::to_string(delay.count()) + " reason=" + failure.what());
            std::this_thread::sleep_for(delay);
        }
    }

    lunanx::LogRuntimeEvent("ps4", "playback_end", "frames=" + std::to_string(displayed) +
        " elapsed_ms=" + std::to_string(lunanx::ElapsedMilliseconds(started)) +
        " backend=" + decoder->Backend());
}
}
