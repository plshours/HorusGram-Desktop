// C++20 header, hgpl, minimal ZIP access on top of vendored miniz.
#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace hgpl::zip {

// Extracts every regular file under `target_dir`. Entries with absolute paths or
// ".." segments are rejected so an archive cannot escape its directory.
bool extract_to(
    const std::filesystem::path& archive,
    const std::filesystem::path& target_dir,
    std::string* error);

bool contains(const std::filesystem::path& archive, std::string_view entry, std::string* error);

// Reads a text entry (<= 4 MiB) without extracting the archive.
bool read_text(
    const std::filesystem::path& archive,
    std::string_view entry,
    std::string& out,
    std::string* error);

} // namespace hgpl::zip
