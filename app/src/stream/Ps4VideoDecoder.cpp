// SPDX-License-Identifier: GPL-3.0-only
//
// PS4 hardware H.264 decoding through libSceVideodec2, behind LunaONE's
// VideoDecoder interface.
//
// The create/query/decode sequence and the libSceVideodec2 ABI structures below
// are adapted from PSBox (https://github.com/RafaelNGP/psbox-cloud-gaming,
// GPL-3.0-or-later), src/media/hw_decoder_ps4.cpp; the structures match
// Orbis/Videodec2.h. PSBox is GPL-3.0-or-later, LunaONE is GPL-3.0-only, so the
// adapted code is used under GPL-3.0 and PSBox's notice is kept here and in
// docs/PSBOX-COMPARISON.md.
//
// Alpha 12 adopts four things from that file that LunaONE was missing, because
// the Alpha 11 console died inside this initialization (last line
// `audio_ready`, no `decoder_ready`, no exception):
//   * the VIDEODEC2 sysmodule is loaded before the first firmware call, and the
//     internal decoder module after it, exactly as PSBox does it;
//   * CPU-visible decoder memory is allocated in Onion (type 0) and only the GPU
//     pool in Garlic (type 3), instead of mapping everything write-combined;
//   * frame buffers honour the alignment the firmware asked for;
//   * direct memory is unmapped before it is released, so a failed attempt does
//     not leak the address range.
// Each step is also bracketed by a crash-stage marker and a journal line, so the
// next console run names the call that dies even though a native fault cannot be
// caught. LunaONE's queue, Frame and logging model replaces PSBox's ring design;
// no PSBox code is copied wholesale.
#include "stream/Ps4VideoDecoder.hpp"

#if defined(__ORBIS__) && defined(LUNAONE_PS4_VIDEODEC2)

#include "core/playback_stage.hpp"
#include "core/platform_clock.hpp"
#include "core/runtime_journal.hpp"
#include "stream/DecodeQueuePolicy.hpp"
#include "stream/H264PresetTable.hpp"
#include "stream/VideoDecoder.hpp"

#include <orbis/Sysmodule.h>
#include <orbis/libkernel.h>

extern "C"
{
#include <libswscale/swscale.h>
}

#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <mutex>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// libSceVideodec2 (linked as -lSceVideodec2). Declared here because the
// OpenOrbis SDK does not ship a C header for it.
extern "C"
{
    // libkernel.h already declares sceKernelLoadStartModule (uint32_t return,
    // six arguments), so only the libSceVideodec2 entry points, which the SDK
    // has no header for, are named here.
    int sceVideodec2QueryComputeMemoryInfo(void* memory);
    int sceVideodec2AllocateComputeQueue(const void* config, const void* memory, void** queue);
    int sceVideodec2ReleaseComputeQueue(void* queue);
    int sceVideodec2QueryDecoderMemoryInfo(const void* config, void* memory);
    int sceVideodec2CreateDecoder(const void* config, const void* memory, void** decoder);
    int sceVideodec2DeleteDecoder(void* decoder);
    int sceVideodec2Decode(void* decoder, const void* input, void* frame, void* output);
    int sceVideodec2Reset(void* decoder);
}

