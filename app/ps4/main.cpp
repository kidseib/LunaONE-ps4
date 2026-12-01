// SPDX-License-Identifier: GPL-3.0-only
#include "playback.hpp"

#include "core/app_paths.hpp"
#include "core/i18n.hpp"
#include "luna/amazon_auth.hpp"
#include "luna/entitlement_policy.hpp"
#include "luna/recent_games.hpp"

#include <orbis/Net.h>
#include <orbis/NetCtl.h>
#include <orbis/Sysmodule.h>
#include <orbis/SystemService.h>
#include <curl/curl.h>
#include <psa/crypto.h>

#include <cstdlib>
#include <initializer_list>
#include <set>
#include <string_view>

#include "font8x8_basic.h"

namespace
{
using namespace std::chrono_literals;
using namespace lunanx::input;
using namespace lunanx::luna;
using namespace lunaone::ps4;

[[noreturn]] void ExitTitle()
{
    sceSystemServiceLoadExec("exit", nullptr);
    // The system can finish closing the title asynchronously.
    std::this_thread::sleep_for(10s);
    std::_Exit(EXIT_SUCCESS);
}

void Screen(VideoOut& display, std::initializer_list<std::string_view> lines)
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
        int y = 88;
        for (auto line : lines)
        {
            int x = 64;
            for (unsigned char character : line)
            {
                if (x + 16 > VideoOut::Width - 64) break;
                const auto& glyph = font8x8_basic[character < 128 ? character : '?'];
                for (int row = 0; row < 16; ++row)
                    for (int column = 0; column < 16; ++column)
                        if (static_cast<unsigned char>(glyph[row / 2]) & (1u << (column / 2)))
                            pixels[(y + row) * VideoOut::Width + x + column] = 0xfff5f8fc;
                x += 16;
            }
            y += 38;
        }
        display.Present();
        return;
    }
}

std::uint16_t Pressed(Controller& controller, std::uint16_t& previous)
{
    GamepadState pad;
    controller.Read(pad);
    const auto pressed = static_cast<std::uint16_t>(pad.buttons & ~previous);
    previous = pad.buttons;
    return pressed;
}

void WaitForBack(Controller& controller)
{
    GamepadState pad;
    controller.Read(pad);
    auto previous = pad.buttons;
    while (!(Pressed(controller, previous) & kB)) std::this_thread::sleep_for(12ms);
}

std::string ChooseMarket(VideoOut& display, Controller& controller)
{
    const auto& markets = AmazonMarkets();
    std::size_t selected = 0;
    std::uint16_t previous = 0;
    for (;;)
    {
        Screen(display, {"LunaONE", "Choose your Amazon account country", markets[selected].label,
                         "Left / Right: change country    Cross: continue"});
        for (;;)
        {
            const auto buttons = Pressed(controller, previous);
            if (buttons & kA) return markets[selected].code;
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

void Run(VideoOut& display, Controller& controller)
{
    DeviceRegistration registration;
    if (!AmazonAuth::Load(registration))
    {
        const auto market = ChooseMarket(display, controller);
        Screen(display, {"LunaONE", "Requesting an Amazon sign-in code..."});
        registration = AmazonAuth::SignInWithCode(market, [&](const DeviceCodeChallenge& challenge) {
            Screen(display, {"LunaONE", "Open this address on your phone or another browser",
                             challenge.verification_url, "Enter this code", challenge.user_code,
                             "Circle: cancel"});
        }, [&] {
            GamepadState pad;
            controller.Read(pad);
            return (pad.buttons & kB) != 0;
        });
        if (!AmazonAuth::Save(registration))
        {
            try { AmazonAuth::Deregister(registration); } catch (const std::exception&) {}
            throw std::runtime_error("Couldn't save Amazon sign-in");
        }
    }

    lunanx::SetUiLanguage("en");
    CookieJar cookies;
    cookies.SetCookies(registration.cookies);
    LunaClient client(std::move(cookies), std::move(registration));
    Screen(display, {"LunaONE", "Signing in and loading your games..."});
    client.SignIn();
    std::vector<Game> games;
    std::set<std::string> keys;
    for (const auto& shelf : client.FetchShelves())
        for (const auto& game : shelf.games)
            if (IsIncludedInPlan(game, client.Plan()) && InsertGameKeys(keys, game)) games.push_back(game);
    if (games.empty()) throw std::runtime_error("No playable games were found on your Luna account");

    std::size_t selected = 0;
    std::uint16_t previous = 0;
    for (;;)
    {
        const auto position = std::to_string(selected + 1) + " / " + std::to_string(games.size());
        Screen(display, {"LunaONE", position, games[selected].title,
                         "Left / Right: select    Cross: play    Circle: exit"});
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
            if (buttons & kA)
            {
                Screen(display, {"Launching", games[selected].title, "L3 + R3 + R1: stop stream"});
                try { Play(client, games[selected], display, controller, {}); }
                catch (const std::exception& error)
                {
                    Screen(display, {"Luna stream ended", error.what(), "Circle: return to games"});
                    WaitForBack(controller);
                }
                GamepadState pad;
                controller.Read(pad);
                previous = pad.buttons;
                break;
            }
            std::this_thread::sleep_for(12ms);
        }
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
        sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NET);
        sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NETCTL);
        sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_AUDIOOUT);
        sceSysmoduleLoadModule(ORBIS_SYSMODULE_RANDOM);
        if (sceSysmoduleIsLoaded(ORBIS_SYSMODULE_RANDOM) < 0)
            throw std::runtime_error("Couldn't load the PS4 random-number module");
        const int network = sceNetInit();
        if (network < 0 && network != static_cast<int>(0x80410101))
            throw std::runtime_error("Couldn't initialize the PS4 network service");
        const int network_control = sceNetCtlInit();
        if (network_control < 0 && network_control != static_cast<int>(0x80412101))
            throw std::runtime_error("Couldn't initialize PS4 network control");

        if (setenv("LUNAONE_DATA_DIR", "/data/lunaone", 0) != 0)
            throw std::runtime_error("Couldn't set the LunaONE storage path");
        lunanx::PrepareAppStorage();
        const auto tls = psa_crypto_init();
        if (tls != PSA_SUCCESS)
            throw std::runtime_error("Couldn't initialize TLS crypto (" + std::to_string(tls) + ")");
        const auto https = curl_global_init(CURL_GLOBAL_DEFAULT);
        if (https != CURLE_OK)
            throw std::runtime_error("HTTPS init (" + std::to_string(https) + "): " + curl_easy_strerror(https));
        const auto cleanup = std::unique_ptr<void, void (*)(void*)>(
            &display, [](void*) { curl_global_cleanup(); });
        Run(display, controller);
    }
    catch (const std::exception& error)
    {
        Screen(display, {"LunaONE", error.what(), "Circle: exit"});
        WaitForBack(controller);
        ExitTitle();
    }
    ExitTitle();
}
