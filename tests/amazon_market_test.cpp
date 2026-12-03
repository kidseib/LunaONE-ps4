// SPDX-License-Identifier: GPL-3.0-only
// The country a sign-in uses, and the endpoints that follow from it. Alpha 9
// defaulted to the first entry of AmazonMarkets() (France) and fell back to it
// for any unknown value, so a fresh US install registered on amazon.fr. These
// checks fail if that order ever decides the default again.
#include "luna/amazon_auth.hpp"
#include "luna/device_code_policy.hpp"
#include "luna/device_code_pacing.hpp"
#include "core/http_client.hpp"
#include "core/i18n.hpp"

#include <jansson.h>

#include <cassert>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
using namespace lunanx;
std::deque<HttpResponse> replies;
std::vector<std::string> urls;
int pair_lifetime = 30;
int pair_interval = 1;
int creates = 0, polls = 0, progress = 0;

HttpResponse Pair()
{
    return {200, "{\"public_code\":\"ABCDE\",\"private_code\":\"test-private\",\"expires_in\":" +
                 std::to_string(pair_lifetime) + ",\"polling_interval_in_seconds\":" +
                 std::to_string(pair_interval) + "}", {}};
}
HttpResponse Success()
{
    return {200, R"({"response":{"success":{"tokens":{"bearer":{"refresh_token":"test-refresh"},"website_cookies":[{"Name":"session-id","Value":"test-cookie","Path":"/"}]},"extensions":{"customer_info":{"given_name":"Test"}}}}})", {}};
}
void MustFail(const std::function<void()>& call)
{
    bool failed = false;
    try { call(); } catch (const std::runtime_error&) { failed = true; }
    assert(failed);
}
}

namespace lunanx
{
const std::string& AppHomePath()
{
    static const std::string path = [] {
        const auto directory = std::filesystem::temp_directory_path() /
                               ("lunaone-market-" + std::to_string(std::rand()));
        std::filesystem::create_directories(directory);
        return directory.string();
    }();
    return path;
}
void PrepareAppStorage() { std::filesystem::create_directories(AppHomePath()); }
void LogRuntimeEvent(const std::string& category, const std::string& name, const std::string& detail)
{
    // Diagnostics may name the market and hosts, never a code or a token.
    assert(detail.find("test-private") == std::string::npos);
    assert(detail.find("test-refresh") == std::string::npos);
    assert(detail.find("test-cookie") == std::string::npos);
    assert(detail.find("ABCDE") == std::string::npos);
    // Auth detail persists on PS4, and the readable journal rejects URLs.
    assert(detail.find("://") == std::string::npos);
    (void)category;
    (void)name;
}
HttpResponse HttpClient::Request(const std::string& method, const std::string& url,
    const std::string&, const std::vector<std::string>&, const std::string& body, long, long) const
{
    (void)method;
    (void)body;
    urls.push_back(url);
    if (url.ends_with("/create/codepair"))
    {
        ++creates;
        return Pair();
    }
    if (url.ends_with("/auth/register"))
    {
        ++polls;
        assert(!replies.empty());
        auto response = replies.front();
        replies.pop_front();
        return response;
    }
    if (url.ends_with("/auth/token"))
        return {200, R"({"access_token":"test-access"})", {}};
    if (url.ends_with("/auth/deregister"))
        return {200, "{}", {}};
    if (url.ends_with("/ap/exchangetoken/cookies"))
        return {200, R"({"response":{"tokens":{"cookies":{".amazon.com":[{"Name":"session-id","Value":"test-cookie","Path":"/"}]}}}})", {}};
    throw std::runtime_error("unexpected URL " + url);
}
HttpResponse HttpClient::Post(const std::string& url, const std::string& agent,
    const std::vector<std::string>& headers, const std::string& body) const
{
    return Request("POST", url, agent, headers, body);
}
}

