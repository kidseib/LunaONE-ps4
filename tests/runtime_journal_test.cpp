// SPDX-License-Identifier: GPL-3.0-only
// The journal is the only evidence a failed console run leaves behind, so the
// rules that keep secrets out of it are tested, not assumed.

#include "core/runtime_journal.hpp"

#include <cassert>
#include <string>

int main()
{
    using namespace lunanx;

    // The PS4 journal keeps details for the locally assembled auth fields; a
    // category outside this list loses them, which is what made Alpha 11's poll
    // lines evidence-free on a console until this policy was made explicit.
    assert(RuntimeJournalPersistsDetail("ps4"));
    assert(RuntimeJournalPersistsDetail("http"));
    assert(RuntimeJournalPersistsDetail("auth"));
    assert(!RuntimeJournalPersistsDetail("luna"));
    assert(!RuntimeJournalPersistsDetail(""));

    // Signed query parameters are dropped: only scheme, host and path remain.
    assert(SanitizeRuntimeUrl(
               "https://api.amazon.com/auth/create/codepair?token=secret&x=1") ==
           "https://api.amazon.com/auth/create/codepair");
    assert(SanitizeRuntimeUrl("https://luna.amazon.com/gameSession?job=abc") ==
           "https://luna.amazon.com/gameSession");

    // A URL without a query is unchanged, so the path stays useful.
    assert(SanitizeRuntimeUrl("https://api.amazon.com/auth/O2/token") ==
           "https://api.amazon.com/auth/O2/token");

    // Input that is not a full URL is only stripped of control characters.
    assert(SanitizeRuntimeUrl("device_code 1234") == "device_code 1234");
    assert(SanitizeRuntimeUrl("line\r\nbreak") == "line  break");

    // A trailing query with an empty path still loses the query.
    assert(SanitizeRuntimeUrl("https://api.amazon.com?token=x") ==
           "https://api.amazon.com");

    // Persisted detail is scheme-free: the readable-journal verifier rejects
    // any "://" so a token-bearing URL cannot hide there. This is the exact
    // shape every http operation line uses.
    assert(SanitizeRuntimeEndpoint(
               "https://api.amazon.com/auth/create/codepair?token=secret&x=1") ==
           "api.amazon.com/auth/create/codepair");
    assert(SanitizeRuntimeEndpoint("http://luna.amazon.com/gameSession") ==
           "luna.amazon.com/gameSession");
    assert(SanitizeRuntimeEndpoint("device_code 1234") == "device_code 1234");

    // Logging before initialization must not crash or allocate a file.
    LogRuntimeEvent("ps4", "preinit", "value=1");
    EndRuntimeOperation(7, "http", "GET", "ok", "url=api.amazon.com/x");

    return 0;
}
