// SPDX-License-Identifier: GPL-3.0-only
#include "stream/VideoDecoder.hpp"

#include "core/runtime_journal.hpp"

#include <string>
#include <utility>

#if defined(__ORBIS__)
#include "stream/Ps4VideoDecoder.hpp"
#endif

namespace lunanx::video
{
namespace
{
// The software decoder predates the interface; this adapter keeps its code
// untouched and still lets playback hold either backend.
class SoftwareVideoDecoder final : public VideoDecoder
{
  public:
    explicit SoftwareVideoDecoder(int fps) : decoder_(fps) {}
    bool Submit(std::span<const std::uint8_t> bytes) override { return decoder_.Submit(bytes); }
    std::shared_ptr<Frame> TakeFrame() override { return decoder_.TakeFrame(); }
    const char* Backend() const override { return "software"; }

  private:
    SoftwareDecoder decoder_;
};
} // namespace

std::unique_ptr<VideoDecoder> CreateVideoDecoder(int fps)
{
#if defined(__ORBIS__)
    if (auto hardware = CreatePs4VideoDecoder(fps))
    {
        lunanx::LogRuntimeEvent("video", "decoder_selected", std::string("backend=") + hardware->Backend());
        return hardware;
    }
#endif
    // Desktop default, and the PS4 fallback when sceVideodec2 cannot open the
    // stream: a hardware failure must never leave the console with no picture.
    auto software = std::make_unique<SoftwareVideoDecoder>(fps);
    lunanx::LogRuntimeEvent("video", "decoder_selected", std::string("backend=") + software->Backend());
    return software;
}
} // namespace lunanx::video
