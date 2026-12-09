// SPDX-License-Identifier: GPL-3.0-only
// The activation wait must not consult a clock. Alpha 10's console journal
// showed no registration request for 207 s with cancellation still observed
// inside the wait: its deadline was never reached by a frozen or wrong-rate
// clock. These checks drive the real wait with an injected sleeper, so no wall
// time passes, and a clock-based implementation cannot satisfy them.
#include "luna/device_code_pacing.hpp"

#include <cassert>

int main()
{
    using namespace lunanx::luna;

    // Three seconds are thirty 100 ms ticks, each one checked.
    int ticks = 0;
    int announced = 0;
    assert(!WaitForPollTicks(3, [] { return false; },
                             [&](int milliseconds) {
                                 assert(milliseconds == kPollTickMilliseconds);
                                 ++ticks;
                             },
                             [&](int elapsed) {
                                 assert(elapsed == announced + 1);
                                 announced = elapsed;
                             }));
    assert(ticks == 30 && announced == 3);

    // Cancellation stops inside the wait, before the next sleep.
    int checks = 0;
    int slept = 0;
    assert(WaitForPollTicks(5, [&] { return ++checks == 7; },
                            [&](int) { ++slept; }));
    assert(slept == 6);

    // A zero or negative interval returns at once and still reports the state.
    assert(!WaitForPollTicks(0, [] { return false; }, [](int) { assert(false); }));
    assert(WaitForPollTicks(0, [] { return true; }, [](int) { assert(false); }));
}
