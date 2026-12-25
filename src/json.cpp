#include "json.hpp"

#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iomanip>
#include <sstream>

namespace codex {

namespace {

void append_utf8(std::string& out, uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        out.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

void escape_string(std::string& out, const std::string& s) {
    out.push_back('"');
    for (unsigned char c : s) {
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

class Parser {
public:
    explicit Parser(std::string_view s) : s_(s) {}

    std::optional<Json> parse_root(std::string* err) {
        skip_ws();
        auto val = parse_value(0);
        if (!val) {
            if (err) *err = error_;
            return std::nullopt;
        }
        skip_ws();
        if (pos_ != s_.size()) {
            if (err) *err = "Unexpected trailing characters at offset " + std::to_string(pos_);
            return std::nullopt;
        }
        return val;
    }

private:
    std::string_view s_;
    size_t pos_ = 0;
    std::string error_;
    static constexpr int kMaxDepth = 128;

    void skip_ws() {
        while (pos_ < s_.size()) {
            char c = s_[pos_];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    bool fail(const std::string& msg) {
        if (error_.empty()) {
            error_ = msg + " at offset " + std::to_string(pos_);
        }
        return false;
    }

    std::optional<Json> parse_value(int depth) {
        if (depth > kMaxDepth) {
            fail("Maximum JSON nesting depth exceeded");
            return std::nullopt;
        }
        skip_ws();
        if (pos_ >= s_.size()) {
            fail("Unexpected end of input");
            return std::nullopt;
        }
        char c = s_[pos_];
        if (c == '{') return parse_object(depth + 1);
        if (c == '[') return parse_array(depth + 1);
        if (c == '"') {
            auto str = parse_string();
            if (!str) return std::nullopt;
            return Json(std::move(*str));
        }
        if (c == 't') return parse_literal("true", Json(true));
        if (c == 'f') return parse_literal("false", Json(false));
        if (c == 'n') return parse_literal("null", Json(nullptr));
        if (c == '-' || (c >= '0' && c <= '9')) return parse_number();

        fail(std::string("Unexpected character '") + c + "'");
        return std::nullopt;
    }

    std::optional<Json> parse_literal(std::string_view lit, Json result) {
        if (s_.substr(pos_, lit.size()) == lit) {
            pos_ += lit.size();
            return result;
        }
        fail("Invalid literal");
        return std::nullopt;
    }

    bool parse_hex4(uint32_t& out) {
        if (pos_ + 4 > s_.size()) {
            return fail("Truncated \\u escape");
        }
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            char c = s_[pos_++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= static_cast<uint32_t>(c - 'A' + 10);
            else return fail("Invalid hex digit in \\u escape");
        }
        out = v;
        return true;
    }

    std::optional<std::string> parse_string() {
        if (pos_ >= s_.size() || s_[pos_] != '"') {
            fail("Expected '\"'");
            return std::nullopt;
        }
        ++pos_;
        std::string out;
        while (pos_ < s_.size()) {
            char c = s_[pos_++];
            if (c == '"') {
                return out;
            }
            if (static_cast<unsigned char>(c) < 0x20) {
                fail("Unescaped control character in string");
                return std::nullopt;
            }
            if (c == '\\') {
                if (pos_ >= s_.size()) {
                    fail("Unexpected end of string escape");
                    return std::nullopt;
                }
                char esc = s_[pos_++];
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
                        if (!parse_hex4(cp)) return std::nullopt;
                        if (cp >= 0xD800 && cp <= 0xDBFF) {
                            if (pos_ + 2 <= s_.size() && s_[pos_] == '\\' && s_[pos_ + 1] == 'u') {
                                pos_ += 2;
                                uint32_t low = 0;
                                if (!parse_hex4(low)) return std::nullopt;
                                if (low >= 0xDC00 && low <= 0xDFFF) {
                                    cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                                } else {
                                    fail("Invalid UTF-16 low surrogate");
                                    return std::nullopt;
                                }
                            } else {
                                fail("Missing UTF-16 low surrogate");
                                return std::nullopt;
                            }
                        }
                        append_utf8(out, cp);
                        break;
                    }
                    default:
                        fail("Invalid escape sequence");
                        return std::nullopt;
                }
            } else {
                out.push_back(c);
            }
        }
        fail("Unterminated string");
        return std::nullopt;
    }

    std::optional<Json> parse_number() {
        size_t start = pos_;
        if (s_[pos_] == '-') ++pos_;
        if (pos_ >= s_.size()) {
            fail("Invalid number");
            return std::nullopt;
        }
        if (s_[pos_] == '0') {
            ++pos_;
        } else if (s_[pos_] >= '1' && s_[pos_] <= '9') {
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        } else {
            fail("Invalid number");
            return std::nullopt;
        }

        bool is_float = false;
        if (pos_ < s_.size() && s_[pos_] == '.') {
            is_float = true;
            ++pos_;
            if (pos_ >= s_.size() || s_[pos_] < '0' || s_[pos_] > '9') {
                fail("Invalid fractional number");
                return std::nullopt;
            }
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            is_float = true;
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            if (pos_ >= s_.size() || s_[pos_] < '0' || s_[pos_] > '9') {
                fail("Invalid exponent");
                return std::nullopt;
            }
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        }

        std::string_view token = s_.substr(start, pos_ - start);
        if (!is_float) {
            int64_t iv = 0;
            auto res = std::from_chars(token.data(), token.data() + token.size(), iv);
            if (res.ec == std::errc() && res.ptr == token.data() + token.size()) {
                return Json(iv);
            }
        }
        std::string tmp(token);
        char* endptr = nullptr;
        double dv = std::strtod(tmp.c_str(), &endptr);
        if (endptr != tmp.c_str() + tmp.size() || !std::isfinite(dv)) {
            fail("Number out of range");
            return std::nullopt;
        }
        return Json(dv);
    }

    std::optional<Json> parse_array(int depth) {
        ++pos_; // '['
        Json::Array arr;
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == ']') {
            ++pos_;
            return Json(std::move(arr));
        }
        while (pos_ < s_.size()) {
            auto val = parse_value(depth);
            if (!val) return std::nullopt;
            arr.push_back(std::move(*val));
            skip_ws();
            if (pos_ >= s_.size()) {
                fail("Unterminated array");
                return std::nullopt;
            }
            if (s_[pos_] == ']') {
                ++pos_;
                return Json(std::move(arr));
            }
            if (s_[pos_] != ',') {
                fail("Expected ',' or ']' in array");
                return std::nullopt;
            }
            ++pos_;
        }
        fail("Unterminated array");
        return std::nullopt;
    }

    std::optional<Json> parse_object(int depth) {
        ++pos_; // '{'
        Json::Object obj;
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == '}') {
            ++pos_;
            return Json(std::move(obj));
        }
        while (pos_ < s_.size()) {
            skip_ws();
            auto key = parse_string();
            if (!key) return std::nullopt;
            skip_ws();
            if (pos_ >= s_.size() || s_[pos_] != ':') {
                fail("Expected ':' after object key");
                return std::nullopt;
            }
            ++pos_;
            auto val = parse_value(depth);
            if (!val) return std::nullopt;
            obj[std::move(*key)] = std::move(*val);
            skip_ws();
            if (pos_ >= s_.size()) {
                fail("Unterminated object");
                return std::nullopt;
            }
            if (s_[pos_] == '}') {
                ++pos_;
                return Json(std::move(obj));
            }
            if (s_[pos_] != ',') {
                fail("Expected ',' or '}' in object");
                return std::nullopt;
            }
            ++pos_;
        }
        fail("Unterminated object");
        return std::nullopt;
    }
};

} // namespace

Json::Type Json::type() const {
    if (is_null()) return Type::Null;
    if (is_bool()) return Type::Bool;
    if (is_int()) return Type::Int;
    if (is_double()) return Type::Double;
    if (is_string()) return Type::String;
    if (is_array()) return Type::Array;
    return Type::Object;
}

bool Json::as_bool(bool def) const {
    if (auto* p = std::get_if<bool>(&value_)) return *p;
    return def;
}

int64_t Json::as_int(int64_t def) const {
    if (auto* p = std::get_if<int64_t>(&value_)) return *p;
    if (auto* p = std::get_if<double>(&value_)) return static_cast<int64_t>(*p);
    return def;
}

double Json::as_double(double def) const {
    if (auto* p = std::get_if<double>(&value_)) return *p;
    if (auto* p = std::get_if<int64_t>(&value_)) return static_cast<double>(*p);
    return def;
}

std::string Json::as_string(const std::string& def) const {
    if (auto* p = std::get_if<std::string>(&value_)) return *p;
    return def;
}

const Json::Array& Json::as_array() const {
    static const Array kEmpty;
    if (auto* p = std::get_if<Array>(&value_)) return *p;
    return kEmpty;
}

Json::Array& Json::as_array() {
    if (!is_array()) value_ = Array{};
    return std::get<Array>(value_);
}

const Json::Object& Json::as_object() const {
    static const Object kEmpty;
    if (auto* p = std::get_if<Object>(&value_)) return *p;
    return kEmpty;
}

Json::Object& Json::as_object() {
    if (!is_object()) value_ = Object{};
    return std::get<Object>(value_);
}

bool Json::contains(const std::string& key) const {
    return find(key) != nullptr;
}

const Json* Json::find(const std::string& key) const {
    if (auto* obj = std::get_if<Object>(&value_)) {
        auto it = obj->find(key);
        if (it != obj->end()) return &it->second;
    }
    return nullptr;
}

Json* Json::find(const std::string& key) {
    if (auto* obj = std::get_if<Object>(&value_)) {
        auto it = obj->find(key);
        if (it != obj->end()) return &it->second;
    }
    return nullptr;
}

Json& Json::operator[](const std::string& key) {
    if (!is_object()) value_ = Object{};
    return std::get<Object>(value_)[key];
}

const Json& Json::at(const std::string& key) const {
    static const Json kNull;
    if (const Json* p = find(key)) return *p;
    return kNull;
}

std::optional<std::string> Json::get_string(const std::string& key) const {
    const Json* p = find(key);
    if (p && p->is_string()) return p->as_string();
    return std::nullopt;
}

std::optional<int64_t> Json::get_int(const std::string& key) const {
    const Json* p = find(key);
    if (p && p->is_number()) return p->as_int();
    return std::nullopt;
}

std::optional<double> Json::get_double(const std::string& key) const {
    const Json* p = find(key);
    if (p && p->is_number()) return p->as_double();
    return std::nullopt;
}

std::optional<bool> Json::get_bool(const std::string& key) const {
    const Json* p = find(key);
    if (p && p->is_bool()) return p->as_bool();
    return std::nullopt;
}

std::string Json::dump(int indent) const {
    std::string out;
    dump_impl(out, indent, 0);
    return out;
}

void Json::dump_impl(std::string& out, int indent, int level) const {
    if (is_null()) {
        out += "null";
    } else if (is_bool()) {
        out += as_bool() ? "true" : "false";
    } else if (is_int()) {
        out += std::to_string(std::get<int64_t>(value_));
    } else if (is_double()) {
        double v = std::get<double>(value_);
        if (!std::isfinite(v)) {
            out += "null";
        } else {
            std::ostringstream oss;
            oss << std::setprecision(15) << v;
            out += oss.str();
        }
    } else if (is_string()) {
        escape_string(out, std::get<std::string>(value_));
    } else if (is_array()) {
        const auto& arr = std::get<Array>(value_);
        if (arr.empty()) {
            out += "[]";
            return;
        }
        out.push_back('[');
        for (size_t i = 0; i < arr.size(); ++i) {
            if (i > 0) out.push_back(',');
            if (indent >= 0) {
                out.push_back('\n');
                out.append(static_cast<size_t>((level + 1) * indent), ' ');
            }
            arr[i].dump_impl(out, indent, level + 1);
        }
        if (indent >= 0) {
            out.push_back('\n');
            out.append(static_cast<size_t>(level * indent), ' ');
        }
        out.push_back(']');
    } else if (is_object()) {
        const auto& obj = std::get<Object>(value_);
        if (obj.empty()) {
            out += "{}";
            return;
        }
        out.push_back('{');
        size_t i = 0;
        for (const auto& [k, v] : obj) {
            if (i++ > 0) out.push_back(',');
            if (indent >= 0) {
                out.push_back('\n');
                out.append(static_cast<size_t>((level + 1) * indent), ' ');
            }
            escape_string(out, k);
            out.push_back(':');
            if (indent >= 0) out.push_back(' ');
            v.dump_impl(out, indent, level + 1);
        }
        if (indent >= 0) {
            out.push_back('\n');
            out.append(static_cast<size_t>(level * indent), ' ');
        }
        out.push_back('}');
    }
}

std::optional<Json> Json::parse(std::string_view input, std::string* error) {
    Parser parser(input);
    return parser.parse_root(error);
}

} // namespace codex
