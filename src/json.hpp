#pragma once

#include <concepts>
#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace codex {

class Json {
public:
    using Object = std::map<std::string, Json>;
    using Array = std::vector<Json>;

    enum class Type {
        Null,
        Bool,
        Int,
        Double,
        String,
        Array,
        Object
    };

    Json() : value_(std::monostate{}) {}
    Json(std::nullptr_t) : value_(std::monostate{}) {}
    Json(bool v) : value_(v) {}
    template <typename T>
    requires (std::integral<T> && !std::same_as<T, bool>)
    Json(T v) : value_(static_cast<int64_t>(v)) {}
    Json(double v) : value_(v) {}
    Json(const char* v) : value_(std::string(v ? v : "")) {}
    Json(std::string v) : value_(std::move(v)) {}
    Json(std::string_view v) : value_(std::string(v)) {}
    Json(Array v) : value_(std::move(v)) {}
    Json(Object v) : value_(std::move(v)) {}

    static Json object() { return Json(Object{}); }
    static Json array() { return Json(Array{}); }

    Type type() const;
    bool is_null() const { return std::holds_alternative<std::monostate>(value_); }
    bool is_bool() const { return std::holds_alternative<bool>(value_); }
    bool is_int() const { return std::holds_alternative<int64_t>(value_); }
    bool is_double() const { return std::holds_alternative<double>(value_); }
    bool is_number() const { return is_int() || is_double(); }
    bool is_string() const { return std::holds_alternative<std::string>(value_); }
    bool is_array() const { return std::holds_alternative<Array>(value_); }
    bool is_object() const { return std::holds_alternative<Object>(value_); }

    bool as_bool(bool def = false) const;
    int64_t as_int(int64_t def = 0) const;
    double as_double(double def = 0.0) const;
    std::string as_string(const std::string& def = "") const;
    const Array& as_array() const;
    Array& as_array();
    const Object& as_object() const;
    Object& as_object();

    bool contains(const std::string& key) const;
    const Json* find(const std::string& key) const;
    Json* find(const std::string& key);

    Json& operator[](const std::string& key);
    const Json& at(const std::string& key) const;

    std::optional<std::string> get_string(const std::string& key) const;
    std::optional<int64_t> get_int(const std::string& key) const;
    std::optional<double> get_double(const std::string& key) const;
    std::optional<bool> get_bool(const std::string& key) const;

    std::string dump(int indent = -1) const;

    static std::optional<Json> parse(std::string_view input, std::string* error = nullptr);

private:
    std::variant<std::monostate, bool, int64_t, double, std::string, Array, Object> value_;

    void dump_impl(std::string& out, int indent, int level) const;
};

} // namespace codex
