// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstdint>
#include <string>

namespace lunanx
{

// A journal record must never carry a token, a cookie, a signed URL query or a
// response body. Callers pass a sanitised URL and short status text only.
std::string SanitizeRuntimeUrl(const std::string& url);

// Appends |event| to the current launch log and, once initialised, to the USB
// mirror. Safe to call before initialisation and from any thread.
void LogRuntimeEvent(
    const std::string& area,
    const std::string& event,
    const std::string& detail = {});

// Pairs begin/end lines so a request that never returns is visible as an
// unmatched operation rather than a silent gap.
uint64_t BeginRuntimeOperation(
    const std::string& area,
    const std::string& name,
    const std::string& detail = {});
void EndRuntimeOperation(
    uint64_t id,
    const std::string& area,
    const std::string& name,
    const std::string& outcome,
    const std::string& detail = {});

// Opens <root>/LunaONE/live.log (or the first root that accepts writes) and
// copies the previous launch to previous.log. |mirror_directory| reports the
// directory that was used, empty when no removable media was writable.
void InitializeRuntimeJournal(const std::string& root_directory);
bool RuntimeJournalMirrored();
std::string RuntimeJournalMirrorDirectory();

// Flushes and closes the journal. Called on a clean exit only; a crash leaves
// whatever was already synced.
void ShutdownRuntimeJournal();

} // namespace lunanx
