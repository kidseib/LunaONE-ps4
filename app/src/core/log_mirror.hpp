// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace lunanx
{

// Appends runtime-journal lines to a second location, so a PS4 that fails
// before its private log can be copied still leaves evidence on a USB stick.
//
// Every operation is best effort: a missing, read-only, full or removed stick
// deactivates the mirror instead of throwing, and the private log keeps going.
class LogMirror
{
  public:
    LogMirror() = default;
    LogMirror(const LogMirror&) = delete;
    LogMirror& operator=(const LogMirror&) = delete;
    ~LogMirror();

    // Tries each root in order: creates <root>/LunaONE and opens <name> for
    // append. The first root that works becomes the mirror. |detail| receives
    // a one-line summary suitable for the journal.
    bool Open(
        const std::vector<std::string>& roots,
        const std::string& file_name,
        std::string* detail = nullptr);

    // Appends one record and syncs it to the removable media. Never throws.
    bool Write(const std::string& line);

    // Replaces <directory>/<name> with |contents|. Used for the README that
    // explains the files on the stick; failures are silent.
    bool WriteFile(const std::string& name, const std::string& contents);

    bool Active() const { return descriptor_ >= 0; }
    const std::string& Directory() const { return directory_; }
    const std::string& Path() const { return path_; }

    void Close();

  private:
    int descriptor_ = -1;
    std::string directory_;
    std::string path_;
};

// Copies at most |maximum_bytes| from |source| to |destination|, creating or
// truncating the destination. Best effort: returns false instead of throwing.
bool CopyFileBounded(
    const std::string& source,
    const std::string& destination,
    std::size_t maximum_bytes = 1024 * 1024);

} // namespace lunanx
