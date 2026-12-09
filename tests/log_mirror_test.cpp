// SPDX-License-Identifier: GPL-3.0-only
// The PS4 mirrors its runtime journal to a USB stick so a failing build can be
// diagnosed without a file manager on the console.

#include "core/app_paths.hpp"
#include "core/log_mirror.hpp"
#include "core/runtime_journal.hpp"

#include <cassert>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace fs = std::filesystem;

namespace
{

std::string ReadAll(const fs::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    return std::string(
        std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}

} // namespace

int main()
{
    using namespace lunanx;

    const fs::path base = fs::temp_directory_path() /
        ("lunaone-log-mirror-" + std::to_string(std::rand()) +
         std::to_string(::time(nullptr)));
    fs::remove_all(base);
    fs::create_directories(base / "data");
    // PrepareAppStorage rejects a data directory other users can read.
    fs::permissions(
        base / "data", fs::perms::owner_all, fs::perm_options::replace);
#if defined(_WIN32)
    _putenv_s("LUNAONE_DATA_DIR", (base / "data").string().c_str());
#else
    setenv("LUNAONE_DATA_DIR", (base / "data").string().c_str(), 1);
#endif

    PrepareAppStorage();
    InitializeRuntimeJournal("test-build");

    // A stick mounted at the second candidate root is found, and every line
    // written afterwards lands on it.
    std::string detail;
    fs::create_directories(base / "usb");
    assert(EnableRuntimeLogMirror(
        {(base / "absent").string(), (base / "usb").string()},
        "ps4-runtime.log", &detail));
    assert(RuntimeLogMirrorActive());
    assert(detail.find("usb/LunaONE") != std::string::npos);
    LogRuntimeEvent("ps4", "mirror_probe", "value=42");
    const std::string mirrored = ReadAll(base / "usb" / "LunaONE" / "ps4-runtime.log");
    assert(mirrored.find("event=mirror_probe") != std::string::npos);
    assert(mirrored.find("value=42") != std::string::npos);

    // The stick explains itself and no writability probe is left behind.
    const std::string readme = ReadAll(base / "usb" / "LunaONE" / "README.txt");
    assert(readme.find("no Amazon tokens") != std::string::npos);
    assert(readme.find("safe to share") != std::string::npos);
    assert(!fs::exists(base / "usb" / "LunaONE" / ".lunaone-probe"));

    // The log written before the mirror existed is copied once, so a failure
    // that happens before the stick is probed is still available.
    const std::string snapshot =
        ReadAll(base / "usb" / "LunaONE" / "ps4-runtime.device.log");
    assert(snapshot.find("version=test-build") != std::string::npos);

    // Without a stick the journal keeps working and nothing throws. The reason
    // names the errno: alpha 6 printed "read_only(2)" for this case, but errno 2
    // is ENOENT (the title's sandbox has no /mnt), and that wording sent the
    // console investigation after the stick instead of the sandbox.
    assert(!EnableRuntimeLogMirror(
        {(base / "absent0").string()}, "ps4-runtime.log", &detail));
    assert(!RuntimeLogMirrorActive());
    assert(detail.find("mkdir=") != std::string::npos);
    assert(detail.find("ENOENT(2)") != std::string::npos);
    assert(detail.find("read_only") == std::string::npos);
    LogRuntimeEvent("ps4", "without_stick", "value=1");
    assert(ReadAll(RuntimeJournalPath()).find("event=without_stick") !=
           std::string::npos);

    // A stick inserted after a failure is picked up on demand, and the device
    // log is copied onto it.
    assert(!EnableRuntimeLogMirror(
        {(base / "usb2").string()}, "ps4-runtime.log", &detail));
    fs::create_directories(base / "usb2");
    LogRuntimeEvent("ps4", "late_insertion", "value=2");
    std::string saved;
    assert(SaveRuntimeJournalToMirror(&saved));
    assert(saved.find("ps4-runtime.log") != std::string::npos);
    const std::string late =
        ReadAll(base / "usb2" / "LunaONE" / "ps4-runtime.device.log");
    assert(late.find("event=late_insertion") != std::string::npos);

    // A read-only root is skipped without throwing.
    fs::create_directories(base / "readonly");
    fs::permissions(
        base / "readonly", fs::perms::owner_read | fs::perms::owner_exec,
        fs::perm_options::replace);
    assert(!EnableRuntimeLogMirror(
        {(base / "readonly").string()}, "ps4-runtime.log", &detail));
    LogRuntimeEvent("ps4", "readonly_root", "value=3");
    fs::permissions(base / "readonly", fs::perms::owner_all, fs::perm_options::replace);

    // A copy never exceeds the requested bound.
    {
        std::ofstream large(base / "large.bin", std::ios::binary);
        const std::string chunk(4096, 'x');
        for (int index = 0; index < 512; ++index)
            large.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
    }
    assert(CopyFileBounded(
        (base / "large.bin").string(), (base / "copy.bin").string(), 1024));
    assert(fs::file_size(base / "copy.bin") == 1024);

    fs::remove_all(base);
    return 0;
}
