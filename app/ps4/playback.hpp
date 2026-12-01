// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "audio.hpp"
#include "controller.hpp"
#include "core/runtime_journal.hpp"
#include "stream/SoftwareDecoder.hpp"
#include "video_out.hpp"
#include "webrtc/luna_stream_session.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <thread>
#include <utility>

namespace lunaone::ps4
{
inline void DrawVideoFrame(std::span<std::uint32_t> output, const lunanx::video::Frame& frame)
{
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

// Owns a complete stream session on the app thread. The status callback is
// invoked from the network worker and must not draw directly to VideoOut.
inline void Play(const lunanx::luna::LunaClient& client, lunanx::luna::Game game, VideoOut& display,
                 Controller& controller, decltype(lunanx::LunaStreamSession::Callbacks::status) status)
{
    using namespace std::chrono_literals;
    auto settings = lunanx::LoadPlaybackPreferences();
    // The PS4 currently decodes in software. Start with the 720p30 profile
    // until measured playback on hardware supports a higher default.
    settings.profile = lunanx::QualityProfile::Low;
    const auto effective = lunanx::ResolvedPlaybackPreferences(settings);
    lunanx::LogRuntimeEvent("ps4", "playback_start", "height=" + std::to_string(effective.height) +
        " fps=" + std::to_string(effective.fps) + " mbps=" + std::to_string(effective.mbps));
    Audio audio(effective);
    lunanx::LogRuntimeEvent("ps4", "audio_ready", "enabled=" + std::to_string(effective.audio));
    lunanx::video::SoftwareDecoder decoder(effective.fps);
    lunanx::LogRuntimeEvent("ps4", "decoder_ready");
    lunanx::LunaStreamSession session(client, std::move(game), {
        .video = [&](auto bytes, auto) { return decoder.Submit(bytes); },
        .audio = [&](auto packet, auto sequence) { audio.Submit(packet, sequence); },
        .status = std::move(status)
    }, settings);

    session.Start();
    std::shared_ptr<lunanx::video::Frame> frame;
    std::uint64_t displayed = 0;
    std::optional<bool> was_connected;
    auto next_report = std::chrono::steady_clock::now() + 5s;
    while (!session.Finished() && !audio.Failed())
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
            break;
        }
        session.SetGamepad(pad);

        if (auto latest = decoder.TakeFrame()) frame = std::move(latest);
        if (frame)
        {
            auto buffer = display.BackBuffer();
            if (!buffer.empty())
            {
                DrawVideoFrame(buffer, *frame);
                if (!display.Present())
                {
                    session.Stop(true);
                    throw std::runtime_error("PS4 video output rejected the frame");
                }
                if (++displayed == 1)
                    lunanx::LogRuntimeEvent("ps4", "first_video_presented",
                        "width=" + std::to_string(frame->width) + " height=" + std::to_string(frame->height));
                frame.reset();
            }
        }
        const auto now = std::chrono::steady_clock::now();
        if (now >= next_report)
        {
            const auto stats = session.Stats();
            lunanx::LogRuntimeEvent("ps4", "playback_progress", "frames=" + std::to_string(displayed) +
                " video_rtp=" + std::to_string(stats.video_rtp_packets) +
                " audio_rtp=" + std::to_string(stats.audio_packets) +
                " gamepad_changes=" + std::to_string(stats.gamepad_changes));
            next_report = now + 5s;
        }
        std::this_thread::sleep_for(2ms);
    }
    session.Stop(true);
    lunanx::LogRuntimeEvent("ps4", "playback_stop", "frames=" + std::to_string(displayed) +
        " audio_failed=" + std::to_string(audio.Failed()));
    if (audio.Failed())
        throw std::runtime_error("PS4 audio output stopped");
    if (const auto error = session.Error(); !error.empty())
        throw std::runtime_error(error);
}
}
