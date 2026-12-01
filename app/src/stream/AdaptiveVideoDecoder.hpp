// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "core/runtime_journal.hpp"
#include "stream/VideoDecoder.hpp"

#include <functional>
#include <memory>
#include <span>
#include <string>
#include <utility>

namespace lunanx::video
{
// Runs a stream on |hardware| until it reports a failure, then finishes it on a
// decoder built by |make_software| - once, never back. The swap happens inside
// Submit/TakeFrame, so playback keeps one object and Backend() always names what
// is decoding now. Frames already handed out own their pixels, so releasing the
// hardware decoder cannot leave a dangling buffer; the software decoder starts
// with needs_idr set, so Submit() reports false until a keyframe arrives and the
// session asks Luna for one.
class AdaptiveVideoDecoder final : public VideoDecoder
{
  public:
    AdaptiveVideoDecoder(std::unique_ptr<VideoDecoder> hardware,
                         std::function<std::unique_ptr<VideoDecoder>()> make_software)
        : hardware_(std::move(hardware)), make_software_(std::move(make_software))
    {
        if (!hardware_) software_ = make_software_();
    }

    bool Submit(std::span<const std::uint8_t> bytes) override
    {
        SwitchIfNeeded();
        return Active().Submit(bytes);
    }

    std::shared_ptr<Frame> TakeFrame() override
    {
        SwitchIfNeeded();
        return Active().TakeFrame();
    }

    const char* Backend() const override { return hardware_ ? "sceVideodec2" : "software"; }

    // Exposed for tests: true once the stream has moved to the software decoder.
    bool FellBack() const { return !hardware_ && software_ != nullptr; }

  private:
    VideoDecoder& Active() { return hardware_ ? static_cast<VideoDecoder&>(*hardware_) : *software_; }

    void SwitchIfNeeded()
    {
        if (!hardware_) return;
        const char* reason = hardware_->FailureReason();
        if (!reason) return;
        LogRuntimeEvent("video", "decoder_switch", std::string("from=sceVideodec2 to=software reason=") + reason);
        hardware_.reset();
        software_ = make_software_();
    }

    std::unique_ptr<VideoDecoder> hardware_;
    std::function<std::unique_ptr<VideoDecoder>()> make_software_;
    std::unique_ptr<VideoDecoder> software_;
};
} // namespace lunanx::video
