// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstddef>
#include <exception>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace lunanx::stream
{

// The order in which playback becomes usable. It is a type, not a comment,
// because Alpha 11's console log proved the order matters: the run reached
// `audio_ready` and died before `decoder_ready`, and no later stage ran. The
// console startup is built from these steps, and the host test drives the same
// sequencer with failing factories.
enum class StartupStage
{
    Renderer,
    Audio,
    Decoder,
    Session,
    Start
};

inline const char* StartupStageName(StartupStage stage)
{
    switch (stage)
    {
    case StartupStage::Renderer: return "renderer";
    case StartupStage::Audio: return "audio";
    case StartupStage::Decoder: return "decoder";
    case StartupStage::Session: return "session";
    case StartupStage::Start: return "start";
    }
    return "unknown";
}

struct StartupStep
{
    StartupStage stage;
    // Creates the object or performs the operation. A throw means this stage
    // failed; the steps that already completed are undone.
    std::function<void()> run;
    // Releases what |run| created. Called in reverse order on failure, and on
    // every completed step if the caller unwinds. Must not throw; a throw here
    // is swallowed so one failing cleanup cannot skip the others.
    std::function<void()> undo;
    // Steps that only observe an already-created object (the renderer is opened
    // during boot) leave this empty.
};

struct StartupOutcome
{
    bool ok = false;
    StartupStage failed = StartupStage::Renderer;
    std::string error;
    std::size_t completed = 0;
};

// |observe| receives (stage, "begin"|"end"|"cleanup", detail) around every
// step. The console implementation writes the crash marker and the journal
// line there, so a native fault inside a step leaves its name on disk.
using StageObserver = std::function<void(StartupStage, const char*, const std::string&)>;

namespace detail
{
inline void UndoCompleted(const std::vector<StartupStep>& steps, std::size_t completed,
                          const StageObserver& observe)
{
    for (std::size_t index = completed; index > 0; --index)
    {
        const StartupStep& step = steps[index - 1];
        try
        {
            if (step.undo)
            {
                step.undo();
                if (observe)
                    observe(step.stage, "cleanup", {});
            }
        }
        catch (const std::exception& error)
        {
            if (observe)
                observe(step.stage, "cleanup", std::string("error=") + error.what());
        }
        catch (...)
        {
            if (observe)
                observe(step.stage, "cleanup", "error=unknown");
        }
    }
}
} // namespace detail

// Runs |steps| in order. On a failure: reports the failing stage and message,
// undoes every completed step in reverse order and returns with |ok| false.
// Nothing escapes; a session that cannot be created is a value, not a crash.
inline StartupOutcome RunPlaybackStartup(const std::vector<StartupStep>& steps,
                                         const StageObserver& observe = {})
{
    StartupOutcome outcome;
    for (const StartupStep& step : steps)
    {
        if (observe)
            observe(step.stage, "begin", {});
        try
        {
            if (step.run)
                step.run();
        }
        catch (const std::exception& error)
        {
            outcome.failed = step.stage;
            outcome.error = error.what() && *error.what() ? error.what() : "unknown error";
            if (observe)
                observe(step.stage, "failed", outcome.error);
            detail::UndoCompleted(steps, outcome.completed, observe);
            return outcome;
        }
        catch (...)
        {
            outcome.failed = step.stage;
            outcome.error = std::string(StartupStageName(step.stage)) + " initialization failed";
            if (observe)
                observe(step.stage, "failed", "unknown exception");
            detail::UndoCompleted(steps, outcome.completed, observe);
            return outcome;
        }
        ++outcome.completed;
        if (observe)
            observe(step.stage, "end", {});
    }
    outcome.ok = true;
    return outcome;
}

} // namespace lunanx::stream