namespace lunanx::video
{
namespace
{
// Adapted from PSBox hw_decoder_ps4.cpp; sizes are checked below.
struct Vdec2DecoderConfig
{
    std::uint64_t thisSize;
    std::uint32_t resourceType;
    std::uint32_t codecType;
    std::uint32_t profile;
    std::uint32_t maxLevel;
    std::int32_t maxFrameWidth;
    std::int32_t maxFrameHeight;
    std::int32_t maxDpbFrameCount;
    std::uint32_t decodePipelineDepth;
    void* computeQueue;
    std::uint64_t cpuAffinityMask;
    std::int32_t cpuThreadPriority;
    bool optimizeProgressiveVideo;
    bool checkMemoryType;
    std::uint8_t reserved0;
    std::uint8_t reserved1;
    void* extraConfigInfo;
};

struct Vdec2DecoderMemory
{
    std::uint64_t thisSize;
    std::uint64_t cpuMemorySize;
    void* cpuMemory;
    std::uint64_t gpuMemorySize;
    void* gpuMemory;
    std::uint64_t cpuGpuMemorySize;
    void* cpuGpuMemory;
    std::uint64_t maxFrameBufferSize;
    std::uint32_t frameBufferAlignment;
    std::uint32_t reserved0;
};

struct Vdec2ComputeConfig
{
    std::uint64_t thisSize;
    std::uint16_t computePipeId;
    std::uint16_t computeQueueId;
    bool checkMemoryType;
    std::uint8_t reserved0;
    std::uint16_t reserved1;
};

struct Vdec2ComputeMemory
{
    std::uint64_t thisSize;
    std::uint64_t cpuGpuMemorySize;
    void* cpuGpuMemory;
};

struct Vdec2Input
{
    std::uint64_t thisSize;
    const void* auData;
    std::uint64_t auSize;
    std::uint64_t ptsData;
    std::uint64_t dtsData;
    std::uint64_t attachedData;
};

struct Vdec2Frame
{
    std::uint64_t thisSize;
    void* frameBuffer;
    std::uint64_t frameBufferSize;
    bool isAccepted;
    std::uint8_t reserved0[7];
};

struct Vdec2Output
{
    std::uint64_t thisSize;
    bool isValid;
    bool isErrorFrame;
    std::uint8_t pictureCount;
    std::uint8_t reserved0;
    std::uint32_t codecType;
    std::uint32_t frameWidth;
    std::uint32_t framePitch;
    std::uint32_t frameHeight;
    std::uint32_t reserved1;
    void* frameBuffer;
    std::uint64_t frameBufferSize;
    std::uint32_t frameFormat;
    std::uint32_t pitchBytes;
};

static_assert(sizeof(Vdec2DecoderConfig) == 72);
static_assert(sizeof(Vdec2DecoderMemory) == 72);
static_assert(sizeof(Vdec2ComputeConfig) == 16);
static_assert(sizeof(Vdec2ComputeMemory) == 24);
static_assert(sizeof(Vdec2Input) == 48);
static_assert(sizeof(Vdec2Frame) == 32);
static_assert(sizeof(Vdec2Output) == 56);

// A frame buffer handed to sceVideodec2Decode stays referenced while the decoder
// holds it as a picture and while a second access unit is in flight, so the ring
// is DPB + pipeline depth - the same arithmetic PSBox uses when it keeps six.
constexpr std::size_t kDpbFrames = 4;
constexpr std::size_t kPipelineDepth = 2;
constexpr std::size_t kFrameSlots = kDpbFrames + kPipelineDepth;
static_assert(kFrameSlots >= kDpbFrames + 1);

constexpr std::size_t kInputSlots = 8;
constexpr std::size_t kInputSlotBytes = 1024 * 1024;
constexpr std::size_t kDirectAlignment = 0x4000;
// A memory report that asks for more than this is garbage from a firmware call
// that did not initialize its output; failing the attempt is better than asking
// the allocator for a terabyte.
constexpr std::size_t kMaximumDirectBytes = 512u * 1024 * 1024;

// PS4 direct-memory types, as in PSBox: CPU-visible pools are Onion (coherent),
// only the GPU pool is Garlic (write-combined). Mapping every pool
// write-combined changes how the CPU sees the decoder's own state.
constexpr int kMemoryTypeOnion = 0;
constexpr int kMemoryTypeGarlic = 3;

// Health limits. A decoder that opens and then never produces a picture is the
// failure mode this pass exists for: after these bounds the stream continues on
// the software decoder instead of showing a frozen frame forever.
constexpr int kMaximumConsecutiveErrors = 3;
constexpr int kUnitsWithoutPicture = 90; // ~3 s at 30 fps
constexpr int kMaximumResetsWithoutPicture = 3;

// libSceVideodec2 returns NV12 (format 0) for the profiles Luna negotiates.
// Anything else is reported and treated as a reason to fall back, rather than
// sws_scale-ing NV12 over a different layout and showing wrong colours.
constexpr std::uint32_t kNv12Format = 0;

// One journal line per initialization step. The crash marker carries the same
// name, so a console that dies here leaves `stage=decoder_create` (or whichever
// call it was) for the next start.
void StageBegin(const char* stage)
{
    MarkPlaybackStage(stage);
    LogRuntimeEvent("video", "decoder_stage", std::string("stage=") + stage + " phase=begin");
}

void StageEnd(const char* stage, const std::string& detail = {})
{
    LogRuntimeEvent("video", "decoder_stage", std::string("stage=") + stage + " phase=end" +
        (detail.empty() ? std::string() : " " + detail));
    ClearPlaybackStage();
}

// PSBox init() loads the decoder sysmodule before its first libSceVideodec2
// call, then the internal module its workers live in. The title already links
// the stub library, which is why the import resolves; what is missing without
// this is the firmware-side decoder. Codes are logged, because "already
// loaded" (0x80020002) and "not present" (0x8002000e) are different answers.
bool LoadDecoderModules(std::string* detail)
{
    // ORBIS_SYSMODULE_VIDEODEC2 (0x00CF) and ORBIS_SYSMODULE_INTERNAL_VDECCORE
    // (0x80000015) are both in the SDK's _types/sysmodule.h, and they are the
    // same two values PSBox loads by number.
    // 0x80020002 does not fit a signed 32-bit constant, so the comparison is
    // made in the unsigned domain the firmware reports.
    constexpr std::uint32_t kAlreadyLoaded = 0x80020002u;

    const std::int32_t module = sceSysmoduleLoadModule(ORBIS_SYSMODULE_VIDEODEC2);
    std::string log = "module=" + std::to_string(module);
    const bool present = module == 0 || static_cast<std::uint32_t>(module) == kAlreadyLoaded;
    bool loaded_any = false;
    if (!present)
    {
        // The decoder is split across these libraries on firmware where the
        // sysmodule id is not registered. Loading them is what PSBox does as
        // its first fallback; a load result of "already loaded" is success.
        static const char* const kDecoderLibraries[] = {
            "/system/common/lib/libSceVdecCore.sprx",
            "/system/common/lib/libSceVdecSavc.sprx",
            "/system/common/lib/libSceVdecSavc2.sprx",
            "/system/common/lib/libSceVdecwrap.sprx"};
        for (const char* library : kDecoderLibraries)
        {
            // libkernel's signature: the sixth argument receives the module's
            // result word. It is a real pointer, not null: this is the rescue
            // path, and a kernel write through a null pointer would turn a
            // failed load into the crash it is meant to avoid.
            int module_result = 0;
            const std::uint32_t loaded =
                sceKernelLoadStartModule(library, 0, nullptr, 0, nullptr, &module_result);
            const std::string name(library);
            log += " " + name.substr(name.find_last_of('/') + 1) + "=" + std::to_string(loaded);
            if (loaded == 0 || loaded == 0x80020002u)
                loaded_any = true;
            else if (loaded != 0x8002000eu)
                log += "!";
        }
    }
    // The compute/decode worker pool. PSBox calls this unconditionally after
    // the public module; it is idempotent.
    const std::uint32_t internal = sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_VDECCORE);
    log += " internal=" + std::to_string(internal);
    *detail = log;
    // Without the module (or, on firmware that does not register that id, one
    // of its libraries) the first sceVideodec2 call has nothing to enter. The
    // caller then falls back to software instead of making that call.
    return present || loaded_any;
}

struct DirectBlock
{
    void* address{};
    std::size_t size{};
    off_t offset{};
};

// |alignment| is the firmware's frame-buffer alignment for frame pools and 16 KiB
// for everything else. The size is rounded to it as well, because the decoder
// hands the same length back in Vdec2Frame::frameBufferSize.
DirectBlock AllocateDirect(std::size_t bytes, int memory_type, std::size_t alignment = kDirectAlignment)
{
    DirectBlock block;
    if (bytes == 0 || bytes > kMaximumDirectBytes) return block;
    alignment = std::max<std::size_t>(alignment, kDirectAlignment);
    block.size = (bytes + alignment - 1) & ~(alignment - 1);
    const auto total = static_cast<off_t>(sceKernelGetDirectMemorySize());
    if (sceKernelAllocateDirectMemory(0, total, block.size, alignment, memory_type, &block.offset) < 0)
        return {};
    constexpr int cpu_gpu_read_write = 0x33;
    if (sceKernelMapDirectMemory(&block.address, block.size, cpu_gpu_read_write, 0, block.offset,
                                 alignment) < 0)
    {
        sceKernelReleaseDirectMemory(block.offset, block.size);
        return {};
    }
    std::memset(block.address, 0, block.size);
    return block;
}

void ReleaseDirect(DirectBlock& block)
{
    if (!block.address) return;
    // PSBox unmaps before releasing; releasing first leaves a mapping to pages
    // that another allocation can hand out again.
    sceKernelMunmap(block.address, block.size);
    sceKernelReleaseDirectMemory(block.offset, block.size);
    block = {};
}

class Ps4HardwareDecoder final : public VideoDecoder
{
    using Clock = PlatformClock;

