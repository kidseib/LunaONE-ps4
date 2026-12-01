// LunaNX-Origin: KazaR-RooT | urn:uuid:57e9877e-564c-4275-ae2a-a70f276bfbed | unit=23c239828debbf16bc21
// Project origin: https://github.com/kazar-root/LunaNX (third-party notices remain applicable).
#include "core/source_origin.hpp"
LUNANX_SOURCE_ORIGIN(u23c239828debbf16bc21, "23c239828debbf16bc21")

#include "app_paths.hpp"

#include <cstdlib>
#include <filesystem>
#include <stdexcept>

#ifndef _WIN32
#include <cerrno>
#include <sys/stat.h>
#include <unistd.h>
#endif

#ifdef __ORBIS__
#include <orbis/libkernel.h>
#include <cstddef>
#include <cstdint>
#include <fcntl.h>
#endif

namespace lunanx
{
namespace
{
namespace fs = std::filesystem;

#ifdef __ORBIS__
// OrbisKernelStat is the 120-byte structure the kernel fills in. The forced
// include app/ps4/ps4_abi.h narrows mode_t so it matches that layout; these
// assertions make the whole build fail the moment the two drift apart again,
// which is also what a build directory configured before the change does:
// delete the CMake cache and reconfigure the PS4 build after toolchain edits.
static_assert(sizeof(OrbisKernelStat) == 120, "the PS4 kernel stat structure is 120 bytes");
static_assert(offsetof(OrbisKernelStat, st_uid) == 12, "st_uid follows a 16-bit st_mode");
static_assert(offsetof(OrbisKernelStat, st_size) == 72, "st_size is not shifted by mode_t");

void PreparePs4Storage(const char* path)
{
    const int result = sceKernelMkdir(path, 0700);
    if (result < 0 && result != static_cast<int>(ORBIS_KERNEL_ERROR_EEXIST))
        throw std::runtime_error("Could not create the LunaONE data directory");

    const int fd = sceKernelOpen(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW, 0);
    if (fd < 0)
        throw std::runtime_error("Could not open the LunaONE data directory");

    OrbisKernelStat info{};
    int status = sceKernelFstat(fd, &info);
    if (status == 0 && S_ISDIR(info.st_mode) && info.st_uid == geteuid() && (info.st_mode & 0777) != 0700)
    {
        status = sceKernelFchmod(fd, 0700);
        if (status == 0)
            status = sceKernelFstat(fd, &info);
    }
    sceKernelClose(fd);
    if (status != 0)
        throw std::runtime_error("Could not check or repair LunaONE storage permissions");
    if (!S_ISDIR(info.st_mode) || info.st_uid != geteuid() || (info.st_mode & 0777) != 0700)
        throw std::runtime_error("LunaONE storage ownership or permissions are invalid");
}
#endif

fs::path DataDirectory(const fs::path& parent)
{
    const auto current = parent / "LunaONE";
    const auto previous = parent / "LunaCore";
    return !fs::exists(current) && fs::exists(previous) ? previous : current;
}

// Adapted for LunaCore on 2026-11-18 to use native desktop data directories.
fs::path ResolveAppHome()
{
    const char* override_path = std::getenv("LUNAONE_DATA_DIR");
    if (!override_path || !*override_path)
        override_path = std::getenv("LUNACORE_DATA_DIR");
    if (override_path && *override_path)
    {
        auto path = fs::absolute(override_path).lexically_normal();
        if (!path.has_filename() && path.has_relative_path())
            path = path.parent_path();
        return path;
    }

#if defined(_WIN32)
    if (const char* app_data = std::getenv("LOCALAPPDATA"); app_data && *app_data)
        return DataDirectory(app_data);
#else
    const char* home = std::getenv("HOME");
#if defined(__APPLE__)
    if (home && *home)
        return DataDirectory(fs::path(home) / "Library" / "Application Support");
#else
    if (const char* data = std::getenv("XDG_DATA_HOME"); data && fs::path(data).is_absolute())
        return DataDirectory(data);
    if (home && *home)
        return DataDirectory(fs::path(home) / ".local" / "share");
#endif
#endif
    throw std::runtime_error("Cannot locate the LunaONE data directory. Set LUNAONE_DATA_DIR.");
}

} // namespace

const std::string& AppHomePath()
{
    static const std::string path = ResolveAppHome().string();
    return path;
}

void PrepareAppStorage()
{
    const fs::path path(AppHomePath());
#ifdef _WIN32
    fs::create_directories(path);
#elif defined(__ORBIS__)
    PreparePs4Storage(path.c_str());
#else
    fs::create_directories(path.parent_path());
    if (mkdir(path.c_str(), 0700) != 0 && errno != EEXIST)
        throw std::runtime_error("Cannot create the LunaONE data directory.");
    struct stat info {};
    if (lstat(path.c_str(), &info) != 0 || !S_ISDIR(info.st_mode) ||
        info.st_uid != geteuid() || (info.st_mode & 0077) != 0)
        throw std::runtime_error("The LunaONE data directory must be private and owned by the current user.");
#endif
}

} // namespace lunanx
