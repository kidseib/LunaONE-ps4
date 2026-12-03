// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>

namespace lunanx
{

// The clock every deadline in the console build uses.
//
// Alpha 11 hardware evidence says the console's std::chrono::steady_clock is
// not usable for deadlines:
//   * a native HTTPS request that the journal timestamps show running for
//     75.0 s (04:09:32.635 -> 04:10:47.655) reported `elapsed_ms=11`;
//   * Alpha 10's device-code loop waited 207 s without reaching a deadline that
//     is capped at 60 s, while Circle cancellation was still observed inside
//     the wait.
// Both are the same fault: CLOCK_MONOTONIC on this firmware does not advance
// with the wall clock (a failing clock_gettime leaves the caller's timespec
// untouched, which is why the elapsed values are small and not zero).
//
// The journal's own timestamps are produced by std::chrono::system_clock and
// advanced by the full 75 s of that request, so the wall clock is the source
// that works. It is made monotonic here by never returning less than the
// largest value already returned: an NTP step backwards cannot make a timeout
// wait forever. A forward step can only shorten a deadline, which fails fast
// instead of hanging, and the console has no clock step during a stream.
//
// Host builds keep steady_clock: the fault is specific to the console, and a
// host test must be able to prove the helpers below behave with a real
// monotonic clock.
class PlatformClock
{
  public:
    using duration = std::chrono::microseconds;
    using rep = duration::rep;
    using period = duration::period;
    using time_point = std::chrono::time_point<PlatformClock, duration>;
    static constexpr bool is_steady = false;

    static time_point now()
    {
#if defined(__ORBIS__)
        const auto wall = std::chrono::duration_cast<duration>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        static std::atomic<std::int64_t> last {0};
        std::int64_t previous = last.load(std::memory_order_relaxed);
        for (;;)
        {
            const std::int64_t value = std::max(previous, static_cast<std::int64_t>(wall));
            if (last.compare_exchange_weak(previous, value, std::memory_order_relaxed))
                return time_point(duration(value));
        }
#else
        return time_point(std::chrono::duration_cast<duration>(
            std::chrono::steady_clock::now().time_since_epoch()));
#endif
    }
};

inline std::int64_t ElapsedMilliseconds(PlatformClock::time_point started)
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        PlatformClock::now() - started).count();
}

// Milliseconds left until |deadline|; never negative, so it can be handed to a
// select()/poll() timeout directly.
inline std::int64_t MillisecondsLeft(PlatformClock::time_point deadline)
{
    const auto now = PlatformClock::now();
    if (now >= deadline)
        return 0;
    return std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
}

} // namespace lunanx
