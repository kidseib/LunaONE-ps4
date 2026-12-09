// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace lunanx
{

// Splits text on '\n' and wraps every logical line at |columns| characters.
// Breaks on the last space that fits and hard-breaks a word that does not.
// An empty input still yields one empty line so callers can draw it directly.
std::vector<std::string> WrapText(const std::string& text, std::size_t columns);

} // namespace lunanx
