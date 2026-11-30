// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "core/playback_preferences.hpp"
#include "stream/audio/OpusRecovery.hpp"
#include "stream/audio/PcmBuffer.hpp"

#include <orbis/AudioOut.h>

#include <array>
#include <atomic>
#include <stdexcept>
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

  private:
    void Output()
    {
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
