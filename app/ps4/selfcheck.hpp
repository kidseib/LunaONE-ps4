// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace lunaone::ps4
{

// One self-check run. Every line is plain ASCII, at most 71 columns, and
// labelled: "ok", "FAIL" or "info" (a condition that is expected and is not an
// application fault, such as /mnt being hidden from a sandboxed title).
struct SelfCheckResult
{
    std::vector<std::string> lines;
    int passed = 0;
    int failed = 0;
    int notes = 0;
    // False when even a 1 MiB allocation fails: the viewer must then avoid
    // growing containers and the caller should report it first.
    bool allocator_ok = true;
};

// Probes the runtime independently of Amazon sign-in: process and modules,
// allocator (malloc, mmap, threads, containers), filesystem (native and libc
// stat, directory creation, writes, journal), DNS, TCP, plain HTTP, HTTPS with
// the shipped trust store, the TLS stack, and the exact device-code request
// that sign-in makes first. It creates no account state and removes nothing
// except its own probe file. |on_line| receives each finished line so the
// caller can draw progress without a filesystem.
SelfCheckResult RunSelfCheck(
    const std::function<void(const std::string&)>& on_line = {});

} // namespace lunaone::ps4
