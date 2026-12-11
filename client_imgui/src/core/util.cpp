#include "util.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace util {

std::string base64Encode(std::string_view in) {
    static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((in.size() + 2) / 3 * 4);
    size_t i = 0;
    for (; i + 2 < in.size(); i += 3) {
        unsigned v = (unsigned char)in[i] << 16 | (unsigned char)in[i + 1] << 8 | (unsigned char)in[i + 2];
        out += tbl[v >> 18];
        out += tbl[(v >> 12) & 63];
        out += tbl[(v >> 6) & 63];
        out += tbl[v & 63];
    }
    if (i < in.size()) {
        unsigned v = (unsigned char)in[i] << 16;
        if (i + 1 < in.size()) v |= (unsigned char)in[i + 1] << 8;
        out += tbl[v >> 18];
        out += tbl[(v >> 12) & 63];
        out += i + 1 < in.size() ? tbl[(v >> 6) & 63] : '=';
        out += '=';
    }
    return out;
}

std::optional<double> parseSpiceNumber(std::string_view sv) {
    std::string s = trim(sv);
    if (s.empty()) return std::nullopt;
    const char* b = s.c_str();
    char* end = nullptr;
    double v = std::strtod(b, &end);
    if (end == b) return std::nullopt;
    std::string suf = lower(std::string(end));
    for (char c : suf)
        if (!std::isalpha((unsigned char)c) && (unsigned char)c < 0x80) return std::nullopt;
    struct S { const char* k; double m; };
    static const S tbl[] = {{"meg", 1e6}, {"mil", 25.4e-6}, {"t", 1e12}, {"g", 1e9}, {"k", 1e3},
                            {"m", 1e-3},  {"u", 1e-6},      {"\xc2\xb5", 1e-6}, {"n", 1e-9}, {"p", 1e-12}, {"f", 1e-15}};
    for (const auto& t : tbl)
        if (suf.rfind(t.k, 0) == 0) return v * t.m;
    return v;
}

std::string fmtNumber(double v) {
    char buf[40];
    std::snprintf(buf, sizeof buf, "%.12g", v);
    return buf;
}

TextEnc detectEncoding(std::string_view d) {
    if (d.size() >= 2 && (unsigned char)d[0] == 0xFF && (unsigned char)d[1] == 0xFE) return TextEnc::Utf16LeBom;
    if (d.size() >= 3 && d.substr(0, 3) == "\xEF\xBB\xBF") return TextEnc::Utf8Bom;
    if (d.size() >= 2 && d[0] != 0 && d[1] == 0) return TextEnc::Utf16Le;
    // validate UTF-8
    size_t i = 0;
    while (i < d.size()) {
        unsigned char c = d[i];
        int n = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : -1;
        if (n < 0) return TextEnc::Latin1;
        for (int k = 1; k <= n; ++k)
            if (i + k >= d.size() || ((unsigned char)d[i + k] >> 6) != 2) return TextEnc::Latin1;
        i += n + 1;
    }
    return TextEnc::Utf8;
}

