// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <chrono>
#include <functional>
#include <thread>

namespace lunanx::luna
{

// One tick of the device-code poll wait. The loop counts ticks instead of
// waiting for a deadline: alpha 10's console journal recorded no
// /auth/register request for 207 s while Circle cancellation was still seen
// inside the wait, and every poll delay is capped at 60 s, so the wait's clock
// never reached its first deadline (frozen, or advancing at the wrong rate).
// Counting sleeps removes the dependency; the self-check's "clock steady" and
// "poll pacing" lines measure the real clock and sleep path on hardware.
inline constexpr int kPollTickMilliseconds = 100;

// Waits |seconds| in kPollTickMilliseconds ticks, checking cancellation before
// every tick. Returns true when cancelled. |on_second| is called once per
// whole second so the screen can count down during a long backoff instead of
// looking frozen. |sleep_ms| lets a host test run the real orchestration
// without waiting and proves the loop never consults a clock.
inline bool WaitForPollTicks(int seconds, const std::function<bool()>& is_cancelled,
                             const std::function<void(int)>& sleep_ms = {},
                             const std::function<void(int)>& on_second = {})
{
    const int ticks = seconds > 0 ? seconds * (1000 / kPollTickMilliseconds) : 0;
    for (int tick = 0; tick < ticks; ++tick)
    {
        if (is_cancelled && is_cancelled())
            return true;
        if (sleep_ms)
            sleep_ms(kPollTickMilliseconds);
        else
            std::this_thread::sleep_for(std::chrono::milliseconds(kPollTickMilliseconds));
        if (on_second && (tick + 1) % (1000 / kPollTickMilliseconds) == 0)
            on_second((tick + 1) / (1000 / kPollTickMilliseconds));
    }
    return is_cancelled && is_cancelled();
}

} // namespace lunanx::luna
