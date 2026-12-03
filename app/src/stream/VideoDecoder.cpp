// SPDX-License-Identifier: GPL-3.0-only
#include "stream/VideoDecoder.hpp"

#include "core/runtime_journal.hpp"
#include "stream/AdaptiveVideoDecoder.hpp"
#include "stream/SoftwareDecoder.hpp"

#include <memory>
#include <stdexcept>
#include <string>

#if defined(__ORBIS__)
#include "stream/Ps4VideoDecoder.hpp"
#endif

namespace lunanx::video
{
namespace
{
const char* PreferenceName(PlaybackDecoder preference)
{
    switch (preference)
    {
    case PlaybackDecoder::Hardware: return "hardware";
    case PlaybackDecoder::Software: return "software";
    default: return "automatic";
    }
}
} // namespace

std::unique_ptr<VideoDecoder> CreateVideoDecoder(int fps, PlaybackDecoder preference)
{
#if defined(__ORBIS__)
    if (preference == PlaybackDecoder::Software)
    {
        // Diagnostic mode: the hardware module is never loaded, so a console
        // whose libSceVideodec2 path kills the process can still play.
        LogRuntimeEvent("video", "decoder_selected", "backend=software reason=forced");
        return std::make_unique<SoftwareDecoder>(fps);
    }
    if (preference == PlaybackDecoder::Hardware)
    {
        auto hardware = CreatePs4VideoDecoder(fps);
        if (!hardware)
            throw std::runtime_error(
                "PS4 hardware decoding is unavailable on this console. "
                "Choose automatic or software decoding.");
        LogRuntimeEvent("video", "decoder_selected", "backend=sceVideodec2 reason=forced");
        return hardware;
    }
    // Hardware first; AdaptiveVideoDecoder moves the live stream to software if
    // sceVideodec2 stops producing pictures, and never moves back.
    auto decoder = std::make_unique<AdaptiveVideoDecoder>(
        CreatePs4VideoDecoder(fps), [fps] { return std::make_unique<SoftwareDecoder>(fps); });
    LogRuntimeEvent("video", "decoder_selected", std::string("backend=") + decoder->Backend() +
        " reason=mode_" + PreferenceName(preference));
    return decoder;
#else
    // The mode only names a console backend; every other platform decodes in
    // software, and the log says so when a hardware request reaches one.
    auto decoder = std::make_unique<SoftwareDecoder>(fps);
    LogRuntimeEvent("video", "decoder_selected", std::string("backend=software reason=") +
        (preference == PlaybackDecoder::Hardware ? "hardware_unsupported" : "platform"));
    return decoder;
#endif
}
} // namespace lunanx::video
