// SPDX-License-Identifier: GPL-3.0-only
//
// Every AVC profile/level the PS4 session can actually offer must be decodable
// by a preset in Ps4VideoDecoder's table. The offers are read out of
// BuildLunaOffer itself rather than a copied list, so changing
// OfferedH264Profile(), the SDP builder or the height clamp without adding a
// preset fails here instead of degrading to software on a console.
#include "core/playback_preferences.hpp"
#include "luna/luna_sdp.hpp"
#include "stream/H264PresetTable.hpp"

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace
{
lunanx::luna::OfferedProfile profile_for(const char* text)
{
    const std::string value(text);
    if (value == "main") return lunanx::luna::OfferedProfile::Main;
    if (value == "high") return lunanx::luna::OfferedProfile::High;
    return lunanx::luna::OfferedProfile::ConstrainedBaseline;
}
} // namespace

int main()
{
    lunanx::luna::LocalTransport transport;
    transport.ice_ufrag = "ufrag";
    transport.ice_pwd = "pwd";
    transport.fingerprint = "AA:BB:CC:DD:EE:FF:00:11:22:33:44:55:66:77:88:99:"
                            "AA:BB:CC:DD:EE:FF:00:11:22:33:44:55:66:77:88:99";
    transport.candidates.push_back("candidate:1 1 UDP 2130706431 192.0.2.1 50000 typ host");

    int checked = 0;
    // Every height and frame rate the settings UI can select, after the clamp
    // the PS4 driver applies: the decoder presets cap the coded height at 1088,
    // so 1440p and 2160p (levels 5.0-5.2) are never offered by this app. If the
    // clamp is raised without a matching preset, this loop fails.
    for (const int height : lunanx::PlaybackHeights)
    for (const int fps : lunanx::PlaybackFrameRates)
    for (const char* name : {"baseline", "main", "high"})
    {
        const int offered_height = lunanx::video::Ps4OfferedHeight(height);
        assert(offered_height <= lunanx::video::kPs4MaximumOfferedHeight);
        const auto sdp = lunanx::luna::BuildLunaOffer(transport, offered_height, fps, profile_for(name), false, false);
        const std::string marker = "profile-level-id=";
        for (std::size_t at = sdp.find(marker); at != std::string::npos; at = sdp.find(marker, at + 1))
        {
            const auto start = at + marker.size();
            const auto end = sdp.find_first_of(";\r\n\"", start);
            const auto hex = sdp.substr(start, end == std::string::npos ? std::string::npos : end - start);
            assert(hex.size() == 6);
            const auto profile_idc = static_cast<std::uint32_t>(std::stoul(hex.substr(0, 2), nullptr, 16));
            const auto level_idc = static_cast<std::uint32_t>(std::stoul(hex.substr(4, 2), nullptr, 16));
            const auto* preset = lunanx::video::FindH264PresetFor(profile_idc, level_idc);
            assert(preset != nullptr);
            std::printf("h264_preset_coverage: offer=%s %dp%d profile_idc=%u level_idc=%u preset_level=%u\n",
                        name, offered_height, fps, profile_idc, level_idc, preset->level_idc);
            ++checked;
        }
    }
    assert(checked >= 3);
    std::printf("h264_preset_coverage: %d offered profile adverts backed by presets\n", checked);
    return 0;
}
