#include "Expstrap/Core/Json.hpp"

#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace expstrap::core {

namespace {

const JsonValue kNullValue{};
const JsonValue::Array kEmptyArray{};
const JsonValue::Object kEmptyObject{};

class Parser {
public:
    explicit Parser(std::string_view src) : src_(src) {
        // Strip UTF-8 BOM if present
        if (src_.size() >= 3 &&
            static_cast<unsigned char>(src_[0]) == 0xEF &&
            static_cast<unsigned char>(src_[1]) == 0xBB &&
            static_cast<unsigned char>(src_[2]) == 0xBF) {
            pos_ = 3;
        }
    }

    bool parse_root(JsonValue& out, std::string& err) {
        skip_ws();
        if (!parse_value(out, err)) {
            return false;
        }
        skip_ws();
        if (pos_ != src_.size()) {
            err = "Unexpected trailing characters at byte " + std::to_string(pos_);
            return false;
        }
        return true;
    }

private:
    std::string_view src_;
    size_t pos_ = 0;

    void skip_ws() {
        while (pos_ < src_.size()) {
            const char c = src_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++pos_;
            } else if (c == '/' && pos_ + 1 < src_.size() && src_[pos_ + 1] == '/') {
                // Allow JSONC line comments in user-edited configs
                pos_ += 2;
                while (pos_ < src_.size() && src_[pos_] != '\n') {
                    ++pos_;
                }
            } else {
                break;
            }
        }
    }

    bool match(std::string_view lit) {
        if (src_.substr(pos_, lit.size()) == lit) {
            pos_ += lit.size();
            return true;
        }
        return false;
    }

    bool parse_value(JsonValue& out, std::string& err) {
        skip_ws();
        if (pos_ >= src_.size()) {
            err = "Unexpected end of JSON input";
            return false;
        }
        const char c = src_[pos_];
        if (c == 'n') {
            if (match("null")) {
                out = JsonValue(nullptr);
                return true;
            }
            err = "Invalid token near 'n' at byte " + std::to_string(pos_);
            return false;
        }
        if (c == 't') {
            if (match("true")) {
                out = JsonValue(true);
                return true;
            }
            err = "Invalid token near 't' at byte " + std::to_string(pos_);
            return false;
        }
        if (c == 'f') {
            if (match("false")) {
                out = JsonValue(false);
                return true;
            }
            err = "Invalid token near 'f' at byte " + std::to_string(pos_);
            return false;
        }
        if (c == '"') {
            std::string s;
            if (!parse_string(s, err)) {
                return false;
            }
            out = JsonValue(std::move(s));
            return true;
        }
        if (c == '[') {
            return parse_array(out, err);
        }
        if (c == '{') {
            return parse_object(out, err);
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            return parse_number(out, err);
        }
        err = std::string("Unexpected character '") + c + "' at byte " + std::to_string(pos_);
        return false;
    }

