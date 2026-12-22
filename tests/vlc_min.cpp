// Teste mínimo do libVLC com log por etapa (diagnóstico).
// Uso: vlc_min.exe "arquivo.mp4"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mfapi.h>

#include <vlc/vlc.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

static FILE* g_log = nullptr;
static void Log(const char* s) {
    if (g_log) {
        std::fprintf(g_log, "%s\n", s);
        std::fflush(g_log);
    }
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    return DefWindowProcW(h, m, w, l);
}

int main(int argc, char** argv) {
    wchar_t tmp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmp);
    const std::wstring logPath = std::wstring(tmp) + L"vlc-min.log";
    _wfopen_s(&g_log, logPath.c_str(), L"w");
    if (!g_log) return 1;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"VlcMinWnd";
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"vlc_min", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                               CW_USEDEFAULT, CW_USEDEFAULT, 800, 500, nullptr, nullptr,
                               wc.hInstance, nullptr);
    Log("janela criada");

    bool optMf = false;
    bool optCom = false;
    for (int i = 2; i < argc; ++i) {
        if (std::strcmp(argv[i], "--mf") == 0) optMf = true;
        if (std::strcmp(argv[i], "--com") == 0) optCom = true;
    }
    if (optCom) {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        Log("COM init");
    }
    if (optMf) {
        MFStartup(MF_VERSION);
        Log("MFStartup ok");
    }

    static const char* args[] = { "--quiet", "--no-video-title-show", "--no-stats" };
    Log("libvlc_new (args do app)...");
    libvlc_instance_t* vlc = libvlc_new(3, args);
    Log(vlc ? "libvlc ok" : "libvlc FALHOU");
    if (!vlc) return 1;

    libvlc_media_t* m = (argc > 1) ? libvlc_media_new_path(vlc, argv[1]) : nullptr;
    Log(m ? "media ok" : "media FALHOU");

    libvlc_media_player_t* mp = m ? libvlc_media_player_new_from_media(m) : nullptr;
    Log(mp ? "player ok" : "player FALHOU");

    if (mp) {
        Log("set_hwnd...");
        libvlc_media_player_set_hwnd(mp, hwnd);
        Log("set_hwnd ok");

        Log("play...");
        libvlc_media_player_play(mp);
        Log("play retornou");

        for (int i = 0; i < 10; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            char buf[64];
            std::snprintf(buf, sizeof(buf), "t=%d state=%d",
                          i, static_cast<int>(libvlc_media_player_get_state(mp)));
            Log(buf);
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
        Log("done");
    }
    std::fclose(g_log);
    return 0;
}
