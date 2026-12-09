// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "core/runtime_journal.hpp"
#include "stream/DecodeQueuePolicy.hpp"
#include "stream/VideoDecoder.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
}

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace lunanx::video
{
class SoftwareDecoder final : public VideoDecoder
{
    using Clock = std::chrono::steady_clock;

  public:
    explicit SoftwareDecoder(int fps) : queue_limit_(lunanx::video::MaximumBurstAccessUnits(fps))
    {
        context_ = avcodec_alloc_context3(avcodec_find_decoder(AV_CODEC_ID_H264));
        if (context_)
        {
            context_->thread_count = 2;
            context_->thread_type = FF_THREAD_SLICE;
            context_->flags |= AV_CODEC_FLAG_LOW_DELAY;
        }
        if (!context_ || !picture_ || !packet_ || avcodec_open2(context_, nullptr, nullptr) < 0)
        {
            Release();
            throw std::runtime_error("H.264 decoder unavailable.");
        }
        try { worker_ = std::thread([this] { Decode(); }); }
        catch (...) { Release(); throw; }
    }

    ~SoftwareDecoder()
    {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        wake_.notify_one();
        worker_.join();
        Release();
    }

    bool Submit(std::span<const std::uint8_t> bytes) override
    {
        const auto now = Clock::now();
        std::lock_guard lock(mutex_);
        if (queue_.size() >= queue_limit_ ||
            bytes.size() > lunanx::video::MaximumBurstQueueBytes - queued_bytes_ ||
            (!queue_.empty() && now - queue_.front().arrival >
                std::chrono::milliseconds(lunanx::video::MaximumBurstQueueDelayMs)))
            ResetQueue();
        if (bytes.size() > lunanx::video::MaximumBurstQueueBytes ||
            (needs_idr_ && !lunanx::video::IsH264Keyframe(bytes)))
            return false;
        queue_.push_back({{bytes.begin(), bytes.end()}, now, generation_, needs_idr_});
        queued_bytes_ += bytes.size();
        needs_idr_ = false;
        wake_.notify_one();
        return true;
    }

    std::shared_ptr<Frame> TakeFrame() override
    {
        std::lock_guard lock(mutex_);
        return std::exchange(latest_, {});
    }

    const char* Backend() const override { return "software"; }

  private:
    struct Unit
    {
        std::vector<std::uint8_t> bytes;
        Clock::time_point arrival;
        std::uint64_t generation;
        bool reset;
    };

    void ResetQueue()
    {
        queue_.clear();
        queued_bytes_ = 0;
        ++generation_;
        needs_idr_ = true;
    }

    void Decode()
    {
        for (;;)
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
            if (stopping_) return;
            auto unit = std::move(queue_.front());
            queue_.pop_front();
            queued_bytes_ -= unit.bytes.size();
            lock.unlock();
            if (unit.reset) avcodec_flush_buffers(context_);
            bool decoded = false;
            std::string reason;
            try { decoded = DecodeUnit(unit); }
            catch (const std::exception& error) { reason = error.what(); }
            if (!decoded)
            {
                // A unit that does not decode used to vanish without a trace and the
                // picture simply froze. Say why, at most once a second.
                ReportDecodeFailure(reason.empty() ? std::string("unit_rejected") : reason);
                lock.lock();
                if (unit.generation == generation_) ResetQueue();
            }
        }
    }

    void ReportDecodeFailure(const std::string& reason)
    {
        const auto now = Clock::now();
        if (now - last_failure_report_ < std::chrono::seconds(1))
        {
            ++suppressed_failures_;
            return;
        }
        last_failure_report_ = now;
        const std::string suppressed = std::to_string(std::exchange(suppressed_failures_, 0));
        LogRuntimeEvent("video", "decode_failed", reason.substr(0, 200) + " suppressed=" + suppressed);
    }

    bool DecodeUnit(const Unit& unit)
    {
        const auto& bytes = unit.bytes;
        av_packet_unref(packet_);
        if (av_new_packet(packet_, static_cast<int>(bytes.size())) < 0)
            return false;
        std::memcpy(packet_->data, bytes.data(), bytes.size());
        if (avcodec_send_packet(context_, packet_) < 0)
            return false;
        while (avcodec_receive_frame(context_, picture_) >= 0)
        {
            const int width = picture_->width, height = picture_->height;
            if (width < 1 || height < 1 || width > 4096 || height > 2304)
                return false;
            scale_ = sws_getCachedContext(scale_, width, height, static_cast<AVPixelFormat>(picture_->format),
                                          width, height, AV_PIX_FMT_BGRA, SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
            if (!scale_)
                return false;
            auto output = std::make_shared<Frame>();
            output->width = width;
            output->height = height;
            output->pixels.resize(static_cast<std::size_t>(width * height) * 4);
            std::uint8_t* planes[] {output->pixels.data()};
            const int strides[] {width * 4};
            sws_scale(scale_, picture_->data, picture_->linesize, 0, height, planes, strides);
            std::lock_guard lock(mutex_);
            if (unit.generation == generation_) latest_ = std::move(output);
        }
        return true;
    }

    void Release()
    {
        if (scale_) sws_freeContext(scale_);
        av_packet_free(&packet_);
        av_frame_free(&picture_);
        avcodec_free_context(&context_);
    }

    AVCodecContext* context_{};
    AVFrame* picture_ = av_frame_alloc();
    AVPacket* packet_ = av_packet_alloc();
    SwsContext* scale_{};
    std::mutex mutex_;
    std::shared_ptr<Frame> latest_;
    std::condition_variable wake_;
    std::deque<Unit> queue_;
    const std::size_t queue_limit_;
    std::size_t queued_bytes_ = 0;
    std::uint64_t generation_ = 0;
    bool needs_idr_ = true, stopping_ = false;
    Clock::time_point last_failure_report_{};
    std::size_t suppressed_failures_ = 0;
    std::thread worker_;
};
}