    static void append_utf8(std::string& dst, uint32_t cp) {
        if (cp <= 0x7Fu) {
            dst.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FFu) {
            dst.push_back(static_cast<char>(0xC0u | ((cp >> 6) & 0x1Fu)));
            dst.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0xFFFFu) {
            dst.push_back(static_cast<char>(0xE0u | ((cp >> 12) & 0x0Fu)));
            dst.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            dst.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else {
            dst.push_back(static_cast<char>(0xF0u | ((cp >> 18) & 0x07u)));
            dst.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
            dst.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            dst.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    }

    bool parse_hex4(uint32_t& cp) {
        if (pos_ + 4 > src_.size()) {
            return false;
        }
        cp = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = src_[pos_++];
            cp <<= 4;
            if (c >= '0' && c <= '9') cp |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') cp |= static_cast<uint32_t>(10 + c - 'a');
            else if (c >= 'A' && c <= 'F') cp |= static_cast<uint32_t>(10 + c - 'A');
            else return false;
        }
        return true;
    }

    bool parse_string(std::string& out, std::string& err) {
        ++pos_; // skip opening '"'
        out.clear();
        while (pos_ < src_.size()) {
            const char c = src_[pos_++];
            if (c == '"') {
                return true;
            }
            if (static_cast<unsigned char>(c) < 0x20u) {
                err = "Unescaped control character in string";
                return false;
            }
            if (c == '\\') {
                if (pos_ >= src_.size()) {
                    err = "Unterminated escape sequence";
                    return false;
                }
                const char esc = src_[pos_++];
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
                        uint32_t cp = 0;
                        if (!parse_hex4(cp)) {
                            err = "Invalid \\uXXXX hex escape";
                            return false;
                        }
                        if (cp >= 0xD800u && cp <= 0xDBFFu && pos_ + 2 <= src_.size() &&
                            src_[pos_] == '\\' && src_[pos_ + 1] == 'u') {
                            pos_ += 2;
                            uint32_t low = 0;
                            if (!parse_hex4(low) || low < 0xDC00u || low > 0xDFFFu) {
                                err = "Invalid UTF-16 surrogate pair";
                                return false;
                            }
                            cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
                        }
                        append_utf8(out, cp);
                        break;
                    }
                    default:
                        err = std::string("Unknown escape '\\") + esc + "'";
                        return false;
                }
            } else {
                out.push_back(c);
            }
        }
        err = "Unterminated string literal";
        return false;
    }

    bool parse_number(JsonValue& out, std::string& err) {
        const size_t start = pos_;
        if (src_[pos_] == '-') ++pos_;
        if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9') {
            err = "Malformed number at byte " + std::to_string(start);
            return false;
        }
        if (src_[pos_] == '0') {
            ++pos_;
        } else {
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        }
        if (pos_ < src_.size() && src_[pos_] == '.') {
            ++pos_;
            if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9') {
                err = "Malformed fraction in number";
                return false;
            }
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
            if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9') {
                err = "Malformed exponent in number";
                return false;
            }
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        }
        const std::string token(src_.substr(start, pos_ - start));
        char* endptr = nullptr;
        const double val = std::strtod(token.c_str(), &endptr);
        if (endptr != token.c_str() + token.size() || !std::isfinite(val)) {
            err = "Numeric overflow or invalid number";
            return false;
        }
        out = JsonValue(val);
        return true;
    }

    bool parse_array(JsonValue& out, std::string& err) {
        ++pos_; // '['
        JsonValue::Array arr;
        skip_ws();
        if (pos_ < src_.size() && src_[pos_] == ']') {
            ++pos_;
            out = JsonValue(std::move(arr));
            return true;
        }
        while (true) {
            JsonValue elem;
            if (!parse_value(elem, err)) return false;
            arr.push_back(std::move(elem));
            skip_ws();
            if (pos_ < src_.size() && src_[pos_] == ',') {
                ++pos_;
                skip_ws();
                // Allow trailing comma in user-edited JSON files
                if (pos_ < src_.size() && src_[pos_] == ']') {
                    ++pos_;
                    break;
                }
                continue;
            }
            if (pos_ < src_.size() && src_[pos_] == ']') {
                ++pos_;
                break;
            }
            err = "Expected ',' or ']' in array at byte " + std::to_string(pos_);
            return false;
        }
        out = JsonValue(std::move(arr));
        return true;
    }

    bool parse_object(JsonValue& out, std::string& err) {
        ++pos_; // '{'
        JsonValue::Object obj;
        skip_ws();
        if (pos_ < src_.size() && src_[pos_] == '}') {
            ++pos_;
            out = JsonValue(std::move(obj));
            return true;
        }
        while (true) {
            skip_ws();
            if (pos_ >= src_.size() || src_[pos_] != '"') {
                err = "Expected string key in object at byte " + std::to_string(pos_);
                return false;
            }
            std::string key;
            if (!parse_string(key, err)) return false;
            skip_ws();
            if (pos_ >= src_.size() || src_[pos_] != ':') {
                err = "Expected ':' after object key at byte " + std::to_string(pos_);
                return false;
            }
            ++pos_;
            JsonValue val;
            if (!parse_value(val, err)) return false;
            obj[std::move(key)] = std::move(val);
            skip_ws();
            if (pos_ < src_.size() && src_[pos_] == ',') {
                ++pos_;
                skip_ws();
                // Allow trailing comma in user-edited JSON files
                if (pos_ < src_.size() && src_[pos_] == '}') {
                    ++pos_;
                    break;
                }
                continue;
            }
            if (pos_ < src_.size() && src_[pos_] == '}') {
                ++pos_;
                break;
            }
            err = "Expected ',' or '}' in object at byte " + std::to_string(pos_);
            return false;
        }
        out = JsonValue(std::move(obj));
        return true;
    }
};

void escape_string(std::string_view sv, std::string& out) {
    out.push_back('"');
    for (unsigned char c : sv) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20u) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
}

