// Teste mínimo de MFPlay + EVR para diagnóstico do backend MF.
// Uso: mf_min.exe "arquivo.mp4" [--poll] [--cbsync] [--asyncnoset]
//   --poll        simula o timer do app (GetState/GetVolume/GetDuration)
//   --cbsync      callback passivo + criação síncrona + SetMediaItem na main
//   --asyncnoset  criação assíncrona, mas o callback nunca chama SetMediaItem

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <mfapi.h>
#include <mfplay.h>
#include <propvarutil.h>
#include <shellapi.h>

static IMFPMediaPlayer* g_player = nullptr;
static bool g_poll = false;
static bool g_asyncNoSet = false;

class Cb final : public IMFPMediaPlayerCallback {
    LONG m_ref = 1;

public:
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFPMediaPlayerCallback)) {
            *ppv = static_cast<IMFPMediaPlayerCallback*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_ref)); }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG c = static_cast<ULONG>(InterlockedDecrement(&m_ref));
        if (c == 0) delete this;
        return c;
    }
    void STDMETHODCALLTYPE OnMediaPlayerEvent(MFP_EVENT_HEADER* e) override {
        if (!e) return;
        if (e->eEventType == MFP_EVENT_TYPE_MEDIAITEM_CREATED) {
            if (g_asyncNoSet) return;
            auto* ev = MFP_GET_MEDIAITEM_CREATED_EVENT(e);
            if (SUCCEEDED(e->hrEvent) && ev->pMediaItem) {
                g_player->SetMediaItem(ev->pMediaItem);
                ev->pMediaItem->Release();
            }
        } else if (e->eEventType == MFP_EVENT_TYPE_MEDIAITEM_SET) {
            if (g_asyncNoSet) return;
            PROPVARIANT dur{};
            g_player->GetDuration(MFP_POSITIONTYPE_100NS, &dur);
            PropVariantClear(&dur);
            g_player->Play();
        }
    }
};

LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    case WM_TIMER:
        if (g_poll && g_player) {
            MFP_MEDIAPLAYER_STATE st = MFP_MEDIAPLAYER_STATE_EMPTY;
            float vol = 0;
            BOOL mute = FALSE;
            PROPVARIANT dur{};
            g_player->GetState(&st);
            g_player->GetVolume(&vol);
            g_player->GetMute(&mute);
            g_player->GetDuration(MFP_POSITIONTYPE_100NS, &dur);
            PropVariantClear(&dur);
        }
        return 0;
    default:
        break;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    MFStartup(MF_VERSION);

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    const wchar_t* file = (argv && argc > 1) ? argv[1] : nullptr;
    bool cbSync = false;
    for (int i = 2; argv && i < argc; ++i) {
        if (wcscmp(argv[i], L"--poll") == 0) g_poll = true;
        else if (wcscmp(argv[i], L"--cbsync") == 0) cbSync = true;
        else if (wcscmp(argv[i], L"--asyncnoset") == 0) g_asyncNoSet = true;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"MFMinWnd";
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"mf_min",
                               WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT,
                               CW_USEDEFAULT, 800, 500, nullptr, nullptr, inst, nullptr);

    auto* cb = new Cb();
    HRESULT hr = MFPCreateMediaPlayer(nullptr, FALSE, MFP_OPTION_NONE, cb, hwnd, &g_player);
    if (FAILED(hr)) {
        cb->Release();
        MessageBoxW(nullptr, L"MFPCreateMediaPlayer falhou", L"mf_min", 0);
        return 1;
    }

    if (file) {
        if (cbSync) {
            IMFPMediaItem* item = nullptr;
            if (SUCCEEDED(g_player->CreateMediaItemFromURL(file, TRUE, 0, &item)) && item) {
                g_player->SetMediaItem(item);
                item->Release();
                g_player->Play();
            }
        } else {
            g_player->CreateMediaItemFromURL(file, FALSE, 0, nullptr);
        }
    }
    if (g_poll) SetTimer(hwnd, 1, 10, nullptr);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (g_player) {
        g_player->Shutdown();
        g_player->Release();
    }
    cb->Release();
    if (argv) LocalFree(argv);
    MFShutdown();
    CoUninitialize();
    return 0;
}
