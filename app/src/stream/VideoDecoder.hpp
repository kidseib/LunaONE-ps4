// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "stream/SoftwareDecoder.hpp"

#include <memory>
#include <span>

namespace lunanx::video
{
// What playback needs from a decoder. SoftwareDecoder and the PS4
// libSceVideodec2 decoder both implement it, so the app can choose a backend at
// run time and fall back without changing the playback code. Frame comes from
// SoftwareDecoder.hpp: both paths hand back the same packed-RGBA picture.
class VideoDecoder
{
  public:
    virtual ~VideoDecoder() = default;

    // False when the unit cannot be decoded yet (a keyframe is required, or the
    // hardware rejected it); the stream uses that to ask for a fresh IDR.
    virtual bool Submit(std::span<const std::uint8_t> bytes) = 0;

    // The newest decoded picture, or null when nothing new arrived.
    virtual std::shared_ptr<Frame> TakeFrame() = 0;

    // "software" or "sceVideodec2": the backend actually in use, for the log.
    virtual const char* Backend() const = 0;
};

// PS4: the hardware decoder when sceVideodec2 opens, otherwise the FFmpeg
// software decoder. Every other platform: the software decoder.
std::unique_ptr<VideoDecoder> CreateVideoDecoder(int fps);

} // namespace lunanx::video
