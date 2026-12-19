#pragma once

// Strict JSON (RFC 8259) for pack manifests and API bodies. OpenCV's FileStorage reads JSON
// loosely (no null, booleans become integers, duplicate keys pass), which a data contract
// between two processes must not do. Numbers keep their source text so 64-bit integers are exact.
#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace madoverse {

struct JsonError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

class Json {
public:
    enum class Type { null, boolean, number, string, array, object };

    // Throws JsonError (with line and column) on any syntax error, duplicate key, nesting deeper
    // than maxDepth, or text after the value.
    static Json parse(const std::string& text, int maxDepth = 64);

    Type type() const { return type_; }
    bool isNull() const { return type_ == Type::null; }
    bool isBool() const { return type_ == Type::boolean; }
    bool isNumber() const { return type_ == Type::number; }
    bool isString() const { return type_ == Type::string; }
    bool isArray() const { return type_ == Type::array; }
    bool isObject() const { return type_ == Type::object; }

    bool boolean() const;
    double number() const;                  // finite by construction
    const std::string& string() const;
    const std::string& numberText() const;  // the literal as written
    const std::vector<Json>& items() const;
    const std::vector<std::pair<std::string, Json>>& members() const;
    const Json* find(const std::string& key) const; // nullptr if absent (objects only)

private:
    Type type_ = Type::null;
    bool bool_ = false;
    double number_ = 0;
    std::string text_; // string value, or number literal
    std::vector<Json> items_;
    std::vector<std::pair<std::string, Json>> members_;
    friend class JsonParser;
};

const char* jsonTypeName(Json::Type type);

// The JSON string literal for text: quotes and backslashes escaped, control characters as \u00XX,
// every other byte (UTF-8 included) as it is. The one quoting function for JSON written by hand.
inline std::string jsonQuote(const std::string& text) {
    static const char hex[] = "0123456789abcdef";
    std::string out;
    out.reserve(text.size() + 2);
    out += '"';
    for (unsigned char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += char(c);
        } else if (c < 0x20) {
            out += "\\u00";
            out += hex[c >> 4];
            out += hex[c & 15];
        } else {
            out += char(c);
        }
    }
    out += '"';
    return out;
}

} // namespace madoverse