int main()
{
    using namespace lunanx::luna;
    lunanx::SetUiLanguage("en");

    // A fresh installation, and any unknown value, is the United States.
    assert(DefaultAmazonMarket().code == "com");
    assert(DefaultAmazonMarket().domain == "com" && DefaultAmazonMarket().identity_code == "com");
    assert(FindAmazonMarket("").code == "com");
    assert(FindAmazonMarket("zz").code == "com");
    assert(FindAmazonMarket("fr").code == "fr");

    // Saved device, then saved preference, then the default: switching country
    // without reinstalling keeps the account that is actually stored.
    assert(ResolveMarketCode("", "") == "com");
    assert(ResolveMarketCode("", "ca") == "ca");
    assert(ResolveMarketCode("fr", "ca") == "fr");
    assert(ResolveMarketCode("", "zz") == "com");
    assert(ResolveMarketCode("zz", "de") == "de");

    // Every market is complete: a missing identity host would send sign-in to
    // api.amazon.<empty> on a real console.
    for (const auto& market : AmazonMarkets())
    {
        assert(!market.code.empty() && !market.domain.empty());
        assert(!market.identity_code.empty() && !market.marketplace_id.empty());
        assert(market.country.size() == 2 && !market.locale.empty());
    }
    assert(AmazonMarkets().size() == 14);

    // A US sign-in: codepair and registration on api.amazon.com, the activation
    // page on www.amazon.com, and cookies for .amazon.com. Approval is queued
    // before the first poll, which happens one second after the code pair.
    replies = {Success()};
    auto registration = AmazonAuth::SignInWithCode("com",
        [](const DeviceCodeChallenge& challenge) {
            assert(challenge.user_code == "ABCDE");
            assert(challenge.verification_url == "https://www.amazon.com/code");
            assert(challenge.expires_in_seconds == 30);
        },
        [] { return false; },
        [](int attempt, int seconds_left) {
            ++progress;
            assert(attempt >= 1 && seconds_left >= 0);
        },
        [](int) {});
    assert(registration.market_code == "com");
    assert(registration.refresh_token == "test-refresh");
    assert(registration.cookies.front().domain == ".amazon.com");
    assert(creates == 1 && polls == 1 && progress >= 1);
    assert(urls[0] == "https://api.amazon.com/auth/create/codepair");
    assert(urls[1] == "https://api.amazon.com/auth/register");

    // Refreshing and deregistering stay on the same store and identity host.
    urls.clear();
    const auto cookies = AmazonAuth::RefreshCookies(registration);
    assert(cookies.size() == 1 && urls.size() == 1);
    assert(urls[0] == "https://www.amazon.com/ap/exchangetoken/cookies");
    urls.clear();
    AmazonAuth::Deregister(registration);
    assert(urls.size() == 2);
    assert(urls[0] == "https://api.amazon.com/auth/token");
    assert(urls[1] == "https://api.amazon.com/auth/deregister");

    // Token persistence: what Save writes is what Load reads, and the market
    // survives the round trip; Erase removes the copy.
    assert(AmazonAuth::Save(registration));
    DeviceRegistration loaded;
    assert(AmazonAuth::Load(loaded));
    assert(loaded.market_code == "com" && loaded.refresh_token == "test-refresh");
    assert(loaded.device_serial == registration.device_serial);
    assert(loaded.cookies.size() == registration.cookies.size());
    AmazonAuth::Erase();
    DeviceRegistration gone;
    assert(!AmazonAuth::Load(gone));
    assert(!std::filesystem::exists(AmazonAuth::StoragePath()));

    // A different market keeps its own store while using the shared identity
    // host, exactly as the European accounts already do.
    replies = {{401, R"({"response":{"error":{"code":"Unauthorized"}}})", {}}, Success()};
    auto dutch = AmazonAuth::SignInWithCode("nl", [](const DeviceCodeChallenge& challenge) {
        assert(challenge.verification_url == "https://www.amazon.de/code");
    }, [] { return false; });
    assert(dutch.market_code == "nl" && dutch.cookies.front().domain == ".amazon.nl");

    // The polling classifier the loop uses: pending, retry and rejection must
    // not be confused on a console where each one needs a different action.
    using Result = DeviceCodePollResult;
    assert(ClassifyDeviceCodePoll(200, "", true) == Result::Success);
    assert(ClassifyDeviceCodePoll(401, "Unauthorized", false) == Result::Pending);
    assert(ClassifyDeviceCodePoll(429, "", false) == Result::Retry);
    assert(ClassifyDeviceCodePoll(400, "slow_down", false) == Result::Retry);
    assert(ClassifyDeviceCodePoll(503, "", false) == Result::Retry);
    assert(ClassifyDeviceCodePoll(403, "Unauthorized", false) == Result::Rejected);

    // The real sign-in orchestration with no clock and no wall time: the
    // challenge is displayed, the first poll is immediate, then a 60 s interval
    // is crossed as 600 injected ticks and the approved poll returns the
    // registration. This is the alpha 10 execution path: its wait's deadline
    // was never reached, so this path must not consult a clock at all.
    replies = {{401, R"({"response":{"error":{"code":"Unauthorized"}}})", {}}, Success()};
    pair_lifetime = 180;
    pair_interval = 60;
    polls = 0;
    creates = 0;
    int ticks = 0;
    bool displayed = false;
    std::vector<std::pair<int, int>> checks;
    auto frozen = AmazonAuth::SignInWithCode("com",
        [&](const DeviceCodeChallenge& challenge) {
            displayed = true;
            assert(challenge.user_code == "ABCDE");
            assert(challenge.verification_url == "https://www.amazon.com/code");
        },
        [] { return false; },
        [&](int attempt, int seconds_left) {
            assert(displayed);
            assert(attempt >= 1 && attempt <= 2);
            assert(seconds_left >= 0);
            checks.emplace_back(attempt, seconds_left);
        },
        [&](int milliseconds) {
            assert(milliseconds == kPollTickMilliseconds);
            ++ticks;
        });
    assert(frozen.market_code == "com");
    assert(creates == 1 && polls == 2 && ticks == 600);
    // One progress line per poll plus the once-a-second countdown during the
    // wait: the screen keeps moving even while no request is in flight.
    assert(checks.size() > 2);
    assert(checks.front().first == 1 && checks.back().first == 2);
    assert(checks.back().second == 120);

    // An expired code makes its immediate poll (pending), then ends with the
    // message that tells the player what to do; it does not poll again.
    replies = {{401, R"({"response":{"error":{"code":"Unauthorized"}}})", {}}};
    pair_lifetime = 1;
    polls = 0;
    bool expired = false;
    try
    {
        AmazonAuth::SignInWithCode("com", [](const DeviceCodeChallenge&) {}, [] { return false; });
    }
    catch (const std::runtime_error& error)
    {
        const std::string message = error.what();
        expired = message.find("expired") != std::string::npos &&
                  message.find("choose it") != std::string::npos;
    }
    assert(expired && polls == 1);

    // Cancelling before the request reaches Amazon says so and asks nothing;
    // the console returns to the country picker instead of stopping.
    creates = 0;
    bool cancelled = false;
    try
    {
        AmazonAuth::SignInWithCode("com", [](const DeviceCodeChallenge&) {}, [] { return true; });
    }
    catch (const std::runtime_error& error)
    {
        cancelled = std::string(error.what()).find("cancelled") != std::string::npos;
    }
    assert(cancelled && creates == 0);

    std::cout << "Amazon market: default, switching, endpoints and persistence passed\n";
}
