#include "madoverse/json.hpp"

#include <cmath>
#include <cstdlib>
#include <set>

namespace madoverse {

class JsonParser {
public:
    JsonParser(const std::string& text, int maxDepth) : s_(text), maxDepth_(maxDepth) {}

    Json document() {
        skip();
        Json value = parseValue(0);
        skip();
        if (i_ != s_.size()) fail("unexpected text after the JSON value");
        return value;
    }

private:
    const std::string& s_;
    size_t i_ = 0;
    int maxDepth_;

    [[noreturn]] void fail(const std::string& what) const {
        size_t line = 1, column = 1;
        for (size_t k = 0; k < i_ && k < s_.size(); ++k) {
            if (s_[k] == '\n') {
                ++line;
                column = 1;
            } else ++column;
        }
        throw JsonError("JSON line " + std::to_string(line) + " column " + std::to_string(column) + ": " + what);
    }

    void skip() {
        while (i_ < s_.size() && (s_[i_] == ' ' || s_[i_] == '\t' || s_[i_] == '\n' || s_[i_] == '\r')) ++i_;
    }

    bool literal(const char* word) {
        size_t n = 0;
        while (word[n]) ++n;
        if (s_.compare(i_, n, word) != 0) return false;
        i_ += n;
        return true;
    }

    Json parseValue(int depth) {
        if (depth > maxDepth_) fail("nesting deeper than " + std::to_string(maxDepth_));
        if (i_ >= s_.size()) fail("unexpected end");
        Json v;
        const char c = s_[i_];
        if (c == '{') {
            v.type_ = Json::Type::object;
            ++i_;
            skip();
            std::set<std::string> keys;
            if (i_ < s_.size() && s_[i_] == '}') {
                ++i_;
                return v;
            }
            for (;;) {
                skip();
                if (i_ >= s_.size() || s_[i_] != '"') fail("expected a string key");
                std::string key = parseString();
                if (!keys.insert(key).second) fail("duplicate key \"" + key + "\"");
                skip();
                if (i_ >= s_.size() || s_[i_] != ':') fail("expected ':'");
                ++i_;
                skip();
                v.members_.emplace_back(std::move(key), parseValue(depth + 1));
                skip();
                if (i_ < s_.size() && s_[i_] == ',') {
                    ++i_;
                    continue;
                }
                if (i_ < s_.size() && s_[i_] == '}') {
                    ++i_;
                    return v;
                }
                fail("expected ',' or '}'");
            }
        }
        if (c == '[') {
            v.type_ = Json::Type::array;
            ++i_;
            skip();
            if (i_ < s_.size() && s_[i_] == ']') {
                ++i_;
                return v;
            }
            for (;;) {
                skip();
                v.items_.push_back(parseValue(depth + 1));
                skip();
                if (i_ < s_.size() && s_[i_] == ',') {
                    ++i_;
                    continue;
                }
                if (i_ < s_.size() && s_[i_] == ']') {
                    ++i_;
                    return v;
                }
                fail("expected ',' or ']'");
            }
        }
        if (c == '"') {
            v.type_ = Json::Type::string;
            v.text_ = parseString();
            return v;
        }
        if (literal("true")) {
            v.type_ = Json::Type::boolean;
            v.bool_ = true;
            return v;
        }
        if (literal("false")) {
            v.type_ = Json::Type::boolean;
            return v;
        }
        if (literal("null")) return v;
        if (c == '-' || (c >= '0' && c <= '9')) return parseNumber();
        fail(std::string("unexpected character '") + c + "'");
    }

    Json parseNumber() {
        const size_t start = i_;
        auto digits = [&] {
            const size_t from = i_;
            while (i_ < s_.size() && s_[i_] >= '0' && s_[i_] <= '9') ++i_;
            return i_ - from;
        };
        if (s_[i_] == '-') ++i_;
        if (i_ < s_.size() && s_[i_] == '0') ++i_;
        else if (digits() == 0) fail("invalid number");
        if (i_ < s_.size() && s_[i_] == '.') {
            ++i_;
            if (digits() == 0) fail("invalid number fraction");
        }
        if (i_ < s_.size() && (s_[i_] == 'e' || s_[i_] == 'E')) {
            ++i_;
            if (i_ < s_.size() && (s_[i_] == '+' || s_[i_] == '-')) ++i_;
            if (digits() == 0) fail("invalid number exponent");
        }
        Json v;
        v.type_ = Json::Type::number;
        v.text_ = s_.substr(start, i_ - start);
        v.number_ = std::strtod(v.text_.c_str(), nullptr);
        if (!std::isfinite(v.number_)) fail("number out of range");
        return v;
    }

