// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "core/runtime_journal.hpp"

#include <mbedtls/build_info.h>
#include <mbedtls/ssl.h>
#include <orbis/NetCtl.h>
#include <orbis/libkernel.h>
#include <curl/curl.h>

#include <cstdlib>
#include <cstring>
#include <sstream>
#include <string>

#if defined(__GLIBC__)
#include <malloc.h>
#endif

namespace lunaone::ps4
{

using lunanx::LogRuntimeEvent;

// Records what the console is, once, at startup. These are the facts every
// failure report needs and that a screenshot cannot show.
inline std::string FirmwareVersion()
{
    OrbisKernelSwVersion version {};
    version.Size = sizeof(version);
    if (sceKernelGetSystemSwVersion(&version) < 0)
        return "unknown";
    // The field is zero-padded to a fixed width, so only printable characters
    // are kept before the leading padding is dropped.
    std::string result;
    for (char character : std::string(version.VersionString, sizeof(version.VersionString)))
        if (character >= 0x20 && character < 0x7f)
            result.push_back(character);
    // The field is padded with spaces and NULs; a leading 0 can be part of the
    // version ("09.00"), so only the padding is removed.
    const auto first = result.find_first_not_of(' ');
    const auto last = result.find_last_not_of(' ');
    if (first == std::string::npos || last == std::string::npos)
        return "unknown";
    return result.substr(first, last - first + 1);
}

inline std::string LocalIp()
{
    OrbisNetCtlInfo info {};
    if (sceNetCtlGetInfo(ORBIS_NET_CTL_INFO_IP_ADDRESS, &info) < 0)
        return "unknown";
    return std::string(info.ip_address, strnlen(info.ip_address, sizeof(info.ip_address)));
}

inline std::string Hex32(unsigned int value)
{
    std::ostringstream out;
    out << "0x" << std::hex << value;
    return out.str();
}

inline void LogCurlEnvironment()
{
    const curl_version_info_data* info = curl_version_info(CURLVERSION_NOW);
    if (!info)
    {
        LogRuntimeEvent("ps4", "curl_env", "unavailable");
        return;
    }
    LogRuntimeEvent(
        "ps4", "curl_env",
        "version=" + std::string(info->version ? info->version : "?") +
        " ssl=" + std::string(info->ssl_version ? info->ssl_version : "none") +
        " ssl_feature=" + std::to_string((info->features & CURL_VERSION_SSL) != 0) +
        " features=" + Hex32(static_cast<unsigned int>(info->features)));
}

inline void LogBootEnvironment()
{
    LogRuntimeEvent(
        "ps4", "boot_env",
        "build=" LUNAONE_PS4_BUILD
        " firmware=" + FirmwareVersion() +
        " ip=" + LocalIp() +
        " direct_memory=" + std::to_string(sceKernelGetDirectMemorySize()) +
        " tls_in=" + std::to_string(MBEDTLS_SSL_IN_CONTENT_LEN) +
        " tls_out=" + std::to_string(MBEDTLS_SSL_OUT_CONTENT_LEN));
    LogCurlEnvironment();
}

// The PS4 libc is musl, which has no mallinfo2; on a glibc host the allocator
// counters are reported so the same line has a meaning where it exists.
inline std::string HeapReport()
{
#if defined(__GLIBC__)
    const struct mallinfo2 info = mallinfo2();
    return "arena=" + std::to_string(info.arena) +
           " uordblks=" + std::to_string(info.uordblks) +
           " fordblks=" + std::to_string(info.fordblks);
#else
    return "mallinfo2=unavailable(musl)";
#endif
}

// The PS4 serves malloc from flexible memory, whose size is not reported by a
// stable API. Probing real allocations answers "can this process allocate?" in
// one line, which is what a CURLE_OUT_OF_MEMORY needs. The boot probe stays
// small on purpose: the exhaustive ladder (up to 128 MB, mmap included) lives
// in the self-check, so a diagnostics build does not add memory pressure to the
// very request it is measuring.
inline void LogMemoryProbes()
{
    LogRuntimeEvent("ps4", "heap_report", HeapReport());
    constexpr std::size_t kSizes[] = {1u << 20, 16u << 20};
    std::string detail;
    for (std::size_t size : kSizes)
    {
        void* block = std::malloc(size);
        detail += std::to_string(size >> 20) + "mb=" + (block ? "ok" : "fail") + " ";
        std::free(block);
    }
    LogRuntimeEvent("ps4", "memory_probe", detail);
}

// One MiB is far below what the HTTPS path needs, so a failure here means the
// allocator itself is unusable and every later error is a symptom.
inline bool HeapLooksUsable()
{
    void* block = std::malloc(1u << 20);
    std::free(block);
    return block != nullptr;
}

} // namespace lunaone::ps4
