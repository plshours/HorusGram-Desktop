// C++20 header, hgpl, plugin metadata and record types (exteraGram-compatible keys).
#pragma once

#include <string>
#include <string_view>

namespace hgpl {

inline constexpr std::string_view kSdkVersion = "1.0.0";
inline constexpr std::string_view kPluginExtension = ".plugin";
inline constexpr std::string_view kBundleExtension = ".zip";

struct Metadata {
    std::string id;
    std::string name;
    std::string description;
    std::string author;
    std::string version = "1.0";
    std::string icon;          // "pack/index", same grammar as exteraGram
    std::string app_version = ">=0";
    std::string sdk_version;   // empty means no requirement
    std::string requirements;  // informational on desktop, no pip
    std::string category;      // comma-joined, informational
    std::string engine = "js";

    bool has_id_and_name() const { return !id.empty() && !name.empty(); }
};

// Parses the `__key__ = value;` header block from a plugin source file.
// Accepts string, number, and array-of-string literals; unknown keys are ignored.
bool parse_metadata(std::string_view source, Metadata& out, std::string* error);

// Same grammar as exteraGram: 2-32 chars, starts with a letter, [A-Za-z0-9_-].
bool is_valid_plugin_id(std::string_view id);

// Parses ">=1.2.3", ">=0" style constraints. Returns true when satisfied.
bool version_satisfied(std::string_view required, std::string_view actual);

enum class PluginState {
    Discovered,
    Loaded,
    Disabled,
    Failed,
};

struct PluginRecord {
    Metadata meta;
    PluginState state = PluginState::Discovered;
    std::string error;
    std::string source_path; // file that was loaded (.plugin or .zip)
    std::string root_dir;    // directory the plugin owns (unpacked bundle or plugins dir)
    bool bundle = false;
    bool enabled = true;
};

std::string_view to_string(PluginState state);

} // namespace hgpl
