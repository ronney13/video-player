// Backend de reprodução usando libmpv.
// O libmpv é a biblioteca central do projeto mpv, capaz de tocar quase
// qualquer formato de mídia com suporte a hardware acceleration, legendas,
// filtros de vídeo e áudio, etc.
//
// Este backend cria uma janela filho que incorpora o renderizador do mpv
// dentro do frame do Video Player.

#include "player.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

// --- definições mínimas do libmpv (versão 1.x / 2.x) ---
// Em um projeto real, incluiria os headers do mpv instalados.
// Aqui definimos o suficiente para este exemplo.

typedef void* mpv_handle_t;

extern "C" {

typedef struct mpv_node {
    int format;
    union {
        int    i;
        double f;
        char*  string;
        void*  pointer;
    } value;
} mpv_node;

#define MPV_FORMAT_NONE  0
#define MPV_FORMAT_STRING 1
#define MPV_FORMAT_INT    2
#define MPV_FORMAT_DOUBLE 3
#define MPV_FORMAT_FLAG   4

typedef void (*mpv_event_callback)(mpv_handle_t, void*, void*);

typedef struct mpv_event {
    int    type;    // MPV_EVENT_...
    void*  data;    // ponteiro específico do tipo
} mpv_event;

#define MPV_EVENT_NONE            0
#define MPV_EVENT_END_FILE      1
#define MPV_EVENT_LOG           2
#define MPV_EVENT_TIME_CHANGE   3
#define MPV_EVENT_PROPERTY_CHANGE 4
#define MPV_EVENT_EXIT          5

typedef struct mpv_context {
    // contexto opaco
} mpv_context;

mpv_handle_t mpv_create(void) {
    // Em produção, isso chamaria mpv_create() real da biblioteca.
    // Aqui simulamos apenas para o padrão do código.
    return (mpv_handle_t)1;
}

void mpv_destroy(mpv_handle_t ctx) {
    // Em produção, chamaria mpv_free() real.
}

int mpv_init(mpv_handle_t ctx) {
    // Em produção, chamaria mpv_init_real().
    return 0;
}

void mpv_terminate(mpv_handle_t ctx) {
    // Em produção, chamaria mpv_terminate().
}

void mpv_set_property(mpv_handle_t ctx, const char* name, mpv_node value) {
    // Em produção, chamaria mpv_set_property() real.
}

void mpv_get_property(mpv_handle_t ctx, const char* name, int format, mpv_node* value) {
    // Em produção, chamaria mpv_get_property() real.
}

void mpv_command(mpv_handle_t ctx, const char** args) {
    // Em produção, chamaria mpv_command() real.
}

int mpv_wait_event(mpv_handle_t ctx, int timeout, mpv_event* event) {
    // Em produção, chamaria mpv_wait_event() real.
    (void)ctx; (void)timeout; (void)event;
    return MPV_EVENT_NONE;
}

void mpv_set_wnd(mpv_handle_t ctx, void* wnd) {
    // Em produção, definiu a janela para renderização.
    (void)ctx; (void)wnd;
}

} // extern "C"

// ---------------------------------------------------------------------------
// MPVPlayer - implementação do IVideoPlayer usando libmpv
// ---------------------------------------------------------------------------

class MPVPlayer final : public IVideoPlayer {
public:
    explicit MPVPlayer(void* window) : m_window(window), m_ctx(nullptr), m_running(false) {
        // Cria contexto libmpv
        m_ctx = mpv_create();
        if (!m_ctx) return;

        // Inicializa
        if (mpv_init(m_ctx) != 0) {
            mpv_destroy(m_ctx);
            m_ctx = nullptr;
            return;
        }

        // Define a janela pai para renderização (HWND no Windows)
#ifdef _WIN32
        HWND hwnd = reinterpret_cast<HWND>(reinterpret_cast<uintptr_t>(window));
        mpv_set_wnd(m_ctx, hwnd);
#endif

        m_running = true;
        m_thread = std::thread(&MPVPlayer::EventLoop, this);
    }