    struct Unit
    {
        std::vector<std::uint8_t> bytes;
        Clock::time_point arrival;
        std::uint64_t generation{};
        bool reset{};
    };

  public:
    explicit Ps4HardwareDecoder(int fps) : queue_limit_(MaximumBurstAccessUnits(fps))
    {
        try
        {
            Open();
            worker_ = std::thread([this] { Worker(); });
        }
        catch (...)
        {
            Close();
            throw;
        }
    }

    ~Ps4HardwareDecoder() override
    {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        wake_.notify_all();
        if (worker_.joinable()) worker_.join();
        Close();
    }

    const char* Backend() const override { return "sceVideodec2"; }

    const char* FailureReason() const override
    {
        return failed_.load(std::memory_order_acquire) ? failure_pointer_ : nullptr;
    }

    bool Submit(std::span<const std::uint8_t> bytes) override
    {
        if (FailureReason()) return false;
        const auto now = Clock::now();
        std::lock_guard lock(mutex_);
        if (queue_.size() >= queue_limit_ || bytes.size() > MaximumBurstQueueBytes - queued_bytes_ ||
            (!queue_.empty() &&
             now - queue_.front().arrival > std::chrono::milliseconds(MaximumBurstQueueDelayMs)))
        {
            // Falling behind on a live stream is better handled by restarting at
            // the next keyframe than by decoding stale pictures.
            generation_ += 1;
            queue_.clear();
            queued_bytes_ = 0;
            pending_reset_ = true;
            // A reset decoder cannot continue on a P-frame: without this the
            // first unit after the reset is a delta frame, which fails, resets
            // again and can push a healthy stream to the software fallback.
            needs_idr_ = true;
        }
        if (bytes.size() > MaximumBurstQueueBytes) return false;
        // Until the decoder holds a keyframe it cannot produce a picture; report
        // it so the session asks Luna for one (same contract as software).
        if (needs_idr_ && !IsH264Keyframe(bytes)) return false;
        queue_.push_back({{bytes.begin(), bytes.end()}, now, generation_, pending_reset_});
        pending_reset_ = false;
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

  private:
    void Fail(const std::string& reason)
    {
        {
            std::lock_guard lock(fail_mutex_);
            if (failed_.load(std::memory_order_relaxed)) return;
            failure_reason_ = reason;
            failure_pointer_ = failure_reason_.c_str();
            failed_.store(true, std::memory_order_release);
        }
        LogRuntimeEvent("video", "decoder_hardware_failed", "backend=sceVideodec2 reason=" + reason);
        // A handled failure unwinds normally, so it must not leave a marker that
        // the next start would read as a crash.
        if (first_decode_marked_)
        {
            first_decode_marked_ = false;
            ClearPlaybackStageIf("decoder_first_decode");
        }
    }

    void CountUnitWithoutPicture()
    {
        if (++units_without_picture_ >= kUnitsWithoutPicture)
            Fail("no_output after " + std::to_string(units_without_picture_) + " units");
    }

    void Open()
    {
        std::string detail;
        StageBegin("decoder_module");
        if (!LoadDecoderModules(&detail))
            throw std::runtime_error("videodec2 sysmodule unavailable (" + detail + ")");
        StageEnd("decoder_module", detail);

        // 720p and 1080p both fit; a title that negotiates 1080p is decoded
        // without a re-create, and the preset table (stream/H264PresetTable.hpp)
        // backs every profile a Luna answer can carry: High, Main, then
        // Constrained Baseline, each at the level the offer advertises.
        constexpr std::int32_t kMaximumWidth = 1920;

        StageBegin("decoder_compute_query");
        Vdec2ComputeMemory compute_memory{};
        compute_memory.thisSize = sizeof(compute_memory);
        const int compute_query = sceVideodec2QueryComputeMemoryInfo(&compute_memory);
        if (compute_query != 0 || compute_memory.cpuGpuMemorySize == 0)
            throw std::runtime_error("videodec2 compute memory query failed (" +
                                     std::to_string(compute_query) + " size=" +
                                     std::to_string(compute_memory.cpuGpuMemorySize) + ")");
        StageEnd("decoder_compute_query", "bytes=" + std::to_string(compute_memory.cpuGpuMemorySize));

        StageBegin("decoder_compute_alloc");
        compute_ = AllocateDirect(compute_memory.cpuGpuMemorySize, kMemoryTypeOnion);
        if (!compute_.address) throw std::runtime_error("videodec2 compute memory allocation failed");
        compute_memory.cpuGpuMemory = compute_.address;
        StageEnd("decoder_compute_alloc", "bytes=" + std::to_string(compute_.size));

        StageBegin("decoder_compute_queue");
        // PSBox tries pipes 0..4; the fifth pipe exists on firmware that
        // reserves one of the first four for something else.
        for (std::uint16_t pipe = 0; pipe < 5 && !compute_queue_; ++pipe)
        {
            Vdec2ComputeConfig config{};
            config.thisSize = sizeof(config);
            config.computePipeId = pipe;
            config.computeQueueId = 0;
            config.checkMemoryType = false;
            if (sceVideodec2AllocateComputeQueue(&config, &compute_memory, &compute_queue_) == 0)
            {
                pipe_ = pipe;
                break;
            }
            compute_queue_ = nullptr;
        }
        if (!compute_queue_) throw std::runtime_error("videodec2 compute queue allocation failed");
        StageEnd("decoder_compute_queue", "pipe=" + std::to_string(pipe_));

        // One table for the decoder and for tests/h264_preset_coverage_test.cpp,
        // which reads the offers out of BuildLunaOffer and fails if a profile or
        // level the session can advertise has no preset behind it.
        StageBegin("decoder_query");
        int last_error = 0;
        std::string tried;
        for (const auto& preset : kPs4H264Presets)
        {
            Vdec2DecoderConfig config{};
            config.thisSize = sizeof(config);
            config.resourceType = 1; // standard
            config.codecType = 1;    // H.264 (AVC)
            config.profile = preset.profile_idc;
            config.maxLevel = preset.level_idc;
            config.maxFrameWidth = kMaximumWidth;
            config.maxFrameHeight = preset.max_height;
            config.maxDpbFrameCount = static_cast<std::int32_t>(kDpbFrames);
            // Two access units in flight: one decodes while the other's picture is
            // handed to the renderer (PSBox measured 1080p decode-bound at depth 1).
            config.decodePipelineDepth = static_cast<std::uint32_t>(kPipelineDepth);
            config.computeQueue = compute_queue_;
            config.cpuAffinityMask = 0x3F;
            config.cpuThreadPriority = 700;
            config.optimizeProgressiveVideo = true;
            config.checkMemoryType = false;

            Vdec2DecoderMemory memory{};
            memory.thisSize = sizeof(memory);
            last_error = sceVideodec2QueryDecoderMemoryInfo(&config, &memory);
            tried += " " + std::to_string(preset.profile_idc) + "/" +
                     std::to_string(preset.level_idc) + "/" + std::to_string(preset.max_height) +
                     "=" + std::to_string(last_error);
            if (last_error != 0) continue;

            StageBegin("decoder_memory");
            if (!AdoptDecoderMemory(memory))
            {
                // A partial adoption leaves the allocated blocks owned by this
                // object; Close() releases them on the way out.
                throw std::runtime_error("videodec2 decoder memory allocation failed");
            }
            StageEnd("decoder_memory", "cpu=" + std::to_string(memory.cpuMemorySize) +
                " gpu=" + std::to_string(memory.gpuMemorySize) +
                " shared=" + std::to_string(memory.cpuGpuMemorySize) +
                " frame=" + std::to_string(memory.maxFrameBufferSize));

            StageBegin("decoder_create");
            last_error = sceVideodec2CreateDecoder(&config, &decoder_memory_, &decoder_);
            if (last_error != 0)
            {
                decoder_ = nullptr;
                ReleaseDecoderMemory();
                continue;
            }
            StageEnd("decoder_create", "profile=" + std::to_string(preset.profile_idc) +
                " level=" + std::to_string(preset.level_idc));
            profile_ = preset.profile_idc;
            level_ = preset.level_idc;
            // PSBox sizes a slot to hold a coded frame even when the firmware
            // reports a smaller number, so a preset that under-reports cannot
            // hand the decoder a buffer it will write past.
            const std::size_t minimum_frame =
                static_cast<std::size_t>(kMaximumWidth) * static_cast<std::size_t>(preset.max_height) * 3 / 2 + 64;
            frame_bytes_ = std::max<std::size_t>(memory.maxFrameBufferSize, minimum_frame);
            frame_alignment_ = std::max<std::size_t>(memory.frameBufferAlignment, kDirectAlignment);
            break;
        }
        if (!decoder_)
            throw std::runtime_error("videodec2 decoder creation failed (" + std::to_string(last_error) +
                                     "; tried" + tried + ")");
        StageEnd("decoder_query", "profile=" + std::to_string(profile_) +
            " level=" + std::to_string(level_) + " tried" + tried);

        StageBegin("decoder_inputs");
        for (auto& slot : input_slots_)
        {
            slot = AllocateDirect(kInputSlotBytes, kMemoryTypeOnion);
            if (!slot.address) throw std::runtime_error("videodec2 input buffer allocation failed");
        }
        StageEnd("decoder_inputs", "slots=" + std::to_string(kInputSlots));

        StageBegin("decoder_frames");
        const std::size_t aligned_frame =
            (frame_bytes_ + frame_alignment_ - 1) & ~(frame_alignment_ - 1);
        for (auto& slot : frame_slots_)
        {
            slot = AllocateDirect(aligned_frame, kMemoryTypeOnion, frame_alignment_);
            if (!slot.address) throw std::runtime_error("videodec2 frame buffer allocation failed");
        }
        StageEnd("decoder_frames", "slots=" + std::to_string(kFrameSlots) +
            " bytes=" + std::to_string(aligned_frame) + " align=" + std::to_string(frame_alignment_));

        LogRuntimeEvent("video", "decoder_hardware", "backend=sceVideodec2 profile=" + std::to_string(profile_) +
            " level=" + std::to_string(level_) + " pipe=" + std::to_string(pipe_) +
            " dpb=" + std::to_string(kDpbFrames) + " frame_slots=" + std::to_string(kFrameSlots) +
            " frame_bytes=" + std::to_string(frame_bytes_));
    }

    bool AdoptDecoderMemory(Vdec2DecoderMemory& memory)
    {
        decoder_memory_ = memory;
        if (memory.cpuMemorySize)
        {
            // Direct Onion memory first, as PSBox does: the flexible heap is the
            // app's scarce pool during a stream.
            cpu_ = AllocateDirect(memory.cpuMemorySize, kMemoryTypeOnion);
            if (!cpu_.address) return false;
            decoder_memory_.cpuMemory = cpu_.address;
            decoder_memory_.cpuMemorySize = cpu_.size;
        }
        if (memory.gpuMemorySize)
        {
            gpu_ = AllocateDirect(memory.gpuMemorySize, kMemoryTypeGarlic);
            if (!gpu_.address) return false;
            decoder_memory_.gpuMemory = gpu_.address;
            decoder_memory_.gpuMemorySize = gpu_.size;
        }
        if (memory.cpuGpuMemorySize)
        {
            cpu_gpu_ = AllocateDirect(memory.cpuGpuMemorySize, kMemoryTypeOnion);
            if (!cpu_gpu_.address) return false;
            decoder_memory_.cpuGpuMemory = cpu_gpu_.address;
            decoder_memory_.cpuGpuMemorySize = cpu_gpu_.size;
        }
        return true;
    }

    void ReleaseDecoderMemory()
    {
        ReleaseDirect(cpu_);
        ReleaseDirect(gpu_);
        ReleaseDirect(cpu_gpu_);
        decoder_memory_ = {};
    }

    void Worker()
    {
        // A worker that never reaches its first wait is a thread-start failure
        // the journal would otherwise show as a silent decoder.
        LogRuntimeEvent("video", "decoder_worker", "backend=sceVideodec2 phase=enter");
        for (;;)
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
            if (stopping_) return;
            auto unit = std::move(queue_.front());
            queue_.pop_front();
            queued_bytes_ -= unit.bytes.size();
            lock.unlock();
            if (unit.reset) sceVideodec2Reset(decoder_);
            if (FailureReason()) continue;
            DecodeOne(unit);
        }
    }

