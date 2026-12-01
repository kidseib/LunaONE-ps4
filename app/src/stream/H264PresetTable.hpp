// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstdint>

namespace lunanx::video
{
// One libSceVideodec2 decoder configuration: the AVC profile and level it must
// accept, and the coded height it reserves. Ps4VideoDecoder tries these in order
// and keeps the first one the firmware accepts.
struct H264Preset
{
    std::uint32_t profile_idc;
    std::uint32_t level_idc;
    std::int32_t max_height;
};

// The order matters: the first entry is what a 1080p answer normally gets. The
// table must back every profile the Luna offer can name (66 Constrained
// Baseline, 77 Main, 100 High); tests/h264_preset_coverage_test.cpp reads the
// offers out of BuildLunaOffer and fails when a profile or level has no preset,
// so a change to OfferedH264Profile() cannot silently degrade to software.
inline constexpr H264Preset kPs4H264Presets[] {
    {100, 42, 1088}, // High 4.2
    {100, 51, 1088}, // High 5.1
    {100, 42, 1080}, // firmware that rejects a 1088 coded height
    {77, 42, 1088},  // Main 4.2, the "4d002a" offer
    {66, 42, 1080},  // Constrained Baseline 4.2, the "42e02a" offer
};

constexpr bool HasH264Preset(std::uint32_t profile_idc) noexcept
{
    for (const auto& preset : kPs4H264Presets)
        if (preset.profile_idc == profile_idc) return true;
    return false;
}

// A preset only backs an offer when it accepts both the profile and the level
// the session advertises.
constexpr const H264Preset* FindH264PresetFor(std::uint32_t profile_idc, std::uint32_t level_idc) noexcept
{
    for (const auto& preset : kPs4H264Presets)
        if (preset.profile_idc == profile_idc && preset.level_idc >= level_idc) return &preset;
    return nullptr;
}

// The presets cap the coded height at 1088, so the PS4 driver never asks Luna for
// a taller stream. tests/h264_preset_coverage_test.cpp applies the same clamp to
// every height PlaybackHeights can select, so raising this without a preset
// (1440p asks for level 5.0, 2160p for 5.0-5.2) fails the suite.
inline constexpr int kPs4MaximumOfferedHeight = 1080;
constexpr int Ps4OfferedHeight(int requested) noexcept
{
    return requested > kPs4MaximumOfferedHeight ? kPs4MaximumOfferedHeight : requested;
}

// The three profiles a Luna offer can name, checked at compile time.
static_assert(HasH264Preset(66) && HasH264Preset(77) && HasH264Preset(100));
} // namespace lunanx::video
