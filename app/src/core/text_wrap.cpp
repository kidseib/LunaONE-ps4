// SPDX-License-Identifier: GPL-3.0-only
#include "core/text_wrap.hpp"

#include <algorithm>

namespace lunanx
{

namespace
{

void WrapLine(const std::string& line, std::size_t columns, std::vector<std::string>& out)
{
    if (columns == 0 || line.empty())
    {
        out.push_back(line);
        return;
    }

    std::size_t start = 0;
    while (start < line.size())
    {
        const std::size_t remaining = line.size() - start;
        std::size_t length = std::min(columns, remaining);
        if (length < remaining)
        {
            const std::size_t space = line.rfind(' ', start + length - 1);
            if (space != std::string::npos && space > start)
                length = space - start;
        }
        if (length == 0)
            length = 1;
        out.push_back(line.substr(start, length));
        start += length;
        while (start < line.size() && line[start] == ' ')
            ++start;
    }
}

} // namespace

std::vector<std::string> WrapText(const std::string& text, std::size_t columns)
{
    std::vector<std::string> lines;
    std::size_t start = 0;
    for (;;)
    {
        const std::size_t newline = text.find('\n', start);
        if (newline == std::string::npos)
        {
            WrapLine(text.substr(start), columns, lines);
            break;
        }
        WrapLine(text.substr(start, newline - start), columns, lines);
        start = newline + 1;
    }
    return lines;
}

} // namespace lunanx
