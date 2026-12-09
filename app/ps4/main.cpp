// SPDX-License-Identifier: GPL-3.0-only
#include "playback.hpp"

#include "core/app_paths.hpp"
#include "core/ascii_text.hpp"
#include "core/i18n.hpp"
#include "core/playback_preferences.hpp"
#include "core/playback_stage.hpp"
#include "core/runtime_journal.hpp"
#include "core/text_wrap.hpp"
#include "luna/amazon_auth.hpp"
#include "luna/entitlement_policy.hpp"
#include "luna/luna_client.hpp"
#include "luna/recent_games.hpp"

#include "diagnostics.hpp"
#include "selfcheck.hpp"
#include "playback_selftest.hpp"

#include <orbis/Net.h>
#include <orbis/NetCtl.h>
#include <orbis/Sysmodule.h>
#include <orbis/SystemService.h>
#include <curl/curl.h>
#include <psa/crypto.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <initializer_list>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "font8x8_basic.h"

namespace
{
using namespace std::chrono_literals;
using namespace lunanx::input;
using namespace lunanx::luna;
using namespace lunaone::ps4;
using lunanx::LogRuntimeEvent;

// The bitmap font is drawn at 128 px from each edge: 71 columns fit.
constexpr std::size_t kScreenColumns = 71;
constexpr int kFirstLineY = 88;
constexpr int kLineHeight = 38;
constexpr std::size_t kMaximumScreenLines = 15;

bool journal_ready = false;

// The console mounts a USB stick here. /mnt/ext0 is the PS4 extended-storage
// format and cannot be written by a homebrew title.
constexpr const char* kUsbRoots[] = {"/mnt/usb0", "/mnt/usb1", "/mnt/usb2"};
constexpr const char* kUsbLogName = "ps4-runtime.log";

[[noreturn]] void ExitTitle()
{
    if (journal_ready)
        lunanx::ShutdownRuntimeJournal();
    sceSystemServiceLoadExec("exit", nullptr);
    // The system can finish closing the title asynchronously.
    std::this_thread::sleep_for(10s);
    std::_Exit(EXIT_SUCCESS);
}

void DrawLines(VideoOut& display, const std::vector<std::string>& lines)
{
    for (int attempt = 0; attempt != 25; ++attempt)
    {
        auto pixels = display.BackBuffer();
        if (pixels.empty())
        {
            std::this_thread::sleep_for(2ms);
            continue;
        }
        std::fill(pixels.begin(), pixels.end(), 0xff111d29);
        int y = kFirstLineY;
        for (std::size_t index = 0; index < lines.size() && index < kMaximumScreenLines; ++index)
        {
            int x = 64;
            for (unsigned char character : lines[index])
            {
                if (x + 16 > VideoOut::Width - 64) break;
                const auto& glyph = font8x8_basic[character < 128 ? character : '?'];
                for (int row = 0; row < 16; ++row)
                    for (int column = 0; column < 16; ++column)
                        if (static_cast<unsigned char>(glyph[row / 2]) & (1u << (column / 2)))
                            pixels[(y + row) * VideoOut::Width + x + column] = 0xfff5f8fc;
                x += 16;
            }
            y += kLineHeight;
        }
        display.Present();
        return;
    }
}

// Drawn without a single allocation: this screen exists for the case where the
// heap cannot give one megabyte, so it must not build strings or vectors to
// appear. Every line is a literal, already within the 71-column limit.
void DrawStatic(VideoOut& display, const char* const* lines, int count)
{
    for (int attempt = 0; attempt != 25; ++attempt)
    {
        auto pixels = display.BackBuffer();
        if (pixels.empty())
        {
            std::this_thread::sleep_for(2ms);
            continue;
        }
        std::fill(pixels.begin(), pixels.end(), 0xff111d29);
        int y = kFirstLineY;
        for (int index = 0; index < count; ++index)
        {
            int x = 64;
            for (const char* text = lines[index]; *text; ++text)
            {
                if (x + 16 > VideoOut::Width - 64) break;
                const auto character = static_cast<unsigned char>(*text);
                const auto& glyph = font8x8_basic[character < 128 ? character : '?'];
                for (int row = 0; row < 16; ++row)
                    for (int column = 0; column < 16; ++column)
                        if (static_cast<unsigned char>(glyph[row / 2]) & (1u << (column / 2)))
                            pixels[(y + row) * VideoOut::Width + x + column] = 0xfff5f8fc;
                x += 16;
            }
            y += kLineHeight;
        }
        display.Present();
        return;
    }
}

// Every line goes through AsciiText and WrapText: the 8x8 font has no accents
// and used to clip long messages at one line.
std::vector<std::string> FormatLines(std::initializer_list<std::string_view> lines)
{
    std::vector<std::string> formatted;
    for (auto line : lines)
        for (auto& part : lunanx::WrapText(lunanx::AsciiText(std::string(line)), kScreenColumns))
            formatted.push_back(part);
    return formatted;
}

void Screen(VideoOut& display, std::initializer_list<std::string_view> lines)
{
    DrawLines(display, FormatLines(lines));
}

std::uint16_t Pressed(Controller& controller, std::uint16_t& previous)
{
    GamepadState pad;
    controller.Read(pad);
    const auto pressed = static_cast<std::uint16_t>(pad.buttons & ~previous);
    previous = pad.buttons;
    return pressed;
}

std::string SaveLogToUsb()
{
    std::string detail;
    if (lunanx::SaveRuntimeJournalToMirror(&detail))
    {
        LogRuntimeEvent("ps4", "usb_log_saved", detail);
        return "Saved: " + lunanx::RuntimeLogMirrorPath();
    }
    LogRuntimeEvent("ps4", "usb_log_save_failed", detail);
    return "USB save failed: " + detail;
}

// A paged message screen. Error text is no longer clipped: Cross pages through
// it, Square retries the USB copy after the stick is inserted, Circle leaves.
void ShowMessage(
    VideoOut& display,
    Controller& controller,
    const std::string& title,
    const std::string& body_text,
    bool exit_after)
{
    const auto title_lines = lunanx::WrapText(lunanx::AsciiText(title), kScreenColumns);
    const auto body = lunanx::WrapText(lunanx::AsciiText(body_text), kScreenColumns);
    // Build label + wrapped title + at most two status lines + footer share the
    // screen with the body. Bound the body so the footer, the only instruction
    // on the screen, is never the line that DrawLines clips.
    const std::size_t reserved = 1 + title_lines.size() + 2 + 1;
    const std::size_t kBodyLines = kMaximumScreenLines > reserved
        ? kMaximumScreenLines - reserved : 1;
    const std::size_t pages =
        std::max<std::size_t>(1, (body.size() + kBodyLines - 1) / kBodyLines);
    std::size_t page = 0;
    std::string status;

    // A button already held when the error happened must not act immediately.
    GamepadState pad;
    controller.Read(pad);
    std::uint16_t previous = pad.buttons;

    for (;;)
    {
        std::vector<std::string> lines;
        lines.push_back(std::string("LunaONE ") + LUNAONE_PS4_BUILD);
        for (const auto& part : title_lines)
            lines.push_back(part);
        for (std::size_t index = page * kBodyLines;
             index < body.size() && index < (page + 1) * kBodyLines; ++index)
            lines.push_back(body[index]);
        if (!status.empty())
            for (auto& part : lunanx::WrapText(lunanx::AsciiText(status), kScreenColumns))
                if (lines.size() < kMaximumScreenLines - 1) lines.push_back(part);
        std::string footer = std::string("Square: save log to USB    Circle: ") +
                             (exit_after ? "exit" : "back");
        if (pages > 1)
            footer = "Cross: next page    " + footer;
        lines.push_back(footer);
        DrawLines(display, lines);

        std::uint16_t pressed = 0;
        while ((pressed = Pressed(controller, previous)) == 0)
            std::this_thread::sleep_for(12ms);

        if (pressed & kB)
            return;
        if ((pressed & kA) && pages > 1)
        {
            page = (page + 1) % pages;
            status.clear();
        }
        else if (pressed & kX)
        {
            status = SaveLogToUsb();
        }
    }
}

// The settings list keeps its French labels, but the first-launch picker shows
// the country in its own language plus the Amazon store it signs in to. The
// 8x8 font is ASCII-only, so native_name is transliterated ("Etats-Unis").
std::string MarketLabel(const AmazonMarket& market)
{
    return lunanx::AsciiText(market.native_name) + " (amazon." + market.domain + ")";
}

// The country picker starts on |initial_code| so a preference or a saved
// account is preselected; a new installation therefore opens on amazon.com.
// Circle returns an empty code: the caller keeps its previous screen and
// writes nothing, so backing out never changes the stored country.
std::string ChooseMarket(VideoOut& display, Controller& controller, const std::string& initial_code)
{
    const auto& markets = AmazonMarkets();
    const std::string current = ResolveMarketCode("", initial_code);
    std::size_t selected = 0;
    for (std::size_t index = 0; index < markets.size(); ++index)
        if (markets[index].code == current)
            selected = index;
    std::uint16_t previous = 0;
    for (;;)
    {
        Screen(display, {"LunaONE", "Choose your Amazon account country",
                         MarketLabel(markets[selected]),
                         "Left / Right: change country    Cross: continue    Circle: back"});
        for (;;)
        {
            const auto buttons = Pressed(controller, previous);
            if (buttons & kA) return markets[selected].code;
            if (buttons & kB) return {};
            if (buttons & kDpadLeft)
            {
                selected = (selected + markets.size() - 1) % markets.size();
                break;
            }
            if (buttons & kDpadRight)
            {
                selected = (selected + 1) % markets.size();
                break;
            }
            std::this_thread::sleep_for(12ms);
        }
    }
}

// Confirms and stores the picker's country and reports whether the player
// chose one. Circle returns false and touches neither the preference nor the
// saved account, so the caller redraws the screen it came from.
bool ChooseAndStoreMarket(VideoOut& display, Controller& controller,
                          const std::string& initial_code, std::string& market)
{
    market = ChooseMarket(display, controller, initial_code);
    if (market.empty())
        return false;
    auto preferences = lunanx::LoadPlaybackPreferences();
    preferences.market = market;
    const bool stored = lunanx::SavePlaybackPreferences(preferences);
    LogRuntimeEvent("ps4", "market_selected",
                    "market=" + market + " saved=" + (stored ? "1" : "0"));
    if (!stored)
        ShowMessage(display, controller, "Couldn't save the Amazon country",
                    "The country applies to this run only. Sign in with it now, "
                    "or choose it again next time.", false);
    return true;
}

void RunSignIn(VideoOut& display, Controller& controller);

// The self-check is drawn entirely from memory: it has to stay readable when
// the filesystem, the journal or the allocator is what failed. Page 1 is the
// summary (the failing lines only); the following pages are the full log.
void ShowSelfCheck(VideoOut& display, Controller& controller, bool exit_after)
{
    constexpr std::size_t kBodyLines = kMaximumScreenLines - 2;
    std::vector<std::string> live;
    live.reserve(kBodyLines);
    const auto progress = [&](const std::string& line)
    {
        for (const auto& part : lunanx::WrapText(line, kScreenColumns))
        {
            if (live.size() == kBodyLines - 1) live.erase(live.begin());
            live.push_back(part);
        }
        std::vector<std::string> lines;
        lines.push_back(std::string("LunaONE ") + LUNAONE_PS4_BUILD + " self-check");
        for (const auto& part : live) lines.push_back(part);
        lines.push_back("Running... a full run can take a minute");
        DrawLines(display, lines);
    };

    for (;;)
    {
        // Say exactly what the run does: it creates and removes probe files and
        // writes journal lines, and a visible stick may get its LunaONE folder.
        Screen(display, {"LunaONE " LUNAONE_PS4_BUILD, "Running self-check...",
                         "No account is used. Only probe files and journal",
                         "lines are written; a visible stick may get its",
                         "LunaONE folder."});
        live.clear();
        SelfCheckResult result;
        std::vector<std::string> displayed;
        std::vector<std::string> failures;
        try
        {
            result = RunSelfCheck(progress);
            // Staged local playback checks - clock, renderer, both decoders and
            // audio - with no Amazon account involved. They run after the
            // network probes so a decoder fault cannot hide the rest, and they
            // feed the same report the screen already pages through.
            if (auto playback = RunPlaybackSelfTest(display, progress); !playback.lines.empty())
            {
                result.passed += playback.passed;
                result.failed += playback.failed;
                result.notes += playback.notes;
                result.lines.insert(result.lines.end(), playback.lines.begin(), playback.lines.end());
            }
            // The report keeps full lines (the end of a network line carries
            // err=, ip= and errno=); wrapping belongs to the viewer.
            for (const auto& line : result.lines)
            {
                const auto parts = lunanx::WrapText(line, kScreenColumns);
                displayed.insert(displayed.end(), parts.begin(), parts.end());
                if (line.rfind("FAIL", 0) == 0)
                    failures.insert(failures.end(), parts.begin(), parts.end());
            }
        }
        catch (...)
        {
            // The heap the check measures can fail inside the check itself.
            static const char* const kOutOfMemory[] = {
                "LunaONE " LUNAONE_PS4_BUILD,
                "",
                "The self-check ran out of memory.",
                "That is the answer: allocation fails",
                "on this console, before any network.",
                "",
                "Press any button to continue"};
            DrawStatic(display, kOutOfMemory,
                       static_cast<int>(sizeof(kOutOfMemory) / sizeof(kOutOfMemory[0])));
            GamepadState pad;
            controller.Read(pad);
            std::uint16_t held = pad.buttons;
            std::uint16_t pressed = 0;
            while ((pressed = Pressed(controller, held)) == 0)
                std::this_thread::sleep_for(12ms);
            if (exit_after)
                ExitTitle();
            return;
        }
        const std::size_t body_pages = std::max<std::size_t>(
            1, (displayed.size() + kBodyLines - 1) / kBodyLines);
        const std::size_t pages = body_pages + 1;
        std::size_t page = 0;

        GamepadState pad;
        controller.Read(pad);
        std::uint16_t previous = pad.buttons;
        for (;;)
        {
            std::vector<std::string> lines;
            lines.push_back("Self-check  ok " + std::to_string(result.passed) +
                            "  fail " + std::to_string(result.failed) +
                            "  info " + std::to_string(result.notes));
            if (page == 0)
            {
                const std::size_t limit = kBodyLines - 1;
                const std::size_t shown = std::min(failures.size(), limit);
                if (failures.empty())
                    lines.push_back("No failures recorded.");
                else
                    for (std::size_t index = 0; index < shown; ++index)
                        lines.push_back(failures[index]);
                // Never let page 1 look complete when it is not, and say where
                // the rest is: Cross shows the full report, not a second
                // failure page.
                if (failures.size() > shown)
                    lines.push_back("(" + std::to_string(failures.size() - shown) +
                                    " more failure lines; Cross shows the report)");
            }
            else
            {
                const std::size_t first = (page - 1) * kBodyLines;
                for (std::size_t index = first;
                     index < displayed.size() && index < first + kBodyLines; ++index)
                    lines.push_back(displayed[index]);
            }
            lines.push_back(
                "Cross: next  Square: prev  Triangle: rerun  Circle: " +
                std::string(exit_after ? "exit" : "back"));
            DrawLines(display, lines);

            std::uint16_t pressed = 0;
            while ((pressed = Pressed(controller, previous)) == 0)
                std::this_thread::sleep_for(12ms);
            if (pressed & kB)
            {
                if (exit_after) ExitTitle();
                return;
            }
            if (pressed & kA)
                page = (page + 1) % pages;
            else if (pressed & kX)
                page = (page + pages - 1) % pages;
            else if (pressed & kY)
                break;
        }
    }
}

// Runs when a 1 MiB allocation failed at boot. The full self-check builds
// strings and containers, so it is offered rather than forced, and a failure
// inside it is caught: this screen has to stay readable whatever the heap does.
[[noreturn]] void ShowHeapFailure(VideoOut& display, Controller& controller)
{
    static const char* const kLines[] = {
        "LunaONE " LUNAONE_PS4_BUILD,
        "",
        "The heap could not give 1 MB.",
        "Amazon sign-in would fail with curl 27.",
        "",
        "Cross: run the self-check anyway",
        "Circle: exit"};
    for (;;)
    {
        DrawStatic(display, kLines, static_cast<int>(sizeof(kLines) / sizeof(kLines[0])));

        GamepadState pad;
        controller.Read(pad);
        std::uint16_t previous = pad.buttons;
        std::uint16_t pressed = 0;
        while ((pressed = Pressed(controller, previous)) == 0)
            std::this_thread::sleep_for(12ms);
        if (pressed & kB)
            ExitTitle();
        if (pressed & kA)
        {
            try
            {
                ShowSelfCheck(display, controller, true);
            }
            catch (...)
            {
                // Redraw this screen: it is the only one that cannot fail.
            }
        }
    }
}

// One screen before any account work. The self-check is reachable without an
// account, a writable directory or a working network, which is the whole point
// of a diagnostic build. Triangle changes the stored Amazon country, so a
// mistake made before sign-in is fixable without reinstalling.
void Run(VideoOut& display, Controller& controller)
{
    for (;;)
    {
        // A button still held when the self-check returns must not re-enter it:
        // the state is seeded from the pad before the screen is drawn.
        GamepadState pad;
        controller.Read(pad);
        std::uint16_t previous = pad.buttons;
        // A stored account has its own screen where the country can be
        // changed; before any account exists the first screen offers it, and
        // the default is the United States.
        DeviceRegistration existing;
        const bool has_account = AmazonAuth::Load(existing);
        std::vector<std::string> menu = {"LunaONE " LUNAONE_PS4_BUILD,
                                         "Cross: sign in to Amazon",
                                         "Square: run self-check (no account needed)"};
        if (has_account)
            menu.push_back("A saved account is stored: Cross uses it");
        else
            menu.push_back("Triangle: choose Amazon country");
        menu.push_back("Circle: exit");
        DrawLines(display, menu);
        std::uint16_t pressed = 0;
        while ((pressed = Pressed(controller, previous)) == 0)
            std::this_thread::sleep_for(12ms);
        if (pressed & kB)
            return;
        if (pressed & kX)
        {
            ShowSelfCheck(display, controller, false);
            continue;
        }
        if ((pressed & kY) && !has_account)
        {
            auto preferences = lunanx::LoadPlaybackPreferences();
            std::string market;
            // Circle in the picker returns here without saving anything.
            ChooseAndStoreMarket(display, controller, preferences.market, market);
            continue;
        }
        if (pressed & kA)
        {
            RunSignIn(display, controller);
            // Sign-in returns here on Circle, cancellation or expiry, so the
            // player can retry or leave without the app stopping.
            continue;
        }
    }
}

void RunSignIn(VideoOut& display, Controller& controller)
{
    // The UI and every auth message are English; set it before the first error
    // so a refused sign-in is not reported in the previous language.
    lunanx::SetUiLanguage("en");
    // Every failure below returns to a screen the player can act on: the saved
    // account, the country picker or the first screen. The saved device is only
    // overwritten once a replacement sign-in has been approved and saved, so a
    // cancelled or failed country change never destroys a working account.
    for (;;)
    {
        auto preferences = lunanx::LoadPlaybackPreferences();
        DeviceRegistration registration;
        bool saved = AmazonAuth::Load(registration);
        std::string market;
        bool use_saved = saved;
        if (saved)
        {
            for (;;)
            {
                Screen(display, {"LunaONE " LUNAONE_PS4_BUILD,
                                 "Saved account: " + MarketLabel(FindAmazonMarket(registration.market_code)),
                                 "Cross: use this account    Triangle: change country",
                                 "Circle: back"});
                GamepadState pad;
                controller.Read(pad);
                std::uint16_t previous = pad.buttons;
                bool decided = false;
                while (!decided)
                {
                    const auto buttons = Pressed(controller, previous);
                    if (buttons & kB) return;
                    if (buttons & kA)
                    {
                        use_saved = true;
                        decided = true;
                    }
                    else if (buttons & kY)
                    {
                        // The picker starts on the account's own country;
                        // Circle comes back here without erasing anything.
                        if (ChooseAndStoreMarket(display, controller,
                                ResolveMarketCode(registration.market_code, preferences.market), market))
                        {
                            use_saved = false;
                            decided = true;
                        }
                        break;
                    }
                    std::this_thread::sleep_for(12ms);
                }
                if (decided)
                    break;
            }
        }
        if (!use_saved)
        {
            if (market.empty())
            {
                // No account yet, or the saved device was refused: choose a
                // country. Circle returns to the saved account (untouched) or
                // to the first screen when nothing is stored.
                if (!ChooseAndStoreMarket(display, controller, preferences.market, market))
                {
                    if (saved)
                        continue;
                    return;
                }
            }
            Screen(display, {"LunaONE", "Requesting an Amazon sign-in code..."});
            std::string activation_code;
            std::string activation_url;
            int activation_lifetime = 600;
            try
            {
                registration = AmazonAuth::SignInWithCode(market,
                    [&](const DeviceCodeChallenge& challenge)
                    {
                        activation_code = challenge.user_code;
                        activation_url = challenge.verification_url;
                        activation_lifetime = challenge.expires_in_seconds;
                        const int minutes = std::max(1, (challenge.expires_in_seconds + 59) / 60);
                        LogRuntimeEvent("ps4", "device_code_received",
                                        "market=" + market + " expires_min=" + std::to_string(minutes));
                        Screen(display, {"LunaONE", "1. On a phone or PC, open", activation_url,
                                         "2. Enter this code", activation_code,
                                         "Waiting for approval - expires in " + std::to_string(minutes) + " min",
                                         "Circle: cancel"});
                    },
                    [&]
                    {
                        GamepadState pad;
                        controller.Read(pad);
                        return (pad.buttons & kB) != 0;
                    },
                    [&](int poll_attempt, int seconds_left)
                    {
                        if (activation_code.empty())
                            return;
                        // Polling starts as soon as the code appears; show that it
                        // is alive with elapsed time, attempts and time left, so a
                        // stall is visible on the console instead of a frozen screen.
                        const int minutes = std::max(0, (seconds_left + 59) / 60);
                        const int elapsed = std::max(0, activation_lifetime - seconds_left);
                        Screen(display, {"LunaONE", "1. On a phone or PC, open", activation_url,
                                         "2. Enter this code", activation_code,
                                         "Checking approval - " + std::to_string(elapsed) +
                                             " s elapsed, attempt " + std::to_string(poll_attempt),
                                         std::to_string(minutes) + " min left - Circle: cancel"});
                    });
            }
            catch (const std::exception& error)
            {
                // Cancellation, expiry and a refused request are retryable: the
                // reason stays on screen and the saved account is untouched.
                // The exception text can carry server-provided text, so the
                // journal records only the fixed classification; the auth loop
                // already logs the sanitized poll outcome that caused this.
                LogRuntimeEvent("ps4", "device_signin_failed", "reason=sign_in_failed");
                ShowMessage(display, controller, "Amazon sign-in did not complete",
                            error.what(), false);
                if (saved)
                    continue;
                market.clear();
                continue;
            }
            if (!AmazonAuth::Save(registration))
            {
                try { AmazonAuth::Deregister(registration); } catch (const std::exception&) {}
                ShowMessage(display, controller, "Couldn't save the Amazon sign-in",
                            "Amazon approved the device but the console could not write the "
                            "account. Free some space and try again.", false);
                market.clear();
                continue;
            }
            // The device is usable from here: a refusal during the Luna
            // sign-in must recover like any other stored account.
            saved = true;
            LogRuntimeEvent("ps4", "device_signin_saved", "market=" + registration.market_code);
        }

        const std::string market_code = registration.market_code;
        lunanx::SetUiLanguage("en");
        CookieJar cookies;
        cookies.SetCookies(registration.cookies);
        LunaClient client(std::move(cookies), std::move(registration));
        Screen(display, {"LunaONE", "Signing in and loading your games..."});
        LogRuntimeEvent("ps4", "account_signin_start", "market=" + market_code);
        try
        {
            client.SignIn();
        }
        catch (const SignInRequired&)
        {
            // A saved device Amazon no longer accepts is not an application
            // fault: erase it and let the player pick a country and sign in.
            if (!saved)
                throw;
            AmazonAuth::Erase();
            LogRuntimeEvent("ps4", "saved_signin_rejected");
            ShowMessage(display, controller, "The saved Amazon sign-in has expired",
                        "Choose your country and sign in again. Nothing else was changed.", false);
            continue;
        }
        LogRuntimeEvent("ps4", "account_signin_ok");
        std::vector<Game> games;
        std::set<std::string> keys;
        for (const auto& shelf : client.FetchShelves())
            for (const auto& game : shelf.games)
                if (IsIncludedInPlan(game, client.Plan()) && InsertGameKeys(keys, game)) games.push_back(game);
        LogRuntimeEvent("ps4", "catalog_received", "games=" + std::to_string(games.size()));
        if (games.empty())
            throw std::runtime_error(
                "No playable games were found on this Luna account. Check that the account "
                "has Luna in " + MarketLabel(FindAmazonMarket(market_code)) +
                ". Triangle on the sign-in screen changes the country.");

        std::size_t selected = 0;
        std::uint16_t previous = 0;
        auto settings = lunanx::LoadPlaybackPreferences();
        for (;;)
        {
            const auto position = std::to_string(selected + 1) + " / " + std::to_string(games.size());
            Screen(display, {"LunaONE", position, games[selected].title,
                             "Left / Right: select    Cross: play    Circle: back",
                             settings.audio ? "Triangle: mute game audio" : "Triangle: enable game audio",
                             std::string("Square: decoder ") + DecoderModeLabel(settings.decoder)});
            for (;;)
            {
                const auto buttons = Pressed(controller, previous);
                if (buttons & kB) return;
                if (buttons & kDpadLeft)
                {
                    selected = (selected + games.size() - 1) % games.size();
                    break;
                }
                if (buttons & kDpadRight)
                {
                    selected = (selected + 1) % games.size();
                    break;
                }
                if (buttons & kY)
                {
                    auto changed = settings;
                    changed.audio = !changed.audio;
                    if (lunanx::SavePlaybackPreferences(changed))
                        settings = std::move(changed);
                    else
                    {
                        LogRuntimeEvent("ps4", "audio_setting_save_failed");
                        ShowMessage(display, controller, "Couldn't save the audio setting",
                                    "The audio setting was not written to the LunaONE folder.", false);
                        previous = 0;
                    }
                    break;
                }
                if (buttons & kX)
                {
                    // Diagnostic mode selectable without leaving the console:
                    // automatic (hardware, software fallback), hardware only,
                    // software only. Software never calls libSceVideodec2, so a
                    // console whose hardware path is the fault can still play.
                    auto changed = settings;
                    changed.decoder = changed.decoder == lunanx::PlaybackDecoder::Automatic ? lunanx::PlaybackDecoder::Hardware :
                                      changed.decoder == lunanx::PlaybackDecoder::Hardware ? lunanx::PlaybackDecoder::Software :
                                                                                            lunanx::PlaybackDecoder::Automatic;
                    if (lunanx::SavePlaybackPreferences(changed))
                    {
                        settings = std::move(changed);
                        LogRuntimeEvent("ps4", "decoder_setting",
                            std::string("decoder=") + DecoderModeLabel(settings.decoder));
                    }
                    else
                    {
                        LogRuntimeEvent("ps4", "decoder_setting_save_failed");
                        ShowMessage(display, controller, "Couldn't save the decoder setting",
                                    "The decoder setting was not written to the LunaONE folder.", false);
                        previous = 0;
                    }
                    break;
                }
                if (buttons & kA)
                {
                    Screen(display, {"Launching", games[selected].title, "L3 + R3 + R1: stop stream"});
                    try { Play(client, games[selected], display, controller, {}); }
                    catch (const std::exception& error)
                    {
                        LogRuntimeEvent("ps4", "playback_failed", error.what());
                        ShowMessage(display, controller, "Luna stream ended", error.what(), false);
                    }
                    GamepadState pad;
                    controller.Read(pad);
                    previous = pad.buttons;
                    break;
                }
                std::this_thread::sleep_for(12ms);
            }
        }
        return;
    }
}
}

