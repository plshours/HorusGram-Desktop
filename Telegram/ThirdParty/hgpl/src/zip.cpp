// C++20, hgpl/src/zip.cpp, hardened ZIP bundle extraction (Zip Slip, symlink, ADS, and zip-bomb protection).
#include "hgpl/zip.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <vector>

#include "miniz.h"
#include "miniz_zip.h"

namespace hgpl::zip {
namespace {

constexpr size_t kMaxEntryBytes = 4u * 1024u * 1024u;
constexpr size_t kMaxTotalBytes = 16u * 1024u * 1024u;
constexpr mz_uint kMaxEntries = 256u;

bool is_windows_reserved_name(std::string_view segment) {
    // Strip trailing extension before checking reserved DOS device names.
    const size_t dot = segment.find('.');
    std::string_view base = (dot == std::string_view::npos) ? segment : segment.substr(0, dot);
    std::string upper;
    upper.reserve(base.size());
    for (const char c : base) {
        const unsigned char u = static_cast<unsigned char>(c);
        upper.push_back(static_cast<char>((u >= 'a' && u <= 'z') ? (u - 'a' + 'A') : u));
    }
    static constexpr std::array<std::string_view, 22> kReserved = {
        "CON", "PRN", "AUX", "NUL",
        "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9",
        "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9",
    };
    for (const auto name : kReserved) {
        if (upper == name) return true;
    }
    return false;
}

bool safe_relative_path(std::string_view name) {
    if (name.empty() || name.size() > 240) return false;
    if (name.find('\0') != std::string_view::npos) return false;
    if (name.find(':') != std::string_view::npos) return false; // drive letter or NTFS ADS
    if (name.front() == '/' || name.front() == '\\') return false;
    size_t start = 0;
    while (start <= name.size()) {
        const size_t slash = name.find_first_of("/\\", start);
        const auto segment = name.substr(
            start,
            slash == std::string_view::npos ? name.size() - start : slash - start);
        if (segment == ".." || segment == ".") return false;
        if (!segment.empty()) {
            // Reject control characters and Windows trailing dots/spaces.
            if (segment.back() == '.' || segment.back() == ' ') return false;
            for (const char c : segment) {
                const unsigned char u = static_cast<unsigned char>(c);
                if (u < 0x20 || c == '<' || c == '>' || c == '"' || c == '|' || c == '?' || c == '*') {
                    return false;
                }
            }
            if (is_windows_reserved_name(segment)) return false;
        }
        if (slash == std::string_view::npos) break;
        start = slash + 1;
    }
    return true;
}

bool is_symlink_entry(const mz_zip_archive_file_stat& stat) {
    const std::uint32_t unix_mode = (stat.m_external_attr >> 16) & 0170000u;
    return unix_mode == 0120000u; // S_IFLNK
}

struct Reader {
    mz_zip_archive archive{};
    bool open = false;

    bool init(const std::filesystem::path& file, std::string* error) {
        std::memset(&archive, 0, sizeof(archive));
        const std::string path = file.string();
        if (!mz_zip_reader_init_file(&archive, path.c_str(), 0)) {
            if (error) *error = "cannot open zip: " + path;
            return false;
        }
        open = true;
        return true;
    }

