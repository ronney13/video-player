#pragma once

#include <string>

// Interface comum aos backends de reprodução (Media Foundation, libVLC, FFmpeg).
class IVideoPlayer {
public:
    virtual ~IVideoPlayer() = default;

    // Nome do backend, mostrado na barra de título.
    virtual const char* Name() const = 0;

    virtual bool Open(const std::wstring& path) = 0;
    virtual void Close() = 0;

    virtual void Play() = 0;
    virtual void Pause() = 0;
    virtual void Stop() = 0;
    virtual bool IsPlaying() const = 0;

    virtual double Position() const = 0;  // segundos
    virtual double Duration() const = 0;  // segundos
    virtual void SeekTo(double seconds) = 0;

    virtual void SetVolume(float v) = 0;  // 0..1
    virtual float Volume() const = 0;
    virtual void SetMute(bool mute) = 0;
    virtual bool Mute() const = 0;

    // velocidade (1.0 = normal)
    virtual bool SupportsRate() const { return false; }
    virtual void SetRate(float /*rate*/) {}
    virtual float Rate() const { return 1.0f; }

    // legendas externas
    virtual bool SupportsSubtitles() const { return false; }
    virtual bool AddSubtitle(const std::wstring& /*path*/) { return false; }
    virtual void SetSubtitleVisible(bool /*visible*/) {}
    virtual bool SubtitleVisible() const { return false; }

    // captura do frame atual (salva em arquivo)
    virtual bool SupportsSnapshot() const { return false; }
    virtual bool TakeSnapshot(const std::wstring& /*path*/) { return false; }
    virtual const wchar_t* SnapshotExtension() const { return L"png"; }

    // fim da mídia (para avançar a playlist)
    virtual bool AtEnd() const { return false; }

    // Desenha o frame mais recente (só o backend FFmpeg precisa; os outros
    // renderizam sozinhos na janela).
    virtual void Render() {}
};

// Cada backend só existe se compilado (HAVE_VLC / HAVE_FFMPEG / HAVE_MPV no CMake).
IVideoPlayer* CreateMFPlayer(void* hwnd);
IVideoPlayer* CreateVLCPlayer(void* hwnd);
IVideoPlayer* CreateFFmpegPlayer(void* hwnd);
IVideoPlayer* CreateMPVPlayer(void* hwnd);
