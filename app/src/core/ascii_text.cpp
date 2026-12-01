// SPDX-License-Identifier: GPL-3.0-only
#include "core/ascii_text.hpp"

namespace lunanx
{

namespace
{

const char* Latin1(unsigned int code)
{
    switch (code)
    {
        case 0xA0:
            return " ";
        case 0xA1:
            return "!";
        case 0xA9:
            return "(c)";
        case 0xAB:
            return "<<";
        case 0xAE:
            return "(R)";
        case 0xB1:
            return "+-";
        case 0xBB:
            return ">>";
        case 0xC0:
        case 0xC1:
        case 0xC2:
        case 0xC3:
        case 0xC4:
        case 0xC5:
            return "A";
        case 0xC6:
            return "AE";
        case 0xC7:
            return "C";
        case 0xC8:
        case 0xC9:
        case 0xCA:
        case 0xCB:
            return "E";
        case 0xCC:
        case 0xCD:
        case 0xCE:
        case 0xCF:
            return "I";
        case 0xD0:
            return "D";
        case 0xD1:
            return "N";
        case 0xD2:
        case 0xD3:
        case 0xD4:
        case 0xD5:
        case 0xD6:
        case 0xD8:
            return "O";
        case 0xD7:
            return "x";
        case 0xD9:
        case 0xDA:
        case 0xDB:
        case 0xDC:
            return "U";
        case 0xDD:
            return "Y";
        case 0xDE:
            return "TH";
        case 0xDF:
            return "ss";
        case 0xE0:
        case 0xE1:
        case 0xE2:
        case 0xE3:
        case 0xE4:
        case 0xE5:
            return "a";
        case 0xE6:
            return "ae";
        case 0xE7:
            return "c";
        case 0xE8:
        case 0xE9:
        case 0xEA:
        case 0xEB:
            return "e";
        case 0xEC:
        case 0xED:
        case 0xEE:
        case 0xEF:
            return "i";
        case 0xF0:
            return "d";
        case 0xF1:
            return "n";
        case 0xF2:
        case 0xF3:
        case 0xF4:
        case 0xF5:
        case 0xF6:
        case 0xF8:
            return "o";
        case 0xF7:
            return "/";
        case 0xF9:
        case 0xFA:
        case 0xFB:
        case 0xFC:
            return "u";
        case 0xFD:
        case 0xFF:
            return "y";
        case 0xFE:
            return "th";
        default:
            return "?";
    }
}

} // namespace

std::string AsciiText(const std::string& text)
{
    std::string output;
    output.reserve(text.size());

    for (std::size_t index = 0; index < text.size();)
    {
        const unsigned char lead = static_cast<unsigned char>(text[index]);
        if (lead < 0x80)
        {
            if (lead == '\n')
                output.push_back('\n');
            else if (lead < 0x20 || lead == 0x7F)
                // The 8x8 font has no glyph for control characters.
                output.push_back(' ');
            else
                output.push_back(static_cast<char>(lead));
            ++index;
            continue;
        }

        unsigned int code = 0;
        std::size_t length = 0;
        if ((lead & 0xE0) == 0xC0)
        {
            code = lead & 0x1F;
            length = 2;
        }
        else if ((lead & 0xF0) == 0xE0)
        {
            code = lead & 0x0F;
            length = 3;
        }
        else if ((lead & 0xF8) == 0xF0)
        {
            code = lead & 0x07;
            length = 4;
        }
        else
        {
            output.push_back('?');
            ++index;
            continue;
        }

        if (index + length > text.size())
        {
            output.push_back('?');
            break;
        }

        bool valid = true;
        for (std::size_t offset = 1; offset < length; ++offset)
        {
            const unsigned char continuation = static_cast<unsigned char>(text[index + offset]);
            if ((continuation & 0xC0) != 0x80)
            {
                valid = false;
                break;
            }
            code = (code << 6) | (continuation & 0x3F);
        }
        if (!valid)
        {
            output.push_back('?');
            ++index;
            continue;
        }
        index += length;

        switch (code)
        {
            case 0x2010:
            case 0x2011:
            case 0x2012:
            case 0x2013:
            case 0x2014:
            case 0x2015:
                output.push_back('-');
                break;
            case 0x2018:
            case 0x2019:
            case 0x201A:
            case 0x201B:
                output.push_back('\'');
                break;
            case 0x201C:
            case 0x201D:
            case 0x201E:
                output.push_back('"');
                break;
            case 0x2026:
                output += "...";
                break;
            case 0x2022:
                output.push_back('*');
                break;
            case 0x20AC:
                output += "EUR";
                break;
            case 0x2122:
                output += "(TM)";
                break;
            default:
                if (code >= 0xA0 && code <= 0xFF)
                    output += Latin1(code);
                else
                    output.push_back('?');
                break;
        }
    }
    return output;
}

} // namespace lunanx