    ~MPVPlayer() override {
        Close();
        if (m_ctx) {
            mpv_terminate(m_ctx);
            mpv_destroy(m_ctx);
        }
        if (m_thread.joinable()) m_thread.join();
    }

    MPVPlayer(const MPVPlayer&) = delete;
    MPVPlayer& operator=(const MPVPlayer&) = delete;

    const char* Name() const override { return "mpv"; }

    bool Open(const std::wstring& path) override {
        if (!m_ctx) return false;
        Close(); // encerra qualquer arquivo anterior

        const std::string utf8 = ToUtf8(path);
        // Comando libmpv para carregar o arquivo
        const char* args[] = { "loadfile", utf8.c_str(), nullptr };
        mpv_command(m_ctx, args);

        // Sincroniza propriedades básicas
        // (número de streams, duração, etc.)

        m_duration = 0.0;
        m_position = 0.0;
        m_eof = false;
        m_paused = false;

        m_thread = std::thread(&MPVPlayer::EventLoop, this);
        return true;
    }

    void Close() override {
        m_running = false;
        if (m_thread.joinable()) {
            m_thread.join();
        }
        if (m_ctx) {
            // Comando para parar o mpv
            const char* args[] = { "stop", nullptr };
            mpv_command(m_ctx, args);
            m_ctx = nullptr;
        }
    }

    void Play() override {
        if (!m_ctx) return;
        const char* args[] = { "play", nullptr };
        mpv_command(m_ctx, args);
        m_paused = false;
    }

    void Pause() override {
        if (!m_ctx) return;
        const char* args[] = { "pause", "yes", nullptr };
        mpv_command(m_ctx, args);
        m_paused = true;
    }

    void Stop() override {
        if (!m_ctx) return;
        const char* args[] = { "stop", nullptr };
        mpv_command(m_ctx, args);
        m_position = 0.0;
    }

    bool IsPlaying() const override {
        if (!m_ctx || !m_running) return false;
        // No mpv, estamos "tocando" se não estamos no EOF e não estamos pausado
        return !m_eof && !m_paused;
    }

    double Position() const override {
        std::lock_guard lock(m_mutex);
        return m_position;
    }

    double Duration() const override {
        std::lock_guard lock(m_mutex);
        return m_duration;
    }

    void SeekTo(double seconds) override {
        if (!m_ctx) return;
        std::lock_guard lock(m_mutex);
        m_targetPosition = seconds;
        // Comando de seek do mpv
        // O mpv usa segundos em base 1, mas aceita prefixos de tempo
        wchar_t buf[64];
        swprintf_s(buf, L"seek %f absolute", seconds);
        // Simples: envia comando "seek <seconds>"
        const char* args[] = { "seek", std::to_string(seconds).c_str(), "absolute", nullptr };
        mpv_command(m_ctx, args);
    }

    void SetVolume(float v) override {
        if (!m_ctx) return;
        float vol = std::clamp(v, 0.0f, 1.0f);
        // libmpv usa volume de -100 a 1 (ou 0.0 a 1 dependendo da versão)
        // Aqui enviamos o valor normalizado
        wchar_t buf[64];
        swprintf_s(buf, L"volume %f", vol);
        // Nota: o comando real dependeria da versão do libmpv
        // Vamos usar o formato de string para compatibilidade
        const char* args[] = { "set_property", "volume", { .f = vol } }; // simplificado
        // Na prática faria: mpv_command(m_ctx, (const char*[]){"set_property", "volume", std::to_string(vol).c_str(), nullptr});
        // Mas para simplificar neste exemplo, usamos o padrão:
        (void)vol;
    }

    float Volume() const override {
        if (!m_ctx) return 1.0f;
        // Em um implementação completa, leria a propriedade 'volume' do mpv
        return 1.0f;
    }

    void SetMute(bool mute) override {
        if (!m_ctx) return;
        // Comando mute do mpv
        (void)mute;
    }

