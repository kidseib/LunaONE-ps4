// SPDX-License-Identifier: GPL-3.0-only
// The PS4 screens draw an ASCII-only bitmap font. Long messages wrap instead of
// being clipped, and accented labels are transliterated instead of showing '?'.

#include "core/ascii_text.hpp"
#include "core/text_wrap.hpp"

#include <cassert>
#include <string>

int main()
{
    using namespace lunanx;

    // A failure message wider than the screen becomes two readable lines.
    const std::string failure =
        "HTTP POST failed for https://api.amazon.com/auth/create/codepair: Out of memory";
    const auto wrapped = WrapText(failure, 76);
    assert(wrapped.size() == 2);
    std::string joined;
    for (const auto& line : wrapped)
    {
        assert(line.size() <= 76);
        if (!joined.empty())
            joined += ' ';
        joined += line;
    }
    assert(joined == failure);

    // Explicit newlines stay separate lines.
    const auto paragraphs = WrapText("first\nsecond", 76);
    assert(paragraphs.size() == 2);
    assert(paragraphs[0] == "first" && paragraphs[1] == "second");

    // A word longer than the screen is hard-broken rather than dropped.
    const auto word = WrapText(std::string(200, 'x'), 76);
    assert(word.size() == 3);
    assert(word[0].size() == 76 && word[1].size() == 76 && word[2].size() == 48);

    // Empty input still yields one drawable line.
    assert(WrapText("", 76).size() == 1);

    // Market labels keep their meaning without their accents.
    assert(AsciiText("États-Unis (amazon.com)") == "Etats-Unis (amazon.com)");
    assert(AsciiText("Suède (amazon.se)") == "Suede (amazon.se)");
    assert(AsciiText("Österreich") == "Osterreich");
    assert(AsciiText("België / Belgique") == "Belgie / Belgique");
    assert(AsciiText("Lëtzebuerg") == "Letzebuerg");
    assert(AsciiText("España") == "Espana");

    // Typographic punctuation and characters with no ASCII form.
    assert(AsciiText("a—b…c") == "a-b...c");
    assert(AsciiText("日本語") == "???");
    assert(AsciiText("tab\there\nnext") == "tab here\nnext");

    // Plain ASCII is untouched.
    assert(AsciiText("France (amazon.fr)") == "France (amazon.fr)");

    return 0;
}
