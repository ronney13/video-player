#pragma once

#include <string>

// Auto-atualização: consulta um manifesto JSON e baixa o instalador novo.
//
// Formato do manifesto (latest.json):
//   { "version": "0.3.0", "url": "https://.../VideoPlayerSetup.exe" }
//
// O manifesto e o instalador podem ser http(s):// ou um caminho local
// (útil para testes: --update-url=C:\caminho\latest.json).

namespace updater {

// Versão atual do app (mantenha em sincronia com CMakeLists / .iss / .wxs).
inline constexpr const wchar_t* kVersion = L"0.3.8";

// Endereço do manifesto. Padrão: servidor local do projeto
// (update-server\server.ps1). Troque quando publicar de verdade.
inline constexpr const wchar_t* kManifestUrl = L"http://localhost:8080/latest.json";

// Mensagens postadas na janela principal quando o instalador já foi baixado.
inline constexpr unsigned kMsgUpdateSilent = 0x8000u + 101u;  // instalar sem perguntar
inline constexpr unsigned kMsgUpdatePrompt = 0x8000u + 102u;  // perguntar antes

struct CheckResult {
    bool ok = false;
    bool newer = false;
    std::wstring latestVersion;
    std::wstring downloadUrl;
};

// Verificação bloqueante (usada por --check-update).
CheckResult CheckNow(const std::wstring& manifestUrl);

// Verifica em segundo plano; se houver versão nova, baixa o instalador e
// posta kMsgUpdateSilent/kMsgUpdatePrompt na janela.
void CheckAsync(void* hwnd, std::wstring manifestUrl, bool silent);

// Caminho do instalador baixado (chamar ao receber a mensagem).
std::wstring TakeInstallerPath();

}  // namespace updater
