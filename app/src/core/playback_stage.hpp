// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <string>

namespace lunanx
{

// Crash-stage recovery for the console playback path.
//
// A native fault in a firmware call (or in a worker thread it started) cannot
// be caught: the process dies without unwinding and without a C++ exception.
// The Alpha 11 console died between `audio_ready` and `decoder_ready` with no
// further line, which is exactly that shape. Writing the name of the step
// before it starts and clearing it after it returns leaves the stage on disk
// when the process never reaches the clear, so the next start can say where it
// died and select a mode that avoids the same step.
//
// The marker is written with its own file, not through the runtime journal, so
// it does not depend on the journal's buffering, rotation or category policy.
void SetPlaybackBuildIdentity(const std::string& build);

// Writes "stage=<name>" to the marker file and closes it before returning.
// Never throws: a marker that cannot be written must not stop playback.
void MarkPlaybackStage(const std::string& stage);

// Removes the marker. Called when the guarded step returned, so a clean exit
// never looks like a crash.
void ClearPlaybackStage();

// Writes the marker only when no other step owns it, and reports whether it
// did. A long step (session start) can still be in flight when the first video
// decode happens; overwriting its marker would blame the decoder for a fault in
// that step, which is the mistake this whole mechanism exists to avoid.
bool MarkPlaybackStageIfIdle(const std::string& stage);

// Removes the marker only when it still names this stage. A step that does not
// own the whole playback lifetime must not delete a marker written after its
// own.
void ClearPlaybackStageIf(const std::string& stage);

// Writes the marker unless a decoder stage owns it, and reports whether it did.
// Decoder initialization is the one step whose crash selects software decoding;
// a session retry that began while the first decode was still pending must not
// take its marker away, or that crash would be blamed on the retry and the
// fallback would never be selected.
bool MarkPlaybackStageUnlessDecoder(const std::string& stage);

// The stage the marker currently names, or empty when nothing is marked. For
// the journal, which names the owner when a step could not take the marker.
std::string PlaybackStageOwner();

struct PlaybackRecovery
{
    // Empty when the previous run cleared its marker (or never wrote one).
    std::string stage;
    // How many consecutive runs died at this stage, including this one.
    int consecutive = 0;
};

// Reads and clears the marker, updates the consecutive-crash record and logs
// nothing itself: the caller owns the journal line and the mode change.
PlaybackRecovery ConsumePlaybackCrash();

// The recorded crash state without consuming anything (for the self-check and
// for tests).
int PlaybackCrashCount();
std::string PlaybackCrashStage();

// Called once a session has actually started: the risky initialization is
// behind us, so the next crash starts a fresh count instead of escalating.
void ResetPlaybackRecovery();

// True for every stage name written by the decoder initialization path, which
// is the part that must fall back to software decoding after a crash.
bool IsDecoderInitStage(const std::string& stage);

} // namespace lunanx