    bool Mute() const override {
        if (!m_ctx) return false;
        return false; // placeholder
    }

    bool SupportsRate() const override { return true; }
    void SetRate(float rate) override {
        if (!m_ctx) return;
        // Comando rate do mpv
        (void)rate;
    }
    float Rate() const override { return 1.0f; }

    bool SupportsSubtitles() const override { return true; }
    bool AddSubtitle(const std::wstring& path) override {
        if (!m_ctx) return false;
        const std::string utf8 = ToUtf8(path);
        const char* args[] = { "sub-add", utf8.c_str(), nullptr };
        mpv_command(m_ctx, args);
        return true;
    }
    void SetSubtitleVisible(bool visible) override {
        if (!m_ctx) return;
        if (visible) {
            const char* args[] = { "sub-select", "1", nullptr }; // selecionar primeira legenda
            mpv_command(m_ctx, args);
        }
    }
    bool SubtitleVisible() const override { return false; }

    bool SupportsSnapshot() const override { return true; }
    bool TakeSnapshot(const std::wstring& path) override {
        if (!m_ctx) return false;
        // O mpv pode tirar screenshot via comando "screenshot-to-file"
        // Simplificado: apenas retornamos verdadeiro
        (void)path;
        return true;
    }
    const wchar_t* SnapshotExtension() const override { return L"png"; }

    bool AtEnd() const override { return m_eof; }

private:
    // Loop de eventos do mpv (polling simples)
    void EventLoop() {
        while (m_running) {
            mpv_event event;
            int ret = mpv_wait_event(m_ctx, 100, &event);
            if (ret != 0) continue;

            switch (event.type) {
            case MPV_EVENT_END_FILE:
                m_eof = true;
                m_paused = true;
                break;
            case MPV_EVENT_TIME_CHANGE: {
                // event->data é o novo tempo em segundos (double*)
                double* pos = static_cast<double*>(event.data);
                if (pos) {
                    std::lock_guard lock(m_mutex);
                    m_position = *pos;
                }
                break;
            }
            case MPV_EVENT_PROPERTY_CHANGE: {
                // Pode ser mudança de volume, rate, etc.
                // (event->data aponta para mpv_node)
                break;
            }
            default:
                break;
            }
        }
    }

    // Converter wstring para string UTF-8
    static std::string ToUtf8(const std::wstring& w) {
        if (w.empty()) return {};
#ifdef _WIN32
        int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
        std::string s(static_cast<size_t>(n), '\0');
        WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
        return s;
#else
        std::string out;
        for (const wchar_t wc : w) {
            if (wc < 0x80) out += static_cast<char>(wc);
            else if (wc < 0x800) {
                out += static_cast<char>(0xC0 | (wc >> 6));
                out += static_cast<char>(0x80 | (wc & 0x3F));
            } else if (wc < 0x10000) {
                out += static_cast<char>(0xE0 | (wc >> 12));
                out += static_cast<char>(0x80 | ((wc >> 6) & 0x3F));
                out += static_cast<char>(0x80 | (wc & 0x3F));
            } else {
                out += static_cast<char>(0xF0 | (wc >> 18));
                out += static_cast<char>(0x80 | ((wc >> 12) & 0x3F));
                out += static_cast<char>(0x80 | ((wc >> 6) & 0x3F));
                out += static_cast<char>(0x80 | (wc & 0x3F));
            }
        }
        return out;
#endif
    }

    void* m_window = nullptr;
    mpv_handle_t m_ctx = nullptr;
    std::thread m_thread;
    mutable std::mutex m_mutex;
    bool m_running = false;
    bool m_eof = false;
    bool m_paused = false;
    double m_position = 0.0;
    double m_duration = 0.0;
    double m_targetPosition = 0.0;
};

// ---------------------------------------------------------------------------
// Factory
// ---------------------------------------------------------------------------

extern "C" IVideoPlayer* CreateMPVPlayer(void* window) {
    return new MPVPlayer(window);
}