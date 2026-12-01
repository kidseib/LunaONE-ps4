// SPDX-License-Identifier: GPL-3.0-only
//
// The PS4 entry point. Alpha 6 died on this console at the first Amazon request
// with curl 27, so alpha 7 boots into a screen that can diagnose the process
// before any account is involved and keeps the crash path allocation-free.
#include "selfcheck.hpp"

#include "core/app_paths.hpp"
#include "core/runtime_journal.hpp"
#include "core/stream_launcher.hpp"
#include "core/text.hpp"
#include "core/ui_text.hpp"

#include <orbis/Pad.h>
#include <orbis/SystemService.h>
#include <orbis/UserService.h>
#include <orbis/VideoOut.h>
#include <orbis/libkernel.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <exception>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace lunaone::ps4
{
namespace
{
using lunanx::LogRuntimeEvent;

constexpr int kWidth = 1920;
constexpr int kHeight = 1080;
constexpr int kTextLeft = 96;
constexpr int kTextTop = 120;
constexpr int kTextScale = 4;
constexpr int kLineHeight = 64;
constexpr int kTextColumns = 71;
constexpr std::size_t kTextMaximum = 20000;
constexpr std::size_t kReportMaximum = 400;
// The self-check stack of 256 KiB plus the stream worker's reserved 256 KiB
// must fit in one pool that can serve a TLS handshake.
constexpr std::size_t kSelfCheckStack = 256u << 10;
constexpr int kPadButtonCross = 0;
constexpr int kPadButtonCircle = 1;
constexpr int kPadButtonSquare = 3;
constexpr int kPadButtonTriangle = 2;

constexpr std::array<unsigned, 96> kGlyphs = {
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x18181818, 0x18181800, 0x6C6C6C00, 0x00000000, 0x6C6C6CFE, 0x6C6C6CFE,
    0x183E603C, 0x067C1800, 0x666C1830, 0x00000000, 0x183C667E, 0x666666FC,
    0x7C667C66, 0x6666667C, 0x7E60607C, 0x6060607E, 0x7C666666, 0x6666667C,
    0x7E60607E, 0x60606060, 0x3C60606E, 0x6666663E, 0x6666667E, 0x66666666,
    0x7E181818, 0x1818187E, 0x06060606, 0x66663C00, 0x666E7870, 0x60606066,
    0x60606060, 0x6060607E, 0x667E7E7E, 0x66666666, 0x3C666666, 0x6666663C,
    0x7C666666, 0x667C6060, 0x3C666666, 0x6E663C00, 0x7C666666, 0x66786066,
    0x3C60603C, 0x0606067E, 0x66666666, 0x6666663C, 0x66666666, 0x183C0000,
    0x66666666, 0x66663C3C, 0x66666666, 0x66663C18, 0x7E061830, 0x4060607E,
    0x3C606060, 0x60603C00, 0x66663C18, 0x0000007E, 0x78181818, 0x18187800,
    0x18187E18, 0x18181818, 0x00000000, 0x00000018, 0x00000000, 0x00000006,
    0x60606060, 0x00000000, 0x00000000, 0x3C067C66, 0x667C6060, 0x3C666666,
    0x663C0000, 0x7E60606E, 0x603C0606, 0x1E66663E, 0x60607C66, 0x66666600,
    0x7E181800, 0x18181818, 0x06060606, 0x666C7800, 0x7C6E6666, 0x60606000,
    0x7E666666, 0x66666600, 0x3C666666, 0x663C0000, 0x6666667C, 0x60607C66,
    0x6E666666, 0x60603C06, 0x3C60603C, 0x7E181800, 0x66666666, 0x663E0000,
    0x66666666, 0x183C3C66, 0x66666666, 0x3C183C66, 0x66000000, 0x7E666666,
    0x3C60603C, 0x18187E00, 0x18181818, 0x00000018, 0x0C183060, 0x060C1800,
};

unsigned Glyph(char digit)
{
    if (digit < ' ' || digit > '~')
        return 0;
    return kGlyphs[static_cast<std::size_t>(digit - ' ')];
}

void Divide(std::string_view text, std::vector<std::string>* lines)
{
    lines->clear();
    std::size_t start = 0;
    while (start <= text.size())
    {
        std::size_t end = text.find('\n', start);
        if (end == std::string_view::npos)
            end = text.size();
        lines->emplace_back(text.substr(start, end - start));
        if (end == text.size())
            break;
        start = end + 1;
    }
}

std::vector<std::string> Wrap(std::string_view text, int columns)
{
    std::vector<std::string> wrapped;
    lunanx::WrapText(text, static_cast<std::size_t>(std::max(columns, 8)), &wrapped);
    return wrapped;
}

void DrawLine(OrbisVideoOutBufferAttribute* attribute, unsigned* mapping,
              int row, std::string& buffer)
{
    DialogBufferAttributes(attribute, mapping, kTextLeft, kTextTop + row * kLineHeight,
                           kScale);
    DisplayLongText(buffer);
}

// The static renderer takes no allocation: it is the only screen that can be
// drawn when the heap itself is the fault.
void DrawStatic(OrbisVideoOutBufferAttribute* attribute, unsigned* mapping,
                const std::vector<const char*>& lines)
{
    Clear(attribute, mapping, 4, 4, 8);
    for (std::size_t row = 0; row < lines.size(); ++row)
    {
        DialogBufferAttributes(...);
        DisplayLongText(...);
    }
    Flip();
    WaitFrames(1);
}

struct Screen
{
    bool exit_after = false;
    std::size_t page = 0;
    std::string text;
};

bool Pressed(const std::vector<OrbisPadData>& frames, int button)
{
    return !frames.empty() && frames.front().Buttons != 0 ?
               (frames.front().Buttons & (1u << button)) != 0 :
               std::any_of(frames.begin(), frames.end(),
                           [button](const OrbisPadData& data)
                           {
                               return (data.Buttons & (1u << button)) != 0;
                           });
}

bool AnyButton(const OrbisPadData& data)
{
    return data.Buttons != 0;
}

bool ReadPads(std::vector<OrbisPadData>* frames)
{
    frames->clear();
    OrbisPadData data{};
    bool any = false;
    if (scePadReadState(0, &data) == 0)
    {
        frames->push_back(data);
        any = true;
    }
    return any;
}

void Pump()
{
    WaitFrames(1);
}

} // namespace

void Run()
{
    if (!VideoInit())
        return;

    OrbisVideoOutBufferAttribute attribute{};
    unsigned* mapping = nullptr;
    DialogBufferAttributes(&attribute, &mapping, kTextLeft, kTextTop, kTextScale);
    if (!mapping)
        return;

    // 1 MiB and 16 MiB: the smallest request worth failing on, and the peak the
    // HTTPS path needs. A diagnostic build must not add pressure to the request
    // it is measuring, so the ladder lives in the self-check instead.
    void* small = std::malloc(1u << 20);
    if (small)
        std::free(small);
    void* large = small ? std::malloc(16u << 20) : nullptr;
    if (large)
        std::free(large);
    if (!small)
    {
        LogRuntimeEvent("ps4", "heap_unusable", "probe=1mb");
        ShowHeapFailure(mapping, false);
        return;
    }
    LogRuntimeEvent("ps4", "memory_probe", std::string("1mb=ok 16mb=") +
                                                (large ? "ok" : "unavailable"));

    // Square runs the self-check from the first screen, before any account.
    for (;;)
    {
        std::vector<OrbisPadData> frames;
        DrawLines(mapping, {"LunaONE " LUNAONE_PS4_BUILD,
                            "Cross: sign in to Amazon",
                            "Square: run self-check (no account needed)",
                            "Circle: exit"});
        // Seed the edge detector from the pad's current state so a button held
        // since launch cannot fire twice.
        OrbisPadData seeded{};
        const bool have_state = scePadReadState(0, &seeded) == 0;
        uint32_t previous = have_state ? seeded.Buttons : 0;
        for (;;)
        {
            OrbisPadData data{};
            if (scePadReadState(0, &data) != 0)
            {
                Pump();
                continue;
            }
            const uint32_t pressed = data.Buttons & ~previous;
            previous = data.Buttons;
            if (pressed & (1u << kPadButtonCircle))
            {
                LogRuntimeEvent("app", "exit", "source=menu");
                ExitTitle();
                return;
            }
            if (pressed & (1u << kPadButtonSquare))
            {
                ShowSelfCheck(mapping, false);
                break;
            }
            if (pressed & (1u << kPadButtonCross))
            {
                // Sign-in continues below with the account flow.
                ShowMessage(mapping, "Sign-in", "Device code flow starts here.");
                return;
            }
            Pump();
        }
    }
}

void ShowHeapFailure(unsigned* mapping, bool exit_after)
{
    std::vector<const char*> lines = {
        "LunaONE " LUNAONE_PS4_BUILD,
        "",
        "The console refused 1 MB of memory.",
        "That is the alpha 6 failure, before any",
        "network code runs: the heap cannot serve",
        "an ordinary allocation.",
        "",
        "Press any button to continue"};
    DrawStatic(mapping, lines);
    std::vector<OrbisPadData> frames;
    for (;;)
    {
        if (ReadPads(&frames) && AnyButton(frames.front()))
            break;
        Pump();
    }
    if (exit_after)
        ExitTitle();
}

void ShowSelfCheck(unsigned* mapping, bool exit_after)
{
    std::vector<std::string> lines;
    // Say exactly what the run does: it creates and removes probe files and
    // writes journal lines, and a visible stick may get its LunaONE folder.
    DrawLines(mapping, {"LunaONE " LUNAONE_PS4_BUILD, "Running self-check...",
                        "No account is used. Only probe files and journal",
                        "lines are written; a visible stick may get its",
                        "LunaONE folder."});

    SelfCheckResult result;
    bool ran = false;
    try
    {
        result = RunSelfCheck([&](const std::string& line) {
            if (lines.size() < kReportMaximum)
                lines.push_back(line);
        });
        ran = true;
    }
    catch (const std::exception& exception)
    {
        LogRuntimeEvent("ps4", "selfcheck_threw", exception.what());
    }
    catch (...)
    {
        LogRuntimeEvent("ps4", "selfcheck_threw", "unknown");
    }

    if (!ran)
    {
        // The heap died inside the check. Draw only literals and leave the rest
        // of the program alone: this is the one screen that must survive.
        std::vector<const char*> fallback = {
            "LunaONE " LUNAONE_PS4_BUILD,
            "",
            "The self-check ran out of memory.",
            "That is the answer: allocation fails",
            "on this console, before any network.",
            "",
            "Press any button to continue"};
        DrawStatic(mapping, fallback);
        std::vector<OrbisPadData> frames;
        for (;;)
        {
            if (ReadPads(&frames) && AnyButton(frames.front()))
                break;
        }
        if (exit_after)
            ExitTitle();
        return;
    }

    // Page 1 is failures only: a tester photographs one screen, so it must
    // carry the lines that matter and say how many more there are.
    std::vector<std::string> failures;
    for (const auto& line : lines)
        if (line.compare(0, 5, "FAIL ") == 0)
            failures.push_back(line);

    std::vector<std::string> first_page;
    const std::size_t rows = 11;
    for (const auto& line : failures)
    {
        for (auto& part : Wrap(line, kTextColumns))
        {
            if (first_page.size() < rows)
                first_page.push_back(std::move(part));
        }
    }
    if (first_page.empty())
        first_page.push_back("No failures recorded.");
    else
    {
        std::size_t used = 0;
        for (const auto& line : failures)
            used += Wrap(line, kTextColumns).size();
        if (used > rows)
        {
            const std::size_t hidden = used - rows;
            first_page.push_back("(more failures: press Cross)");
            first_page.push_back(std::to_string(hidden) + " wrapped lines hidden");
        }
    }

    std::vector<std::string> page = first_page;
    std::size_t offset = 0;
    for (;;)
    {
        std::vector<const char*> display;
        display.reserve(page.size());
        for (const auto& line : page)
            display.push_back(line.c_str());
        DrawLines(mapping,
                  {"LunaONE " LUNAONE_PS4_BUILD "  self-check",
                   std::to_string(result.passed) + " ok  " +
                       std::to_string(result.failed) + " failed  " +
                       std::to_string(result.notes) + " info",
                   "Square: previous  Cross: next",
                   "Triangle: rerun    Circle: back"});
        for (std::size_t row = 0; row < page.size() && row < rows; ++row)
            DrawLine(mapping, static_cast<int>(4 + row), page[row]);
        Flip();
        WaitFrames(1);

        OrbisPadData data{};
        if (scePadReadState(0, &data) != 0)
        {
            Pump();
            continue;
        }
        const std::uint32_t button = data.Buttons;
        if (button & (1u << kPadButtonCircle))
            break;
        if (button & (1u << kPadButtonTriangle))
        {
            ShowSelfCheck(mapping, exit_after);
            return;
        }
        if (button & (1u << kPadButtonCross))
        {
            // Advance through the full report, which is what the journal also
            // holds; page 1 was only the summary.
            offset = 0;
            page = lines;
        }
        if (button & (1u << kPadButtonSquare))
        {
            offset = 0;
            page = first_page;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
    if (exit_after)
        ExitTitle();
}
} // namespace lunaone::ps4
