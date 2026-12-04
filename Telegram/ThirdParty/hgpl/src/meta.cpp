// C++20, hgpl/src/meta.cpp, static metadata header parser (no JS execution).
#include "hgpl/plugin.h"

#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

namespace hgpl {
namespace {

std::string_view trim(std::string_view value) {
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front()))) {
        value.remove_prefix(1);
    }
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back()))) {
        value.remove_suffix(1);
    }
    return value;
}

std::string unquote(std::string_view value) {
    if (value.size() >= 2) {
        const char q = value.front();
        if ((q == '"' || q == '\'') && value.back() == q) {
            return std::string(value.substr(1, value.size() - 2));
        }
    }
    return std::string(value);
}

bool read_array(std::string_view value, std::vector<std::string>& out) {
    value = trim(value);
    if (value.empty() || value.front() != '[' || value.back() != ']') return false;
    value.remove_prefix(1);
    value.remove_suffix(1);
    size_t start = 0;
    bool in_string = false;
    char quote = 0;
    for (size_t i = 0; i <= value.size(); ++i) {
        const char c = i < value.size() ? value[i] : ',';
        if (in_string) {
            if (c == quote && (i == 0 || value[i - 1] != '\\')) in_string = false;
            continue;
        }
        if (c == '"' || c == '\'') {
            in_string = true;
            quote = c;
        } else if (c == ',' || i == value.size()) {
            const auto item = trim(value.substr(start, i - start));
            if (!item.empty()) out.push_back(unquote(item));
            start = i + 1;
        }
    }
    return true;
}

bool key_is(std::string_view key, std::string_view name) { return key == name; }

} // namespace

bool is_valid_plugin_id(std::string_view id) {
    if (id.size() < 2 || id.size() > 32) return false;
    if (!std::isalpha(static_cast<unsigned char>(id.front())) || id.front() > 0x7F) return false;
    for (const char c : id) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (!std::isalnum(u) && c != '_' && c != '-') return false;
        if (u > 0x7F) return false;
    }
    return true;
}

bool version_satisfied(std::string_view required, std::string_view actual) {
    required = trim(required);
    if (required.empty()) return true;

    std::string_view op = ">=";
    if (required.rfind(">=", 0) == 0) required.remove_prefix(2);
    else if (required.rfind("<=", 0) == 0) { op = "<="; required.remove_prefix(2); }
    else if (required.rfind("==", 0) == 0) { op = "=="; required.remove_prefix(2); }
    else if (required.rfind('>', 0) == 0) { op = ">"; required.remove_prefix(1); }
    else if (required.rfind('<', 0) == 0) { op = "<"; required.remove_prefix(1); }
    else if (!required.empty() && std::isdigit(static_cast<unsigned char>(required.front()))) {
        op = ">="; // bare version means minimum
    } else {
        return false;
    }
    required = trim(required);

    const auto parse = [](std::string_view text, int parts[3]) {
        parts[0] = parts[1] = parts[2] = 0;
        int index = 0;
        int value = 0;
        bool any = false;
        for (size_t i = 0; i <= text.size() && index < 3; ++i) {
            const char c = i < text.size() ? text[i] : '.';
            if (c >= '0' && c <= '9') {
                value = value * 10 + (c - '0');
                any = true;
            } else if (c == '.') {
                parts[index++] = value;
                value = 0;
            } else {
                break; // suffix such as -beta is ignored
            }
        }
        return any;
    };

    int a[3];
    int b[3];
    if (!parse(required, a) || !parse(actual, b)) return false;
    for (int i = 0; i < 3; ++i) {
        if (a[i] != b[i]) {
            const bool greater = b[i] > a[i];
            if (op == ">=") return greater;
            if (op == "<=") return !greater;
            if (op == "==") return false;
            if (op == ">") return greater;
            if (op == "<") return !greater;
            return false;
        }
    }
    if (op == ">") return false;
    if (op == "<") return false;
    return true; // equal satisfies >=, <=, ==
}

