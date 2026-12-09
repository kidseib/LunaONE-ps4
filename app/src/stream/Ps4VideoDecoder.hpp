// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <memory>

namespace lunanx::video
{
class VideoDecoder;

// Null when the hardware decoder cannot be set up (no compute queue, no decoder
// memory, a decode error during priming); the caller then keeps the software
// decoder. Never throws.
std::unique_ptr<VideoDecoder> CreatePs4VideoDecoder(int fps);
} // namespace lunanx::video
