#include "json.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace json {

static const Value kNull;
static const std::string kEmpty;

const std::string& Value::asString() const { return t_ == Type::String ? s_ : kEmpty; }

const Value& Value::operator[](size_t i) const {
    return (t_ == Type::Array && i < arr_.size()) ? arr_[i] : kNull;
}

Value& Value::push(Value v) {
    if (t_ != Type::Array) { *this = array(); }
    arr_.push_back(std::move(v));
    return arr_.back();
}

const Value* Value::find(std::string_view key) const {
    if (t_ != Type::Object) return nullptr;
    for (size_t i = 0; i < keys_.size(); ++i)
        if (keys_[i] == key) return &vals_[i];
    return nullptr;
}

const Value& Value::operator[](std::string_view key) const {
    const Value* v = find(key);
    return v ? *v : kNull;
}

Value& Value::set(std::string key, Value v) {
    if (t_ != Type::Object) { *this = object(); }
    for (size_t i = 0; i < keys_.size(); ++i)
        if (keys_[i] == key) { vals_[i] = std::move(v); return vals_[i]; }
    keys_.push_back(std::move(key));
    vals_.push_back(std::move(v));
    return vals_.back();
}

// ----------------------------------------------------------------- dump
void escapeString(std::string& out, std::string_view s) {
    out += '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\u%04x", c);
                    out += buf;
                } else {
                    out += char(c);
                }
        }
    }
    out += '"';
}

void Value::dumpTo(std::string& out) const {
    switch (t_) {
        case Type::Null: out += "null"; break;
        case Type::Bool: out += b_ ? "true" : "false"; break;
        case Type::Number: {
            if (!std::isfinite(n_)) { out += "null"; break; }
            char buf[32];
            if (n_ == std::floor(n_) && std::fabs(n_) < 1e15)
                std::snprintf(buf, sizeof buf, "%.0f", n_);
            else
                std::snprintf(buf, sizeof buf, "%.17g", n_);
            out += buf;
            break;
        }
        case Type::String: escapeString(out, s_); break;
        case Type::Array:
            out += '[';
            for (size_t i = 0; i < arr_.size(); ++i) {
                if (i) out += ',';
                arr_[i].dumpTo(out);
            }
            out += ']';
            break;
        case Type::Object:
            out += '{';
            for (size_t i = 0; i < keys_.size(); ++i) {
                if (i) out += ',';
                escapeString(out, keys_[i]);
                out += ':';
                vals_[i].dumpTo(out);
            }
            out += '}';
            break;
    }
}

std::string Value::dump() const {
    std::string out;
    dumpTo(out);
    return out;
}

// ----------------------------------------------------------------- parse
namespace {
struct Parser {
    std::string_view s;
    size_t p = 0;

    [[noreturn]] void fail(const char* what) {
        throw ParseError(std::string("JSON: ") + what + " at offset " + std::to_string(p));
    }
    void ws() {
        while (p < s.size() && (s[p] == ' ' || s[p] == '\t' || s[p] == '\n' || s[p] == '\r')) ++p;
    }
    bool lit(const char* w) {
        size_t n = std::char_traits<char>::length(w);
        if (s.substr(p, n) == w) { p += n; return true; }
        return false;
    }
    static void utf8(std::string& out, unsigned cp) {
        if (cp < 0x80) out += char(cp);
        else if (cp < 0x800) { out += char(0xC0 | (cp >> 6)); out += char(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) {
            out += char(0xE0 | (cp >> 12)); out += char(0x80 | ((cp >> 6) & 0x3F)); out += char(0x80 | (cp & 0x3F));
        } else {
            out += char(0xF0 | (cp >> 18)); out += char(0x80 | ((cp >> 12) & 0x3F));
            out += char(0x80 | ((cp >> 6) & 0x3F)); out += char(0x80 | (cp & 0x3F));
        }
    }
    unsigned hex4() {
        if (p + 4 > s.size()) fail("bad \\u escape");
        unsigned v = 0;
        for (int i = 0; i < 4; ++i) {
            char c = s[p++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= c - '0';
            else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
            else fail("bad hex digit");
        }
        return v;
    }
    std::string str() {
        if (s[p] != '"') fail("expected string");
        ++p;
        std::string out;
        while (true) {
            if (p >= s.size()) fail("unterminated string");
            char c = s[p++];
            if (c == '"') break;
            if (c != '\\') { out += c; continue; }
            if (p >= s.size()) fail("bad escape");
            char e = s[p++];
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
                    unsigned cp = hex4();
                    if (cp >= 0xD800 && cp < 0xDC00 && s.substr(p, 2) == "\\u") {
                        p += 2;
                        unsigned lo = hex4();
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    }
                    utf8(out, cp);
                    break;
                }
                default: fail("bad escape");
            }
        }
        return out;
    }
    Value value(int depth) {
        if (depth > 200) fail("nesting too deep");
        ws();
        if (p >= s.size()) fail("unexpected end");
        char c = s[p];
        if (c == '{') {
            ++p;
            Value o = Value::object();
            ws();
            if (p < s.size() && s[p] == '}') { ++p; return o; }
            while (true) {
                ws();
                std::string k = str();
                ws();
                if (p >= s.size() || s[p] != ':') fail("expected ':'");
                ++p;
                o.set(std::move(k), value(depth + 1));
                ws();
                if (p < s.size() && s[p] == ',') { ++p; continue; }
                if (p < s.size() && s[p] == '}') { ++p; return o; }
                fail("expected ',' or '}'");
            }
        }
        if (c == '[') {
            ++p;
            Value a = Value::array();
            ws();
            if (p < s.size() && s[p] == ']') { ++p; return a; }
            while (true) {
                a.push(value(depth + 1));
                ws();
                if (p < s.size() && s[p] == ',') { ++p; continue; }
                if (p < s.size() && s[p] == ']') { ++p; return a; }
                fail("expected ',' or ']'");
            }
        }
        if (c == '"') return Value(str());
        if (lit("true")) return Value(true);
        if (lit("false")) return Value(false);
        if (lit("null")) return Value();
        if (lit("NaN")) return Value();  // Python's json may emit these
        if (lit("Infinity")) return Value(HUGE_VAL);
        if (lit("-Infinity")) return Value(-HUGE_VAL);
        // number
        size_t start = p;
        if (p < s.size() && (s[p] == '-' || s[p] == '+')) ++p;
        while (p < s.size() && (std::isdigit((unsigned char)s[p]) || s[p] == '.' || s[p] == 'e' ||
                                s[p] == 'E' || s[p] == '-' || s[p] == '+'))
            ++p;
        if (p == start) fail("unexpected character");
        std::string num(s.substr(start, p - start));
        char* end = nullptr;
        double d = std::strtod(num.c_str(), &end);
        if (!end || *end) fail("bad number");
        return Value(d);
    }
};
}  // namespace

Value Value::parse(std::string_view text) {
    Parser ps{text};
    Value v = ps.value(0);
    ps.ws();
    if (ps.p != text.size()) ps.fail("trailing characters");
    return v;
}

}  // namespace json