bool parse_metadata(std::string_view source, Metadata& out, std::string* error) {
    out = Metadata{};
    bool saw_assign = false;

    size_t pos = 0;
    while (pos < source.size()) {
        size_t end = source.find('\n', pos);
        if (end == std::string_view::npos) end = source.size();
        std::string_view line = source.substr(pos, end - pos);
        pos = end + 1;

        line = trim(line);
        if (line.empty() || line.rfind("//", 0) == 0 || line.rfind('#', 0) == 0) continue;
        if (line.rfind("/*", 0) == 0) continue;
        if (line.size() < 7 || line.rfind("__", 0) != 0) continue;

        const size_t close = line.find("__", 2);
        if (close == std::string_view::npos) continue;
        const auto key = line.substr(2, close - 2);
        std::string_view rest = trim(line.substr(close + 2));
        if (rest.empty() || rest.front() != '=') continue;
        rest = trim(rest.substr(1));
        if (!rest.empty() && rest.back() == ';') rest.remove_suffix(1);
        rest = trim(rest);
        saw_assign = true;

        if (key_is(key, "id")) out.id = unquote(rest);
        else if (key_is(key, "name")) out.name = unquote(rest);
        else if (key_is(key, "description")) out.description = unquote(rest);
        else if (key_is(key, "author")) out.author = unquote(rest);
        else if (key_is(key, "version")) out.version = unquote(rest);
        else if (key_is(key, "icon")) out.icon = unquote(rest);
        else if (key_is(key, "app_version")) out.app_version = unquote(rest);
        else if (key_is(key, "min_version")) {
            const auto value = unquote(rest);
            // exteraGram Android plugins declare __min_version__ like "11.12.0"
            // (Android Telegram version scheme), whereas HorusGram Desktop uses 7.x.
            // Ignore Android >=10.x min_version constraints on Desktop.
            int major = 0;
            size_t i = 0;
            while (i < value.size() && !std::isdigit(static_cast<unsigned char>(value[i]))) ++i;
            while (i < value.size() && std::isdigit(static_cast<unsigned char>(value[i]))) {
                major = major * 10 + (value[i] - '0');
                ++i;
            }
            if (major > 0 && major < 10) {
                out.app_version = value.rfind(">=", 0) == 0 ? value : ">=" + value;
            }
        } else if (key_is(key, "sdk_version")) out.sdk_version = unquote(rest);
        else if (key_is(key, "engine")) out.engine = unquote(rest);
        else if (key_is(key, "requirements")) {
            std::vector<std::string> list;
            if (read_array(rest, list)) {
                for (size_t i = 0; i < list.size(); ++i) {
                    if (i) out.requirements += ", ";
                    out.requirements += list[i];
                }
            } else {
                out.requirements = unquote(rest);
            }
        } else if (key_is(key, "category")) {
            std::vector<std::string> list;
            if (read_array(rest, list)) {
                for (size_t i = 0; i < list.size(); ++i) {
                    if (i) out.category += ", ";
                    out.category += list[i];
                }
            } else {
                out.category = unquote(rest);
            }
        }
    }

    if (!saw_assign) {
        if (error) *error = "no plugin metadata found";
        return false;
    }
    if (out.id.empty()) {
        if (error) *error = "missing __id__";
        return false;
    }
    if (!is_valid_plugin_id(out.id)) {
        if (error) *error = "invalid __id__ (2-32 chars, letter first, [A-Za-z0-9_-])";
        return false;
    }
    if (out.name.empty()) out.name = out.id;
    if (error) error->clear();
    return true;
}

std::string_view to_string(PluginState state) {
    switch (state) {
    case PluginState::Discovered: return "discovered";
    case PluginState::Loaded: return "loaded";
    case PluginState::Disabled: return "disabled";
    case PluginState::Failed: return "error";
    }
    return "unknown";
}

} // namespace hgpl