    void DecodeOne(const Unit& unit)
    {
        if (needs_idr_ && !IsH264Keyframe(unit.bytes)) return;
        needs_idr_ = false;
        if (unit.bytes.size() > kInputSlotBytes)
        {
            // A unit larger than one input slot cannot be submitted. It is
            // counted and named once instead of vanishing, so a stream with
            // oversized IDRs ends in the adaptive fallback with a reason.
            if (!unit_too_large_logged_)
            {
                unit_too_large_logged_ = true;
                LogRuntimeEvent("video", "decoder_unit_too_large",
                    "bytes=" + std::to_string(unit.bytes.size()) +
                    " limit=" + std::to_string(kInputSlotBytes));
            }
            // The unit is a keyframe the decoder still has not seen, so the
            // gate has to stay closed: decoding the delta frames that follow a
            // dropped IDR would only spend the error budget.
            needs_idr_ = true;
            CountUnitWithoutPicture();
            return;
        }

        // The first firmware decode is the next risk after creation: creation
        // succeeding proves nothing about the worker call. The marker stays on
        // disk until a picture comes out (or the decoder fails), so a fault
        // here is attributed to `decoder_first_decode` and selects safe mode.
        if (!first_decode_marked_ && !first_picture_seen_)
        {
            // Only when the marker is idle: `start` may still be running, and
            // its marker is what a fault in Start must be blamed on.
            first_decode_marked_ = MarkPlaybackStageIfIdle("decoder_first_decode");
            if (first_decode_marked_)
                LogRuntimeEvent("video", "decoder_stage", "stage=decoder_first_decode phase=begin");
        }

        auto& input_slot = input_slots_[input_slot_];
        input_slot_ = (input_slot_ + 1) % kInputSlots;
        std::memcpy(input_slot.address, unit.bytes.data(), unit.bytes.size());

        // The frame slot is only retired once the decoder accepts the access
        // unit: a refused unit (no SPS/IDR yet) writes nothing, and rotating
        // anyway would hand the DPB a buffer it may still be referencing.
        auto& frame_slot = frame_slots_[frame_slot_];

        Vdec2Input input{};
        input.thisSize = sizeof(input);
        input.auData = input_slot.address;
        input.auSize = unit.bytes.size();
        input.ptsData = ++pts_;
        input.dtsData = pts_;

        Vdec2Frame frame{};
        frame.thisSize = sizeof(frame);
        frame.frameBuffer = frame_slot.address;
        frame.frameBufferSize = frame_slot.size;

        Vdec2Output output{};
        output.thisSize = sizeof(output);
        const int result = sceVideodec2Decode(decoder_, &input, &frame, &output);
        if (frame.isAccepted) frame_slot_ = (frame_slot_ + 1) % kFrameSlots;

        if (result != 0 || output.isErrorFrame)
        {
            // Reset and wait for an IDR rather than flushing; three resets with no
            // picture in between mean the decoder cannot do this stream and the
            // adaptive wrapper moves it to software.
            sceVideodec2Reset(decoder_);
            needs_idr_ = true;
            if (++resets_without_picture_ >= kMaximumResetsWithoutPicture)
            {
                Fail("reset_loop resets=" + std::to_string(resets_without_picture_) +
                     " rc=" + std::to_string(result));
                return;
            }
            if (++consecutive_errors_ >= kMaximumConsecutiveErrors)
            {
                Fail("decode_errors=" + std::to_string(consecutive_errors_));
                return;
            }
            LogRuntimeEvent("video", "decode_error", "backend=sceVideodec2 rc=" + std::to_string(result) +
                " error_frame=" + std::to_string(output.isErrorFrame));
            CountUnitWithoutPicture();
            return;
        }
        consecutive_errors_ = 0;

        if (!output.isValid || output.pictureCount == 0)
        {
            CountUnitWithoutPicture();
            return;
        }

        if (output.frameFormat != kNv12Format)
        {
            // Named, once, then the stream continues on software: converting NV12
            // over another layout would show wrong colours instead of a picture.
            Fail("frame_format=" + std::to_string(output.frameFormat));
            return;
        }

        if (!format_logged_)
        {
            format_logged_ = true;
            LogRuntimeEvent("video", "decoder_frame", "backend=sceVideodec2 format=" +
                std::to_string(output.frameFormat) + " width=" + std::to_string(output.frameWidth) +
                " height=" + std::to_string(output.frameHeight) + " pitch=" + std::to_string(output.pitchBytes));
        }

        auto decoded = Convert(output);
        if (!decoded)
        {
            CountUnitWithoutPicture();
            return;
        }
        resets_without_picture_ = 0;
        units_without_picture_ = 0;
        if (first_decode_marked_)
        {
            first_decode_marked_ = false;
            first_picture_seen_ = true;
            LogRuntimeEvent("video", "decoder_stage", "stage=decoder_first_decode phase=end");
            ClearPlaybackStageIf("decoder_first_decode");
        }
        std::lock_guard lock(mutex_);
        if (unit.generation == generation_) latest_ = std::move(decoded);
    }

