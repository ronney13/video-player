// Backend de reprodução usando FFmpeg (demux/decode) + SDL2 (render/áudio).
// Toca qualquer formato que o FFmpeg conheça.

#include "player.hpp"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#define SDL_MAIN_HANDLED
#include <SDL.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

namespace {

double NowSeconds() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

std::string ToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
#ifdef _WIN32
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                                     nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                        s.data(), n, nullptr, nullptr);
    return s;
#else
    // wchar_t é UTF-32 no Linux
    std::string out;
    for (const wchar_t wc : w) {
        const uint32_t cp = static_cast<uint32_t>(wc);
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
#endif
}

class FFmpegPlayer final : public IVideoPlayer {
public:
    explicit FFmpegPlayer(void* window) : m_window(window) {
        if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_TIMER) != 0) return;
        m_sdlReady = true;
        m_sdlWindow = SDL_CreateWindowFrom(m_window);
        if (!m_sdlWindow) return;
        m_renderer = SDL_CreateRenderer(m_sdlWindow, -1, SDL_RENDERER_ACCELERATED);
        if (!m_renderer) m_renderer = SDL_CreateRenderer(m_sdlWindow, -1, 0);
    }

    ~FFmpegPlayer() override {
        Close();
        if (m_renderer) SDL_DestroyRenderer(m_renderer);
        if (m_sdlWindow) SDL_DestroyWindow(m_sdlWindow);
        if (m_sdlReady) SDL_Quit();
    }

    FFmpegPlayer(const FFmpegPlayer&) = delete;
    FFmpegPlayer& operator=(const FFmpegPlayer&) = delete;

    const char* Name() const override { return "FFmpeg + SDL2"; }

    // ------------------------------------------------------------------
    // Abrir / fechar
    // ------------------------------------------------------------------
    bool Open(const std::wstring& path) override {
        Close();
        if (!m_renderer) return false;

        const std::string utf8 = ToUtf8(path);
        if (avformat_open_input(&m_fmt, utf8.c_str(), nullptr, nullptr) < 0) {
            m_fmt = nullptr;
            return false;
        }
        if (avformat_find_stream_info(m_fmt, nullptr) < 0) {
            Close();
            return false;
        }

        m_videoStream = av_find_best_stream(m_fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
        m_audioStream = av_find_best_stream(m_fmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
        if (m_videoStream < 0 && m_audioStream < 0) {
            Close();
            return false;
        }

        if (m_videoStream >= 0 && !OpenVideo()) {
            Close();
            return false;
        }
        if (m_audioStream >= 0 && !OpenAudio()) {
            // sem áudio ainda dá para ver o vídeo
            avcodec_free_context(&m_audioCtx);
            if (m_swr) swr_free(&m_swr);
            m_audioStream = -1;
        }

        m_duration = m_fmt->duration > 0 ? static_cast<double>(m_fmt->duration) / AV_TIME_BASE : 0.0;

        m_clockPos = 0.0;
        m_clockTickAt = NowSeconds();
        m_clockRunning = true;
        m_eof = false;
        m_seekRequest = false;
        m_paused = false;
        m_running = true;
        m_thread = std::thread(&FFmpegPlayer::DecodeLoop, this);
        return true;
    }

    void Close() override {
        m_running = false;
        if (m_thread.joinable()) m_thread.join();

        if (m_audioDev) {
            SDL_CloseAudioDevice(m_audioDev);
            m_audioDev = 0;
        }
        if (m_swr) swr_free(&m_swr);
        if (m_sws) {
            sws_freeContext(m_sws);
            m_sws = nullptr;
        }
        avcodec_free_context(&m_videoCtx);
        avcodec_free_context(&m_audioCtx);
        if (m_fmt) avformat_close_input(&m_fmt);
        if (m_texture) {
            SDL_DestroyTexture(m_texture);
            m_texture = nullptr;
        }

        m_videoStream = -1;
        m_audioStream = -1;
        m_duration = 0.0;
        m_clockRunning = false;
        m_clockPos = 0.0;
        {
            std::lock_guard lock(m_mutex);
            m_hasNewFrame = false;
            m_frameFront.clear();
            m_frameBack.clear();
        }
        m_audioBuf.clear();
    }

    // ------------------------------------------------------------------
    // Controles
    // ------------------------------------------------------------------
    void Play() override {
        if (!m_fmt) return;
        if (m_eof) SeekTo(0.0);  // terminou: recomeça
        m_paused = false;
        if (m_audioDev) SDL_PauseAudioDevice(m_audioDev, 0);
        m_clockTickAt = NowSeconds();
        m_clockRunning = true;
    }

    void Pause() override {
        if (!m_fmt) return;
        m_clockPos = CurrentPos();
        m_clockRunning = false;
        m_paused = true;
        if (m_audioDev) SDL_PauseAudioDevice(m_audioDev, 1);
    }

    void Stop() override {
        SeekTo(0.0);
        Pause();
    }

    bool IsPlaying() const override { return m_clockRunning && !m_eof; }

    double Position() const override {
        double p = CurrentPos();
        if (m_duration > 0.0) p = std::min(p, m_duration);
        return std::max(0.0, p);
    }

    double Duration() const override { return m_duration; }

    void SeekTo(double seconds) override {
        if (!m_fmt) return;
        const double target = m_duration > 0 ? std::clamp(seconds, 0.0, m_duration)
                                            : std::max(0.0, seconds);
        m_seekTarget = target;
        m_seekRequest = true;
        m_clockPos = target;
        m_clockTickAt = NowSeconds();
        std::lock_guard lock(m_mutex);
        m_hasNewFrame = false;
    }

    void SetVolume(float v) override { m_volume = std::clamp(v, 0.0f, 1.0f); }
    float Volume() const override { return m_volume; }
    void SetMute(bool mute) override { m_mute = mute; }
    bool Mute() const override { return m_mute; }

    bool AtEnd() const override { return m_eof; }

    bool SupportsSnapshot() const override { return true; }
    const wchar_t* SnapshotExtension() const override { return L"bmp"; }
    bool TakeSnapshot(const std::wstring& path) override {
        std::lock_guard lock(m_mutex);
        if (m_frameFront.empty() || m_frameW <= 0 || m_frameH <= 0) return false;

        std::FILE* f = nullptr;
#ifdef _WIN32
        if (_wfopen_s(&f, path.c_str(), L"wb") != 0) f = nullptr;
#else
        std::string utf8;
        for (const wchar_t wc : path) {
            const uint32_t cp = static_cast<uint32_t>(wc);
            if (cp < 0x80) {
                utf8 += static_cast<char>(cp);
            } else if (cp < 0x800) {
                utf8 += static_cast<char>(0xC0 | (cp >> 6));
                utf8 += static_cast<char>(0x80 | (cp & 0x3F));
            } else if (cp < 0x10000) {
                utf8 += static_cast<char>(0xE0 | (cp >> 12));
                utf8 += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                utf8 += static_cast<char>(0x80 | (cp & 0x3F));
            } else {
                utf8 += static_cast<char>(0xF0 | (cp >> 18));
                utf8 += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
                utf8 += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                utf8 += static_cast<char>(0x80 | (cp & 0x3F));
            }
        }
        f = std::fopen(utf8.c_str(), "wb");
#endif
        if (!f) return false;

        const int w = m_frameW;
        const int h = m_frameH;
        const uint32_t imgSize = static_cast<uint32_t>(w) * h * 4;
        uint8_t hdr[54] = {};
        hdr[0] = 'B';
        hdr[1] = 'M';
        const uint32_t fileSize = 54 + imgSize;
        std::memcpy(&hdr[2], &fileSize, 4);
        const uint32_t offset = 54;
        std::memcpy(&hdr[10], &offset, 4);
        const uint32_t hdrSize = 40;
        std::memcpy(&hdr[14], &hdrSize, 4);
        const int32_t iw = w;
        const int32_t ih = h;
        std::memcpy(&hdr[18], &iw, 4);
        std::memcpy(&hdr[22], &ih, 4);
        const uint16_t planes = 1;
        const uint16_t bpp = 32;
        std::memcpy(&hdr[26], &planes, 2);
        std::memcpy(&hdr[28], &bpp, 2);
        std::memcpy(&hdr[34], &imgSize, 4);

        std::fwrite(hdr, 1, sizeof(hdr), f);
        // BMP é bottom-up; o frame já é BGRA (ARGB8888 little-endian)
        for (int y = h - 1; y >= 0; --y) {
            std::fwrite(&m_frameFront[static_cast<size_t>(y) * w * 4], 1,
                        static_cast<size_t>(w) * 4, f);
        }
        std::fclose(f);
        return true;
    }

    // Chamado pela janela a cada tick do timer: desenha o frame mais recente.
    void Render() override {
        if (!m_renderer || !m_texture) return;

        int w = 0, h = 0;
        {
            std::lock_guard lock(m_mutex);
            if (!m_hasNewFrame) return;
            w = m_frameW;
            h = m_frameH;
            if (w <= 0 || h <= 0) return;
            SDL_UpdateTexture(m_texture, nullptr, m_frameFront.data(), w * 4);
            m_hasNewFrame = false;
        }

        int outW = 0, outH = 0;
        SDL_GetRendererOutputSize(m_renderer, &outW, &outH);
        if (outW <= 0 || outH <= 0) return;

        const double aspect = static_cast<double>(w) / h;
        SDL_Rect dst{};
        if (outW / static_cast<double>(outH) > aspect) {
            dst.h = outH;
            dst.w = static_cast<int>(outH * aspect + 0.5);
            dst.x = (outW - dst.w) / 2;
            dst.y = 0;
        } else {
            dst.w = outW;
            dst.h = static_cast<int>(outW / aspect + 0.5);
            dst.x = 0;
            dst.y = (outH - dst.h) / 2;
        }

        SDL_RenderClear(m_renderer);
        SDL_RenderCopy(m_renderer, m_texture, nullptr, &dst);
        SDL_RenderPresent(m_renderer);
    }

private:
    // ------------------------------------------------------------------
    // Relógio de reprodução
    // ------------------------------------------------------------------
    double CurrentPos() const {
        if (!m_clockRunning) return m_clockPos;
        return m_clockPos + (NowSeconds() - m_clockTickAt);
    }

    // ------------------------------------------------------------------
    // Inicialização de streams
    // ------------------------------------------------------------------
    bool OpenVideo() {
        AVStream* st = m_fmt->streams[m_videoStream];
        const AVCodec* dec = avcodec_find_decoder(st->codecpar->codec_id);
        if (!dec) return false;

        m_videoCtx = avcodec_alloc_context3(dec);
        if (!m_videoCtx) return false;
        avcodec_parameters_to_context(m_videoCtx, st->codecpar);
        m_videoCtx->thread_count = 0;  // multithread automático
        if (avcodec_open2(m_videoCtx, dec, nullptr) < 0) return false;

        m_videoTimeBase = av_q2d(st->time_base);
        m_videoW = m_videoCtx->width;
        m_videoH = m_videoCtx->height;
        if (m_videoW <= 0 || m_videoH <= 0) return false;

        m_sws = sws_getContext(m_videoW, m_videoH, m_videoCtx->pix_fmt,
                               m_videoW, m_videoH, AV_PIX_FMT_BGRA,
                               SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!m_sws) return false;

        m_texture = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_ARGB8888,
                                     SDL_TEXTUREACCESS_STREAMING, m_videoW, m_videoH);
        return m_texture != nullptr;
    }

    bool OpenAudio() {
        AVStream* st = m_fmt->streams[m_audioStream];
        const AVCodec* dec = avcodec_find_decoder(st->codecpar->codec_id);
        if (!dec) return false;

        m_audioCtx = avcodec_alloc_context3(dec);
        if (!m_audioCtx) return false;
        avcodec_parameters_to_context(m_audioCtx, st->codecpar);
        if (avcodec_open2(m_audioCtx, dec, nullptr) < 0) return false;
        m_audioTimeBase = av_q2d(st->time_base);

        SDL_AudioSpec want{};
        SDL_AudioSpec have{};
        want.freq = 48000;
        want.format = AUDIO_S16SYS;
        want.channels = 2;
        want.samples = 1024;
        want.callback = nullptr;
        m_audioDev = SDL_OpenAudioDevice(nullptr, 0, &want, &have,
                                        SDL_AUDIO_ALLOW_FREQUENCY_CHANGE |
                                        SDL_AUDIO_ALLOW_CHANNELS_CHANGE);
        if (!m_audioDev) return false;

        m_sampleRate = have.freq;
        m_channels = have.channels;
        m_bytesPerSec = static_cast<double>(m_sampleRate) * m_channels * 2;

        AVChannelLayout outLayout{};
        av_channel_layout_default(&outLayout, m_channels);
        const int ret = swr_alloc_set_opts2(&m_swr, &outLayout, AV_SAMPLE_FMT_S16, m_sampleRate,
                                           &m_audioCtx->ch_layout, m_audioCtx->sample_fmt,
                                           m_audioCtx->sample_rate, 0, nullptr);
        av_channel_layout_uninit(&outLayout);
        if (ret < 0 || swr_init(m_swr) < 0) return false;

        SDL_PauseAudioDevice(m_audioDev, 0);
        return true;
    }

    // ------------------------------------------------------------------
    // Thread de decodificação
    // ------------------------------------------------------------------
    void DecodeLoop() {
        AVPacket* pkt = av_packet_alloc();
        AVFrame* frame = av_frame_alloc();
        if (!pkt || !frame) {
            av_packet_free(&pkt);
            av_frame_free(&frame);
            return;
        }

        while (m_running) {
            if (m_seekRequest) {
                DoSeek();
                continue;
            }
            if (m_eof) {
                std::this_thread::sleep_for(std::chrono::milliseconds(15));
                continue;
            }
            if (m_paused) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                continue;
            }

            if (av_read_frame(m_fmt, pkt) < 0) {
                // fim do arquivo: descarrega decoders
                if (m_videoCtx) avcodec_send_packet(m_videoCtx, nullptr);
                if (m_audioCtx) avcodec_send_packet(m_audioCtx, nullptr);
                if (m_videoCtx) ReceiveVideo(frame);
                if (m_audioCtx) ReceiveAudio(frame);
                m_eof = true;
                continue;
            }

            if (pkt->stream_index == m_videoStream && m_videoCtx) {
                if (avcodec_send_packet(m_videoCtx, pkt) >= 0) ReceiveVideo(frame);
            } else if (pkt->stream_index == m_audioStream && m_audioCtx) {
                if (avcodec_send_packet(m_audioCtx, pkt) >= 0) ReceiveAudio(frame);
            }
            av_packet_unref(pkt);
        }

        av_frame_free(&frame);
        av_packet_free(&pkt);
    }

    void DoSeek() {
        if (!m_fmt) {
            m_seekRequest = false;
            return;
        }
        const int64_t ts = static_cast<int64_t>(m_seekTarget * AV_TIME_BASE);
        if (av_seek_frame(m_fmt, -1, ts, AVSEEK_FLAG_BACKWARD) < 0 && m_videoStream >= 0) {
            av_seek_frame(m_fmt, m_videoStream,
                          static_cast<int64_t>(m_seekTarget / m_videoTimeBase),
                          AVSEEK_FLAG_BACKWARD);
        }
        if (m_videoCtx) avcodec_flush_buffers(m_videoCtx);
        if (m_audioCtx) avcodec_flush_buffers(m_audioCtx);
        if (m_audioDev) SDL_ClearQueuedAudio(m_audioDev);
        m_bytesPushed = 0;
        m_audioPts0Valid = false;
        m_eof = false;
        m_seekRequest = false;
    }

    void WaitForClock(double pts) {
        if (m_audioStream >= 0) return;  // com áudio, o áudio comanda o relógio
        while (m_running && !m_seekRequest && CurrentPos() + 0.005 < pts) {
            if (pts - CurrentPos() > 2.0) break;  // salto grande: não trava
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    }

    void ReceiveVideo(AVFrame* frame) {
        while (m_running && !m_seekRequest && avcodec_receive_frame(m_videoCtx, frame) == 0) {
            const double pts = frame->best_effort_timestamp != AV_NOPTS_VALUE
                                   ? frame->best_effort_timestamp * m_videoTimeBase
                                   : CurrentPos();
            // frame atrasado: descarta para manter o vídeo no ritmo do áudio
            if (m_audioStream >= 0 && pts < CurrentPos() - 0.15) {
                av_frame_unref(frame);
                continue;
            }
            WaitForClock(pts);
            if (m_seekRequest) {
                av_frame_unref(frame);
                return;
            }
            if (m_sws && m_videoW > 0 && m_videoH > 0) {
                const size_t need = static_cast<size_t>(m_videoW) * m_videoH * 4;
                if (m_frameBack.size() != need) m_frameBack.resize(need);
                uint8_t* dstData[1] = { m_frameBack.data() };
                int dstLines[1] = { m_videoW * 4 };
                sws_scale(m_sws, frame->data, frame->linesize, 0, m_videoH, dstData, dstLines);
                std::lock_guard lock(m_mutex);
                std::swap(m_frameFront, m_frameBack);
                m_frameW = m_videoW;
                m_frameH = m_videoH;
                m_hasNewFrame = true;
            }
            av_frame_unref(frame);
        }
    }

    void ReceiveAudio(AVFrame* frame) {
        while (m_running && !m_seekRequest && avcodec_receive_frame(m_audioCtx, frame) == 0) {
            if (!m_swr || !m_audioDev) {
                av_frame_unref(frame);
                continue;
            }
            const double framePts = frame->pts != AV_NOPTS_VALUE
                                        ? frame->pts * m_audioTimeBase
                                        : (m_audioPts0Valid ? m_nextAudioPts : CurrentPos());

            // não deixa a fila de áudio crescer demais
            while (m_running && !m_seekRequest && !m_paused &&
                   SDL_GetQueuedAudioSize(m_audioDev) > static_cast<Uint32>(m_bytesPerSec * 0.4)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            if (m_seekRequest || m_paused) {
                av_frame_unref(frame);
                return;
            }

            const int maxOut = static_cast<int>(av_rescale_rnd(
                swr_get_delay(m_swr, m_audioCtx->sample_rate) + frame->nb_samples,
                m_sampleRate, m_audioCtx->sample_rate, AV_ROUND_UP)) + 32;
            const size_t need = static_cast<size_t>(maxOut) * m_channels * 2;
            if (m_audioBuf.size() < need) m_audioBuf.resize(need);

            uint8_t* outData[1] = { m_audioBuf.data() };
            const int got = swr_convert(m_swr, outData, maxOut,
                                       const_cast<const uint8_t**>(frame->extended_data),
                                       frame->nb_samples);
            const double nextPts = framePts + frame->nb_samples /
                                                  static_cast<double>(m_audioCtx->sample_rate);
            av_frame_unref(frame);
            if (got <= 0) continue;

            const int bytes = got * m_channels * 2;

            // volume / mudo aplicado antes de enfileirar
            const float vol = m_mute ? 0.0f : m_volume.load();
            if (vol < 0.999f) {
                auto* s = reinterpret_cast<int16_t*>(m_audioBuf.data());
                const int n = bytes / 2;
                for (int i = 0; i < n; ++i)
                    s[i] = static_cast<int16_t>(s[i] * vol);
            }

            if (!m_audioPts0Valid || SDL_GetQueuedAudioSize(m_audioDev) == 0) {
                m_audioPts0 = framePts;
                m_bytesPushed = 0;
                m_audioPts0Valid = true;
            }
            SDL_QueueAudio(m_audioDev, m_audioBuf.data(), static_cast<Uint32>(bytes));
            m_bytesPushed += static_cast<uint64_t>(bytes);
            m_nextAudioPts = nextPts;

            // corrige o relógio se o áudio divergir dele
            if (m_clockRunning) {
                const double played =
                    static_cast<double>(m_bytesPushed - SDL_GetQueuedAudioSize(m_audioDev)) /
                    m_bytesPerSec;
                const double audioPos = m_audioPts0 + played;
                if (std::abs(audioPos - CurrentPos()) > 0.25) {
                    m_clockPos = audioPos;
                    m_clockTickAt = NowSeconds();
                }
            }
        }
    }

    // ------------------------------------------------------------------
    // Membros
    // ------------------------------------------------------------------
    void* m_window = nullptr;
    bool m_sdlReady = false;
    SDL_Window* m_sdlWindow = nullptr;
    SDL_Renderer* m_renderer = nullptr;
    SDL_Texture* m_texture = nullptr;
    SDL_AudioDeviceID m_audioDev = 0;

    AVFormatContext* m_fmt = nullptr;
    int m_videoStream = -1;
    int m_audioStream = -1;
    AVCodecContext* m_videoCtx = nullptr;
    AVCodecContext* m_audioCtx = nullptr;
    SwsContext* m_sws = nullptr;
    SwrContext* m_swr = nullptr;
    double m_videoTimeBase = 0.0;
    double m_audioTimeBase = 0.0;
    int m_videoW = 0;
    int m_videoH = 0;
    int m_sampleRate = 48000;
    int m_channels = 2;
    double m_bytesPerSec = 48000.0 * 2 * 2;
    double m_duration = 0.0;

    std::thread m_thread;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_paused{false};
    std::atomic<bool> m_seekRequest{false};
    std::atomic<double> m_seekTarget{0.0};
    std::atomic<bool> m_eof{false};

    std::mutex m_mutex;
    std::vector<uint8_t> m_frameFront;  // frame pronto para desenhar
    std::vector<uint8_t> m_frameBack;   // sendo decodificado
    int m_frameW = 0;
    int m_frameH = 0;
    bool m_hasNewFrame = false;
    std::vector<uint8_t> m_audioBuf;

    std::atomic<double> m_clockPos{0.0};
    std::atomic<double> m_clockTickAt{0.0};
    std::atomic<bool> m_clockRunning{false};

    double m_audioPts0 = 0.0;
    double m_nextAudioPts = 0.0;
    uint64_t m_bytesPushed = 0;
    bool m_audioPts0Valid = false;

    std::atomic<float> m_volume{1.0f};
    std::atomic<bool> m_mute{false};
};

}  // namespace

IVideoPlayer* CreateFFmpegPlayer(void* window) {
    return new FFmpegPlayer(window);
}
