// C++20 header, hgpl, minimal dependency-free JSON value used by the plugin host.
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hgpl {

class Json {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    using Array = std::vector<Json>;
    using Object = std::map<std::string, Json, std::less<>>;

    Json() = default;
    Json(std::nullptr_t) {}
    Json(bool value) : type_(Type::Bool), bool_(value) {}
    Json(int value) : type_(Type::Number), number_(static_cast<double>(value)) {}
    Json(int64_t value) : type_(Type::Number), number_(static_cast<double>(value)) {}
    Json(double value) : type_(Type::Number), number_(value) {}
    Json(const char* value) : type_(Type::String), string_(value) {}
    Json(std::string value) : type_(Type::String), string_(std::move(value)) {}
    Json(std::string_view value) : type_(Type::String), string_(value) {}
    Json(Array value) : type_(Type::Array), array_(std::make_unique<Array>(std::move(value))) {}
    Json(Object value) : type_(Type::Object), object_(std::make_unique<Object>(std::move(value))) {}

    Json(const Json& other) { copy_from(other); }
    Json(Json&& other) noexcept = default;
    Json& operator=(const Json& other) {
        if (this != &other) {
            copy_from(other);
        }
        return *this;
    }
    Json& operator=(Json&& other) noexcept = default;
    ~Json() = default;

    Type type() const { return type_; }
    bool is_null() const { return type_ == Type::Null; }
    bool is_bool() const { return type_ == Type::Bool; }
    bool is_number() const { return type_ == Type::Number; }
    bool is_string() const { return type_ == Type::String; }
    bool is_array() const { return type_ == Type::Array; }
    bool is_object() const { return type_ == Type::Object; }

    bool as_bool(bool fallback = false) const { return is_bool() ? bool_ : fallback; }
    double as_double(double fallback = 0.0) const { return is_number() ? number_ : fallback; }
    int as_int(int fallback = 0) const {
        return is_number() ? static_cast<int>(number_) : fallback;
    }
    int64_t as_int64(int64_t fallback = 0) const {
        return is_number() ? static_cast<int64_t>(number_) : fallback;
    }
    const std::string& as_string() const {
        static const std::string kEmpty;
        return is_string() ? string_ : kEmpty;
    }
    std::string string_or(std::string fallback) const {
        return is_string() ? string_ : std::move(fallback);
    }

    const Array& array() const {
        static const Array kEmpty;
        return is_array() ? *array_ : kEmpty;
    }
    Array& array() {
        ensure_array();
        return *array_;
    }
    const Object& object() const {
        static const Object kEmpty;
        return is_object() ? *object_ : kEmpty;
    }
    Object& object() {
        ensure_object();
        return *object_;
    }

    size_t size() const {
        if (is_array()) return array_->size();
        if (is_object()) return object_->size();
        if (is_string()) return string_.size();
        return 0;
    }
    bool empty() const { return size() == 0; }

    void push_back(Json value) {
        ensure_array();
        array_->push_back(std::move(value));
    }

    // Missing keys and index misses return a shared null value; operator[] creates.
    const Json& get(std::string_view key) const {
        static const Json kNull;
        if (!is_object()) return kNull;
        auto it = object_->find(key);
        return it == object_->end() ? kNull : it->second;
    }
    Json& operator[](std::string_view key) {
        ensure_object();
        return (*object_)[std::string(key)];
    }
    const Json& operator[](std::string_view key) const { return get(key); }

    bool contains(std::string_view key) const {
        return is_object() && object_->find(key) != object_->end();
    }
    void erase(std::string_view key) {
        if (is_object()) object_->erase(std::string(key));
    }

    const Json& at(size_t index) const {
        static const Json kNull;
        if (!is_array() || index >= array_->size()) return kNull;
        return (*array_)[index];
    }

    // Strict parser: rejects trailing garbage, duplicate keys take the last value.
    static Json parse(std::string_view text, std::string* error = nullptr);

    // Stream parser: returns consumed byte count so socket fans can split messages.
    static Json parse_partial(
        std::string_view text,
        size_t* consumed,
        std::string* error = nullptr);

    std::string dump(int indent = -1) const;
    void dump_to(std::string& out, int indent, int depth) const;

    bool operator==(const Json& other) const;

private:
    void copy_from(const Json& other);
    void ensure_array();
    void ensure_object();

    Type type_ = Type::Null;
    bool bool_ = false;
    double number_ = 0.0;
    std::string string_;
    // unique_ptr keeps the variant cheap to copy and stable across moves.
    std::unique_ptr<Array> array_;
    std::unique_ptr<Object> object_;
};

} // namespace hgpl
