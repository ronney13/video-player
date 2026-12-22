// Backend de reprodução usando libVLC: toca praticamente qualquer formato.

#include "player.hpp"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

#include <vlc/vlc.h>

#include <algorithm>
#include <cstdint>
#include <string>

namespace {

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

class VLCPlayer final : public IVideoPlayer {
public:
    explicit VLCPlayer(uintptr_t window) : m_window(window) {
        static const char* args[] = {
            "--quiet",
            "--no-video-title-show",
            "--no-stats",
        };
        m_vlc = libvlc_new(3, args);
    }

    ~VLCPlayer() override {
        Close();
        if (m_vlc) libvlc_release(m_vlc);
    }

    VLCPlayer(const VLCPlayer&) = delete;
    VLCPlayer& operator=(const VLCPlayer&) = delete;

    const char* Name() const override { return "libVLC"; }

    bool Open(const std::wstring& path) override {
        if (!m_vlc) return false;
        Close();

        const std::string utf8 = ToUtf8(path);
        m_media = libvlc_media_new_path(m_vlc, utf8.c_str());
        if (!m_media) return false;

        m_mp = libvlc_media_player_new_from_media(m_media);
        if (!m_mp) return false;

        if (m_window) {
#ifdef _WIN32
            libvlc_media_player_set_hwnd(m_mp, reinterpret_cast<HWND>(m_window));
#else
            libvlc_media_player_set_xwindow(m_mp, static_cast<uint32_t>(m_window));
#endif
        }
        libvlc_media_player_play(m_mp);
        libvlc_audio_set_volume(m_mp, VolumeToVlc());
        libvlc_audio_set_mute(m_mp, m_mute ? 1 : 0);
        return true;
    }

    void Close() override {
        if (m_mp) {
            libvlc_media_player_stop(m_mp);
            libvlc_media_player_release(m_mp);
            m_mp = nullptr;
        }
        if (m_media) {
            libvlc_media_release(m_media);
            m_media = nullptr;
        }
    }

    void Play() override {
        if (m_mp) libvlc_media_player_play(m_mp);
    }

    void Pause() override {
        if (m_mp) libvlc_media_player_set_pause(m_mp, 1);
    }

    void Stop() override {
        if (m_mp) libvlc_media_player_stop(m_mp);
    }

    bool IsPlaying() const override {
        return m_mp && libvlc_media_player_is_playing(m_mp) != 0;
    }

    double Position() const override {
        return m_mp ? static_cast<double>(libvlc_media_player_get_time(m_mp)) / 1000.0 : 0.0;
    }

    double Duration() const override {
        return m_mp ? static_cast<double>(libvlc_media_player_get_length(m_mp)) / 1000.0 : 0.0;
    }

    void SeekTo(double s) override {
        if (m_mp) libvlc_media_player_set_time(m_mp, static_cast<libvlc_time_t>(s * 1000.0));
    }

    void SetVolume(float v) override {
        m_volume = std::clamp(v, 0.0f, 1.0f);
        if (m_mp) libvlc_audio_set_volume(m_mp, VolumeToVlc());
    }

    float Volume() const override { return m_volume; }

    void SetMute(bool mute) override {
        m_mute = mute;
        if (m_mp) libvlc_audio_set_mute(m_mp, mute ? 1 : 0);
    }

    bool Mute() const override { return m_mute; }

    bool SupportsRate() const override { return true; }
    void SetRate(float rate) override {
        if (m_mp) libvlc_media_player_set_rate(m_mp, rate);
    }
    float Rate() const override {
        return m_mp ? libvlc_media_player_get_rate(m_mp) : 1.0f;
    }

    bool SupportsSubtitles() const override { return true; }
    bool AddSubtitle(const std::wstring& path) override {
        if (!m_mp) return false;
        const std::string utf8 = ToUtf8(path);
        return libvlc_media_player_add_slave(
                   m_mp, libvlc_media_slave_type_subtitle, utf8.c_str(), true) == 0;
    }
    void SetSubtitleVisible(bool visible) override {
        if (!m_mp) return;
        if (visible) {
            if (m_spuId >= 0) libvlc_video_set_spu(m_mp, m_spuId);
        } else {
            m_spuId = libvlc_video_get_spu(m_mp);
            libvlc_video_set_spu(m_mp, -1);
        }
    }
    bool SubtitleVisible() const override {
        return m_mp && libvlc_video_get_spu(m_mp) >= 0;
    }

    bool SupportsSnapshot() const override { return true; }
    bool TakeSnapshot(const std::wstring& path) override {
        if (!m_mp) return false;
        const std::string utf8 = ToUtf8(path);
        return libvlc_video_take_snapshot(m_mp, 0, utf8.c_str(), 0, 0) == 0;
    }

    bool AtEnd() const override {
        return m_mp && libvlc_media_player_get_state(m_mp) == libvlc_Ended;
    }

private:
    int VolumeToVlc() const { return static_cast<int>(m_volume * 100.0f + 0.5f); }

    uintptr_t m_window = 0;  // HWND (Windows) ou XID (Linux)
    libvlc_instance_t* m_vlc = nullptr;
    libvlc_media_player_t* m_mp = nullptr;
    libvlc_media_t* m_media = nullptr;
    float m_volume = 1.0f;
    bool m_mute = false;
    int m_spuId = -1;
};

}  // namespace

IVideoPlayer* CreateVLCPlayer(void* window) {
    return new VLCPlayer(reinterpret_cast<uintptr_t>(window));
}
