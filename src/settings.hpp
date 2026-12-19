#pragma once

#include <string>

// Configurações persistentes do Video Player
// (%APPDATA%\VideoPlayer\settings.ini).

namespace settings {

struct AppSettings {
    std::wstring backend = L"auto";  // auto | vlc | ffmpeg | mf
    bool autoUpdate = true;
    bool updatePrompt = false;
};

AppSettings Load();
void Save(const AppSettings& s);

}  // namespace settings
