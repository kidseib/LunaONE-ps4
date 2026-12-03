// SPDX-License-Identifier: GPL-3.0-only
//
// The startup sequence the console uses, driven with failing factories. Alpha
// 11's console log ended after `audio_ready` and before `decoder_ready`, so the
// order of these steps and what happens when one throws are the behaviour that
// has to be pinned: no later stage may run, every completed stage is undone in
// reverse order, and the failure is a value the caller can report and recover
// from instead of a partially initialized stream.
#include "stream/PlaybackStartup.hpp"

#include <cassert>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

using lunanx::stream::RunPlaybackStartup;
using lunanx::stream::StartupOutcome;
using lunanx::stream::StartupStage;
using lunanx::stream::StartupStep;

namespace
{
struct Trace
{
    std::vector<std::string> events;
};

StartupStep Step(StartupStage stage, Trace& trace, bool fail = false)
{
    const std::string name = lunanx::stream::StartupStageName(stage);
    return StartupStep{stage,
        [&trace, name, fail]
        {
            trace.events.push_back("run:" + name);
            if (fail)
                throw std::runtime_error(name + " failed");
        },
        [&trace, name] { trace.events.push_back("undo:" + name); }};
}

std::string Join(const std::vector<std::string>& events)
{
    std::string joined;
    for (const auto& event : events)
        joined += (joined.empty() ? "" : ",") + event;
    return joined;
}
} // namespace

int main()
{
    // Every stage runs, in order, and nothing is undone on success.
    {
        Trace trace;
        const auto outcome = RunPlaybackStartup({
            Step(StartupStage::Renderer, trace),
            Step(StartupStage::Decoder, trace),
            Step(StartupStage::Audio, trace),
            Step(StartupStage::Session, trace),
            Step(StartupStage::Start, trace),
        });
        assert(outcome.ok);
        assert(outcome.completed == 5);
        // Decoder before audio: Alpha 11's log stopped between the audio device
        // and decoder creation, so the decoder must own that window alone.
        assert(Join(trace.events) ==
               "run:renderer,run:decoder,run:audio,run:session,run:start");
    }

    // A decoder that cannot start (what a failed std::thread construction looks
    // like) stops the sequence before the audio device exists, so nothing else
    // is opened and only the renderer is undone.
    {
        Trace trace;
        const auto outcome = RunPlaybackStartup({
            Step(StartupStage::Renderer, trace),
            Step(StartupStage::Decoder, trace, true),
            Step(StartupStage::Audio, trace),
            Step(StartupStage::Session, trace),
            Step(StartupStage::Start, trace),
        });
        assert(!outcome.ok);
        assert(outcome.failed == StartupStage::Decoder);
        assert(outcome.completed == 1);
        assert(outcome.error == "decoder failed");
        assert(Join(trace.events) == "run:renderer,run:decoder,undo:renderer");
    }

    // An audio device that cannot open is undone after the decoder, in reverse
    // order, and the session never starts.
    {
        Trace trace;
        const auto outcome = RunPlaybackStartup({
            Step(StartupStage::Renderer, trace),
            Step(StartupStage::Decoder, trace),
            Step(StartupStage::Audio, trace, true),
            Step(StartupStage::Session, trace),
            Step(StartupStage::Start, trace),
        });
        assert(!outcome.ok);
        assert(outcome.failed == StartupStage::Audio);
        assert(outcome.completed == 2);
        assert(Join(trace.events) ==
               "run:renderer,run:decoder,run:audio,undo:decoder,undo:renderer");
    }

    // The first stage failing undoes nothing and does not run any other stage.
    {
        Trace trace;
        const auto outcome = RunPlaybackStartup({
            Step(StartupStage::Audio, trace, true),
            Step(StartupStage::Decoder, trace),
        });
        assert(!outcome.ok);
        assert(outcome.failed == StartupStage::Audio);
        assert(outcome.completed == 0);
        assert(Join(trace.events) == "run:audio");
    }

    // std::thread's failure mode is std::system_error; the message must survive
    // so the screen can name the real resource problem.
    {
        Trace trace;
        const auto outcome = RunPlaybackStartup({
            StartupStep{StartupStage::Audio, [] {}, {}},
            StartupStep{StartupStage::Decoder,
                []
                {
                    throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again),
                                            "thread create");
                },
                {}},
        });
        assert(!outcome.ok);
        assert(outcome.failed == StartupStage::Decoder);
        assert(outcome.error.find("thread create") != std::string::npos);
    }

    // A throwing undo must not skip the remaining undos: cleanup of the audio
    // device may fail, and the decoder still has to be released.
    {
        std::vector<std::string> events;
        const auto outcome = RunPlaybackStartup({
            StartupStep{StartupStage::Renderer, [&] { events.push_back("run:renderer"); },
                        [&] { events.push_back("undo:renderer"); }},
            StartupStep{StartupStage::Audio, [&] { events.push_back("run:audio"); },
                        [&]
                        {
                            events.push_back("undo:audio");
                            throw std::runtime_error("device busy");
                        }},
            StartupStep{StartupStage::Decoder,
                        [&] { throw std::runtime_error("hardware decoder unavailable"); }, {}},
        });
        assert(!outcome.ok);
        assert(Join(events) == "run:renderer,run:audio,undo:audio,undo:renderer");
    }

    // The observer sees begin/end around each stage and the failing stage before
    // its cleanup, which is what writes the console's crash marker.
    {
        Trace trace;
        std::vector<std::string> observed;
        const auto observe = [&observed](StartupStage stage, const char* phase, const std::string&)
        {
            observed.push_back(std::string(lunanx::stream::StartupStageName(stage)) + ":" + phase);
        };
        const auto outcome = RunPlaybackStartup({
            Step(StartupStage::Renderer, trace),
            Step(StartupStage::Audio, trace, true),
        }, observe);
        assert(!outcome.ok);
        assert(Join(observed) == "renderer:begin,renderer:end,audio:begin,audio:failed,renderer:cleanup");
    }

    std::printf("playback_startup: order, failure isolation and reverse cleanup verified\n");
    return 0;
}
