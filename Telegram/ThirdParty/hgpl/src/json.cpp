// C++20, hgpl/src/json.cpp, strict JSON parser and serializer (no external deps).
#include "hgpl/json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace hgpl {
namespace {

constexpr int kMaxDepth = 64;

struct Cursor {
    std::string_view text;
    size_t pos = 0;
    std::string error;

    bool done() const { return pos >= text.size(); }
    char peek() const { return done() ? '\0' : text[pos]; }
    char take() { return done() ? '\0' : text[pos++]; }

    void skip_ws() {
        while (!done()) {
            const char c = text[pos];
            if (c != ' ' && c != '\t' && c != '\n' && c != '\r') break;
            ++pos;
        }
    }

    bool fail(std::string message) {
        if (error.empty()) {
            error = std::move(message) + " at offset " + std::to_string(pos);
        }
        return false;
    }
};

bool parse_value(Cursor& cur, Json& out, int depth);

bool parse_string(Cursor& cur, std::string& out) {
    if (cur.take() != '"') return cur.fail("expected string");
    out.clear();
    while (true) {
        if (cur.done()) return cur.fail("unterminated string");
        const unsigned char c = static_cast<unsigned char>(cur.take());
        if (c == '"') return true;
        if (c < 0x20) return cur.fail("control character in string");
        if (c != '\\') {
            out.push_back(static_cast<char>(c));
            continue;
        }
        if (cur.done()) return cur.fail("unterminated escape");
        const char esc = cur.take();
        switch (esc) {
        case '"': out.push_back('"'); break;
        case '\\': out.push_back('\\'); break;
        case '/': out.push_back('/'); break;
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        case 'u': {
            if (cur.pos + 4 > cur.text.size()) return cur.fail("short \\u escape");
            unsigned code = 0;
            for (int i = 0; i < 4; ++i) {
                const char h = cur.take();
                code <<= 4;
                if (h >= '0' && h <= '9') code |= static_cast<unsigned>(h - '0');
                else if (h >= 'a' && h <= 'f') code |= static_cast<unsigned>(h - 'a' + 10);
                else if (h >= 'A' && h <= 'F') code |= static_cast<unsigned>(h - 'A' + 10);
                else return cur.fail("bad hex digit in \\u escape");
            }
            // Surrogate pair handling: emit UTF-8, pairing high/low when adjacent.
            if (code >= 0xD800 && code <= 0xDBFF && cur.pos + 6 <= cur.text.size()
                && cur.text[cur.pos] == '\\' && cur.text[cur.pos + 1] == 'u') {
                cur.pos += 2;
                unsigned low = 0;
                for (int i = 0; i < 4; ++i) {
                    const char h = cur.take();
                    low <<= 4;
                    if (h >= '0' && h <= '9') low |= static_cast<unsigned>(h - '0');
                    else if (h >= 'a' && h <= 'f') low |= static_cast<unsigned>(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') low |= static_cast<unsigned>(h - 'A' + 10);
                    else return cur.fail("bad hex digit in \\u escape");
                }
                if (low >= 0xDC00 && low <= 0xDFFF) {
                    code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                }
            }
            if (code < 0x80) {
                out.push_back(static_cast<char>(code));
            } else if (code < 0x800) {
                out.push_back(static_cast<char>(0xC0 | (code >> 6)));
                out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
            } else if (code < 0x10000) {
                out.push_back(static_cast<char>(0xE0 | (code >> 12)));
                out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
            } else {
                out.push_back(static_cast<char>(0xF0 | (code >> 18)));
                out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
            }
            break;
        }
        default: return cur.fail("unknown escape");
        }
    }
}

bool parse_number(Cursor& cur, Json& out) {
    const size_t start = cur.pos;
    if (cur.peek() == '-') cur.take();
    if (cur.done()) return cur.fail("truncated number");
    if (cur.peek() == '0') {
        cur.take();
    } else if (cur.peek() >= '1' && cur.peek() <= '9') {
        while (!cur.done() && cur.peek() >= '0' && cur.peek() <= '9') cur.take();
    } else {
        return cur.fail("bad number");
    }
    if (!cur.done() && cur.peek() == '.') {
        cur.take();
        if (cur.done() || cur.peek() < '0' || cur.peek() > '9') return cur.fail("bad fraction");
        while (!cur.done() && cur.peek() >= '0' && cur.peek() <= '9') cur.take();
    }
    if (!cur.done() && (cur.peek() == 'e' || cur.peek() == 'E')) {
        cur.take();
        if (!cur.done() && (cur.peek() == '+' || cur.peek() == '-')) cur.take();
        if (cur.done() || cur.peek() < '0' || cur.peek() > '9') return cur.fail("bad exponent");
        while (!cur.done() && cur.peek() >= '0' && cur.peek() <= '9') cur.take();
    }
    const std::string literal(cur.text.substr(start, cur.pos - start));
    out = Json(std::strtod(literal.c_str(), nullptr));
    return true;
}

bool parse_value(Cursor& cur, Json& out, int depth) {
    if (depth > kMaxDepth) return cur.fail("nesting too deep");
    cur.skip_ws();
    if (cur.done()) return cur.fail("unexpected end of input");
    const char c = cur.peek();
    switch (c) {
    case 'n':
        if (cur.text.substr(cur.pos, 4) != "null") return cur.fail("bad literal");
        cur.pos += 4;
        out = Json();
        return true;
    case 't':
        if (cur.text.substr(cur.pos, 4) != "true") return cur.fail("bad literal");
        cur.pos += 4;
        out = Json(true);
        return true;
    case 'f':
        if (cur.text.substr(cur.pos, 5) != "false") return cur.fail("bad literal");
        cur.pos += 5;
        out = Json(false);
        return true;
    case '"': {
        std::string s;
        if (!parse_string(cur, s)) return false;
        out = Json(std::move(s));
        return true;
    }
    case '[': {
        cur.take();
        Json::Array values;
        cur.skip_ws();
        if (cur.peek() == ']') {
            cur.take();
            out = Json(std::move(values));
            return true;
        }
        while (true) {
            Json item;
            if (!parse_value(cur, item, depth + 1)) return false;
            values.push_back(std::move(item));
            cur.skip_ws();
            const char next = cur.take();
            if (next == ']') break;
            if (next != ',') return cur.fail("expected , or ]");
        }
        out = Json(std::move(values));
        return true;
    }
    case '{': {
        cur.take();
        Json::Object fields;
        cur.skip_ws();
        if (cur.peek() == '}') {
            cur.take();
            out = Json(std::move(fields));
            return true;
        }
        while (true) {
            cur.skip_ws();
            std::string key;
            if (cur.peek() != '"' || !parse_string(cur, key)) return cur.fail("expected key");
            cur.skip_ws();
            if (cur.take() != ':') return cur.fail("expected :");
            Json item;
            if (!parse_value(cur, item, depth + 1)) return false;
            fields[std::move(key)] = std::move(item);
            cur.skip_ws();
            const char next = cur.take();
            if (next == '}') break;
            if (next != ',') return cur.fail("expected , or }");
        }
        out = Json(std::move(fields));
        return true;
    }
    default:
        if (c == '-' || (c >= '0' && c <= '9')) return parse_number(cur, out);
        return cur.fail("unexpected character");
    }
}

void escape_into(const std::string& value, std::string& out) {
    out.push_back('"');
    for (const unsigned char c : value) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
        }
    }
    out.push_back('"');
}

} // namespace

