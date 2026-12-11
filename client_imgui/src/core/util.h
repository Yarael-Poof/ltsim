// Small helpers shared by the client: base64, SPICE numbers, text encodings, files.
#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace util {

std::string base64Encode(std::string_view data);

// "10k" -> 1e4, "4.7u" -> 4.7e-6, "1meg" -> 1e6. nullopt if not a number.
std::optional<double> parseSpiceNumber(std::string_view s);
std::string fmtNumber(double v);  // %.12g, same as the server

enum class TextEnc { Utf8, Utf8Bom, Utf16Le, Utf16LeBom, Latin1 };
TextEnc detectEncoding(std::string_view bytes);
std::string decodeToUtf8(std::string_view bytes, TextEnc* encOut = nullptr);
std::string encodeFromUtf8(std::string_view utf8, TextEnc enc);

std::optional<std::string> readFile(const std::string& utf8Path);
bool writeFile(const std::string& utf8Path, std::string_view data);

std::string trim(std::string_view s);
std::vector<std::string> split(std::string_view s, char sep);  // trims each piece, drops empties
std::string lower(std::string s);
std::string join(const std::vector<std::string>& v, std::string_view sep);

}  // namespace util
