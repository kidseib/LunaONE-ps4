// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <orbis/VideoOut.h>
#include <orbis/libkernel.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <span>

namespace lunaone::ps4
{
class VideoOut
{
  public:
    static constexpr int Width = 1280;
    static constexpr int Height = 720;

    VideoOut() = default;
    VideoOut(const VideoOut&) = delete;
    VideoOut& operator=(const VideoOut&) = delete;
    ~VideoOut() { Close(); }

    bool Open()
    {
        if (handle_ >= 0) return true;
        handle_ = sceVideoOutOpen(ORBIS_USER_SERVICE_USER_ID_SYSTEM, 0, 0, nullptr);
        if (handle_ < 0) return false;

        const auto total = sceKernelGetDirectMemorySize();
        constexpr int write_combined = 3;
        if (sceKernelAllocateDirectMemory(0, total, kAllocation, kAlignment, write_combined, &offset_) < 0)
        {
            Close();
            return false;
        }
        allocated_ = true;

        constexpr int cpu_gpu_read_write = 0x33;
        if (sceKernelMapDirectMemory(&mapping_, kAllocation, cpu_gpu_read_write, 0, offset_, kAlignment) < 0)
        {
            mapping_ = nullptr;
            Close();
            return false;
        }
        std::memset(mapping_, 0, kAllocation);
        for (std::size_t i = 0; i < buffers_.size(); ++i)
            buffers_[i] = static_cast<std::uint8_t*>(mapping_) + i * kFrameBytes;

        constexpr std::uint32_t bgra_srgb = 0x80000000;
        constexpr std::uint32_t linear = 1;
        OrbisVideoOutBufferAttribute attributes{};
        sceVideoOutSetBufferAttribute(&attributes, bgra_srgb, linear, 0, Width, Height, Width);
        if (sceVideoOutRegisterBuffers(handle_, 0, buffers_.data(), buffers_.size(), &attributes) < 0)
        {
            Close();
            return false;
        }
        registered_ = true;
        sceVideoOutSetFlipRate(handle_, 0);
        return true;
    }

    // Drawing and presenting are owned by the app thread. An empty span means
    // a previous frame is still pending and drawing must wait for the next tick.
    std::span<std::uint32_t> BackBuffer()
    {
        if (handle_ < 0) return {};
        OrbisVideoOutFlipStatus status{};
        if (sceVideoOutGetFlipStatus(handle_, &status) < 0 || status.numFlipPending || status.numGpuFlipPending)
            return {};
        index_ = status.currentBuffer == 0 ? 1 : 0;
        return {static_cast<std::uint32_t*>(buffers_[index_]), Width * Height};
    }

    bool Present()
    {
        if (index_ < 0) return false;
        constexpr std::uint32_t vsync = 1;
        const int index = index_;
        index_ = -1;
        return sceVideoOutSubmitFlip(handle_, index, vsync, ++flip_) >= 0;
    }

  private:
    void Close()
    {
        if (handle_ >= 0)
        {
            if (registered_) sceVideoOutUnregisterBuffers(handle_, 0);
            sceVideoOutClose(handle_);
            handle_ = -1;
            registered_ = false;
        }
        if (mapping_)
        {
            sceKernelMunmap(mapping_, kAllocation);
            mapping_ = nullptr;
        }
        if (allocated_)
        {
            sceKernelReleaseDirectMemory(offset_, kAllocation);
            allocated_ = false;
        }
        index_ = -1;
    }

    static constexpr std::size_t kAlignment = 0x200000;
    static constexpr std::size_t kFrameBytes = Width * Height * sizeof(std::uint32_t);
    static constexpr std::size_t kAllocation = (2 * kFrameBytes + kAlignment - 1) & ~(kAlignment - 1);

    int handle_ = -1;
    int index_ = -1;
    int64_t flip_ = 0;
    off_t offset_ = 0;
    bool allocated_ = false;
    bool registered_ = false;
    void* mapping_ = nullptr;
    std::array<void*, 2> buffers_{};
};
}
