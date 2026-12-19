#include "settings.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <string>

namespace settings {
namespace {

std::wstring SettingsPath() {
    wchar_t appdata[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"APPDATA", appdata, MAX_PATH) == 0) return {};
    return std::wstring(appdata) + L"\\VideoPlayer\\settings.ini";
}

}  // namespace

AppSettings Load() {
    AppSettings s;
    const std::wstring path = SettingsPath();
    if (path.empty()) return s;

    wchar_t buf[64] = {};
    GetPrivateProfileStringW(L"geral", L"backend", L"auto", buf, 64, path.c_str());
    s.backend = buf;
    s.autoUpdate = GetPrivateProfileIntW(L"geral", L"auto_update", 1, path.c_str()) != 0;
    s.updatePrompt = GetPrivateProfileIntW(L"geral", L"update_prompt", 0, path.c_str()) != 0;
    return s;
}

void Save(const AppSettings& s) {
    const std::wstring path = SettingsPath();
    if (path.empty()) return;

    const std::wstring dir = path.substr(0, path.find_last_of(L'\\'));
    CreateDirectoryW(dir.c_str(), nullptr);

    WritePrivateProfileStringW(L"geral", L"backend", s.backend.c_str(), path.c_str());
    WritePrivateProfileStringW(L"geral", L"auto_update",
                               s.autoUpdate ? L"1" : L"0", path.c_str());
    WritePrivateProfileStringW(L"geral", L"update_prompt",
                               s.updatePrompt ? L"1" : L"0", path.c_str());
}

}  // namespace settings
