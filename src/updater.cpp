#include "updater.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winhttp.h>

#include <cstdlib>
#include <cwchar>
#include <fstream>
#include <mutex>
#include <sstream>
#include <thread>

namespace updater {

namespace {

std::mutex g_mutex;
std::wstring g_installerPath;

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                                     nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

// Lê um arquivo local ou file:// (remove o prefixo e as barras iniciais).
bool ReadLocalFile(std::wstring path, std::string& out) {
    if (path.rfind(L"file://", 0) == 0) {
        path = path.substr(7);
        while (!path.empty() && (path[0] == L'/' || path[0] == L'\\')) path.erase(0, 1);
    }
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

bool IsHttp(const std::wstring& url) {
    return url.rfind(L"http://", 0) == 0 || url.rfind(L"https://", 0) == 0;
}

bool HttpGet(const std::wstring& url, std::string& out) {
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = {};
    wchar_t path[2048] = {};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 255;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2047;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) return false;

    HINTERNET session = WinHttpOpen(L"VideoPlayer/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return false;
    WinHttpSetTimeouts(session, 4000, 4000, 5000, 8000);

    bool ok = false;
    HINTERNET conn = WinHttpConnect(session, host, uc.nPort, 0);
    if (conn) {
        HINTERNET req = WinHttpOpenRequest(
            conn, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
            uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
        if (req) {
            if (WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                   WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                WinHttpReceiveResponse(req, nullptr)) {
                ok = true;
                for (;;) {
                    DWORD avail = 0;
                    if (!WinHttpQueryDataAvailable(req, &avail) || avail == 0) break;
                    std::string chunk(avail, '\0');
                    DWORD read = 0;
                    if (!WinHttpReadData(req, chunk.data(), avail, &read) || read == 0) {
                        ok = false;
                        break;
                    }
                    chunk.resize(read);
                    out += chunk;
                }
            }
            WinHttpCloseHandle(req);
        }
        WinHttpCloseHandle(conn);
    }
    WinHttpCloseHandle(session);
    return ok;
}

bool ReadUrl(const std::wstring& url, std::string& out) {
    if (IsHttp(url)) return HttpGet(url, out);
    return ReadLocalFile(url, out);
}

bool DownloadUrl(const std::wstring& url, const std::wstring& dest) {
    if (IsHttp(url)) {
        std::string data;
        if (!HttpGet(url, data) || data.empty()) return false;
        std::ofstream f(dest, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f.write(data.data(), static_cast<std::streamsize>(data.size()));
        return f.good();
    }
    std::wstring src = url;
    if (src.rfind(L"file://", 0) == 0) {
        src = src.substr(7);
        while (!src.empty() && (src[0] == L'/' || src[0] == L'\\')) src.erase(0, 1);
    }
    return CopyFileW(src.c_str(), dest.c_str(), FALSE) != FALSE;
}

void ParseVersion(const std::wstring& v, int out[3]) {
    out[0] = out[1] = out[2] = 0;
    int idx = 0;
    std::wstring cur;
    for (const wchar_t c : v) {
        if (c == L'.') {
            if (idx < 3) out[idx++] = _wtoi(cur.c_str());
            cur.clear();
        } else if (c == L'-' || c == L'+') {
            break;
        } else {
            cur += c;
        }
    }
    if (idx < 3) out[idx] = _wtoi(cur.c_str());
}

int CompareVersions(const std::wstring& a, const std::wstring& b) {
    int pa[3], pb[3];
    ParseVersion(a, pa);
    ParseVersion(b, pb);
    for (int i = 0; i < 3; ++i) {
        if (pa[i] != pb[i]) return pa[i] < pb[i] ? -1 : 1;
    }
    return 0;
}

std::wstring JsonString(const std::string& json, const char* key) {
    const std::string needle = std::string("\"") + key + "\"";
    size_t pos = json.find(needle);
    if (pos == std::string::npos) return {};
    pos = json.find('"', pos + needle.size());
    if (pos == std::string::npos) return {};
    const size_t end = json.find('"', pos + 1);
    if (end == std::string::npos) return {};
    return Utf8ToWide(json.substr(pos + 1, end - pos - 1));
}

}  // namespace

CheckResult CheckNow(const std::wstring& manifestUrl) {
    CheckResult r;
    std::string manifest;
    if (!ReadUrl(manifestUrl, manifest)) return r;
    r.latestVersion = JsonString(manifest, "version");
    r.downloadUrl = JsonString(manifest, "url");
    r.ok = !r.latestVersion.empty() && !r.downloadUrl.empty();
    r.newer = r.ok && CompareVersions(r.latestVersion, kVersion) > 0;
    return r;
}

void CheckAsync(void* hwnd, std::wstring manifestUrl, bool silent) {
    std::thread([hwnd, manifestUrl = std::move(manifestUrl), silent] {
        const CheckResult r = CheckNow(manifestUrl);
        if (!r.ok || !r.newer) return;

        wchar_t tmp[MAX_PATH] = {};
        if (GetTempPathW(MAX_PATH, tmp) == 0) return;
        const std::wstring dest =
            std::wstring(tmp) + L"VideoPlayerSetup-" + r.latestVersion + L".exe";
        if (!DownloadUrl(r.downloadUrl, dest)) return;

        {
            std::lock_guard lock(g_mutex);
            g_installerPath = dest;
        }
        PostMessageW(static_cast<HWND>(hwnd),
                     silent ? kMsgUpdateSilent : kMsgUpdatePrompt, 0, 0);
    }).detach();
}

std::wstring TakeInstallerPath() {
    std::lock_guard lock(g_mutex);
    std::wstring p = std::move(g_installerPath);
    g_installerPath.clear();
    return p;
}

}  // namespace updater