static void putUtf8(std::string& out, unsigned cp) {
    if (cp < 0x80) out += char(cp);
    else if (cp < 0x800) { out += char(0xC0 | (cp >> 6)); out += char(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) {
        out += char(0xE0 | (cp >> 12)); out += char(0x80 | ((cp >> 6) & 0x3F)); out += char(0x80 | (cp & 0x3F));
    } else {
        out += char(0xF0 | (cp >> 18)); out += char(0x80 | ((cp >> 12) & 0x3F));
        out += char(0x80 | ((cp >> 6) & 0x3F)); out += char(0x80 | (cp & 0x3F));
    }
}

std::string decodeToUtf8(std::string_view d, TextEnc* encOut) {
    TextEnc e = detectEncoding(d);
    if (encOut) *encOut = e;
    switch (e) {
        case TextEnc::Utf8: return std::string(d);
        case TextEnc::Utf8Bom: return std::string(d.substr(3));
        case TextEnc::Latin1: {
            std::string out;
            for (unsigned char c : d) putUtf8(out, c);
            return out;
        }
        case TextEnc::Utf16Le:
        case TextEnc::Utf16LeBom: {
            size_t i = e == TextEnc::Utf16LeBom ? 2 : 0;
            std::string out;
            for (; i + 1 < d.size(); i += 2) {
                unsigned cp = (unsigned char)d[i] | (unsigned char)d[i + 1] << 8;
                if (cp >= 0xD800 && cp < 0xDC00 && i + 3 < d.size()) {
                    unsigned lo = (unsigned char)d[i + 2] | (unsigned char)d[i + 3] << 8;
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    i += 2;
                }
                putUtf8(out, cp);
            }
            return out;
        }
    }
    return std::string(d);
}

static std::vector<unsigned> codepoints(std::string_view s) {
    std::vector<unsigned> cps;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = s[i];
        unsigned cp;
        int n;
        if (c < 0x80) { cp = c; n = 0; }
        else if ((c >> 5) == 6) { cp = c & 0x1F; n = 1; }
        else if ((c >> 4) == 14) { cp = c & 0x0F; n = 2; }
        else { cp = c & 0x07; n = 3; }
        for (int k = 1; k <= n && i + k < s.size(); ++k) cp = cp << 6 | ((unsigned char)s[i + k] & 0x3F);
        cps.push_back(cp);
        i += n + 1;
    }
    return cps;
}

std::string encodeFromUtf8(std::string_view s, TextEnc e) {
    switch (e) {
        case TextEnc::Utf8: return std::string(s);
        case TextEnc::Utf8Bom: return "\xEF\xBB\xBF" + std::string(s);
        case TextEnc::Latin1: {
            std::string out;
            for (unsigned cp : codepoints(s)) out += char(cp < 256 ? cp : '?');
            return out;
        }
        case TextEnc::Utf16Le:
        case TextEnc::Utf16LeBom: {
            std::string out = e == TextEnc::Utf16LeBom ? std::string("\xFF\xFE") : std::string();
            auto put16 = [&](unsigned u) { out += char(u & 0xFF); out += char(u >> 8); };
            for (unsigned cp : codepoints(s)) {
                if (cp >= 0x10000) {
                    cp -= 0x10000;
                    put16(0xD800 + (cp >> 10));
                    put16(0xDC00 + (cp & 0x3FF));
                } else {
                    put16(cp);
                }
            }
            return out;
        }
    }
    return std::string(s);
}

std::optional<std::string> readFile(const std::string& path) {
    std::ifstream f(fs::u8path(path), std::ios::binary);
    if (!f) return std::nullopt;
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

bool writeFile(const std::string& path, std::string_view data) {
    std::ofstream f(fs::u8path(path), std::ios::binary);
    if (!f) return false;
    f.write(data.data(), std::streamsize(data.size()));
    return bool(f);
}

std::string trim(std::string_view s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace((unsigned char)s[a])) ++a;
    while (b > a && std::isspace((unsigned char)s[b - 1])) --b;
    return std::string(s.substr(a, b - a));
}

std::vector<std::string> split(std::string_view s, char sep) {
    std::vector<std::string> out;
    size_t p = 0;
    while (p <= s.size()) {
        size_t q = s.find(sep, p);
        if (q == std::string_view::npos) q = s.size();
        std::string t = trim(s.substr(p, q - p));
        if (!t.empty()) out.push_back(t);
        p = q + 1;
    }
    return out;
}

std::string lower(std::string s) {
    for (auto& c : s) c = char(std::tolower((unsigned char)c));
    return s;
}

std::string join(const std::vector<std::string>& v, std::string_view sep) {
    std::string out;
    for (size_t i = 0; i < v.size(); ++i) {
        if (i) out += sep;
        out += v[i];
    }
    return out;
}

}  // namespace util
