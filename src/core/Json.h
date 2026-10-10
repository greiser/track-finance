// Minimal JSON reader (RFC 8259) for provider responses: objects, arrays, strings (with \u
// escapes, surrogate pairs), numbers (kept as their source text too, so prices are read without
// a binary round trip), true / false / null. Parsing never throws: a malformed document gives
// an invalid root (ok() false). Lookups on missing members return a shared null value, so
// chains like v["chart"]["result"][0]["meta"] are safe.
#pragma once
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace tf::json {

class Value {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type() const { return type_; }
    bool isNull() const { return type_ == Type::Null; }
    bool isNumber() const { return type_ == Type::Number; }
    bool isString() const { return type_ == Type::String; }
    bool isArray() const { return type_ == Type::Array; }
    bool isObject() const { return type_ == Type::Object; }

    const Value& operator[](const std::string& key) const;
    const Value& operator[](size_t i) const;
    size_t size() const { return type_ == Type::Array ? items_.size() : type_ == Type::Object ? members_.size() : 0; }
    bool has(const std::string& key) const { return members_.count(key) != 0; }

    // Number value; a numeric string ("336.64") is read too. nullopt otherwise.
    std::optional<double> number() const;
    // The number's text as written ("380.6000061035156").
    const std::string& numberText() const { return text_; }
    // String value ("" for non-strings).
    const std::string& str() const { return text_; }
    bool boolean() const { return type_ == Type::Bool && flag_; }

    // Builders used by the parser.
    static Value makeNull() { return Value(); }
    static Value makeBool(bool b) { Value v; v.type_ = Type::Bool; v.flag_ = b; return v; }
    static Value makeNumber(std::string t) { Value v; v.type_ = Type::Number; v.text_ = std::move(t); return v; }
    static Value makeString(std::string t) { Value v; v.type_ = Type::String; v.text_ = std::move(t); return v; }
    static Value makeArray() { Value v; v.type_ = Type::Array; return v; }
    static Value makeObject() { Value v; v.type_ = Type::Object; return v; }
    std::vector<Value>& items() { return items_; }
    std::map<std::string, Value>& members() { return members_; }
    const std::vector<Value>& items() const { return items_; }
    const std::map<std::string, Value>& members() const { return members_; }

private:
    Type type_ = Type::Null;
    bool flag_ = false;
    std::string text_;
    std::vector<Value> items_;
    std::map<std::string, Value> members_;
};

struct Document {
    Value root;
    bool ok = false;
    std::string error;  // where parsing stopped, for messages
};

Document parse(std::string_view text);

}  // namespace tf::json
