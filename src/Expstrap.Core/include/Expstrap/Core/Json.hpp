#pragma once
/// @file Json.hpp
/// @brief Lightweight, zero-dependency RFC 8259 JSON value, parser, and pretty serializer.

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace expstrap::core {

class JsonValue {
public:
    using Array  = std::vector<JsonValue>;
    using Object = std::map<std::string, JsonValue, std::less<>>;

    JsonValue() noexcept : data_(nullptr) {}
    JsonValue(std::nullptr_t) noexcept : data_(nullptr) {}
    JsonValue(bool b) noexcept : data_(b) {}
    JsonValue(int v) noexcept : data_(static_cast<double>(v)) {}
    JsonValue(int64_t v) noexcept : data_(static_cast<double>(v)) {}
    JsonValue(uint64_t v) noexcept : data_(static_cast<double>(v)) {}
    JsonValue(double d) noexcept : data_(d) {}
    JsonValue(const char* s) : data_(std::string(s ? s : "")) {}
    JsonValue(std::string_view sv) : data_(std::string(sv)) {}
    JsonValue(std::string s) noexcept : data_(std::move(s)) {}
    JsonValue(Array a) noexcept : data_(std::move(a)) {}
    JsonValue(Object o) noexcept : data_(std::move(o)) {}

    bool is_null() const noexcept { return std::holds_alternative<std::nullptr_t>(data_); }
    bool is_bool() const noexcept { return std::holds_alternative<bool>(data_); }
    bool is_number() const noexcept { return std::holds_alternative<double>(data_); }
    bool is_string() const noexcept { return std::holds_alternative<std::string>(data_); }
    bool is_array() const noexcept { return std::holds_alternative<Array>(data_); }
    bool is_object() const noexcept { return std::holds_alternative<Object>(data_); }

    bool as_bool(bool fallback = false) const noexcept;
    double as_number(double fallback = 0.0) const noexcept;
    int64_t as_int64(int64_t fallback = 0) const noexcept;
    std::string as_string(std::string_view fallback = "") const;
    const Array& as_array() const noexcept;
    Array& as_array_mut();
    const Object& as_object() const noexcept;
    Object& as_object_mut();

    bool contains(std::string_view key) const noexcept;
    const JsonValue& get(std::string_view key) const noexcept;

    bool get_bool(std::string_view key, bool fallback = false) const noexcept {
        return get(key).as_bool(fallback);
    }
    double get_number(std::string_view key, double fallback = 0.0) const noexcept {
        return get(key).as_number(fallback);
    }
    int64_t get_int64(std::string_view key, int64_t fallback = 0) const noexcept {
        return get(key).as_int64(fallback);
    }
    std::string get_string(std::string_view key, std::string_view fallback = "") const {
        return get(key).as_string(fallback);
    }

    JsonValue& operator[](const std::string& key);

    static bool parse(std::string_view input, JsonValue& out, std::string* error_out = nullptr);
    std::string dump(int indent = 2) const;

private:
    std::variant<std::nullptr_t, bool, double, std::string, Array, Object> data_;
};

} // namespace expstrap::core
