// LunaNX-Origin: KazaR-RooT | urn:uuid:57e9877e-564c-4275-ae2a-a70f276bfbed | unit=4c8bbe9a37eda03ea53d
// Project origin: https://github.com/kazar-root/LunaNX (third-party notices remain applicable).

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace lunanx
{

void InitializeRuntimeJournal(const std::string& app_version);
void ShutdownRuntimeJournal();
void LogRuntimeEvent(
    const std::string& category,
    const std::string& event,
    const std::string& detail = {});

// PS4 diagnostics persist detail only for categories whose fields are built
// locally from numbers, market codes and hosts. A server response body, a
// token, a cookie and a device code never reach these categories. Shared
// code is not allowed to add a category silently: the policy is one function
// so the PS4 filter and the host test cannot drift apart.
inline bool RuntimeJournalPersistsDetail(const std::string& category)
{
    return category == "ps4" || category == "http" || category == "auth";
}

std::uint64_t BeginRuntimeOperation(
    const std::string& category,
    const std::string& operation,
    const std::string& detail = {});
void EndRuntimeOperation(
    std::uint64_t operation_id,
    const std::string& category,
    const std::string& operation,
    const std::string& result,
    const std::string& detail = {});

std::string SanitizeRuntimeUrl(const std::string& url);
// The same sanitized host and path without a scheme. The readable journal is
// rejected if it contains "://" at all, so http detail must use this form;
// error messages shown to a person can keep using SanitizeRuntimeUrl.
std::string SanitizeRuntimeEndpoint(const std::string& url);
const std::string& RuntimeJournalPath();

// Mirrors the journal into a directory another title can read. The private
// journal lives in a 0700 directory because the Amazon device token is stored
// next to it, which also stops GoldHEN's FTP server and file managers from
// opening it; this copy holds only the already-redacted journal lines. Returns
// false (with a short reason in |detail|) instead of throwing.
bool EnableReadableRuntimeLog(
    const std::string& directory, std::string* detail = nullptr);
std::string ReadableRuntimeLogPath();

// Opens the readable copy the way another process would, after the fact: the
// file must exist, its mode must let another title read it, it must contain
// journal lines, and it must contain no URL. Alpha 7 only reported that the
// private journal existed, which is not the same claim.
bool VerifyReadableRuntimeLog(std::string* detail = nullptr);

// Copies the journal to a removable stick while the app runs, so a PS4 that
// fails before its private log can be collected still leaves evidence. Roots
// are tried in order (/mnt/usb0, /mnt/usb1...). Every failure is silent: the
// private journal keeps working and the call returns false.
bool EnableRuntimeLogMirror(
    const std::vector<std::string>& roots,
    const std::string& file_name,
    std::string* detail = nullptr);

// Re-probes the configured roots (a stick inserted after a failure), then
// copies the private log and its rotated predecessor onto it.
bool SaveRuntimeJournalToMirror(std::string* detail = nullptr);

bool RuntimeLogMirrorActive();
std::string RuntimeLogMirrorPath();

} // namespace lunanx
