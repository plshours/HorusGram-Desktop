// C++20, hgpl/src/settings.cpp, settings descriptor decoding and per-plugin JSON store.
#include "hgpl/settings.h"

#include <fstream>
#include <sstream>

namespace hgpl {

std::string_view to_string(SettingType type) {
    switch (type) {
    case SettingType::Header: return "header";
    case SettingType::Divider: return "divider";
    case SettingType::Switch: return "switch";
    case SettingType::Selector: return "selector";
    case SettingType::Input: return "input";
    case SettingType::Text: return "text";
    case SettingType::EditText: return "edit_text";
    case SettingType::Custom: return "custom";
    }
    return "header";
}

SettingType setting_type_from(std::string_view name) {
    if (name == "divider") return SettingType::Divider;
    if (name == "switch") return SettingType::Switch;
    if (name == "selector") return SettingType::Selector;
    if (name == "input") return SettingType::Input;
    if (name == "text") return SettingType::Text;
    if (name == "edit_text") return SettingType::EditText;
    if (name == "custom") return SettingType::Custom;
    return SettingType::Header;
}

namespace {

// Descriptors may use exteraGram snake_case or the camelCase JS style; both are
// accepted so ported code and hand-written plugin code agree.
const Json& pick(const Json& descriptor, std::string_view snake, std::string_view camel) {
    const Json& value = descriptor.get(snake);
    if (!value.is_null()) return value;
    return camel.empty() ? value : descriptor.get(camel);
}

std::string pick_string(const Json& descriptor, std::string_view snake, std::string_view camel) {
    return pick(descriptor, snake, camel).as_string();
}

int pick_int(const Json& descriptor, std::string_view snake, std::string_view camel, int fallback) {
    return pick(descriptor, snake, camel).as_int(fallback);
}

bool pick_bool(const Json& descriptor, std::string_view snake, std::string_view camel) {
    return pick(descriptor, snake, camel).as_bool(false);
}

} // namespace

SettingItem SettingItem::from_descriptor(const Json& descriptor) {
    SettingItem item;
    item.raw = descriptor;
    item.type = setting_type_from(descriptor["type"].as_string());
    item.key = descriptor["key"].as_string();
    item.text = descriptor["text"].as_string();
    item.subtext = descriptor["subtext"].as_string();
    item.icon = descriptor["icon"].as_string();
    item.hint = descriptor["hint"].as_string();
    item.link_alias = pick_string(descriptor, "link_alias", "linkAlias");
    item.mask = descriptor["mask"].as_string();
    item.value = descriptor["default"];
    item.callback = descriptor["callback"].as_int(-1);
    item.long_click_callback = pick_int(descriptor, "long_click", "longClick", -1);
    item.sub_page_callback = pick_int(descriptor, "sub_page", "subPage", -1);
    item.factory_callback = descriptor["factory"].as_int(-1);
    item.accent = pick_bool(descriptor, "accent", "");
    item.red = pick_bool(descriptor, "red", "");
    item.multiline = pick_bool(descriptor, "multiline", "");
    item.max_length = pick_int(descriptor, "max_length", "maxLength", 0);
    const Json& view = pick(descriptor, "view", "item");
    if (!view.is_null()) item.view = view;
    for (const auto& option : descriptor["items"].array()) {
        item.items.push_back(option.as_string());
    }
    return item;
}

bool SettingsStore::load(std::string* error) {
    values_ = Json::Object{};
    if (file_.empty()) return true;
    std::error_code ec;
    if (std::filesystem::is_symlink(file_, ec) || !std::filesystem::exists(file_, ec)) return true;
    const auto size = std::filesystem::file_size(file_, ec);
    if (ec || size > 512u * 1024u) {
        if (error) *error = "settings file too large or unreadable";
        return false;
    }

    std::ifstream input(file_, std::ios::binary);
    if (!input) {
        if (error) *error = "cannot open " + file_.string();
        return false;
    }
    std::ostringstream buffer;
    buffer << input.rdbuf();
    std::string parse_error;
    Json parsed = Json::parse(buffer.str(), &parse_error);
    if (!parse_error.empty() || !parsed.is_object()) {
        if (error) *error = "bad settings json: " + parse_error;
        return false;
    }
    values_ = std::move(parsed);
    if (error) error->clear();
    return true;
}

bool SettingsStore::save(std::string* error) const {
    if (file_.empty()) return true;
    std::error_code ec;
    std::filesystem::create_directories(file_.parent_path(), ec);
    auto temp = file_;
    temp += ".tmp";
    {
        std::ofstream output(temp, std::ios::binary | std::ios::trunc);
        if (!output) {
            if (error) *error = "cannot write " + file_.string();
            return false;
        }
        output << values_.dump(2) << '\n';
        output.flush();
        if (!output) {
            output.close();
            std::filesystem::remove(temp, ec);
            if (error) *error = "write failed for " + file_.string();
            return false;
        }
    }
    std::filesystem::rename(temp, file_, ec);
    if (ec) {
        std::filesystem::copy_file(temp, file_, std::filesystem::copy_options::overwrite_existing, ec);
        std::filesystem::remove(temp, ec);
        if (ec) {
            if (error) *error = "cannot finalize " + file_.string();
            return false;
        }
    }
    if (error) error->clear();
    return true;
}

Json SettingsStore::get(std::string_view key, Json fallback) const {
    const Json& value = values_.get(key);
    return value.is_null() ? std::move(fallback) : value;
}

void SettingsStore::set(std::string_view key, Json value) { values_[key] = std::move(value); }

void SettingsStore::remove(std::string_view key) { values_.erase(key); }

void SettingsStore::replace_all(Json values) {
    values_ = values.is_object() ? std::move(values) : Json(Json::Object{});
}

void SettingsStore::clear() { values_ = Json(Json::Object{}); }

} // namespace hgpl
