// C++20 header, hgpl, plugin settings model and JSON persistence.
#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "hgpl/json.h"

namespace hgpl {

// Mirrors ui.settings dataclasses from the exteraGram SDK.
enum class SettingType { Header, Divider, Switch, Selector, Input, Text, EditText, Custom };

std::string_view to_string(SettingType type);
SettingType setting_type_from(std::string_view name);

struct SettingItem {
    SettingType type = SettingType::Header;
    std::string key;
    std::string text;
    std::string subtext;
    std::string icon;
    std::string hint;
    std::string link_alias;
    std::string mask;
    Json value;                       // "default" in the descriptor
    std::vector<std::string> items;    // Selector options
    int callback = -1;                 // engine-side function id for on_change/on_click
    int long_click_callback = -1;      // on_long_click
    int sub_page_callback = -1;        // create_sub_fragment -> nested page
    int factory_callback = -1;         // Custom(factory=...) on desktop
    bool accent = false;
    bool red = false;
    bool multiline = false;
    int max_length = 0;
    Json view;                         // Custom(view=/item=) value, opaque to hgpl
    Json raw;                         // untouched descriptor for the UI layer

    static SettingItem from_descriptor(const Json& descriptor);
};

// One JSON file per plugin: <data_dir>/settings/<plugin_id>.json
class SettingsStore {
public:
    SettingsStore() = default;
    explicit SettingsStore(std::filesystem::path file) : file_(std::move(file)) {}

    bool load(std::string* error = nullptr);
    bool save(std::string* error = nullptr) const;

    Json get(std::string_view key, Json fallback) const;
    void set(std::string_view key, Json value);
    void remove(std::string_view key);
    Json all() const { return values_; }
    void replace_all(Json values);
    void clear();

    const std::filesystem::path& file() const { return file_; }
    void set_file(std::filesystem::path file) { file_ = std::move(file); }

private:
    std::filesystem::path file_;
    Json values_ = Json::Object{};
};

} // namespace hgpl