    // libSceVideodec2 hands back NV12 in a pitched buffer; the renderer wants
    // packed BGRA (the same layout the software decoder emits), so the sws call
    // here mirrors SoftwareDecoder::DecodeUnit.
    std::shared_ptr<Frame> Convert(const Vdec2Output& output)
    {
        const int width = static_cast<int>(output.frameWidth);
        const int height = static_cast<int>(output.frameHeight);
        if (width < 1 || height < 1 || width > 4096 || height > 2304) return {};
        const auto* base = static_cast<const std::uint8_t*>(output.frameBuffer);
        const int pitch = static_cast<int>(output.pitchBytes ? output.pitchBytes : output.framePitch);
        if (!base || pitch < width) return {};
        // The chroma plane starts one luma plane in. Check that the firmware buffer
        // really holds it before the converter reads past the end.
        const auto needed = static_cast<std::uint64_t>(pitch) * static_cast<std::uint64_t>(height) * 3 / 2;
        if (output.frameBufferSize != 0 && static_cast<std::uint64_t>(output.frameBufferSize) < needed)
            return {};

        const std::uint8_t* planes[4] {base, base + static_cast<std::size_t>(pitch) * height, nullptr, nullptr};
        const int strides[4] {pitch, pitch, 0, 0};
        scale_ = sws_getCachedContext(scale_, width, height, AV_PIX_FMT_NV12, width, height, AV_PIX_FMT_BGRA,
                                      SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
        if (!scale_) return {};

        auto frame = std::make_shared<Frame>();
        frame->width = width;
        frame->height = height;
        frame->pixels.resize(static_cast<std::size_t>(width) * height * 4);
        std::uint8_t* destination[4] {frame->pixels.data(), nullptr, nullptr, nullptr};
        int destination_stride[4] {width * 4, 0, 0, 0};
        sws_scale(scale_, planes, strides, 0, height, destination, destination_stride);
        return frame;
    }

    void Close()
    {
        if (first_decode_marked_)
        {
            first_decode_marked_ = false;
            ClearPlaybackStageIf("decoder_first_decode");
        }
        if (decoder_)
        {
            sceVideodec2DeleteDecoder(decoder_);
            decoder_ = nullptr;
        }
        if (compute_queue_)
        {
            sceVideodec2ReleaseComputeQueue(compute_queue_);
            compute_queue_ = nullptr;
        }
        for (auto& slot : input_slots_) ReleaseDirect(slot);
        for (auto& slot : frame_slots_) ReleaseDirect(slot);
        ReleaseDecoderMemory();
        ReleaseDirect(compute_);
        if (scale_) sws_freeContext(scale_);
        scale_ = nullptr;
    }

    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Unit> queue_;
    std::size_t queue_limit_;
    std::size_t queued_bytes_{};
    std::uint64_t generation_{};
    bool pending_reset_{};
    // Written by the decode worker and read by Submit: atomic, so a keyframe
    // gate change cannot be a data race.
    std::atomic<bool> needs_idr_{true};
    bool stopping_{};
    std::shared_ptr<Frame> latest_;

    std::thread worker_;
    void* decoder_{};
    void* compute_queue_{};
    Vdec2DecoderMemory decoder_memory_{};
    std::uint32_t profile_{};
    std::uint32_t level_{};
    std::uint16_t pipe_{};
    std::size_t frame_bytes_{};
    std::size_t frame_alignment_{kDirectAlignment};
    DirectBlock compute_;
    DirectBlock cpu_;
    DirectBlock gpu_;
    DirectBlock cpu_gpu_;
    DirectBlock input_slots_[kInputSlots] {};
    DirectBlock frame_slots_[kFrameSlots] {};
    std::size_t input_slot_{};
    std::size_t frame_slot_{};
    std::uint64_t pts_{};
    SwsContext* scale_{};

    int consecutive_errors_{};
    int units_without_picture_{};
    int resets_without_picture_{};
    bool format_logged_{};
    bool first_decode_marked_{};
    bool first_picture_seen_{};
    bool unit_too_large_logged_{};
    std::mutex fail_mutex_;
    std::string failure_reason_;
    const char* failure_pointer_{};
    std::atomic<bool> failed_{false};
};
} // namespace

std::unique_ptr<VideoDecoder> CreatePs4VideoDecoder(int fps)
{
    try
    {
        return std::make_unique<Ps4HardwareDecoder>(fps);
    }
    catch (const std::exception& failure)
    {
        // A throw unwinds normally, so this is a handled failure and must not
        // look like a crash on the next start: clear the marker the failing
        // step left behind.
        ClearPlaybackStage();
        // The app keeps the software decoder; the reason is on the log so a
        // hardware fault is distinguishable from a quiet fallback.
        LogRuntimeEvent("video", "decoder_fallback", std::string("backend=software reason=") + failure.what());
        return {};
    }
}
} // namespace lunanx::video

#else

// No libSceVideodec2 in this SDK: the factory still exists so the app keeps a
// single selection path, and the reason reaches the runtime log.
#include "core/runtime_journal.hpp"
#include "stream/VideoDecoder.hpp"

#include <memory>

namespace lunanx::video
{
std::unique_ptr<VideoDecoder> CreatePs4VideoDecoder(int)
{
    LogRuntimeEvent("video", "decoder_fallback", "backend=software reason=libSceVideodec2_unavailable");
    return {};
}
} // namespace lunanx::video

#endif
