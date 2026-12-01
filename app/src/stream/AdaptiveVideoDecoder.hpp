// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "core/runtime_journal.hpp"
#include "stream/VideoDecoder.hpp"

#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <utility>

namespace lunanx::video
{
// Runs a stream on |hardware| until it reports a failure, then finishes it on a
// decoder built by |make_software| - once, never back. The swap happens inside
// Submit/TakeFrame, so playback keeps one object and Backend() always names what
// is decoding now.
//
// Submit is called from the session's network thread and TakeFrame from the
// playback thread, so every access to the backend pointers and to the failure
// state is serialised by one mutex; the swap can otherwise race a frame read.
//
// The switch cannot fail the stream: the software decoder is constructed before
// the hardware one is released, and if its construction throws the object stays
// in a defined "nothing can decode" state (Submit false, TakeFrame null,
// Backend "none") instead of dereferencing a null backend. Submit returning
// false makes the session ask Luna for a keyframe.
class AdaptiveVideoDecoder final : public VideoDecoder
{
  public:
    AdaptiveVideoDecoder(std::unique_ptr<VideoDecoder> hardware,
                         std::function<std::unique_ptr<VideoDecoder>()> make_software)
        : hardware_(std::move(hardware)), make_software_(std::move(make_software))
    {
        std::lock_guard lock(mutex_);
        if (!hardware_) StartSoftwareLocked();
    }

    bool Submit(std::span<const std::uint8_t> bytes) override
    {
        std::lock_guard lock(mutex_);
        if (unavailable_) return false;
        if (hardware_ && hardware_->FailureReason()) SwitchLocked();
        VideoDecoder* active = hardware_ ? hardware_.get() : software_.get();
        if (!active) return false;
        return active->Submit(bytes);
    }

    std::shared_ptr<Frame> TakeFrame() override
    {
        std::lock_guard lock(mutex_);
        // The last picture the hardware produced is delivered before the switch
        // releases it: the stream is already fragile at this moment, and dropping
        // a finished frame would stutter for no reason.
        std::shared_ptr<Frame> pending;
        if (hardware_) pending = hardware_->TakeFrame();
        if (hardware_ && hardware_->FailureReason()) SwitchLocked();
        if (pending) return pending;
        return software_ ? software_->TakeFrame() : nullptr;
    }

    const char* Backend() const override
    {
        std::lock_guard lock(mutex_);
        return BackendLocked();
    }

    // Exposed for tests: true once the stream has moved to the software decoder.
    bool FellBack() const
    {
        std::lock_guard lock(mutex_);
        return !hardware_ && software_ != nullptr;
    }
    // True when no backend is available (software construction failed).
    bool Unavailable() const
    {
        std::lock_guard lock(mutex_);
        return unavailable_;
    }

  private:
    const char* BackendLocked() const
    {
        if (hardware_) return "sceVideodec2";
        return software_ ? "software" : "none";
    }

    void StartSoftwareLocked()
    {
        try
        {
            software_ = make_software_();
        }
        catch (const std::exception& failure)
        {
            unavailable_ = true;
            LogRuntimeEvent("video", "decoder_unavailable", std::string("backend=none reason=") + failure.what());
            return;
        }
        LogRuntimeEvent("video", "decoder_selected", std::string("backend=") + BackendLocked());
    }

    void SwitchLocked()
    {
        if (!hardware_) return;
        const char* reason = hardware_->FailureReason();
        if (!reason) return;

        LogRuntimeEvent("video", "decoder_switch", std::string("from=sceVideodec2 to=software reason=") + reason);
        // Build first, release second: a throw here must not leave the object with
        // no decoder at all while the hardware buffers are already gone.
        std::unique_ptr<VideoDecoder> software;
        std::string failure;
        try
        {
            software = make_software_();
        }
        catch (const std::exception& error)
        {
            failure = error.what();
        }
        hardware_.reset();
        if (!software)
        {
            unavailable_ = true;
            LogRuntimeEvent("video", "decoder_switch_failed",
                            "backend=none after=sceVideodec2 reason=" + failure);
            return;
        }
        software_ = std::move(software);
        LogRuntimeEvent("video", "decoder_selected", "backend=software");
    }

    mutable std::mutex mutex_;
    std::unique_ptr<VideoDecoder> hardware_;
    std::function<std::unique_ptr<VideoDecoder>()> make_software_;
    std::unique_ptr<VideoDecoder> software_;
    bool unavailable_{};
};
} // namespace lunanx::video
