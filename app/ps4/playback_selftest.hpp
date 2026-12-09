// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Staged local playback self-tests, with no Amazon account, no network and no
// Luna session. Alpha 11 reached `audio_ready` and died before `decoder_ready`,
// and the self-check of that build measured neither the decoder, the renderer
// nor the audio device. These stages do, in the order playback uses them:
//
//   clock platform            a 250 ms sleep measured by both clocks
//   playback render           one colour-bar frame through VideoOut
//   playback decoder software a bundled 128x72 IDR decoded by FFmpeg
//   playback decoder hardware the same IDR decoded by libSceVideodec2
//   playback audio            200 ms tone on the stream's own device settings
//
// Each stage writes its crash marker before the risky call, so a native fault
// inside it names the stage on the next boot instead of ending the log.

#include "audio.hpp"
#include "core/platform_clock.hpp"
#include "core/playback_stage.hpp"
#include "core/runtime_journal.hpp"
#include "stream/SelfTestStream.hpp"
#include "stream/VideoDecoder.hpp"
#include "video_out.hpp"

#include <chrono>
#include <cstdint>
#include <ctime>
#include <exception>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace lunaone::ps4
{

struct PlaybackSelfTestResult
{
    std::vector<std::string> lines;
    int passed = 0;
    int failed = 0;
    int notes = 0;
};

inline PlaybackSelfTestResult RunPlaybackSelfTest(
    VideoOut& display, const std::function<void(const std::string&)>& on_line = {})
{
    using namespace lunanx::video;
    PlaybackSelfTestResult result;

    const auto emit = [&](const std::string& line)
    {
        if (on_line && on_line)
            on_line(line);
        result.lines.push_back(line);
    };
    const auto add = [&](bool ok, const std::string& label, const std::string& detail)
    {
        if (ok) ++result.passed;
        else ++result.failed;
        emit(std::string(ok ? "ok   " : "FAIL ") + label + (detail.empty() ? "" : ": " + detail));
        lunanx::LogRuntimeEvent("ps4", std::string("playback_selftest_") +
            (ok ? "ok" : "fail"), label + (detail.empty() ? "" : " " + detail));
    };
    const auto info = [&](const std::string& label, const std::string& detail)
    {
        ++result.notes;
        emit("info " + label + (detail.empty() ? "" : ": " + detail));
    };

    // 1. Two clocks, one line. PlatformClock is what playback uses, and
    // steady_clock is what the rest of the tree used before alpha 12; the
    // console measured a 75 s request as 11 ms with the latter. Both are
    // compared against a real sleep so the log says which one moves.
    {
        const auto platform_started = lunanx::PlatformClock::now();
        const auto steady_started = std::chrono::steady_clock::now();
        const auto wall_started = std::time(nullptr);
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        const auto platform_ms = lunanx::ElapsedMilliseconds(platform_started);
        const auto steady_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - steady_started).count();
        const auto wall_s = static_cast<long long>(std::time(nullptr)) - static_cast<long long>(wall_started);
        add(platform_ms >= 200 && platform_ms <= 5000, "clock platform",
            "platform_ms=" + std::to_string(platform_ms) + " wall_s=" + std::to_string(wall_s) +
                " expected_ms=250");
        info("clock monotonic", "steady_ms=" + std::to_string(steady_ms) +
                                    " (std::chrono::steady_clock, 250 ms sleep)");
    }

    // 2. Renderer. The app's own output, so the check uses the handle the stream
    // will draw to. A flip can still be pending after a menu, so the back buffer
    // is retried briefly instead of reported as broken.
    {
        lunanx::MarkPlaybackStage("selftest_render");
        std::span<std::uint32_t> buffer;
        const auto deadline = lunanx::PlatformClock::now() + std::chrono::milliseconds(500);
        while (buffer.empty() && lunanx::PlatformClock::now() < deadline)
        {
            buffer = display.BackBuffer();
            if (buffer.empty())
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        bool presented = false;
        if (!buffer.empty())
        {
            static constexpr std::uint32_t kBars[] {
                0xff0000ff, 0xff00ffff, 0xffff00ff, 0xff00ff00,
                0xffff00ff, 0xff0000ff, 0xff00ffff, 0xffffffff};
            for (int y = 0; y < VideoOut::Height; ++y)
                for (int x = 0; x < VideoOut::Width; ++x)
                    buffer[static_cast<std::size_t>(y) * VideoOut::Width + x] =
                        kBars[static_cast<std::size_t>(x) * 8 / VideoOut::Width];
            presented = display.Present();
        }
        lunanx::ClearPlaybackStage();
        add(presented, "playback render",
            presented ? "1280x720 colour bars presented" : "no back buffer or the flip was refused");
    }

    // 3. Decoder: create, feed five IDR access units, wait for one picture and
    // check its size and a pixel. A decoder that opens but produces nothing is
    // the failure mode a backend name alone cannot show.
    const auto decode = [&](lunanx::PlaybackDecoder mode, const std::string& label, const char* stage)
    {
        lunanx::MarkPlaybackStage(stage);
        const auto started = lunanx::PlatformClock::now();
        std::string detail;
        bool ok = false;
        try
        {
            auto decoder = CreateVideoDecoder(30, mode);
            for (const auto& unit : kSelfTestAccessUnits)
                decoder->Submit({kSelfTestH264 + unit.offset, unit.size});
            std::shared_ptr<Frame> frame;
            const auto deadline = started + std::chrono::seconds(4);
            while (!frame && lunanx::PlatformClock::now() < deadline)
            {
                frame = decoder->TakeFrame();
                if (!frame)
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            if (!frame)
            {
                detail = std::string("no picture backend=") + decoder->Backend() +
                         " within_ms=" + std::to_string(lunanx::ElapsedMilliseconds(started));
            }
            else
            {
                const auto* pixel = frame->pixels.data() +
                    (static_cast<std::size_t>(frame->height / 2) * frame->width + frame->width / 2) * 4;
                const bool size_ok = frame->width == kSelfTestWidth && frame->height == kSelfTestHeight;
                // The source frame is red, so BGRA carries a strong blue and a
                // weak green: a picture that decodes to something else fails.
                const bool colour_ok = pixel[2] > 120 && pixel[1] < 90;
                ok = size_ok && colour_ok;
                detail = std::string("backend=") + decoder->Backend() +
                         " size=" + std::to_string(frame->width) + "x" + std::to_string(frame->height) +
                         " bgra=" + std::to_string(pixel[0]) + "," + std::to_string(pixel[1]) + "," +
                         std::to_string(pixel[2]) + "," + std::to_string(pixel[3]) +
                         " ms=" + std::to_string(lunanx::ElapsedMilliseconds(started));
            }
        }
        catch (const std::exception& error)
        {
            detail = error.what();
        }
        lunanx::ClearPlaybackStage();
        add(ok, label, detail);
    };

    decode(lunanx::PlaybackDecoder::Software, "playback decoder software", "decoder_selftest_sw");

    // The hardware stage is skipped in software-only mode: that mode exists
    // because the hardware path killed a previous run, and a diagnostic must not
    // re-enter it behind the user's back.
    const auto preferences = lunanx::LoadPlaybackPreferences();
    if (preferences.decoder == lunanx::PlaybackDecoder::Software)
        info("playback decoder hardware", "skipped: decoder=software (safe mode)");
    else
        decode(lunanx::PlaybackDecoder::Hardware, "playback decoder hardware", "decoder_selftest_hw");

    // 4. Audio: the same device, port type and grain size the stream uses.
    {
        lunanx::MarkPlaybackStage("selftest_audio");
        std::string detail;
        const bool audio = Audio::DeviceSelfTest(200, &detail);
        lunanx::ClearPlaybackStage();
        add(audio, "playback audio", detail);
    }

    return result;
}

} // namespace lunaone::ps4
