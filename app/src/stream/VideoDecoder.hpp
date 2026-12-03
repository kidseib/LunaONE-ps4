// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "core/playback_preferences.hpp"
#include "stream/VideoFrame.hpp"

#include <memory>
#include <span>

namespace lunanx::video
{
// What playback needs from a decoder. SoftwareDecoder and the PS4
// libSceVideodec2 decoder both implement it, so the app can choose a backend at
// run time, report the one actually decoding, and move a live stream off a
// backend that has stopped producing pictures.
class VideoDecoder
{
  public:
    virtual ~VideoDecoder() = default;

    // False when the unit cannot be decoded yet (a keyframe is required, or the
    // hardware rejected it); the stream uses that to ask for a fresh IDR.
    virtual bool Submit(std::span<const std::uint8_t> bytes) = 0;

    // The newest decoded picture, or null when nothing new arrived.
    virtual std::shared_ptr<Frame> TakeFrame() = 0;

    // The backend currently decoding: "software" or "sceVideodec2".
    virtual const char* Backend() const = 0;

    // Non-null when this backend can no longer be trusted to produce pictures
    // (repeated decode errors, no output at all, a reset loop, a frame format
    // the converter does not support). The caller must then finish the stream on
    // another decoder. Software returns null: it either decodes or throws.
    virtual const char* FailureReason() const { return nullptr; }
};

// PS4: the hardware decoder while it is healthy, the FFmpeg decoder otherwise.
// Every other platform: the software decoder.
//
// |preference| is the player's diagnostic mode. Software never touches the
// libSceVideodec2 path at all, which is what makes it usable on a console where
// that path crashes the process. Hardware starts on sceVideodec2 only and throws
// when it cannot open, instead of hiding the failure behind a silent fallback.
// Automatic is the normal mode: hardware first, software at runtime if needed.
std::unique_ptr<VideoDecoder> CreateVideoDecoder(int fps,
                                                 PlaybackDecoder preference = PlaybackDecoder::Automatic);

} // namespace lunanx::video
