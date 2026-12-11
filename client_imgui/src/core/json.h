// Minimal JSON value: parse, build, dump. Object key order is preserved.
#pragma once
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace json {

struct ParseError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

class Value {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    Value() = default;
    Value(std::nullptr_t) {}
    Value(bool b) : t_(Type::Bool), b_(b) {}
    Value(int n) : t_(Type::Number), n_(n) {}
    Value(long n) : t_(Type::Number), n_(double(n)) {}
    Value(long long n) : t_(Type::Number), n_(double(n)) {}
    Value(double n) : t_(Type::Number), n_(n) {}
    Value(const char* s) : t_(Type::String), s_(s) {}
    Value(std::string s) : t_(Type::String), s_(std::move(s)) {}

    static Value array() { Value v; v.t_ = Type::Array; return v; }
    static Value object() { Value v; v.t_ = Type::Object; return v; }
    static Value parse(std::string_view text);  // throws ParseError

    Type type() const { return t_; }
    bool isNull() const { return t_ == Type::Null; }
    bool isBool() const { return t_ == Type::Bool; }
    bool isNumber() const { return t_ == Type::Number; }
    bool isString() const { return t_ == Type::String; }
    bool isArray() const { return t_ == Type::Array; }
    bool isObject() const { return t_ == Type::Object; }

    // Lenient accessors: return the fallback on type mismatch.
    bool asBool(bool fb = false) const { return t_ == Type::Bool ? b_ : fb; }
    double asNumber(double fb = 0) const { return t_ == Type::Number ? n_ : fb; }
    long long asInt(long long fb = 0) const { return t_ == Type::Number ? (long long)n_ : fb; }
    const std::string& asString() const;
    std::string str(const std::string& fb = "") const { return t_ == Type::String ? s_ : fb; }

    // Arrays
    size_t size() const { return t_ == Type::Array ? arr_.size() : t_ == Type::Object ? vals_.size() : 0; }
    const Value& operator[](size_t i) const;
    const std::vector<Value>& items() const { return arr_; }
    Value& push(Value v);

    // Objects
    const Value& operator[](std::string_view key) const;  // null if missing
    const Value* find(std::string_view key) const;
    Value& set(std::string key, Value v);                 // insert or replace
    const std::vector<std::string>& keys() const { return keys_; }
    const std::vector<Value>& values() const { return vals_; }

    std::string dump() const;

private:
    void dumpTo(std::string& out) const;
    Type t_ = Type::Null;
    bool b_ = false;
    double n_ = 0;
    std::string s_;
    std::vector<Value> arr_;
    std::vector<std::string> keys_;
    std::vector<Value> vals_;
};

void escapeString(std::string& out, std::string_view s);

}  // namespace json
