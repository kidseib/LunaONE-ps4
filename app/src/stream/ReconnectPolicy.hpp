// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <algorithm>
#include <chrono>

namespace lunanx::stream
{
// A dropped Luna session is retried a few times with an increasing delay: long
// enough that a restarting server is not hammered, short enough that the user
// sees the stream come back instead of a dead app.
inline constexpr int kMaximumStreamReconnects = 5;
inline constexpr int kReconnectBaseDelayMs = 1000;
inline constexpr int kReconnectMaximumDelayMs = 15000;

// attempt starts at 1: 1 s, 2 s, 4 s, 8 s, then 15 s.
inline std::chrono::milliseconds ReconnectDelay(int attempt)
{
    const int exponent = std::clamp(attempt - 1, 0, 4);
    const int delay = kReconnectBaseDelayMs * (1 << exponent);
    return std::chrono::milliseconds(std::min(delay, kReconnectMaximumDelayMs));
}
} // namespace lunanx::stream
