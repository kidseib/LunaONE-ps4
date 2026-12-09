// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "core/playback_preferences.hpp"
#include "core/runtime_journal.hpp"
#include "stream/audio/OpusRecovery.hpp"
#include "stream/audio/PcmBuffer.hpp"

#include <orbis/AudioOut.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <thread>

namespace lunaone::ps4
{
// Own this on the playback thread. Stop and join the session before destruction
// so its packet callback cannot outlive this output.
class Audio
{
  public:
    explicit Audio(const lunanx::PlaybackPreferences& settings)
        : volume_(settings.volume), buffer_(settings.buffer_ms)
    {
        if (!settings.audio) return;

        const int result = sceAudioOutInit();
        if (result < 0 && result != static_cast<int>(ORBIS_AUDIO_OUT_ERROR_ALREADY_INIT))
            throw std::runtime_error("PS4 audio initialization failed");

        decoder_ = opus_decoder_create(kRate, kChannels, nullptr);
        if (!decoder_) throw std::runtime_error("Opus decoder initialization failed");

        port_ = sceAudioOutOpen(ORBIS_USER_SERVICE_USER_ID_SYSTEM, ORBIS_AUDIO_OUT_PORT_TYPE_MAIN,
                                0, kGrain, kRate, ORBIS_AUDIO_OUT_PARAM_FORMAT_S16_STEREO);
        if (port_ < 0)
        {
            opus_decoder_destroy(decoder_);
            throw std::runtime_error("PS4 audio output could not be opened");
        }

        try
        {
            worker_ = std::thread(&Audio::Output, this);
            lunanx::LogRuntimeEvent("ps4", "audio_worker", "phase=started port=" + std::to_string(port_));
        }
        catch (...)
        {
            sceAudioOutClose(port_);
            opus_decoder_destroy(decoder_);
            throw;
        }
    }

    Audio(const Audio&) = delete;
    Audio& operator=(const Audio&) = delete;

    ~Audio()
    {
        stop_.store(true);
        if (worker_.joinable()) worker_.join();
        if (port_ >= 0) sceAudioOutClose(port_);
        if (decoder_) opus_decoder_destroy(decoder_);
    }

    // Called by LunaStreamSession's packet callback, which must stay nonblocking
    // with respect to the console audio device.
    void Submit(std::span<const std::uint8_t> packet, std::uint16_t sequence)
    {
        if (!decoder_ || Failed()) return;
        const int frames = recovery_.Decode(decoder_, packet, sequence, pcm_);
        if (frames <= 0) return;
        std::span samples(pcm_.data(), static_cast<std::size_t>(frames) * kChannels);
        lunanx::audio::ApplyVolume(samples, volume_);
        buffer_.Submit(samples);
    }

    bool Failed() const { return failed_.load(); }

    // Local audio-path test for the staged self-check: opens the same device,
    // port type and grain size the stream uses, plays a quiet 440 Hz tone and
    // closes it. No Opus and no Amazon, so a console with a working audio device
    // and a broken stream can be told apart on the spot.
    static bool DeviceSelfTest(int milliseconds, std::string* detail)
    {
        const int init = sceAudioOutInit();
        constexpr int already_initialized = static_cast<int>(ORBIS_AUDIO_OUT_ERROR_ALREADY_INIT);
        if (init < 0 && init != already_initialized)
        {
            *detail = "init=" + std::to_string(init);
            return false;
        }
        const int port = sceAudioOutOpen(ORBIS_USER_SERVICE_USER_ID_SYSTEM, ORBIS_AUDIO_OUT_PORT_TYPE_MAIN,
                                         0, kGrain, kRate, ORBIS_AUDIO_OUT_PARAM_FORMAT_S16_STEREO);
        if (port < 0)
        {
            *detail = "open=" + std::to_string(port);
            return false;
        }
        std::array<std::int16_t, kGrain * kChannels> samples{};
        const int grains = std::max(1, milliseconds * kRate / 1000 / kGrain);
        constexpr double amplitude = 2400.0; // about -22 dBFS: audible, not alarming
        double phase = 0.0;
        const double step = 2.0 * 3.14159265358979323846 * 440.0 / kRate;
        int played = 0;
        for (int grain = 0; grain < grains; ++grain)
        {
            for (int frame = 0; frame < kGrain; ++frame)
            {
                const auto value = static_cast<std::int16_t>(std::sin(phase) * amplitude);
                samples[frame * kChannels] = value;
                samples[frame * kChannels + 1] = value;
                phase += step;
                if (phase > 2.0 * 3.14159265358979323846) phase -= 2.0 * 3.14159265358979323846;
            }
            if (sceAudioOutOutput(port, samples.data()) < 0) break;
            ++played;
        }
        sceAudioOutClose(port);
        *detail = "port=ok grains=" + std::to_string(played) + "/" + std::to_string(grains);
        return played == grains;
    }

  private:
    void Output()
    {
        lunanx::LogRuntimeEvent("ps4", "audio_worker", "phase=enter");
        std::array<std::int16_t, kGrain * kChannels> samples{};
        while (!stop_.load())
        {
            buffer_.Render(samples);
            if (sceAudioOutOutput(port_, samples.data()) < 0)
            {
                failed_.store(true);
                break;
            }
        }
    }

    static constexpr int kRate = 48000;
    static constexpr int kChannels = 2;
    static constexpr int kGrain = 256;

    int volume_;
    lunanx::audio::PcmBuffer buffer_;
    lunanx::audio::OpusRecovery recovery_;
    std::array<std::int16_t, 5760 * kChannels> pcm_{};
    OpusDecoder* decoder_ = nullptr;
    int port_ = -1;
    std::atomic<bool> failed_{false};
    std::atomic<bool> stop_{false};
    std::thread worker_;
};
}
