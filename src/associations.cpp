#include "associations.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>

#include <string>

namespace assoc {
namespace {

const wchar_t* const kProgId = L"VideoPlayer.Video";
const wchar_t* const kAppName = L"Video Player";

const wchar_t* const kExtensions[] = {
    L".mp4", L".m4v", L".mkv", L".avi", L".mov", L".wmv", L".asf", L".webm",
    L".mpg", L".mpeg", L".m2ts", L".mts", L".ts", L".3gp", L".3g2", L".flv",
    L".ogv", L".vob", L".divx",
};

std::wstring ExePath() {
    wchar_t buf[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return buf;
}

bool SetReg(HKEY root, const std::wstring& subkey, const wchar_t* name,
            const std::wstring& value) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(root, subkey.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr,
                       &key, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    const DWORD bytes = static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t));
    const LSTATUS st = RegSetValueExW(key, name, 0, REG_SZ,
                                     reinterpret_cast<const BYTE*>(value.c_str()),
                                     bytes);
    RegCloseKey(key);
    return st == ERROR_SUCCESS;
}

}  // namespace

void Register() {
    const std::wstring exe = ExePath();
    if (exe.empty()) return;
    const std::wstring icon = exe + L",0";
    const std::wstring command = L"\"" + exe + L"\" \"%1\"";

    // ProgID próprio
    const std::wstring prog = std::wstring(L"Software\\Classes\\") + kProgId;
    SetReg(HKEY_CURRENT_USER, prog, nullptr, L"Vídeo");
    SetReg(HKEY_CURRENT_USER, prog, L"FriendlyTypeName", L"Vídeo do Video Player");
    SetReg(HKEY_CURRENT_USER, prog + L"\\DefaultIcon", nullptr, icon);
    SetReg(HKEY_CURRENT_USER, prog + L"\\shell", nullptr, L"open");
    SetReg(HKEY_CURRENT_USER, prog + L"\\shell\\open\\command", nullptr, command);

    // entrada "Abrir com"
    const std::wstring appKey = L"Software\\Classes\\Applications\\video_player.exe";
    SetReg(HKEY_CURRENT_USER, appKey, L"FriendlyAppName", kAppName);
    SetReg(HKEY_CURRENT_USER, appKey + L"\\shell\\open\\command", nullptr, command);

    for (const wchar_t* ext : kExtensions) {
        SetReg(HKEY_CURRENT_USER,
               std::wstring(L"Software\\Classes\\") + ext + L"\\OpenWithProgids",
               kProgId, L"");
        SetReg(HKEY_CURRENT_USER, appKey + L"\\SupportedTypes", ext, L"");
        SetReg(HKEY_CURRENT_USER,
               L"Software\\VideoPlayer\\Capabilities\\FileAssociations", ext, kProgId);
    }

    // Capabilities: é o que aparece em Configurações > Aplicativos padrão
    SetReg(HKEY_CURRENT_USER, L"Software\\VideoPlayer\\Capabilities",
           L"ApplicationName", kAppName);
    SetReg(HKEY_CURRENT_USER, L"Software\\VideoPlayer\\Capabilities",
           L"ApplicationDescription", L"Player de vídeo em C++ com interface glass.");
    SetReg(HKEY_CURRENT_USER, L"Software\\VideoPlayer\\Capabilities",
           L"ApplicationIcon", icon);
    SetReg(HKEY_CURRENT_USER, L"Software\\RegisteredApplications", kAppName,
           L"Software\\VideoPlayer\\Capabilities");
}

void OpenDefaultApps() {
    // deep link do Windows 11 focado no nosso app; se falhar, a página geral
    const auto ret = reinterpret_cast<INT_PTR>(ShellExecuteW(
        nullptr, L"open", L"ms-settings:defaultapps?registeredAppUser=Video Player",
        nullptr, nullptr, SW_SHOWNORMAL));
    if (ret <= 32) {
        ShellExecuteW(nullptr, L"open", L"ms-settings:defaultapps",
                      nullptr, nullptr, SW_SHOWNORMAL);
    }
}

}  // namespace assoc