    static void appendUtf8(std::string& out, uint32_t cp) {
        if (cp < 0x80) out += char(cp);
        else if (cp < 0x800) {
            out += char(0xC0 | (cp >> 6));
            out += char(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += char(0xE0 | (cp >> 12));
            out += char(0x80 | ((cp >> 6) & 0x3F));
            out += char(0x80 | (cp & 0x3F));
        } else {
            out += char(0xF0 | (cp >> 18));
            out += char(0x80 | ((cp >> 12) & 0x3F));
            out += char(0x80 | ((cp >> 6) & 0x3F));
            out += char(0x80 | (cp & 0x3F));
        }
    }

    uint32_t hex4() {
        if (i_ + 4 > s_.size()) fail("short \\u escape");
        uint32_t v = 0;
        for (int k = 0; k < 4; ++k) {
            const char h = s_[i_++];
            v <<= 4;
            if (h >= '0' && h <= '9') v |= uint32_t(h - '0');
            else if (h >= 'a' && h <= 'f') v |= uint32_t(h - 'a' + 10);
            else if (h >= 'A' && h <= 'F') v |= uint32_t(h - 'A' + 10);
            else fail("invalid \\u escape");
        }
        return v;
    }

    std::string parseString() {
        ++i_; // opening quote
        std::string out;
        for (;;) {
            if (i_ >= s_.size()) fail("unterminated string");
            const unsigned char c = static_cast<unsigned char>(s_[i_++]);
            if (c == '"') return out;
            if (c < 0x20) fail("control character in string");
            if (c != '\\') {
                out += char(c);
                continue;
            }
            if (i_ >= s_.size()) fail("unterminated escape");
            const char e = s_[i_++];
            switch (e) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                uint32_t cp = hex4();
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    if (i_ + 2 > s_.size() || s_[i_] != '\\' || s_[i_ + 1] != 'u') fail("unpaired surrogate");
                    i_ += 2;
                    const uint32_t low = hex4();
                    if (low < 0xDC00 || low > 0xDFFF) fail("invalid surrogate pair");
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) fail("unpaired surrogate");
                appendUtf8(out, cp);
                break;
            }
            default: fail(std::string("invalid escape \\") + e);
            }
        }
    }
};

Json Json::parse(const std::string& text, int maxDepth) { return JsonParser(text, maxDepth).document(); }

namespace {
[[noreturn]] void wrongType(Json::Type have, const char* want) {
    throw JsonError(std::string("expected ") + want + ", found " + jsonTypeName(have));
}
} // namespace

bool Json::boolean() const {
    if (type_ != Type::boolean) wrongType(type_, "boolean");
    return bool_;
}
double Json::number() const {
    if (type_ != Type::number) wrongType(type_, "number");
    return number_;
}
const std::string& Json::string() const {
    if (type_ != Type::string) wrongType(type_, "string");
    return text_;
}
const std::string& Json::numberText() const {
    if (type_ != Type::number) wrongType(type_, "number");
    return text_;
}
const std::vector<Json>& Json::items() const {
    if (type_ != Type::array) wrongType(type_, "array");
    return items_;
}
const std::vector<std::pair<std::string, Json>>& Json::members() const {
    if (type_ != Type::object) wrongType(type_, "object");
    return members_;
}
const Json* Json::find(const std::string& key) const {
    if (type_ != Type::object) wrongType(type_, "object");
    for (const auto& [k, v] : members_)
        if (k == key) return &v;
    return nullptr;
}

const char* jsonTypeName(Json::Type type) {
    switch (type) {
    case Json::Type::null: return "null";
    case Json::Type::boolean: return "boolean";
    case Json::Type::number: return "number";
    case Json::Type::string: return "string";
    case Json::Type::array: return "array";
    case Json::Type::object: return "object";
    }
    return "?";
}

} // namespace madoverse
