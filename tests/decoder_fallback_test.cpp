// SPDX-License-Identifier: GPL-3.0-only
//
// Proves the runtime rule this pass exists for: a hardware decoder that opens
// and then stops producing pictures must move the live stream to the software
// decoder exactly once, keep decoding the units that arrive, and report the
// backend that is actually working. A second scenario proves that a throwing
// software factory cannot crash the stream. Uses fakes, so it runs on the host.
#include "stream/AdaptiveVideoDecoder.hpp"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>

namespace
{
// Shared with the test body: the decoder destroys its backend on a switch, so
// the counters cannot live in the object being destroyed.
struct Counters
{
    int hardware_submits{};
    int software_submits{};
    std::size_t software_last_bytes{};
    int switches{};
};

struct FakeHardware final : lunanx::video::VideoDecoder
{
    explicit FakeHardware(std::shared_ptr<Counters> counters) : counters_(std::move(counters)) {}

    bool Submit(std::span<const std::uint8_t>) override
    {
        ++counters_->hardware_submits;
        return true;
    }
    std::shared_ptr<lunanx::video::Frame> TakeFrame() override { return {}; }
    const char* Backend() const override { return "sceVideodec2"; }
    const char* FailureReason() const override
    {
        return counters_->hardware_submits >= 2 ? "decode_errors=3" : nullptr;
    }

  private:
    std::shared_ptr<Counters> counters_;
};

struct FakeSoftware final : lunanx::video::VideoDecoder
{
    explicit FakeSoftware(std::shared_ptr<Counters> counters) : counters_(std::move(counters)) {}

    bool Submit(std::span<const std::uint8_t> bytes) override
    {
        ++counters_->software_submits;
        counters_->software_last_bytes = bytes.size();
        return true;
    }
    std::shared_ptr<lunanx::video::Frame> TakeFrame() override
    {
        auto frame = std::make_shared<lunanx::video::Frame>();
        frame->width = 640;
        frame->height = 360;
        frame->pixels.assign(static_cast<std::size_t>(640 * 360) * 4, 0);
        return frame;
    }
    const char* Backend() const override { return "software"; }

  private:
    std::shared_ptr<Counters> counters_;
};
} // namespace

int main()
{
    auto counters = std::make_shared<Counters>();
    auto counter_copy = counters;
    lunanx::video::AdaptiveVideoDecoder decoder(
        std::make_unique<FakeHardware>(counters),
        [counter_copy, &counters] {
            ++counter_copy->switches;
            return std::make_unique<FakeSoftware>(counter_copy);
        });

    const std::uint8_t unit[4] {0, 0, 0, 1};
    assert(std::string(decoder.Backend()) == "sceVideodec2");
    decoder.Submit(unit);
    assert(std::string(decoder.Backend()) == "sceVideodec2");
    assert(counters->hardware_submits == 1);
    assert(!decoder.FellBack());

    // The second unit is decoded by hardware; after it, hardware reports that it
    // can no longer be trusted. The switch must happen before the next decode.
    decoder.Submit(unit);
    assert(counters->hardware_submits == 2);
    assert(!decoder.FellBack());

    decoder.Submit(unit);
    assert(decoder.FellBack());
    assert(std::string(decoder.Backend()) == "software");
    assert(counters->software_submits == 1);
    assert(counters->hardware_submits == 2);
    assert(counters->switches == 1);

    auto frame = decoder.TakeFrame();
    assert(frame && frame->width == 640 && frame->height == 360);

    const std::uint8_t bigger[8] {0, 0, 0, 1, 7, 7, 7, 7};
    decoder.Submit(bigger);
    assert(counters->software_last_bytes == 8);
    decoder.TakeFrame();

    // Never back to hardware, and the switch is one-way for the session.
    assert(std::string(decoder.Backend()) == "software");
    assert(counters->hardware_submits == 2);
    assert(counters->switches == 1);

    // A factory that throws must not crash the stream and must not pretend a
    // backend exists: no hardware, no software, and every call answers safely.
    {
        struct NeverUsed final : lunanx::video::VideoDecoder
        {
            bool Submit(std::span<const std::uint8_t>) override { return true; }
            std::shared_ptr<lunanx::video::Frame> TakeFrame() override { return {}; }
            const char* Backend() const override { return "sceVideodec2"; }
            const char* FailureReason() const override { return "decode_errors=3"; }
        };
        lunanx::video::AdaptiveVideoDecoder broken(
            std::make_unique<NeverUsed>(), []() -> std::unique_ptr<lunanx::video::VideoDecoder> {
                throw std::runtime_error("H.264 decoder unavailable.");
            });

        broken.Submit(unit);
        assert(std::string(broken.Backend()) == "none");
        assert(broken.Unavailable());
        assert(!broken.Submit(unit));
        assert(!broken.TakeFrame());
        assert(std::string(broken.Backend()) == "none");
    }

    std::printf("decoder_fallback: hardware -> software switch verified\n");
    return 0;
}