void dump_impl(const JsonValue& v, std::string& out, int indent, int depth) {
    if (v.is_null()) {
        out += "null";
    } else if (v.is_bool()) {
        out += v.as_bool() ? "true" : "false";
    } else if (v.is_number()) {
        const double d = v.as_number();
        const double rounded = std::round(d);
        if (std::fabs(d - rounded) < 1e-12 && std::fabs(d) < 9e15) {
            out += std::to_string(static_cast<int64_t>(rounded));
        } else {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%.15g", d);
            out += buf;
        }
    } else if (v.is_string()) {
        escape_string(v.as_string(), out);
    } else if (v.is_array()) {
        const auto& arr = v.as_array();
        if (arr.empty()) {
            out += "[]";
            return;
        }
        out.push_back('[');
        for (size_t i = 0; i < arr.size(); ++i) {
            if (indent >= 0) {
                out.push_back('\n');
                out.append(static_cast<size_t>((depth + 1) * indent), ' ');
            }
            dump_impl(arr[i], out, indent, depth + 1);
            if (i + 1 < arr.size()) out.push_back(',');
        }
        if (indent >= 0) {
            out.push_back('\n');
            out.append(static_cast<size_t>(depth * indent), ' ');
        }
        out.push_back(']');
    } else if (v.is_object()) {
        const auto& obj = v.as_object();
        if (obj.empty()) {
            out += "{}";
            return;
        }
        out.push_back('{');
        size_t i = 0;
        for (const auto& [k, val] : obj) {
            if (indent >= 0) {
                out.push_back('\n');
                out.append(static_cast<size_t>((depth + 1) * indent), ' ');
            }
            escape_string(k, out);
            out.push_back(':');
            if (indent >= 0) out.push_back(' ');
            dump_impl(val, out, indent, depth + 1);
            if (++i < obj.size()) out.push_back(',');
        }
        if (indent >= 0) {
            out.push_back('\n');
            out.append(static_cast<size_t>(depth * indent), ' ');
        }
        out.push_back('}');
    }
}

} // namespace

bool JsonValue::as_bool(bool fallback) const noexcept {
    if (const auto* p = std::get_if<bool>(&data_)) return *p;
    return fallback;
}

double JsonValue::as_number(double fallback) const noexcept {
    if (const auto* p = std::get_if<double>(&data_)) return *p;
    return fallback;
}

int64_t JsonValue::as_int64(int64_t fallback) const noexcept {
    if (const auto* p = std::get_if<double>(&data_)) return static_cast<int64_t>(std::llround(*p));
    return fallback;
}

std::string JsonValue::as_string(std::string_view fallback) const {
    if (const auto* p = std::get_if<std::string>(&data_)) return *p;
    return std::string(fallback);
}

const JsonValue::Array& JsonValue::as_array() const noexcept {
    if (const auto* p = std::get_if<Array>(&data_)) return *p;
    return kEmptyArray;
}

JsonValue::Array& JsonValue::as_array_mut() {
    if (!is_array()) data_ = Array{};
    return std::get<Array>(data_);
}

const JsonValue::Object& JsonValue::as_object() const noexcept {
    if (const auto* p = std::get_if<Object>(&data_)) return *p;
    return kEmptyObject;
}

JsonValue::Object& JsonValue::as_object_mut() {
    if (!is_object()) data_ = Object{};
    return std::get<Object>(data_);
}

bool JsonValue::contains(std::string_view key) const noexcept {
    if (const auto* p = std::get_if<Object>(&data_)) {
        return p->find(key) != p->end();
    }
    return false;
}

const JsonValue& JsonValue::get(std::string_view key) const noexcept {
    if (const auto* p = std::get_if<Object>(&data_)) {
        const auto it = p->find(key);
        if (it != p->end()) return it->second;
    }
    return kNullValue;
}

JsonValue& JsonValue::operator[](const std::string& key) {
    return as_object_mut()[key];
}

bool JsonValue::parse(std::string_view input, JsonValue& out, std::string* error_out) {
    Parser p(input);
    std::string err;
    if (!p.parse_root(out, err)) {
        if (error_out) *error_out = std::move(err);
        return false;
    }
    return true;
}

std::string JsonValue::dump(int indent) const {
    std::string out;
    out.reserve(256);
    dump_impl(*this, out, indent, 0);
    return out;
}

} // namespace expstrap::core