int main()
{
    VideoOut display;
    if (!display.Open()) ExitTitle();
    Controller controller;
    std::uint32_t user_service_priority = 0x2ff;
    const int user = sceUserServiceInitialize(&user_service_priority);
    if ((user < 0 && user != static_cast<int>(ORBIS_USER_SERVICE_ERROR_ALREADY_INITIALIZED)) ||
        controller.Open() < 0)
    {
        Screen(display, {"LunaONE", "Couldn't open the DualShock 4 controller"});
        std::this_thread::sleep_for(4s);
        ExitTitle();
    }

    try
    {
        if (setenv("LUNAONE_DATA_DIR", "/data/lunaone", 0) != 0)
            throw std::runtime_error("Couldn't set the LunaONE storage path");
        lunanx::PrepareAppStorage();
        // The private directory is 0700 because it holds the Amazon device
        // token, and another title cannot open it (the user's FTP and file
        // manager failed on it). The readable copy holds the same redacted
        // journal lines only, so a folder browser can collect it.
        std::string readable_detail;
        const bool readable =
            lunanx::EnableReadableRuntimeLog("/data/lunaone-public", &readable_detail);
        lunanx::InitializeRuntimeJournal(LUNAONE_PS4_BUILD);
        journal_ready = true;
        lunanx::SetPlaybackBuildIdentity(LUNAONE_PS4_BUILD);
        // A marker left behind means the previous run died inside playback
        // without unwinding. Name the step, and if it was decoder
        // initialization move this install to software decoding: the console
        // must be playable after the crash that Alpha 11 ended on, without a
        // menu the tester cannot reach.
        {
            const auto recovery = lunanx::ConsumePlaybackCrash();
            if (!recovery.stage.empty())
            {
                LogRuntimeEvent("ps4", "playback_crash_recovered",
                    "stage=" + recovery.stage + " count=" + std::to_string(recovery.consecutive));
                if (lunanx::IsDecoderInitStage(recovery.stage))
                {
                    auto preferences = lunanx::LoadPlaybackPreferences();
                    if (preferences.decoder != lunanx::PlaybackDecoder::Software)
                    {
                        preferences.decoder = lunanx::PlaybackDecoder::Software;
                        const bool saved = lunanx::SavePlaybackPreferences(preferences);
                        LogRuntimeEvent("ps4", "playback_safe_mode", "decoder=software stage=" +
                            recovery.stage + " saved=" + std::to_string(saved ? 1 : 0));
                    }
                }
            }
        }
        LogRuntimeEvent("ps4", readable ? "readable_log_ready" : "readable_log_unavailable",
                        readable_detail);

        // The stick is probed before any network call, so every later line is
        // already on it when the console fails.
        std::string mirror_detail;
        bool mirrored = false;
        try
        {
            mirrored = lunanx::EnableRuntimeLogMirror(
                {kUsbRoots[0], kUsbRoots[1], kUsbRoots[2]}, kUsbLogName, &mirror_detail);
        }
        catch (const std::exception& error)
        {
            // A stick problem must never decide whether the app starts.
            mirror_detail = error.what();
        }
        LogRuntimeEvent("ps4", mirrored ? "usb_log_ready" : "usb_log_unavailable", mirror_detail);
        LogRuntimeEvent("ps4", "storage_display_controller_ready");
        LogMemoryProbes();

        sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NET);
        sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NETCTL);
        sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_AUDIOOUT);
        sceSysmoduleLoadModule(ORBIS_SYSMODULE_RANDOM);
        // The header documents 0 for a loaded module and a negative error code
        // otherwise, so "< 0" caught the usual failure but discarded the code
        // and ignored a positive result. Any non-zero answer now stops boot,
        // and the self-check prints the code.
        if (sceSysmoduleIsLoaded(ORBIS_SYSMODULE_RANDOM) != 0)
            throw std::runtime_error("Couldn't load the PS4 random-number module");
        const int network = sceNetInit();
        LogRuntimeEvent("ps4", "net_init", "code=" + std::to_string(network));
        if (network < 0 && network != static_cast<int>(0x80410101))
            throw std::runtime_error("Couldn't initialize the PS4 network service");
        const int network_control = sceNetCtlInit();
        LogRuntimeEvent("ps4", "netctl_init", "code=" + std::to_string(network_control));
        if (network_control < 0 && network_control != static_cast<int>(0x80412101))
            throw std::runtime_error("Couldn't initialize PS4 network control");
        // The local IP is only readable once network control is initialized.
        LogBootEnvironment();

        const auto tls = psa_crypto_init();
        LogRuntimeEvent("ps4", "tls_init", "code=" + std::to_string(tls));
        if (tls != PSA_SUCCESS)
            throw std::runtime_error("Couldn't initialize TLS crypto (" + std::to_string(tls) + ")");
        const auto https = curl_global_init(CURL_GLOBAL_DEFAULT);
        LogRuntimeEvent("ps4", "https_init", "code=" + std::to_string(https));
        if (https != CURLE_OK)
            throw std::runtime_error("HTTPS init (" + std::to_string(https) + "): " + curl_easy_strerror(https));
        const auto cleanup = std::unique_ptr<void, void (*)(void*)>(
            &display, [](void*) { curl_global_cleanup(); });
        // A heap that cannot serve one modest block cannot do anything else:
        // say so on a screen that needs no allocation, and offer the check.
        if (!HeapLooksUsable())
        {
            LogRuntimeEvent("ps4", "heap_unusable");
            ShowHeapFailure(display, controller);
        }
        Run(display, controller);
    }
    catch (const std::exception& error)
    {
        if (journal_ready)
            LogRuntimeEvent("ps4", "application_error", error.what());
        ShowMessage(display, controller, "LunaONE stopped", error.what(), true);
        ExitTitle();
    }
    ExitTitle();
}
