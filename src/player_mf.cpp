// Backend de reprodução usando Media Foundation (MFPlay).
// Renderiza direto na janela (EVR) e usa os codecs instalados no Windows.
//
// IMPORTANTE: nunca chame métodos do IMFPMediaPlayer de dentro do callback
// (SetMediaItem/Play/GetDuration...). Isso corrompe o estado interno do MFPlay
// e derruba o processo segundos depois. O callback aqui só observa eventos.

#include "player.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <mfapi.h>
#include <mfplay.h>
#include <propvarutil.h>

#include <algorithm>
#include <cwchar>

namespace {

class MFPlayer;

// MFPlay entrega eventos por callback; como o app tem um único player por
// processo, guardamos a instância atual aqui.
MFPlayer* g_mfPlayer = nullptr;

class PlayerCallback final : public IMFPMediaPlayerCallback {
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
    STDMETHODIMP_(ULONG) AddRef() override {
        return static_cast<ULONG>(InterlockedIncrement(&m_ref));
    }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG count = static_cast<ULONG>(InterlockedDecrement(&m_ref));
        if (count == 0) delete this;
        return count;
    }

    void STDMETHODCALLTYPE OnMediaPlayerEvent(MFP_EVENT_HEADER* e) override;
};

class MFPlayer final : public IVideoPlayer {
public:
    explicit MFPlayer(HWND hwnd) : m_hwnd(hwnd) {
        g_mfPlayer = this;
        m_callback = new PlayerCallback();
        MFPCreateMediaPlayer(nullptr, FALSE, MFP_OPTION_NONE, m_callback, hwnd, &m_player);
    }

    ~MFPlayer() override {
        if (m_player) {
            m_player->Shutdown();
            m_player->Release();
        }
        if (m_callback) m_callback->Release();
        g_mfPlayer = nullptr;
    }

    MFPlayer(const MFPlayer&) = delete;
    MFPlayer& operator=(const MFPlayer&) = delete;

    const char* Name() const override { return "Media Foundation"; }

    bool Open(const std::wstring& path) override {
        if (!m_player) return false;
        m_player->Stop();
        m_player->ClearMediaItem();
        m_duration = 0.0;
        m_base = 0.0;
        m_tracking = false;
        m_ended = false;

        // Criação síncrona + controles fora do callback (ver comentário no topo).
        IMFPMediaItem* item = nullptr;
        if (FAILED(m_player->CreateMediaItemFromURL(path.c_str(), TRUE, 0, &item)) || !item) {
            return false;
        }
        const HRESULT hr = m_player->SetMediaItem(item);
        item->Release();
        if (FAILED(hr)) return false;

        PROPVARIANT dur{};
        if (SUCCEEDED(m_player->GetDuration(MFP_POSITIONTYPE_100NS, &dur)) && dur.vt == VT_I8) {
            m_duration = static_cast<double>(dur.hVal.QuadPart) / 10000000.0;
        }
        PropVariantClear(&dur);

        m_player->Play();
        return true;
    }

    void Close() override {
        if (!m_player) return;
        m_player->Stop();
        m_player->ClearMediaItem();
        m_duration = 0.0;
        m_base = 0.0;
        m_tracking = false;
    }

    void Play() override {
        if (!m_player) return;
        m_ended = false;
        MFP_MEDIAPLAYER_STATE st = MFP_MEDIAPLAYER_STATE_EMPTY;
        if (FAILED(m_player->GetState(&st))) return;
        if (st == MFP_MEDIAPLAYER_STATE_STOPPED) SeekTo(0.0);
        m_player->Play();
    }

    void Pause() override {
        if (m_player) m_player->Pause();
    }

    void Stop() override {
        if (m_player) m_player->Stop();
    }

    bool IsPlaying() const override {
        if (!m_player) return false;
        MFP_MEDIAPLAYER_STATE st = MFP_MEDIAPLAYER_STATE_EMPTY;
        if (FAILED(m_player->GetState(&st))) return false;
        return st == MFP_MEDIAPLAYER_STATE_PLAYING;
    }