Json Json::parse(std::string_view text, std::string* error) {
    size_t consumed = 0;
    Json value = parse_partial(text, &consumed, error);
    if (error && error->empty()) {
        size_t rest = consumed;
        while (rest < text.size()) {
            const char c = text[rest];
            if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
                *error = "trailing characters at offset " + std::to_string(rest);
                return Json();
            }
            ++rest;
        }
    }
    return value;
}

Json Json::parse_partial(std::string_view text, size_t* consumed, std::string* error) {
    Cursor cur{text, 0, {}};
    Json value;
    const bool ok = parse_value(cur, value, 0);
    if (consumed) *consumed = cur.pos;
    if (!ok) {
        if (error) *error = cur.error.empty() ? "parse error" : cur.error;
        return Json();
    }
    if (error) error->clear();
    return value;
}

std::string Json::dump(int indent) const {
    std::string out;
    dump_to(out, indent, 0);
    return out;
}

void Json::dump_to(std::string& out, int indent, int depth) const {
    const bool pretty = indent >= 0;
    const auto newline = [&](int level) {
        if (!pretty) return;
        out.push_back('\n');
        out.append(static_cast<size_t>(indent * level), ' ');
    };
    switch (type_) {
    case Type::Null: out += "null"; break;
    case Type::Bool: out += bool_ ? "true" : "false"; break;
    case Type::Number: {
        char buf[40];
        if (std::isfinite(number_) && std::floor(number_) == number_
            && std::fabs(number_) < 1e15) {
            std::snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(number_));
        } else {
            std::snprintf(buf, sizeof(buf), "%.17g", number_);
        }
        out += buf;
        break;
    }
    case Type::String: escape_into(string_, out); break;
    case Type::Array: {
        out.push_back('[');
        bool first = true;
        for (const auto& item : *array_) {
            if (!first) out.push_back(',');
            first = false;
            if (pretty) newline(depth + 1);
            item.dump_to(out, indent, depth + 1);
        }
        if (!first && pretty) newline(depth);
        out.push_back(']');
        break;
    }
    case Type::Object: {
        out.push_back('{');
        bool first = true;
        for (const auto& [key, item] : *object_) {
            if (!first) out.push_back(',');
            first = false;
            if (pretty) newline(depth + 1);
            escape_into(key, out);
            out.push_back(':');
            if (pretty) out.push_back(' ');
            item.dump_to(out, indent, depth + 1);
        }
        if (!first && pretty) newline(depth);
        out.push_back('}');
        break;
    }
    }
}

bool Json::operator==(const Json& other) const {
    if (type_ != other.type_) return false;
    switch (type_) {
    case Type::Null: return true;
    case Type::Bool: return bool_ == other.bool_;
    case Type::Number: return number_ == other.number_;
    case Type::String: return string_ == other.string_;
    case Type::Array: return *array_ == *other.array_;
    case Type::Object: return *object_ == *other.object_;
    }
    return false;
}

void Json::copy_from(const Json& other) {
    type_ = other.type_;
    bool_ = other.bool_;
    number_ = other.number_;
    string_ = other.string_;
    array_.reset(other.array_ ? new Array(*other.array_) : nullptr);
    object_.reset(other.object_ ? new Object(*other.object_) : nullptr);
}

void Json::ensure_array() {
    if (!array_) {
        array_ = std::make_unique<Array>();
        object_.reset();
        type_ = Type::Array;
        string_.clear();
        bool_ = false;
        number_ = 0.0;
    }
}

void Json::ensure_object() {
    if (!object_) {
        object_ = std::make_unique<Object>();
        array_.reset();
        type_ = Type::Object;
        string_.clear();
        bool_ = false;
        number_ = 0.0;
    }
}

} // namespace hgpl
