#include "platform.h"

#include <algorithm>
#include <filesystem>

namespace fs = std::filesystem;

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>

namespace platform {

static std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}

static std::string narrow(const wchar_t* w, size_t len) {
    if (!len) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w, int(len), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, int(len), s.data(), n, nullptr, nullptr);
    return s;
}

static std::wstring filterString(const Filters& f) {
    std::wstring out;
    for (const auto& [name, pat] : f) {
        out += widen(name + " (" + pat + ")");
        out += L'\0';
        out += widen(pat);
        out += L'\0';
    }
    out += L"All files (*.*)";
    out += L'\0';
    out += L"*.*";
    out += L'\0';
    out += L'\0';
    return out;
}

static std::optional<std::vector<std::string>> runOpen(const char* title, const Filters& filters,
                                                       const std::string& initialDir, bool multi) {
    std::vector<wchar_t> buf(32768, L'\0');
    std::wstring filt = filterString(filters), wtitle = widen(title), wdir = widen(initialDir);
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = GetActiveWindow();
    ofn.lpstrFilter = filt.c_str();
    ofn.lpstrFile = buf.data();
    ofn.nMaxFile = DWORD(buf.size());
    ofn.lpstrTitle = wtitle.c_str();
    ofn.lpstrInitialDir = wdir.empty() ? nullptr : wdir.c_str();
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
    if (multi) ofn.Flags |= OFN_ALLOWMULTISELECT;
    if (!GetOpenFileNameW(&ofn)) return std::nullopt;
    std::vector<std::string> out;
    const wchar_t* p = buf.data();
    std::wstring first = p;
    p += first.size() + 1;
    if (!multi || *p == L'\0') {
        out.push_back(narrow(first.c_str(), first.size()));
    } else {  // directory, then file names
        while (*p) {
            std::wstring name = p;
            std::wstring full = first + L"\\" + name;
            out.push_back(narrow(full.c_str(), full.size()));
            p += name.size() + 1;
        }
    }
    return out;
}

std::optional<std::string> openFileDialog(const char* title, const Filters& filters, const std::string& initialDir) {
    auto r = runOpen(title, filters, initialDir, false);
    if (!r || r->empty()) return std::nullopt;
    return r->front();
}

std::optional<std::vector<std::string>> openFilesDialog(const char* title, const Filters& filters,
                                                        const std::string& initialDir) {
    return runOpen(title, filters, initialDir, true);
}

std::optional<std::string> saveFileDialog(const char* title, const std::string& defaultName, const Filters& filters,
                                          const std::string& initialDir) {
    std::vector<wchar_t> buf(32768, L'\0');
    std::wstring def = widen(defaultName);
    def.copy(buf.data(), std::min(def.size(), buf.size() - 1));
    std::wstring filt = filterString(filters), wtitle = widen(title), wdir = widen(initialDir);
    std::wstring ext;
    if (!filters.empty()) {
        auto pat = filters.front().second;  // "*.csv" -> "csv"
        auto dot = pat.find('.');
        if (dot != std::string::npos) ext = widen(pat.substr(dot + 1, pat.find(';') == std::string::npos ? std::string::npos : pat.find(';') - dot - 1));
    }
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = GetActiveWindow();
    ofn.lpstrFilter = filt.c_str();
    ofn.lpstrFile = buf.data();
    ofn.nMaxFile = DWORD(buf.size());
    ofn.lpstrTitle = wtitle.c_str();
    ofn.lpstrInitialDir = wdir.empty() ? nullptr : wdir.c_str();
    ofn.lpstrDefExt = ext.empty() ? nullptr : ext.c_str();
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
    if (!GetSaveFileNameW(&ofn)) return std::nullopt;
    return narrow(buf.data(), wcslen(buf.data()));
}

std::string configDir() {
    PWSTR p = nullptr;
    std::string dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &p))) {
        dir = narrow(p, wcslen(p)) + "\\ltsim";
        CoTaskMemFree(p);
    } else {
        dir = ".";
    }
    std::error_code ec;
    fs::create_directories(fs::u8path(dir), ec);
    return dir;
}

void openWithShell(const std::string& path) {
    ShellExecuteW(nullptr, L"open", widen(path).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

}  // namespace platform

#else  // ---------------------------------------------------------------- non-Windows stubs

#include <cstdlib>

namespace platform {
std::optional<std::string> openFileDialog(const char*, const Filters&, const std::string&) { return std::nullopt; }
std::optional<std::vector<std::string>> openFilesDialog(const char*, const Filters&, const std::string&) {
    return std::nullopt;
}
std::optional<std::string> saveFileDialog(const char*, const std::string&, const Filters&, const std::string&) {
    return std::nullopt;
}
std::string configDir() {
    const char* h = std::getenv("HOME");
    std::string d = std::string(h ? h : ".") + "/.config/ltsim";
    std::error_code ec;
    fs::create_directories(d, ec);
    return d;
}
void openWithShell(const std::string&) {}
}  // namespace platform

#endif
