#pragma once

#include <string>

// Configurações persistentes do Video Player
// (Windows: %APPDATA%\VideoPlayer | Linux: ~/.config/video-player).

namespace settings {

struct AppSettings {
    std::wstring backend = L"auto";  // auto | vlc | ffmpeg | mf
    bool autoUpdate = true;
    bool updatePrompt = false;
    bool alwaysOnTop = false;
};

AppSettings Load();
void Save(const AppSettings& s);

// Retomar de onde parou (por arquivo).
double LoadResume(const std::wstring& path);
void SaveResume(const std::wstring& path, double seconds);

}  // namespace settings
