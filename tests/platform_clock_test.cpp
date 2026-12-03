// SPDX-License-Identifier: GPL-3.0-only
//
// The deadline clock must advance with real time and never move backwards. On
// the console the std::chrono::steady_clock version failed both in practice
// (75 s measured as 11 ms), which is why every streaming and HTTP deadline now
// uses this type; on the host it must at least behave like a normal clock so a
// test cannot pass with a frozen one.
#include "core/platform_clock.hpp"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <thread>

int main()
{
    using lunanx::ElapsedMilliseconds;
    using lunanx::MillisecondsLeft;
    using lunanx::PlatformClock;

    const auto start = PlatformClock::now();
    auto previous = start;
    for (int sample = 0; sample < 200; ++sample)
    {
        const auto now = PlatformClock::now();
        assert(now >= previous);
        previous = now;
    }

    // A real sleep has to be visible to the clock. The upper bound is generous
    // so a loaded CI host cannot fail the test; the lower bound is what catches
    // a clock that does not advance at all.
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    const auto elapsed = ElapsedMilliseconds(start);
    assert(elapsed >= 20);
    assert(elapsed < 5000);

    // A deadline in the past is expired, never negative; a future one has time
    // left. These are the two answers select()/poll() receive.
    assert(MillisecondsLeft(PlatformClock::now() - std::chrono::milliseconds(1)) == 0);
    const auto left = MillisecondsLeft(PlatformClock::now() + std::chrono::milliseconds(250));
    assert(left >= 200 && left <= 260);

    // The type keeps microsecond resolution: a sub-millisecond difference must
    // not collapse to zero the way a whole-second clock would.
    const auto fine = PlatformClock::now();
    std::this_thread::sleep_for(std::chrono::microseconds(1500));
    assert(PlatformClock::now() - fine >= std::chrono::microseconds(500));

    std::printf("platform_clock: monotonic advance %lld ms verified\n",
                static_cast<long long>(elapsed));
    return 0;
}
