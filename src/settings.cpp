#include "settings.hpp"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

#include <cstdint>
#include <cstdlib>
#include <cmath>
#include <fstream>
#include <map>
#include <mutex>
#include <string>

#ifndef _WIN32
#include <filesystem>
#endif

namespace settings {
namespace {

std::string WideToUtf8(const std::wstring& w) {
    std::string out;
    for (size_t i = 0; i < w.size(); ++i) {
        uint32_t cp = static_cast<uint32_t>(w[i]);
#ifdef _WIN32
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < w.size()) {
            const uint32_t lo = static_cast<uint32_t>(w[++i]);
            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
        }
#endif
        if (cp < 0x80) {
            out += static_cast<char>(cp);
        } else if (cp < 0x800) {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }
    return out;
}

std::wstring Utf8ToWide(const std::string& s) {
    std::wstring out;
    size_t i = 0;
    while (i < s.size()) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        uint32_t cp = c;
        int extra = 0;
        if (c >= 0xF0) { cp = c & 0x07; extra = 3; }
        else if (c >= 0xE0) { cp = c & 0x0F; extra = 2; }
        else if (c >= 0xC0) { cp = c & 0x1F; extra = 1; }
        for (int k = 0; k < extra && i + 1 + k < s.size(); ++k)
            cp = (cp << 6) | (static_cast<unsigned char>(s[i + 1 + k]) & 0x3F);
#ifdef _WIN32
        if (cp >= 0x10000) {
            cp -= 0x10000;
            out += static_cast<wchar_t>(0xD800 + (cp >> 10));
            out += static_cast<wchar_t>(0xDC00 + (cp & 0x3FF));
        } else {
            out += static_cast<wchar_t>(cp);
        }
#else
        out += static_cast<wchar_t>(cp);
#endif
        i += 1 + extra;
    }
    return out;
}

std::wstring ConfigDir() {
#ifdef _WIN32
    wchar_t appdata[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"APPDATA", appdata, MAX_PATH) == 0) return {};
    return std::wstring(appdata) + L"\\VideoPlayer";
#else
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    std::string base;
    if (xdg && *xdg) {
        base = xdg;
    } else {
        const char* home = std::getenv("HOME");
        if (!home) return {};
        base = std::string(home) + "/.config";
    }
    return Utf8ToWide(base + "/video-player");
#endif
}

std::wstring JoinPath(const std::wstring& dir, const wchar_t* file) {
#ifdef _WIN32
    return dir + L"\\" + file;
#else
    return dir + L"/" + file;
#endif
}

std::ifstream OpenIn(const std::wstring& path) {
#ifdef _WIN32
    return std::ifstream(path);
#else
    return std::ifstream(WideToUtf8(path));
#endif
}

std::ofstream OpenOut(const std::wstring& path) {
#ifdef _WIN32
    return std::ofstream(path, std::ios::trunc);
#else
    return std::ofstream(WideToUtf8(path), std::ios::trunc);
#endif
}

void EnsureDir() {
    const std::wstring dir = ConfigDir();
    if (dir.empty()) return;
#ifdef _WIN32
    CreateDirectoryW(dir.c_str(), nullptr);
#else
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(WideToUtf8(dir)), ec);
#endif
}

std::mutex g_mutex;
std::map<std::wstring, double> g_resume;
bool g_loaded = false;

std::wstring StatePath() {
    const std::wstring dir = ConfigDir();
    return dir.empty() ? L"" : JoinPath(dir, L"state.txt");
}

void LoadResumeIfNeeded() {
    if (g_loaded) return;
    g_loaded = true;
    const std::wstring path = StatePath();
    if (path.empty()) return;
    std::ifstream f = OpenIn(path);
    if (!f) return;
    std::string line;
    while (std::getline(f, line)) {
        const size_t tab = line.find('\t');
        if (tab == std::string::npos) continue;
        const double secs = std::atof(line.substr(0, tab).c_str());
        g_resume[Utf8ToWide(line.substr(tab + 1))] = secs;
    }
}

void FlushResume() {
    const std::wstring path = StatePath();
    if (path.empty()) return;
    EnsureDir();
    std::ofstream f = OpenOut(path);
    if (!f) return;
    for (const auto& entry : g_resume) {
        f << entry.second << '\t' << WideToUtf8(entry.first) << '\n';
    }
}

}  // namespace

AppSettings Load() {
    AppSettings s;
    const std::wstring dir = ConfigDir();
    if (dir.empty()) return s;
    std::ifstream f = OpenIn(JoinPath(dir, L"settings.ini"));
    if (!f) return s;
    std::string line;
    while (std::getline(f, line)) {
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = line.substr(0, eq);
        std::string v = line.substr(eq + 1);
        while (!v.empty() && (v.back() == '\r' || v.back() == '\n')) v.pop_back();
        if (k == "backend") s.backend = Utf8ToWide(v);
        else if (k == "auto_update") s.autoUpdate = v != "0";
        else if (k == "update_prompt") s.updatePrompt = v != "0";
        else if (k == "always_on_top") s.alwaysOnTop = v != "0";
    }
    return s;
}

void Save(const AppSettings& s) {
    EnsureDir();
    const std::wstring dir = ConfigDir();
    if (dir.empty()) return;
    std::ofstream f = OpenOut(JoinPath(dir, L"settings.ini"));
    if (!f) return;
    f << "backend=" << WideToUtf8(s.backend) << "\n"
      << "auto_update=" << (s.autoUpdate ? 1 : 0) << "\n"
      << "update_prompt=" << (s.updatePrompt ? 1 : 0) << "\n"
      << "always_on_top=" << (s.alwaysOnTop ? 1 : 0) << "\n";
}

double LoadResume(const std::wstring& path) {
    std::lock_guard lock(g_mutex);
    LoadResumeIfNeeded();
    const auto it = g_resume.find(path);
    return it == g_resume.end() ? 0.0 : it->second;
}

void SaveResume(const std::wstring& path, double seconds) {
    if (path.empty()) return;
    std::lock_guard lock(g_mutex);
    LoadResumeIfNeeded();

    const auto it = g_resume.find(path);
    const double old = it == g_resume.end() ? 0.0 : it->second;

    if (seconds < 1.0) {
        if (it == g_resume.end()) return;  // nada para apagar
        g_resume.erase(path);
    } else {
        if (std::abs(old - seconds) < 2.0) return;  // quase igual: não reescreve
        g_resume[path] = seconds;
    }
    while (g_resume.size() > 100) g_resume.erase(g_resume.begin());
    FlushResume();
}

}  // namespace settings
