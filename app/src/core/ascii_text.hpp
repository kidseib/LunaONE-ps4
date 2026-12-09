// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <string>

namespace lunanx
{

// The PS4 screens draw an 8x8 bitmap font that only covers ASCII. This maps
// UTF-8 text to ASCII without changing intent: accented letters lose their
// accent, typographic punctuation becomes its ASCII equivalent and a character
// with no mapping becomes '?'. Newlines are preserved; other control
// characters, tabs included, become spaces because the font has no glyphs.
std::string AsciiText(const std::string& text);

} // namespace lunanx
