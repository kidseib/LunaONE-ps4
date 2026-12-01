// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstdint>
#include <vector>

namespace lunanx::video
{
// One decoded picture, packed BGRA - the layout the PS4 renderer copies straight
// into its scanout buffer, and what both decoder backends emit. Keeping it in
// its own header means the decoder interface does not pull in libavcodec.
struct Frame
{
    int width{}, height{};
    std::vector<std::uint8_t> pixels;
};
} // namespace lunanx::video
