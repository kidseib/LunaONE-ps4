// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "audio.hpp"
#include "controller.hpp"
#include "stream/SoftwareDecoder.hpp"
#include "video_out.hpp"
#include "webrtc/luna_stream_session.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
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
    const auto settings = lunanx::ResolvedPlaybackPreferences(lunanx::LoadPlaybackPreferences());
    Audio audio(settings);
    lunanx::video::SoftwareDecoder decoder(settings.fps);
    lunanx::LunaStreamSession session(client, std::move(game), {
        .video = [&](auto bytes, auto) { return decoder.Submit(bytes); },
        .audio = [&](auto packet, auto sequence) { audio.Submit(packet, sequence); },
        .status = std::move(status)
    });

    session.Start();
    std::shared_ptr<lunanx::video::Frame> frame;
    while (!session.Finished() && !audio.Failed())
    {
        lunanx::input::GamepadState pad;
        controller.Read(pad);
        if (lunanx::input::ExitStreamChord(pad)) break;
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
                frame.reset();
            }
        }
        std::this_thread::sleep_for(2ms);
    }
    session.Stop(true);
    if (audio.Failed())
        throw std::runtime_error("PS4 audio output stopped");
    if (const auto error = session.Error(); !error.empty())
        throw std::runtime_error(error);
}
}
