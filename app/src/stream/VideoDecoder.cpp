// SPDX-License-Identifier: GPL-3.0-only
#include "stream/VideoDecoder.hpp"

#include "core/runtime_journal.hpp"
#include "stream/AdaptiveVideoDecoder.hpp"
#include "stream/SoftwareDecoder.hpp"

#include <memory>
#include <string>

#if defined(__ORBIS__)
#include "stream/Ps4VideoDecoder.hpp"
#endif

namespace lunanx::video
{
std::unique_ptr<VideoDecoder> CreateVideoDecoder(int fps)
{
#if defined(__ORBIS__)
    // Hardware first; AdaptiveVideoDecoder moves the live stream to software if
    // sceVideodec2 stops producing pictures, and never moves back.
    auto decoder = std::make_unique<AdaptiveVideoDecoder>(
        CreatePs4VideoDecoder(fps), [fps] { return std::make_unique<SoftwareDecoder>(fps); });
    lunanx::LogRuntimeEvent("video", "decoder_selected", std::string("backend=") + decoder->Backend());
    return decoder;
#else
    auto decoder = std::make_unique<SoftwareDecoder>(fps);
    lunanx::LogRuntimeEvent("video", "decoder_selected", std::string("backend=") + decoder->Backend());
    return decoder;
#endif
}
} // namespace lunanx::video