    double Position() const override {
        if (!m_tracking) return m_base;
        return m_base + static_cast<double>(GetTickCount64() - m_anchor) / 1000.0;
    }

    double Duration() const override { return m_duration; }

    void SeekTo(double seconds) override {
        if (!m_player || m_duration <= 0.0) return;
        m_ended = false;
        const double target = std::clamp(seconds, 0.0, m_duration);
        m_base = target;
        m_anchor = GetTickCount64();

        PROPVARIANT pos{};
        pos.vt = VT_I8;
        pos.hVal.QuadPart = static_cast<LONGLONG>(target * 10000000.0);
        m_player->SetPosition(MFP_POSITIONTYPE_100NS, &pos);
    }

    void SetVolume(float v) override {
        if (m_player) m_player->SetVolume(std::clamp(v, 0.0f, 1.0f));
    }

    float Volume() const override {
        float v = 1.0f;
        if (m_player && SUCCEEDED(m_player->GetVolume(&v))) return v;
        return 1.0f;
    }

    void SetMute(bool mute) override {
        if (m_player) m_player->SetMute(mute ? TRUE : FALSE);
    }

    bool Mute() const override {
        BOOL m = FALSE;
        if (m_player && SUCCEEDED(m_player->GetMute(&m))) return m != FALSE;
        return false;
    }

    bool SupportsRate() const override { return true; }
    void SetRate(float rate) override {
        if (m_player) m_player->SetRate(rate);
    }
    float Rate() const override {
        float r = 1.0f;
        if (m_player && SUCCEEDED(m_player->GetRate(&r))) return r;
        return 1.0f;
    }

    bool AtEnd() const override { return m_ended; }

    // Chamado pelo callback do MFPlay: só observa, nunca mexe no player.
    void OnEvent(MFP_EVENT_HEADER* e) {
        if (!e) return;
        switch (e->eEventType) {
        case MFP_EVENT_TYPE_PLAY:
            if (!m_tracking) {
                m_anchor = GetTickCount64();
                m_tracking = true;
            }
            break;
        case MFP_EVENT_TYPE_PAUSE:
            if (m_tracking) {
                m_base += static_cast<double>(GetTickCount64() - m_anchor) / 1000.0;
                m_tracking = false;
            }
            break;
        case MFP_EVENT_TYPE_STOP:
            m_base = 0.0;
            m_tracking = false;
            break;
        case MFP_EVENT_TYPE_PLAYBACK_ENDED:
            m_base = 0.0;
            m_tracking = false;
            m_ended = true;
            break;
        case MFP_EVENT_TYPE_POSITION_SET:
            m_anchor = GetTickCount64();
            break;
        case MFP_EVENT_TYPE_ERROR:
            ShowError(e->hrEvent, L"Erro de reprodução.");
            break;
        default:
            break;
        }
    }

private:
    void ShowError(HRESULT hr, const wchar_t* context) const {
        wchar_t buf[512];
        swprintf_s(buf, L"%s\n\nCódigo de erro: 0x%08lX", context,
                   static_cast<unsigned long>(hr));
        MessageBoxW(m_hwnd, buf, L"Video Player", MB_ICONERROR);
    }

    HWND m_hwnd = nullptr;
    IMFPMediaPlayer* m_player = nullptr;
    PlayerCallback* m_callback = nullptr;

    double m_duration = 0.0;
    double m_base = 0.0;       // posição na última âncora
    ULONGLONG m_anchor = 0;    // GetTickCount64() na âncora
    bool m_tracking = false;   // true enquanto reproduzindo
    bool m_ended = false;
};

void STDMETHODCALLTYPE PlayerCallback::OnMediaPlayerEvent(MFP_EVENT_HEADER* e) {
    if (g_mfPlayer) g_mfPlayer->OnEvent(e);
}

}  // namespace

IVideoPlayer* CreateMFPlayer(void* hwnd) {
    return new MFPlayer(static_cast<HWND>(hwnd));
}