    ~Reader() {
        if (open) mz_zip_reader_end(&archive);
    }
};

struct BoundedWriter {
    std::ofstream* stream = nullptr;
    size_t entry_written = 0;
    size_t total_written = 0;
    bool overflow = false;
};

size_t bounded_write_cb(void* opaque, mz_uint64, const void* buf, size_t n) {
    auto* writer = static_cast<BoundedWriter*>(opaque);
    if (!writer || !writer->stream || writer->overflow) return 0;
    if (writer->entry_written + n > kMaxEntryBytes
        || writer->total_written + n > kMaxTotalBytes) {
        writer->overflow = true;
        return 0;
    }
    writer->stream->write(static_cast<const char*>(buf), static_cast<std::streamsize>(n));
    if (!writer->stream->good()) return 0;
    writer->entry_written += n;
    writer->total_written += n;
    return n;
}

} // namespace

bool extract_to(
    const std::filesystem::path& archive_path,
    const std::filesystem::path& target_dir,
    std::string* error) {
    Reader reader;
    if (!reader.init(archive_path, error)) return false;

    const mz_uint count = mz_zip_reader_get_num_files(&reader.archive);
    if (count == 0) {
        if (error) *error = "zip has no entries";
        return false;
    }
    if (count > kMaxEntries) {
        if (error) *error = "zip entry count above limit";
        return false;
    }

    std::error_code ec;
    std::filesystem::create_directories(target_dir, ec);
    const auto canonical_root = std::filesystem::weakly_canonical(target_dir, ec);
    if (ec) {
        if (error) *error = "cannot resolve target directory";
        return false;
    }
    const std::string root_prefix = canonical_root.generic_string() + "/";

    size_t total_extracted = 0;
    for (mz_uint i = 0; i < count; ++i) {
        mz_zip_archive_file_stat stat{};
        if (!mz_zip_reader_file_stat(&reader.archive, i, &stat)) {
            if (error) *error = "zip entry stat failed";
            return false;
        }
        const std::string name = stat.m_filename;
        if (!safe_relative_path(name)) {
            if (error) *error = "unsafe zip entry: " + name;
            return false;
        }
        if (is_symlink_entry(stat)) {
            if (error) *error = "symlinks are forbidden in plugin bundles: " + name;
            return false;
        }
        if (stat.m_is_directory) continue;
        if (stat.m_uncomp_size > kMaxEntryBytes
            || total_extracted + stat.m_uncomp_size > kMaxTotalBytes) {
            if (error) *error = "zip entry exceeds size limit: " + name;
            return false;
        }

        const auto target = target_dir / std::filesystem::path(name);
        const auto canonical_target = std::filesystem::weakly_canonical(target, ec);
        if (ec || canonical_target.generic_string().rfind(root_prefix, 0) != 0) {
            if (error) *error = "zip entry escapes target directory: " + name;
            return false;
        }
        std::filesystem::create_directories(target.parent_path(), ec);
        if (std::filesystem::is_symlink(target.parent_path(), ec)
            || std::filesystem::is_symlink(target, ec)) {
            if (error) *error = "refusing to extract through symlink: " + name;
            return false;
        }

        std::ofstream out(target, std::ios::binary | std::ios::trunc);
        if (!out) {
            if (error) *error = "cannot create extracted file: " + name;
            return false;
        }
        BoundedWriter writer{&out, 0, total_extracted, false};
        const bool ok = mz_zip_reader_extract_to_callback(
            &reader.archive, i, bounded_write_cb, &writer, 0) != 0;
        out.close();
        if (!ok || writer.overflow) {
            std::filesystem::remove(target, ec);
            if (error) *error = writer.overflow
                ? ("zip bomb limit exceeded: " + name)
                : ("cannot extract " + name);
            return false;
        }
        total_extracted = writer.total_written;
    }
    if (error) error->clear();
    return true;
}

bool contains(const std::filesystem::path& archive_path, std::string_view entry, std::string* error) {
    Reader reader;
    if (!reader.init(archive_path, error)) return false;
    const std::string name(entry);
    const bool found = mz_zip_reader_locate_file(&reader.archive, name.c_str(), nullptr, 0) >= 0;
    if (error) error->clear();
    return found;
}

bool read_text(
    const std::filesystem::path& archive_path,
    std::string_view entry,
    std::string& out,
    std::string* error) {
    Reader reader;
    if (!reader.init(archive_path, error)) return false;
    const std::string name(entry);
    const int index = mz_zip_reader_locate_file(&reader.archive, name.c_str(), nullptr, 0);
    if (index < 0) {
        if (error) *error = "entry not found: " + name;
        return false;
    }
    mz_zip_archive_file_stat stat{};
    if (!mz_zip_reader_file_stat(&reader.archive, static_cast<mz_uint>(index), &stat)) {
        if (error) *error = "entry stat failed: " + name;
        return false;
    }
    if (is_symlink_entry(stat)) {
        if (error) *error = "entry is a symlink: " + name;
        return false;
    }
    if (stat.m_uncomp_size > kMaxEntryBytes) {
        if (error) *error = "entry too large: " + name;
        return false;
    }
    out.assign(static_cast<size_t>(stat.m_uncomp_size), '\0');
    if (!out.empty() && !mz_zip_reader_extract_to_mem(
            &reader.archive, static_cast<mz_uint>(index), out.data(), out.size(), 0)) {
        out.clear();
        if (error) *error = "cannot read entry: " + name;
        return false;
    }
    if (error) error->clear();
    return true;
}

} // namespace hgpl::zip
