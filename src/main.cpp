// Video Player em C++ para Windows 11 - interface "liquid glass".
//
// - Janela sem borda, cantos arredondados (DWM), barra de controles em vidro
//   desenhada com GDI+ (play, seek, volume, abrir, tela cheia, minimizar, fechar)
// - Backends: libVLC, FFmpeg + SDL2 e Media Foundation (automático)
// - Auto-atualização via manifesto JSON (ver updater.hpp)
//
// Atalhos:
//   Espaço  play/pause      ← →  -/+ 5s        Home  início
//   ↑ ↓     volume         M    mudo          O     abrir arquivo
//   F/F11   tela cheia     Esc  sair/fechar
// Duplo clique no vídeo: tela cheia. Arraste um vídeo para a janela para abrir.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <commdlg.h>
#include <dwmapi.h>
#include <mfapi.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <windowsx.h>

#include <gdiplus.h>

#include "player.hpp"
#include "updater.hpp"
#include "associations.hpp"
#include "settings.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>
#include <vector>

using namespace Gdiplus;

namespace {

// ---------------------------------------------------------------------------
// Constantes / estado
// ---------------------------------------------------------------------------
constexpr int kMargin = 12;
constexpr int kBarHeight = 92;
constexpr float kBarRadius = 18.0f;
constexpr UINT kMsgToggleFullscreen = WM_APP + 1;
constexpr UINT_PTR kTimerRender = 1;
constexpr int IDI_APPICON = 101;

enum class Backend { Auto, MF, VLC, FFmpeg };

HWND g_hwnd = nullptr;
HWND g_videoHwnd = nullptr;
IVideoPlayer* g_player = nullptr;
std::wstring g_fileName;
std::wstring g_currentPath;
std::vector<std::wstring> g_playlist;
int g_playlistIndex = -1;
bool g_subtitleLoaded = false;
bool g_alwaysOnTop = false;
bool g_endHandled = false;
bool g_loading = false;
std::wstring g_loadingName;
ULONGLONG g_lastResumeSave = 0;

settings::AppSettings g_settings;
Backend g_backendPref = Backend::Auto;
bool g_settingsOpen = false;
int g_settingsHover = -1;
constexpr int kSettingsRowCount = 6;

bool g_fullscreen = false;
RECT g_savedRect{};
LONG_PTR g_savedStyle = 0;
unsigned g_timerTicks = 0;

enum class Hit { None, Play, Open, Settings, Fullscreen, Minimize, Close, Seek, Volume };

struct UiLayout {
    RECT bar{};
    RECT play{};
    RECT open{};
    RECT settings{};
    RECT fullscreen{};
    RECT minimize{};
    RECT close{};
    RECT seek{};
    RECT volume{};
    RECT video{};
    RECT settingsCard{};
    RECT settingsRows[kSettingsRowCount]{};
    bool visible = true;
};
UiLayout g_layout;

Hit g_hover = Hit::None;
bool g_dragSeek = false;
bool g_dragVolume = false;
bool g_trackingMouse = false;

ULONG_PTR g_gdiToken = 0;

// back buffer reaproveitado entre repaints
HDC g_backDC = nullptr;
HBITMAP g_backBmp = nullptr;
HGDIOBJ g_backOld = nullptr;
int g_backW = 0;
int g_backH = 0;

// ---------------------------------------------------------------------------
// Tema (acompanha o modo claro/escuro do Windows)
// ---------------------------------------------------------------------------
struct Theme {
    bool light = false;
    Color windowBg;
    Color panelTop;
    Color panelBottom;
    Color panelBorder;
    Color panelShine;
    Color text;
    Color muted;
    Color icon;
    Color iconHover;
    Color hoverBg;
    Color track;
    Color glassTop;
    Color glassBottom;
    Color rimTop;
    Color rimBottom;
    Color specular;
    Color playIcon;
    Color knobRim;
    BYTE shadowAlpha = 14;
};

Theme g_theme;

bool SystemUsesLightTheme() {
    // override para testes: set VIDEO_PLAYER_THEME=light|dark
    wchar_t forced[16] = {};
    if (GetEnvironmentVariableW(L"VIDEO_PLAYER_THEME", forced, 16) > 0) {
        return _wcsicmp(forced, L"light") == 0;
    }

    DWORD value = 0;
    DWORD size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER,
                     L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value,
                     &size) != ERROR_SUCCESS) {
        return false;  // padrão do Windows é escuro
    }
    return value != 0;
}

Theme MakeTheme(bool light) {
    Theme t;
    t.light = light;
    if (light) {
        t.windowBg = Color(255, 246, 246, 249);
        t.panelTop = Color(232, 255, 255, 255);
        t.panelBottom = Color(224, 238, 240, 247);
        t.panelBorder = Color(110, 30, 30, 40);
        t.panelShine = Color(90, 255, 255, 255);
        t.text = Color(255, 24, 26, 34);
        t.muted = Color(160, 92, 94, 108);
        t.icon = Color(210, 64, 66, 78);
        t.iconHover = Color(255, 20, 20, 28);
        t.hoverBg = Color(26, 20, 20, 30);
        t.track = Color(70, 30, 30, 40);
        t.glassTop = Color(56, 30, 30, 45);
        t.glassBottom = Color(14, 30, 30, 45);
        t.rimTop = Color(140, 255, 255, 255);
        t.rimBottom = Color(60, 30, 30, 40);
        t.specular = Color(160, 255, 255, 255);
        t.playIcon = Color(255, 28, 30, 40);
        t.knobRim = Color(140, 30, 30, 40);
        t.shadowAlpha = 10;
    } else {
        t.windowBg = Color(255, 12, 12, 16);
        t.panelTop = Color(214, 40, 42, 56);
        t.panelBottom = Color(196, 18, 19, 27);
        t.panelBorder = Color(56, 255, 255, 255);
        t.panelShine = Color(22, 255, 255, 255);
        t.text = Color(255, 236, 238, 245);
        t.muted = Color(170, 160, 166, 185);
        t.icon = Color(200, 220, 222, 232);
        t.iconHover = Color(255, 255, 255, 255);
        t.hoverBg = Color(36, 255, 255, 255);
        t.track = Color(56, 255, 255, 255);
        t.glassTop = Color(74, 255, 255, 255);
        t.glassBottom = Color(24, 255, 255, 255);
        t.rimTop = Color(150, 255, 255, 255);
        t.rimBottom = Color(90, 10, 10, 20);
        t.specular = Color(130, 255, 255, 255);
        t.playIcon = Color(255, 255, 255, 255);
        t.knobRim = Color(180, 255, 255, 255);
        t.shadowAlpha = 14;
    }
    return t;
}

void UpdateTheme() { g_theme = MakeTheme(SystemUsesLightTheme()); }

// definidas mais abaixo
bool EnsurePlayer();
void ToggleSettings();
void SettingsClick(int row);
void SwitchBackend();
void DrawAurora(Graphics& g, const RECT& area, bool card);

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
int RectWidth(const RECT& r) { return r.right - r.left; }
int RectHeight(const RECT& r) { return r.bottom - r.top; }
bool PtIn(const RECT& r, int x, int y) {
    return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
}

std::wstring FromUtf8(const char* s) {
    if (!s || !*s) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    if (n <= 1) return {};
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w.data(), n);
    w.pop_back();
    return w;
}

std::wstring FormatTime(double seconds) {
    if (!std::isfinite(seconds) || seconds < 0) seconds = 0;
    const int total = static_cast<int>(seconds + 0.5);
    const int h = total / 3600;
    const int m = (total % 3600) / 60;
    const int s = total % 60;
    wchar_t buf[32];
    if (h > 0) swprintf_s(buf, L"%d:%02d:%02d", h, m, s);
    else swprintf_s(buf, L"%d:%02d", m, s);
    return buf;
}

void UpdateCaption() {
    std::wstring t = L"Video Player";
    if (!g_fileName.empty()) t += L" - " + g_fileName;
    SetWindowTextW(g_hwnd, t.c_str());
}

// ---------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------
void LayoutUi(int w, int h) {
    UiLayout L;
    L.visible = !g_fullscreen;

    if (g_fullscreen) {
        L.video = { 0, 0, w, h };
    } else {
        L.bar = { kMargin, h - kMargin - kBarHeight, w - kMargin, h - kMargin };
        L.video = { kMargin, kMargin, w - kMargin, L.bar.top - 8 };

        const RECT& b = L.bar;
        const int pad = 18;
        const int cy = b.bottom - 34;

        L.play = { b.left + pad, cy - 22, b.left + pad + 44, cy + 22 };

        int x = b.right - pad;
        auto nextBtn = [&](RECT& r) {
            r = { x - 26, cy - 13, x, cy + 13 };
            x -= 26 + 14;
        };
        nextBtn(L.close);
        nextBtn(L.minimize);
        nextBtn(L.fullscreen);
        nextBtn(L.open);
        nextBtn(L.settings);

        L.volume = { x - 84, cy - 3, x, cy + 3 };
        x -= 84 + 12;

        L.seek = { L.play.right + 18, cy - 3, x - 14, cy + 3 };
    }

    // cartão de ajustes (centralizado na área de vídeo)
    constexpr int kCardW = 480;
    constexpr int kRowH = 46;
    constexpr int kHeaderH = 56;
    const int cardH = kHeaderH + kSettingsRowCount * kRowH + 14;
    const int cx = (L.video.left + L.video.right) / 2;
    const int cy = (L.video.top + L.video.bottom) / 2;
    L.settingsCard = { cx - kCardW / 2, cy - cardH / 2, cx + kCardW / 2, cy + cardH / 2 };
    int rowY = L.settingsCard.top + kHeaderH;
    for (int i = 0; i < kSettingsRowCount; ++i) {
        L.settingsRows[i] = { L.settingsCard.left + 14, rowY,
                              L.settingsCard.right - 14, rowY + kRowH - 6 };
        rowY += kRowH;
    }

    g_layout = L;

    if (g_videoHwnd && RectWidth(L.video) > 0 && RectHeight(L.video) > 0) {
        MoveWindow(g_videoHwnd, L.video.left, L.video.top,
                   RectWidth(L.video), RectHeight(L.video), TRUE);
    }
}

// ---------------------------------------------------------------------------
// Ações
// ---------------------------------------------------------------------------
void TogglePlay() {
    if (!g_player) return;
    if (g_player->IsPlaying()) g_player->Pause();
    else g_player->Play();
}

void PlayIndex(int index, bool resume = true) {
    if (g_playlist.empty()) return;

    // salva a posição do vídeo atual antes de trocar
    if (g_player && !g_currentPath.empty()) {
        settings::SaveResume(g_currentPath, g_player->Position());
    }

    const int size = static_cast<int>(g_playlist.size());
    g_playlistIndex = ((index % size) + size) % size;
    const std::wstring& path = g_playlist[static_cast<size_t>(g_playlistIndex)];

    if (!EnsurePlayer()) {
        MessageBoxW(g_hwnd, L"Nenhum backend de reprodução disponível.",
                    L"Video Player", MB_ICONERROR);
        return;
    }
    g_loadingName = PathFindFileNameW(path.c_str());
    g_loading = true;
    InvalidateRect(g_hwnd, nullptr, TRUE);
    UpdateWindow(g_hwnd);
    const bool opened = g_player->Open(path);
    g_loading = false;

    if (!opened) {
        MessageBoxW(g_hwnd,
                    L"Não foi possível abrir o arquivo.\n"
                    L"O formato pode não ser suportado por este backend.",
                    L"Video Player", MB_ICONERROR);
        return;
    }

    g_fileName = PathFindFileNameW(path.c_str());
    g_currentPath = path;
    g_subtitleLoaded = false;
    g_endHandled = false;
    UpdateCaption();

    if (resume) {
        const double pos = settings::LoadResume(path);
        const double dur = g_player->Duration();
        if (pos > 3.0 && (dur <= 0.0 || pos < dur - 3.0)) g_player->SeekTo(pos);
    }
}

void OpenFiles(const std::vector<std::wstring>& files, size_t startIndex) {
    if (files.empty()) return;
    g_playlist = files;
    PlayIndex(static_cast<int>(startIndex));
}

void OpenFile(const std::wstring& path) {
    if (path.empty()) return;
    OpenFiles({ path }, 0);
}

void PlayNext() {
    if (g_playlist.size() > 1) PlayIndex(g_playlistIndex + 1);
}

void PlayPrev() {
    if (g_playlist.size() > 1) PlayIndex(g_playlistIndex - 1);
}

void ToggleAlwaysOnTop() {
    g_alwaysOnTop = !g_alwaysOnTop;
    SetWindowPos(g_hwnd, g_alwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST,
                 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void CycleRate(int direction) {
    static const float rates[] = { 0.5f, 0.75f, 1.0f, 1.25f, 1.5f, 1.75f, 2.0f };
    if (!g_player || !g_player->SupportsRate()) return;
    const float cur = g_player->Rate();
    int idx = 2;
    for (int i = 0; i < 7; ++i) {
        if (std::abs(rates[i] - cur) < 0.01f) {
            idx = i;
            break;
        }
    }
    idx = std::clamp(idx + direction, 0, 6);
    g_player->SetRate(rates[idx]);
}

void ToggleSubtitle() {
    if (!g_player || !g_player->SupportsSubtitles()) return;
    if (g_subtitleLoaded) {
        g_player->SetSubtitleVisible(!g_player->SubtitleVisible());
        return;
    }
    wchar_t buf[MAX_PATH] = L"";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter = L"Legendas\0*.srt;*.vtt;*.ass;*.ssa;*.sub\0Todos os arquivos\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER;
    if (GetOpenFileNameW(&ofn)) g_subtitleLoaded = g_player->AddSubtitle(buf);
}

std::wstring VersionFromInstaller(const std::wstring& path) {
    const std::wstring name = PathFindFileNameW(path.c_str());
    const size_t start = name.find(L"Setup-");
    const size_t end = name.rfind(L'.');
    if (start == std::wstring::npos || end == std::wstring::npos || end <= start) return L"";
    return name.substr(start + 6, end - start - 6);
}

// Balão na bandeja mostrando que está atualizando.
void ShowUpdateBalloon(const std::wstring& version) {
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_hwnd;
    nid.uID = 1;
    nid.uFlags = NIF_ICON | NIF_INFO | NIF_TIP;
    nid.hIcon = static_cast<HICON>(LoadImageW(
        GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON,
        GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0));
    wcscpy_s(nid.szTip, L"Video Player");
    wcscpy_s(nid.szInfoTitle, L"Atualização do Video Player");
    const std::wstring text =
        version.empty() ? L"Instalando a nova versão - o app vai reabrir."
                        : L"Atualizando para a versão " + version + L" - o app vai reabrir.";
    wcscpy_s(nid.szInfo, text.c_str());
    nid.dwInfoFlags = NIIF_INFO;
    Shell_NotifyIconW(NIM_ADD, &nid);
}

void TakeSnapshot() {    if (!g_player || !g_player->SupportsSnapshot() || g_currentPath.empty()) return;

    std::wstring dir = g_currentPath;
    std::wstring base = dir;
    const size_t slash = dir.find_last_of(L"\\/");
    if (slash != std::wstring::npos) {
        base = dir.substr(slash + 1);
        dir = dir.substr(0, slash);
    } else {
        dir = L".";
    }
    const size_t dot = base.find_last_of(L'.');
    if (dot != std::wstring::npos) base = base.substr(0, dot);

    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t file[1024] = L"";
    swprintf_s(file, L"%s\\%s_%04d%02d%02d_%02d%02d%02d.%s",
               dir.c_str(), base.c_str(), st.wYear, st.wMonth, st.wDay, st.wHour,
               st.wMinute, st.wSecond, g_player->SnapshotExtension());
    g_player->TakeSnapshot(file);
}

void OpenFileDialog() {
    std::vector<wchar_t> buf(32768, 0);
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter =
        L"Vídeos\0"
        L"*.mp4;*.m4v;*.mkv;*.avi;*.mov;*.wmv;*.asf;*.webm;*.mpg;*.mpeg;"
        L"*.m2ts;*.mts;*.ts;*.3gp;*.3g2;*.flv;*.ogv;*.vob;*.divx\0"
        L"Todos os arquivos\0*.*\0";
    ofn.lpstrFile = buf.data();
    ofn.nMaxFile = static_cast<DWORD>(buf.size());
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER | OFN_ALLOWMULTISELECT;
    if (!GetOpenFileNameW(&ofn)) return;

    // "dir\0file1\0file2\0\0" ou "caminho completo\0"
    std::vector<std::wstring> files;
    const wchar_t* p = buf.data();
    const std::wstring dir = p;
    p += dir.size() + 1;
    if (*p == 0) {
        files.push_back(dir);
    } else {
        while (*p) {
            files.push_back(dir + L"\\" + p);
            p += wcslen(p) + 1;
        }
    }
    OpenFiles(files, 0);
}

void ApplyDwmAttributes(HWND hwnd) {
    const BOOL dark = g_theme.light ? FALSE : TRUE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    const DWM_WINDOW_CORNER_PREFERENCE corner =
        g_fullscreen ? DWMWCP_DONOTROUND : DWMWCP_ROUND;
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
}

void ToggleFullscreen() {
    if (!g_hwnd) return;
    if (!g_fullscreen) {
        GetWindowRect(g_hwnd, &g_savedRect);
        g_savedStyle = GetWindowLongPtrW(g_hwnd, GWL_STYLE);

        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(MonitorFromWindow(g_hwnd, MONITOR_DEFAULTTOPRIMARY), &mi);

        SetWindowLongPtrW(g_hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN);
        SetWindowPos(g_hwnd, HWND_TOP,
                     mi.rcMonitor.left, mi.rcMonitor.top,
                     mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top,
                     SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
        g_fullscreen = true;
    } else {
        SetWindowLongPtrW(g_hwnd, GWL_STYLE, g_savedStyle);
        SetWindowPos(g_hwnd, nullptr,
                     g_savedRect.left, g_savedRect.top,
                     g_savedRect.right - g_savedRect.left,
                     g_savedRect.bottom - g_savedRect.top,
                     SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOOWNERZORDER);
        g_fullscreen = false;
    }
    ApplyDwmAttributes(g_hwnd);
    InvalidateRect(g_hwnd, nullptr, TRUE);
}

// ---------------------------------------------------------------------------
// Interação com a barra
// ---------------------------------------------------------------------------
Hit HitTestControls(int x, int y) {
    if (!g_layout.visible) return Hit::None;
    if (PtIn(g_layout.play, x, y)) return Hit::Play;
    if (PtIn(g_layout.open, x, y)) return Hit::Open;
    if (PtIn(g_layout.settings, x, y)) return Hit::Settings;
    if (PtIn(g_layout.fullscreen, x, y)) return Hit::Fullscreen;
    if (PtIn(g_layout.minimize, x, y)) return Hit::Minimize;
    if (PtIn(g_layout.close, x, y)) return Hit::Close;

    RECT s = g_layout.seek;
    s.top -= 8;
    s.bottom += 8;
    if (PtIn(s, x, y)) return Hit::Seek;

    RECT v = g_layout.volume;
    v.top -= 8;
    v.bottom += 8;
    if (PtIn(v, x, y)) return Hit::Volume;

    return Hit::None;
}

void SeekToX(int x) {
    if (!g_player) return;
    const double dur = g_player->Duration();
    if (dur <= 0.0 || g_layout.seek.right <= g_layout.seek.left) return;
    const double frac = std::clamp(
        static_cast<double>(x - g_layout.seek.left) / RectWidth(g_layout.seek), 0.0, 1.0);
    g_player->SeekTo(frac * dur);
}

float VolumeAt(int x) {
    if (g_layout.volume.right <= g_layout.volume.left) return 1.0f;
    return static_cast<float>(std::clamp(
        static_cast<double>(x - g_layout.volume.left) / RectWidth(g_layout.volume), 0.0, 1.0));
}

void DoAction(Hit h) {
    switch (h) {
    case Hit::Play: TogglePlay(); break;
    case Hit::Open: OpenFileDialog(); break;
    case Hit::Settings: ToggleSettings(); break;
    case Hit::Fullscreen: ToggleFullscreen(); break;
    case Hit::Minimize: ShowWindow(g_hwnd, SW_MINIMIZE); break;
    case Hit::Close: PostMessageW(g_hwnd, WM_CLOSE, 0, 0); break;
    default: break;
    }
}

// ---------------------------------------------------------------------------
// Desenho
// ---------------------------------------------------------------------------
void RoundRectPath(GraphicsPath& path, const RECT& r, float radius) {
    const float d = radius * 2;
    path.AddArc(static_cast<float>(r.left), static_cast<float>(r.top), d, d, 180, 90);
    path.AddArc(static_cast<float>(r.right) - d, static_cast<float>(r.top), d, d, 270, 90);
    path.AddArc(static_cast<float>(r.right) - d, static_cast<float>(r.bottom) - d, d, d, 0, 90);
    path.AddArc(static_cast<float>(r.left), static_cast<float>(r.bottom) - d, d, d, 90, 90);
    path.CloseFigure();
}

enum class IconKind { Open, Settings, Fullscreen, Minimize, Close };

void DrawGlassPill(Graphics& g, const RECT& r, float radius, float frac) {
    GraphicsPath pill;
    RoundRectPath(pill, r, radius);

    // parte preenchida (gradiente de acento, recortado pela pílula)
    if (frac > 0.001f) {
        Region clip(&pill);
        g.SetClip(&clip);
        LinearGradientBrush grad(Point(r.left, r.top), Point(r.right, r.top),
                                 Color(255, 139, 92, 246), Color(255, 34, 211, 238));
        g.FillRectangle(&grad, r.left, r.top,
                        static_cast<int>(static_cast<float>(RectWidth(r)) * frac + 0.5f),
                        RectHeight(r));
        g.ResetClip();
    }

    // vidro por cima
    LinearGradientBrush glass(Point(r.left, r.top), Point(r.left, r.bottom),
                              g_theme.glassTop, g_theme.glassBottom);
    g.FillPath(&glass, &pill);

    // aro
    Pen border(g_theme.panelBorder, 1.0f);
    g.DrawPath(&border, &pill);

    // reflexo no topo
    RECT shine = r;
    shine.bottom = r.top + (RectHeight(r) / 2);
    GraphicsPath sp;
    RoundRectPath(sp, shine, radius);
    SolidBrush sb(g_theme.panelShine);
    g.FillPath(&sb, &sp);
}

void DrawGlassKnob(Graphics& g, float cx, float cy, float d) {
    const RectF r(cx - d / 2, cy - d / 2, d, d);
    GraphicsPath c;
    c.AddEllipse(r);

    LinearGradientBrush b(PointF(cx, r.Y), PointF(cx, r.Y + d),
                          Color(255, 255, 255, 255), Color(200, 210, 216, 232));
    g.FillPath(&b, &c);

    Pen rim(g_theme.knobRim, 1.0f);
    g.DrawPath(&rim, &c);
}

void DrawPlayButton(Graphics& g, const RECT& r, bool playing, bool hover) {
    const float d = static_cast<float>(RectHeight(r));
    const RectF circle(static_cast<float>(r.left), static_cast<float>(r.top), d, d);
    const float cx = circle.X + d / 2;
    const float cy = circle.Y + d / 2;

    // brilho de acento atrás (halo líquido)
    {
        GraphicsPath halo;
        halo.AddEllipse(circle.X - 7, circle.Y - 7, d + 14, d + 14);
        PathGradientBrush hb(&halo);
        hb.SetCenterColor(Color(hover ? 110 : 55, 139, 92, 246));
        const Color surround[] = { Color(0, 34, 211, 238) };
        int count = 1;
        hb.SetSurroundColors(surround, &count);
        hb.SetCenterPoint(PointF(cx, cy));
        g.FillPath(&hb, &halo);
    }

    // corpo de vidro
    GraphicsPath body;
    body.AddEllipse(circle);
    const Color gt = g_theme.glassTop;
    const Color gb = g_theme.glassBottom;
    LinearGradientBrush glass(
        PointF(circle.X, circle.Y), PointF(circle.X + d * 0.35f, circle.Y + d),
        Color(static_cast<BYTE>(std::min(255, gt.GetA() + (hover ? 26 : 0))), gt.GetR(), gt.GetG(), gt.GetB()),
        Color(static_cast<BYTE>(std::min(255, gb.GetA() + (hover ? 12 : 0))), gb.GetR(), gb.GetG(), gb.GetB()));
    g.FillPath(&glass, &body);

    // tinta de acento por dentro
    {
        GraphicsPath tintPath;
        tintPath.AddEllipse(circle.X + 1, circle.Y + 1, d - 2, d - 2);
        PathGradientBrush tint(&tintPath);
        tint.SetCenterColor(Color(80, 139, 92, 246));
        const Color surround[] = { Color(0, 34, 211, 238) };
        int count = 1;
        tint.SetSurroundColors(surround, &count);
        tint.SetCenterPoint(PointF(cx - d * 0.1f, cy));
        g.FillPath(&tint, &tintPath);
    }

    // aro: topo iluminado, base escura
    Pen rimTop(g_theme.rimTop, 1.2f);
    g.DrawArc(&rimTop, circle.X + 0.6f, circle.Y + 0.6f, d - 1.2f, d - 1.2f, 200.0f, 140.0f);
    Pen rimBottom(g_theme.rimBottom, 1.2f);
    g.DrawArc(&rimBottom, circle.X + 0.6f, circle.Y + 0.6f, d - 1.2f, d - 1.2f, 20.0f, 140.0f);

    // reflexo especular no topo
    {
        GraphicsPath hl;
        hl.AddEllipse(circle.X + d * 0.20f, circle.Y + d * 0.10f, d * 0.60f, d * 0.34f);
        PathGradientBrush hb(&hl);
        hb.SetCenterColor(g_theme.specular);
        const Color surround[] = { Color(0, 255, 255, 255) };
        int count = 1;
        hb.SetSurroundColors(surround, &count);
        g.FillPath(&hb, &hl);
    }

    SolidBrush white(g_theme.playIcon);
    if (playing) {
        const float bw = d * 0.13f;
        const float bh = d * 0.42f;
        GraphicsPath bars;
        bars.AddRectangle(RectF(cx - bw * 1.7f, cy - bh / 2, bw, bh));
        bars.AddRectangle(RectF(cx + bw * 0.7f, cy - bh / 2, bw, bh));
        g.FillPath(&white, &bars);
    } else {
        const float t = d * 0.21f;
        const PointF pts[3] = {
            PointF(cx - t * 0.45f, cy - t),
            PointF(cx - t * 0.45f, cy + t),
            PointF(cx + t * 0.9f, cy),
        };
        g.FillPolygon(&white, pts, 3);
    }
}

void DrawIconButton(Graphics& g, const RECT& r, IconKind kind, bool hover) {
    if (hover) {
        GraphicsPath bg;
        RoundRectPath(bg, r, 8.0f);
        SolidBrush hb(g_theme.hoverBg);
        g.FillPath(&hb, &bg);
    }

    Pen pen(hover ? g_theme.iconHover : g_theme.icon, 1.6f);
    pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);

    const float cx = (r.left + r.right) / 2.0f;
    const float cy = (r.top + r.bottom) / 2.0f;
    const float s = 5.0f;

    switch (kind) {
    case IconKind::Close:
        g.DrawLine(&pen, cx - s, cy - s, cx + s, cy + s);
        g.DrawLine(&pen, cx + s, cy - s, cx - s, cy + s);
        break;
    case IconKind::Minimize:
        g.DrawLine(&pen, cx - s, cy + 3.0f, cx + s, cy + 3.0f);
        break;
    case IconKind::Fullscreen:
        g.DrawLine(&pen, cx - s, cy - s + 4.0f, cx - s, cy - s);
        g.DrawLine(&pen, cx - s, cy - s, cx - s + 4.0f, cy - s);
        g.DrawLine(&pen, cx + s - 4.0f, cy - s, cx + s, cy - s);
        g.DrawLine(&pen, cx + s, cy - s, cx + s, cy - s + 4.0f);
        g.DrawLine(&pen, cx - s, cy + s - 4.0f, cx - s, cy + s);
        g.DrawLine(&pen, cx - s, cy + s, cx - s + 4.0f, cy + s);
        g.DrawLine(&pen, cx + s - 4.0f, cy + s, cx + s, cy + s);
        g.DrawLine(&pen, cx + s, cy + s, cx + s, cy + s - 4.0f);
        break;
    case IconKind::Open:
        g.DrawRectangle(&pen, cx - s, cy - 2.0f, s * 2, s + 1.0f);
        g.DrawLine(&pen, cx - s, cy - 2.0f, cx - s + 3.0f, cy - s);
        g.DrawLine(&pen, cx - s + 3.0f, cy - s, cx + 1.0f, cy - s);
        g.DrawLine(&pen, cx + 1.0f, cy - s, cx + 3.0f, cy - 2.0f);
        break;
    case IconKind::Settings: {
        g.DrawLine(&pen, cx - s, cy - 4.0f, cx + s, cy - 4.0f);
        g.DrawLine(&pen, cx - s, cy, cx + s, cy);
        g.DrawLine(&pen, cx - s, cy + 4.0f, cx + s, cy + 4.0f);
        SolidBrush knob(hover ? g_theme.iconHover : g_theme.icon);
        g.FillEllipse(&knob, cx - 1.0f - 3.0f, cy - 4.0f - 3.0f, 6.0f, 6.0f);
        g.FillEllipse(&knob, cx + 4.0f - 3.0f, cy - 3.0f, 6.0f, 6.0f);
        g.FillEllipse(&knob, cx - 5.0f - 3.0f, cy + 4.0f - 3.0f, 6.0f, 6.0f);
        break;
    }
    }
}

void DrawSeek(Graphics& g) {
    const RECT r = g_layout.seek;
    const float y = (r.top + r.bottom) / 2.0f;
    const float x1 = static_cast<float>(r.left);
    const float x2 = static_cast<float>(r.right);

    double pos = 0, dur = 0;
    if (g_player) {
        pos = g_player->Position();
        dur = g_player->Duration();
    }
    const float frac = dur > 0 ? static_cast<float>(std::clamp(pos / dur, 0.0, 1.0)) : 0.0f;

    const RECT trackRect = { r.left, static_cast<LONG>(y) - 4, r.right, static_cast<LONG>(y) + 4 };
    DrawGlassPill(g, trackRect, 4.0f, frac);

    if (g_hover == Hit::Seek || g_dragSeek) {
        DrawGlassKnob(g, x1 + (x2 - x1) * frac, y, 12.0f);
    }
}

void DrawVolume(Graphics& g) {
    const RECT r = g_layout.volume;
    const int cy = (r.top + r.bottom) / 2;
    const float iconCx = static_cast<float>(r.left) - 18.0f;

    SolidBrush fg(g_theme.icon);
    const float cyf = static_cast<float>(cy);
    const PointF speaker[6] = {
        PointF(iconCx - 6, cyf - 3), PointF(iconCx - 2, cyf - 3),
        PointF(iconCx + 3, cyf - 7), PointF(iconCx + 3, cyf + 7),
        PointF(iconCx - 2, cyf + 3), PointF(iconCx - 6, cyf + 3),
    };
    g.FillPolygon(&fg, speaker, 6);

    const float vol = g_player ? g_player->Volume() : 1.0f;
    const bool muted = g_player && g_player->Mute();
    if (muted) {
        Pen x(g_theme.text, 1.6f);
        g.DrawLine(&x, iconCx + 6, cyf - 4, iconCx + 12, cyf + 4);
        g.DrawLine(&x, iconCx + 12, cyf - 4, iconCx + 6, cyf + 4);
    } else {
        Pen wave(g_theme.icon, 1.4f);
        if (vol > 0.02f) {
            g.DrawArc(&wave, iconCx + 1.0f, static_cast<float>(cy) - 5.0f, 10.0f, 10.0f, -50.0f, 100.0f);
        }
        if (vol > 0.5f) {
            g.DrawArc(&wave, iconCx, static_cast<float>(cy) - 8.0f, 16.0f, 16.0f, -50.0f, 100.0f);
        }
    }

    const float y = (r.top + r.bottom) / 2.0f;
    const RECT trackRect = { r.left, cy - 4, r.right, cy + 4 };
    DrawGlassPill(g, trackRect, 4.0f, vol);

    if (g_hover == Hit::Volume || g_dragVolume) {
        DrawGlassKnob(g, static_cast<float>(r.left) + RectWidth(r) * vol, y, 12.0f);
    }
}

void DrawTitleRow(Graphics& g) {
    const RECT b = g_layout.bar;
    static FontFamily family(L"Segoe UI");
    static Font titleFont(&family, 10.0f, FontStyleBold, UnitPoint);
    static Font smallFont(&family, 9.0f, FontStyleRegular, UnitPoint);
    SolidBrush text(g_theme.text);
    SolidBrush muted(g_theme.muted);

    std::wstring title = g_fileName.empty() ? L"Nenhum vídeo aberto" : g_fileName;
    if (g_loading) {
        title = L"Abrindo " + g_loadingName + L"…";
    } else if (g_player) {
        title += L"  ·  ";
        title += FromUtf8(g_player->Name());
    }
    if (g_playlist.size() > 1) {
        wchar_t pb[32];
        swprintf_s(pb, L"  (%d/%d)", g_playlistIndex + 1,
                   static_cast<int>(g_playlist.size()));
        title += pb;
    }
    if (g_player && g_player->SupportsRate() && std::abs(g_player->Rate() - 1.0f) > 0.01f) {
        wchar_t rb[32];
        swprintf_s(rb, L"  ·  %.2gx", g_player->Rate());
        title += rb;
    }

    StringFormat fmt;
    fmt.SetTrimming(StringTrimmingEllipsisCharacter);
    fmt.SetFormatFlags(StringFormatFlagsNoWrap);
    RectF tr(static_cast<float>(b.left) + 20, static_cast<float>(b.top) + 12,
             static_cast<float>(RectWidth(b)) - 140, 20.0f);
    g.DrawString(title.c_str(), -1, &titleFont, tr, &fmt, &text);

    if (g_player) {
        wchar_t time[64];
        swprintf_s(time, L"%s / %s",
                   FormatTime(g_player->Position()).c_str(),
                   FormatTime(g_player->Duration()).c_str());
        StringFormat right;
        right.SetAlignment(StringAlignmentFar);
        RectF timeRect(static_cast<float>(b.left), static_cast<float>(b.top) + 12,
                       static_cast<float>(RectWidth(b)) - 20, 20.0f);
        g.DrawString(time, -1, &smallFont, timeRect, &right, &muted);
    }
}

void DrawBar(Graphics& g) {
    const RECT b = g_layout.bar;
    GraphicsPath panel;
    RoundRectPath(panel, b, kBarRadius);

    // sombra suave
    for (int i = 5; i >= 1; --i) {
        RECT s = b;
        InflateRect(&s, i, i);
        GraphicsPath sh;
        RoundRectPath(sh, s, kBarRadius + static_cast<float>(i));
        Pen sp(Color(static_cast<BYTE>(g_theme.shadowAlpha * (6 - i)), 0, 0, 0), 2.0f);
        g.DrawPath(&sp, &sh);
    }

    // aurora desfocada + vidro por cima
    DrawAurora(g, b, false);
    LinearGradientBrush glass(Point(b.left, b.top), Point(b.left, b.bottom),
                              g_theme.panelTop, g_theme.panelBottom);
    g.FillPath(&glass, &panel);

    // borda luminosa + reflexo no topo
    Pen border(g_theme.panelBorder, 1.0f);
    g.DrawPath(&border, &panel);

    RECT sr = b;
    sr.bottom = b.top + 2;
    GraphicsPath shine;
    RoundRectPath(shine, sr, kBarRadius);
    SolidBrush shineBrush(g_theme.panelShine);
    g.FillPath(&shineBrush, &shine);

    DrawTitleRow(g);

    DrawPlayButton(g, g_layout.play, g_player && g_player->IsPlaying(),
                   g_hover == Hit::Play);
    DrawSeek(g);
    DrawVolume(g);
    DrawIconButton(g, g_layout.open, IconKind::Open, g_hover == Hit::Open);
    DrawIconButton(g, g_layout.settings, IconKind::Settings, g_hover == Hit::Settings);
    DrawIconButton(g, g_layout.fullscreen, IconKind::Fullscreen, g_hover == Hit::Fullscreen);
    DrawIconButton(g, g_layout.minimize, IconKind::Minimize, g_hover == Hit::Minimize);
    DrawIconButton(g, g_layout.close, IconKind::Close, g_hover == Hit::Close);
}

std::wstring BackendLabel(const std::wstring& b) {
    if (b == L"vlc") return L"libVLC";
    if (b == L"ffmpeg") return L"FFmpeg + SDL2";
    if (b == L"mf") return L"Media Foundation";
    return L"Automático";
}

std::wstring SettingsRowLabel(int row) {
    switch (row) {
    case 0: return L"Backend de reprodução";
    case 1: return L"Atualizações automáticas";
    case 2: return L"Avisar antes de instalar";
    case 3: return L"Associar arquivos de vídeo";
    case 4: return L"Sempre no topo";
    default: return L"Fechar";
    }
}

std::wstring SettingsRowValue(int row) {
    switch (row) {
    case 0: return BackendLabel(g_settings.backend);
    case 1: return g_settings.autoUpdate ? L"Ligadas" : L"Desligadas";
    case 2: return g_settings.updatePrompt ? L"Sim" : L"Não";
    case 3: return L"Abrir configurações do Windows  ›";
    case 4: return g_alwaysOnTop ? L"Sim" : L"Não";
    default: return L"Esc";
    }
}

void DrawSettings(Graphics& g) {
    const RECT c = g_layout.settingsCard;

    for (int i = 6; i >= 1; --i) {
        RECT s = c;
        InflateRect(&s, i, i);
        GraphicsPath sh;
        RoundRectPath(sh, s, 20.0f + static_cast<float>(i));
        Pen sp(Color(static_cast<BYTE>(g_theme.shadowAlpha * (7 - i) * 6 / 7), 0, 0, 0), 2.0f);
        g.DrawPath(&sp, &sh);
    }

    DrawAurora(g, c, true);
    GraphicsPath panel;
    RoundRectPath(panel, c, 20.0f);
    LinearGradientBrush glass(Point(c.left, c.top), Point(c.left, c.bottom),
                              g_theme.panelTop, g_theme.panelBottom);
    g.FillPath(&glass, &panel);
    Pen border(g_theme.panelBorder, 1.0f);
    g.DrawPath(&border, &panel);

    static FontFamily family(L"Segoe UI");
    static Font titleFont(&family, 13.0f, FontStyleBold, UnitPoint);
    static Font smallFont(&family, 9.0f, FontStyleRegular, UnitPoint);
    static Font rowFont(&family, 10.0f, FontStyleRegular, UnitPoint);
    SolidBrush text(g_theme.text);
    SolidBrush muted(g_theme.muted);
    StringFormat right;
    right.SetAlignment(StringAlignmentFar);
    StringFormat fmt;
    fmt.SetTrimming(StringTrimmingEllipsisCharacter);
    fmt.SetFormatFlags(StringFormatFlagsNoWrap);

    RectF titleRect(static_cast<float>(c.left) + 24, static_cast<float>(c.top) + 16,
                    static_cast<float>(RectWidth(c)) - 48, 24.0f);
    g.DrawString(L"Ajustes", -1, &titleFont, titleRect, nullptr, &text);
    RectF hintRect(static_cast<float>(c.left) + 24, static_cast<float>(c.top) + 18,
                   static_cast<float>(RectWidth(c)) - 48, 20.0f);
    g.DrawString(L"Esc para fechar", -1, &smallFont, hintRect, &right, &muted);

    for (int i = 0; i < kSettingsRowCount; ++i) {
        const RECT r = g_layout.settingsRows[i];
        if (g_settingsHover == i) {
            GraphicsPath bg;
            RoundRectPath(bg, r, 10.0f);
            SolidBrush hb(g_theme.hoverBg);
            g.FillPath(&hb, &bg);
        }
        RectF labelRect(static_cast<float>(r.left) + 12, static_cast<float>(r.top) + 9,
                        static_cast<float>(RectWidth(r)) * 0.5f, 20.0f);
        g.DrawString(SettingsRowLabel(i).c_str(), -1, &rowFont, labelRect, &fmt, &text);
        RectF valueRect(static_cast<float>(r.left), static_cast<float>(r.top) + 10,
                        static_cast<float>(RectWidth(r)) - 12, 20.0f);
        g.DrawString(SettingsRowValue(i).c_str(), -1, &smallFont, valueRect, &right, &muted);
    }
}

void DestroyBackBuffer() {
    if (g_backDC) {
        if (g_backOld) SelectObject(g_backDC, g_backOld);
        DeleteDC(g_backDC);
        g_backDC = nullptr;
        g_backOld = nullptr;
    }
    if (g_backBmp) {
        DeleteObject(g_backBmp);
        g_backBmp = nullptr;
    }
    g_backW = 0;
    g_backH = 0;
}

// ---------------------------------------------------------------------------
// Blur (aurora desfocada atrás do vidro)
// ---------------------------------------------------------------------------
void Blur1D(const uint32_t* src, uint32_t* dst, int n, int radius) {
    if (radius < 1 || n <= 0) return;
    const long d = radius * 2 + 1;
    long a = 0, rr = 0, gg = 0, bb = 0;
    for (int i = -radius; i <= radius; ++i) {
        const uint32_t c = src[std::clamp(i, 0, n - 1)];
        a += (c >> 24) & 255;
        rr += (c >> 16) & 255;
        gg += (c >> 8) & 255;
        bb += c & 255;
    }
    for (int i = 0; i < n; ++i) {
        dst[i] = (static_cast<uint32_t>(a / d) << 24) |
                 (static_cast<uint32_t>(rr / d) << 16) |
                 (static_cast<uint32_t>(gg / d) << 8) |
                 static_cast<uint32_t>(bb / d);
        const uint32_t add = src[std::min(i + radius + 1, n - 1)];
        const uint32_t sub = src[std::max(i - radius, 0)];
        a += static_cast<long>((add >> 24) & 255) - ((sub >> 24) & 255);
        rr += static_cast<long>((add >> 16) & 255) - ((sub >> 16) & 255);
        gg += static_cast<long>((add >> 8) & 255) - ((sub >> 8) & 255);
        bb += static_cast<long>(add & 255) - (sub & 255);
    }
}

void BlurARGB(std::vector<uint32_t>& px, int w, int h, int radius) {
    if (radius < 1) return;
    std::vector<uint32_t> tmp(px.size());
    std::vector<uint32_t> line(static_cast<size_t>(std::max(w, h)));
    std::vector<uint32_t> lineOut(line.size());
    for (int pass = 0; pass < 3; ++pass) {  // 3x box ≈ gaussiano
        for (int y = 0; y < h; ++y) {
            Blur1D(&px[static_cast<size_t>(y) * w], &tmp[static_cast<size_t>(y) * w], w, radius);
        }
        for (int x = 0; x < w; ++x) {
            for (int y = 0; y < h; ++y) line[y] = tmp[static_cast<size_t>(y) * w + x];
            Blur1D(line.data(), lineOut.data(), h, radius);
            for (int y = 0; y < h; ++y) tmp[static_cast<size_t>(y) * w + x] = lineOut[y];
        }
        px.swap(tmp);
    }
}

// Desenha manchas de cor desfocadas atrás do vidro (aurora).
void DrawAurora(Graphics& g, const RECT& area, bool card) {
    constexpr int scale = 4;
    const int w = std::max(2, RectWidth(area) / scale);
    const int h = std::max(2, RectHeight(area) / scale);

    // cache: a aurora só depende do tamanho e do tema
    // (o ponteiro vaza no exit de propósito: destrutor estático após GdiplusShutdown crasha)
    static Bitmap* cached = nullptr;
    static int cachedW = 0;
    static int cachedH = 0;
    static bool cachedLight = false;
    static bool cachedCard = false;

    if (!cached || cachedW != w || cachedH != h || cachedLight != g_theme.light ||
        cachedCard != card) {
        delete cached;
        cached = new Bitmap(w, h, PixelFormat32bppARGB);
        cachedW = w;
        cachedH = h;
        cachedLight = g_theme.light;
        cachedCard = card;

        {
            Graphics gb(cached);
            gb.SetSmoothingMode(SmoothingModeAntiAlias);
            gb.Clear(Color(0, 0, 0, 0));

            const BYTE glow = g_theme.light ? 90 : 130;
            auto blob = [&](float cx, float cy, float rx, float ry, Color center) {
                GraphicsPath path;
                path.AddEllipse(cx - rx, cy - ry, rx * 2, ry * 2);
                PathGradientBrush pb(&path);
                pb.SetCenterColor(center);
                const Color surround[] = { Color(0, center.GetR(), center.GetG(), center.GetB()) };
                int count = 1;
                pb.SetSurroundColors(surround, &count);
                pb.SetCenterPoint(PointF(cx, cy));
                gb.FillPath(&pb, &path);
            };

            blob(w * 0.18f, h * 0.5f, w * 0.45f, h * 1.4f, Color(glow, 139, 92, 246));
            blob(w * 0.85f, h * 0.2f, w * 0.50f, h * 1.2f,
                 Color(static_cast<BYTE>(glow * 0.8f), 34, 211, 238));
            if (!card) {
                blob(w * 0.55f, h * 1.1f, w * 0.35f, static_cast<float>(h),
                     Color(static_cast<BYTE>(glow * 0.5f), 79, 70, 229));
            }
        }

        Rect lockRect(0, 0, w, h);
        BitmapData bd{};
        if (cached->LockBits(&lockRect,
                             static_cast<ImageLockMode>(ImageLockModeRead | ImageLockModeWrite),
                             PixelFormat32bppARGB, &bd) == Ok) {
            std::vector<uint32_t> px(static_cast<size_t>(w) * h);
            for (int y = 0; y < h; ++y) {
                std::memcpy(&px[static_cast<size_t>(y) * w],
                            static_cast<uint8_t*>(bd.Scan0) + static_cast<size_t>(y) * bd.Stride,
                            static_cast<size_t>(w) * 4);
            }
            BlurARGB(px, w, h, card ? 6 : 5);
            for (int y = 0; y < h; ++y) {
                std::memcpy(static_cast<uint8_t*>(bd.Scan0) + static_cast<size_t>(y) * bd.Stride,
                            &px[static_cast<size_t>(y) * w], static_cast<size_t>(w) * 4);
            }
            cached->UnlockBits(&bd);
        }
    }

    const GraphicsState state = g.Save();
    GraphicsPath clip;
    RoundRectPath(clip, area, card ? 20.0f : kBarRadius);
    g.SetClip(&clip);
    g.SetInterpolationMode(InterpolationModeHighQualityBilinear);
    g.DrawImage(cached, Rect(area.left, area.top, RectWidth(area), RectHeight(area)));
    g.Restore(state);
}

void DrawScene(Graphics& g, const RECT& rc) {
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);

    SolidBrush bg(g_theme.windowBg);
    g.FillRectangle(&bg, 0, 0, rc.right, rc.bottom);

    // aurora desfocada cobrindo a janela toda
    DrawAurora(g, rc, false);

    if (g_layout.visible) DrawBar(g);
    if (g_settingsOpen) DrawSettings(g);
}

void Paint(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    if (!hdc) return;

    RECT rc;
    GetClientRect(hwnd, &rc);
    if (rc.right <= 0 || rc.bottom <= 0) {
        EndPaint(hwnd, &ps);
        return;
    }

    if (!g_backDC || g_backW != rc.right || g_backH != rc.bottom) {
        DestroyBackBuffer();
        g_backDC = CreateCompatibleDC(hdc);
        g_backBmp = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
        g_backOld = SelectObject(g_backDC, g_backBmp);
        g_backW = rc.right;
        g_backH = rc.bottom;
    }

    {
        Graphics g(g_backDC);
        g.SetClip(Rect(ps.rcPaint.left, ps.rcPaint.top,
                       ps.rcPaint.right - ps.rcPaint.left,
                       ps.rcPaint.bottom - ps.rcPaint.top));
        DrawScene(g, rc);
    }

    BitBlt(hdc, ps.rcPaint.left, ps.rcPaint.top,
           ps.rcPaint.right - ps.rcPaint.left, ps.rcPaint.bottom - ps.rcPaint.top,
           g_backDC, ps.rcPaint.left, ps.rcPaint.top, SRCCOPY);
    EndPaint(hwnd, &ps);
}

// ---------------------------------------------------------------------------
// Teclado
// ---------------------------------------------------------------------------
void HandleKey(UINT vk) {
    switch (vk) {
    case VK_SPACE: TogglePlay(); break;
    case VK_LEFT: if (g_player) g_player->SeekTo(g_player->Position() - 5.0); break;
    case VK_RIGHT: if (g_player) g_player->SeekTo(g_player->Position() + 5.0); break;
    case VK_HOME: if (g_player) g_player->SeekTo(0.0); break;
    case VK_UP: if (g_player) g_player->SetVolume(g_player->Volume() + 0.1f); break;
    case VK_DOWN: if (g_player) g_player->SetVolume(g_player->Volume() - 0.1f); break;
    case 'M': if (g_player) g_player->SetMute(!g_player->Mute()); break;
    case 'S': ToggleSettings(); break;
    case 'D': assoc::Register(); assoc::OpenDefaultApps(); break;
    case 'N': PlayNext(); break;
    case 'P': PlayPrev(); break;
    case '[': CycleRate(-1); break;
    case ']': CycleRate(1); break;
    case 'V': ToggleSubtitle(); break;
    case 'C': TakeSnapshot(); break;
    case 'T':
        ToggleAlwaysOnTop();
        g_settings.alwaysOnTop = g_alwaysOnTop;
        settings::Save(g_settings);
        break;
    case 'O': OpenFileDialog(); break;
    case 'F':
    case VK_F11: ToggleFullscreen(); break;
    case VK_ESCAPE:
        if (g_settingsOpen) ToggleSettings();
        else if (g_fullscreen) ToggleFullscreen();
        else DestroyWindow(g_hwnd);
        break;
    default: break;
    }
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// ---------------------------------------------------------------------------
// Janela do vídeo (recebe a renderização dos backends)
// ---------------------------------------------------------------------------
LRESULT CALLBACK VideoHostProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_LBUTTONDBLCLK:
        PostMessageW(GetParent(hwnd), kMsgToggleFullscreen, 0, 0);
        return 0;
    case WM_KEYDOWN:
    case WM_MOUSEWHEEL:
    case WM_DROPFILES:
        PostMessageW(GetParent(hwnd), msg, wp, lp);
        return 0;
    case WM_ERASEBKGND: {
        RECT rc;
        GetClientRect(hwnd, &rc);
        FillRect(reinterpret_cast<HDC>(wp), &rc,
                 static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        return 1;
    }
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------------------
// Janela principal
// ---------------------------------------------------------------------------
LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_NCCALCSIZE:
        if (wp == TRUE) {
            // remove a moldura padrão mas mantém o redimensionamento
            if (IsZoomed(hwnd)) {
                auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lp);
                const int border = GetSystemMetrics(SM_CXSIZEFRAME) +
                                   GetSystemMetrics(SM_CXPADDEDBORDER);
                params->rgrc[0].left += border;
                params->rgrc[0].right -= border;
                params->rgrc[0].top += border;
                params->rgrc[0].bottom -= border;
            }
            return 0;
        }
        break;

    case WM_NCHITTEST: {
        const int x = GET_X_LPARAM(lp);
        const int y = GET_Y_LPARAM(lp);
        RECT rc;
        GetWindowRect(hwnd, &rc);

        if (!g_fullscreen && !IsZoomed(hwnd)) {
            const int edge = 6;
            const bool left = x < rc.left + edge;
            const bool right = x >= rc.right - edge;
            const bool top = y < rc.top + edge;
            const bool bottom = y >= rc.bottom - edge;
            if (top && left) return HTTOPLEFT;
            if (top && right) return HTTOPRIGHT;
            if (bottom && left) return HTBOTTOMLEFT;
            if (bottom && right) return HTBOTTOMRIGHT;
            if (left) return HTLEFT;
            if (right) return HTRIGHT;
            if (top) return HTTOP;
            if (bottom) return HTBOTTOM;
        }

        POINT p{ x, y };
        ScreenToClient(hwnd, &p);
        if (g_layout.visible && PtIn(g_layout.bar, p.x, p.y) &&
            HitTestControls(p.x, p.y) == Hit::None) {
            return HTCAPTION;
        }
        return HTCLIENT;
    }

    case WM_NCLBUTTONDBLCLK:
        if (wp == HTCAPTION) {
            ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
            return 0;
        }
        break;

    case WM_GETMINMAXINFO: {
        auto* mm = reinterpret_cast<MINMAXINFO*>(lp);
        mm->ptMinTrackSize = { 480, 320 };
        return 0;
    }

    case WM_SIZE:
        if (wp != SIZE_MINIMIZED) {
            const int w = LOWORD(lp);
            const int h = HIWORD(lp);
            if (w > 0 && h > 0) LayoutUi(w, h);
        }
        return 0;

    case WM_DPICHANGED: {
        const RECT* r = reinterpret_cast<RECT*>(lp);
        SetWindowPos(hwnd, nullptr, r->left, r->top,
                     r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }

    case WM_SETTINGCHANGE:
        if (lp && wcscmp(reinterpret_cast<const wchar_t*>(lp), L"ImmersiveColorSet") == 0) {
            UpdateTheme();
            ApplyDwmAttributes(hwnd);
            InvalidateRect(hwnd, nullptr, TRUE);
        }
        return 0;

    case WM_PAINT:
        Paint(hwnd);
        return 0;

    case WM_PRINTCLIENT: {
        // permite PrintWindow / captura da interface
        RECT rc;
        GetClientRect(hwnd, &rc);
        Graphics g(reinterpret_cast<HDC>(wp));
        DrawScene(g, rc);
        return 0;
    }

    case WM_TIMER:
        if (wp == kTimerRender) {
            if (g_player) g_player->Render();
            ++g_timerTicks;

            // fim do vídeo: avança a playlist (uma vez só)
            if (g_player && g_player->AtEnd()) {
                if (!g_endHandled) {
                    g_endHandled = true;
                    if (!g_currentPath.empty()) settings::SaveResume(g_currentPath, 0.0);
                    if (g_playlist.size() > 1) PlayNext();
                }
            } else {
                g_endHandled = false;
                if (g_player && g_player->IsPlaying() &&
                    GetTickCount64() - g_lastResumeSave > 15000 && !g_currentPath.empty()) {
                    g_lastResumeSave = GetTickCount64();
                    settings::SaveResume(g_currentPath, g_player->Position());
                }
            }

            if (g_timerTicks % 10 == 0 && g_layout.visible && g_player &&
                g_player->IsPlaying()) {
                InvalidateRect(hwnd, &g_layout.bar, FALSE);
            }
        }
        return 0;

    case WM_MOUSEMOVE: {
        const int x = GET_X_LPARAM(lp);
        const int y = GET_Y_LPARAM(lp);
        if (g_dragSeek) {
            SeekToX(x);
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (g_dragVolume) {
            if (g_player) g_player->SetVolume(VolumeAt(x));
            InvalidateRect(hwnd, nullptr, FALSE);
        } else {
            const Hit h = HitTestControls(x, y);
            if (h != g_hover) {
                g_hover = h;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            int row = -1;
            if (g_settingsOpen) {
                for (int i = 0; i < kSettingsRowCount; ++i) {
                    if (PtIn(g_layout.settingsRows[i], x, y)) {
                        row = i;
                        break;
                    }
                }
            }
            if (row != g_settingsHover) {
                g_settingsHover = row;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            SetCursor(LoadCursorW(nullptr, (h != Hit::None || row >= 0) ? IDC_HAND : IDC_ARROW));
        }
        if (!g_trackingMouse) {
            TRACKMOUSEEVENT tme{};
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd;
            TrackMouseEvent(&tme);
            g_trackingMouse = true;
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        g_trackingMouse = false;
        if (g_hover != Hit::None) {
            g_hover = Hit::None;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_LBUTTONDOWN: {
        SetFocus(hwnd);
        const int x = GET_X_LPARAM(lp);
        const int y = GET_Y_LPARAM(lp);

        if (g_settingsOpen) {
            for (int i = 0; i < kSettingsRowCount; ++i) {
                if (PtIn(g_layout.settingsRows[i], x, y)) {
                    SettingsClick(i);
                    return 0;
                }
            }
        }

        const Hit h = HitTestControls(x, y);
        if (h == Hit::Seek) {
            g_dragSeek = true;
            SetCapture(hwnd);
            SeekToX(x);
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (h == Hit::Volume) {
            g_dragVolume = true;
            SetCapture(hwnd);
            if (g_player) g_player->SetVolume(VolumeAt(x));
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (h != Hit::None) {
            DoAction(h);
        }
        return 0;
    }

    case WM_LBUTTONUP:
        if (g_dragSeek || g_dragVolume) {
            g_dragSeek = false;
            g_dragVolume = false;
            ReleaseCapture();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_MOUSEWHEEL:
        if (g_player) {
            const int delta = GET_WHEEL_DELTA_WPARAM(wp);
            g_player->SetVolume(g_player->Volume() + (delta > 0 ? 0.05f : -0.05f));
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_DROPFILES: {
        auto drop = reinterpret_cast<HDROP>(wp);
        const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
        std::vector<std::wstring> files;
        for (UINT i = 0; i < count; ++i) {
            wchar_t path[MAX_PATH] = L"";
            DragQueryFileW(drop, i, path, MAX_PATH);
            if (path[0]) files.push_back(path);
        }
        DragFinish(drop);
        if (!files.empty()) OpenFiles(files, 0);
        return 0;
    }

    case WM_KEYDOWN:
        HandleKey(static_cast<UINT>(wp));
        return 0;

    case kMsgToggleFullscreen:
        ToggleFullscreen();
        return 0;

    case updater::kMsgUpdateSilent: {
        const std::wstring installer = updater::TakeInstallerPath();
        if (!installer.empty()) {
            ShowUpdateBalloon(VersionFromInstaller(installer));
            Sleep(2500);  // deixa o balão aparecer antes de fechar
            ShellExecuteW(nullptr, L"open", installer.c_str(),
                          L"/VERYSILENT /NORESTART /CLOSEAPPLICATIONS /SUPPRESSMSGBOXES /RELAUNCH=1",
                          nullptr, SW_SHOWNORMAL);
        }
        DestroyWindow(hwnd);
        return 0;
    }

    case updater::kMsgUpdatePrompt: {
        const std::wstring installer = updater::TakeInstallerPath();
        if (!installer.empty() &&
            MessageBoxW(hwnd, L"Uma nova versão do Video Player foi baixada.\nInstalar agora?",
                        L"Atualização", MB_YESNO | MB_ICONQUESTION) == IDYES) {
            ShellExecuteW(nullptr, L"open", installer.c_str(),
                          L"/VERYSILENT /NORESTART /CLOSEAPPLICATIONS /SUPPRESSMSGBOXES /RELAUNCH=1",
                          nullptr, SW_SHOWNORMAL);
            DestroyWindow(hwnd);
        }
        return 0;
    }

    case WM_CLOSE:
        if (g_player && !g_currentPath.empty()) {
            settings::SaveResume(g_currentPath, g_player->Position());
        }
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        DestroyBackBuffer();
        PostQuitMessage(0);
        return 0;

    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------------------
// Backend
// ---------------------------------------------------------------------------
Backend ParseBackend(const std::wstring& s) {
    if (s == L"mf") return Backend::MF;
    if (s == L"vlc") return Backend::VLC;
    if (s == L"ffmpeg") return Backend::FFmpeg;
    return Backend::Auto;
}

IVideoPlayer* TryCreate(Backend b) {
    switch (b) {
#ifdef HAVE_VLC
    case Backend::VLC:
        return CreateVLCPlayer(g_videoHwnd);
#endif
#ifdef HAVE_FFMPEG
    case Backend::FFmpeg:
        return CreateFFmpegPlayer(g_videoHwnd);
#endif
    case Backend::MF:
        return CreateMFPlayer(g_videoHwnd);
    default:
        return nullptr;
    }
}

IVideoPlayer* CreateBackend(Backend pref) {
    if (pref != Backend::Auto) {
        if (IVideoPlayer* p = TryCreate(pref)) return p;
    }
    for (Backend b : { Backend::VLC, Backend::FFmpeg, Backend::MF }) {
        if (IVideoPlayer* p = TryCreate(b)) return p;
    }
    return nullptr;
}

// Cria o backend só quando necessário (abrir vídeo): o app abre na hora.
bool EnsurePlayer() {
    if (g_player) return true;
    g_player = CreateBackend(g_backendPref);
    return g_player != nullptr;
}

// ---------------------------------------------------------------------------
// Ajustes
// ---------------------------------------------------------------------------
void SwitchBackend() {
    const std::wstring path = g_currentPath;
    double pos = 0.0;
    if (g_player) {
        pos = g_player->Position();
        delete g_player;
        g_player = nullptr;
    }
    g_backendPref = ParseBackend(g_settings.backend);
    if (!EnsurePlayer()) return;
    if (!path.empty() && g_player->Open(path) && pos > 0.5) g_player->SeekTo(pos);
}

void CycleBackend() {
    static const wchar_t* order[] = { L"auto", L"vlc", L"ffmpeg", L"mf" };
    int idx = 0;
    for (int i = 0; i < 4; ++i) {
        if (g_settings.backend == order[i]) {
            idx = i;
            break;
        }
    }
    g_settings.backend = order[(idx + 1) % 4];
    settings::Save(g_settings);
    SwitchBackend();
}

void SettingsClick(int row) {
    switch (row) {
    case 0: CycleBackend(); break;
    case 1:
        g_settings.autoUpdate = !g_settings.autoUpdate;
        settings::Save(g_settings);
        break;
    case 2:
        g_settings.updatePrompt = !g_settings.updatePrompt;
        settings::Save(g_settings);
        break;
    case 3:
        assoc::Register();
        assoc::OpenDefaultApps();
        break;
    case 4:
        ToggleAlwaysOnTop();
        g_settings.alwaysOnTop = g_alwaysOnTop;
        settings::Save(g_settings);
        break;
    default:
        ToggleSettings();
        break;
    }
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void ToggleSettings() {
    g_settingsOpen = !g_settingsOpen;
    g_settingsHover = -1;
    if (g_videoHwnd) ShowWindow(g_videoHwnd, g_settingsOpen ? SW_HIDE : SW_SHOW);
    RECT rc;
    if (g_hwnd && GetClientRect(g_hwnd, &rc)) LayoutUi(rc.right, rc.bottom);
    if (g_hwnd) InvalidateRect(g_hwnd, nullptr, TRUE);
}

}  // namespace

// ---------------------------------------------------------------------------
// Entrada
// ---------------------------------------------------------------------------
int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int nCmdShow) {
    UpdateTheme();

    // ---- modo utilidade: registrar associações e sair ----
    {
        int argc0 = 0;
        LPWSTR* argv0 = CommandLineToArgvW(GetCommandLineW(), &argc0);
        bool regAssoc = false;
        bool setDefault = false;
        if (argv0) {
            for (int i = 1; i < argc0; ++i) {
                const std::wstring a = argv0[i];
                if (a == L"--register-associations") regAssoc = true;
                else if (a == L"--set-default") setDefault = true;
            }
            LocalFree(argv0);
        }
        if (regAssoc || setDefault) {
            assoc::Register();
            if (setDefault) assoc::OpenDefaultApps();
            return 0;
        }
    }

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
        MessageBoxW(nullptr, L"Falha ao inicializar COM.", L"Video Player", MB_ICONERROR);
        return 1;
    }

    GdiplusStartupInput gdiIn;
    if (GdiplusStartup(&g_gdiToken, &gdiIn, nullptr) != Ok) {
        MessageBoxW(nullptr, L"Falha ao inicializar GDI+.", L"Video Player", MB_ICONERROR);
        CoUninitialize();
        return 1;
    }

    if (FAILED(MFStartup(MF_VERSION))) {
        MessageBoxW(nullptr, L"Falha ao inicializar Media Foundation.",
                    L"Video Player", MB_ICONERROR);
        GdiplusShutdown(g_gdiToken);
        CoUninitialize();
        return 1;
    }

    const HINSTANCE inst = hInstance;
    const HICON icon = static_cast<HICON>(
        LoadImageW(inst, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON,
                   GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0));

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DROPSHADOW | CS_DBLCLKS;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.hIcon = icon;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;  // a janela é toda pintada em Paint()
    wc.lpszClassName = L"VideoPlayerWnd";
    RegisterClassExW(&wc);

    WNDCLASSEXW vc{};
    vc.cbSize = sizeof(vc);
    vc.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
    vc.lpfnWndProc = VideoHostProc;
    vc.hInstance = inst;
    vc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    vc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    vc.lpszClassName = L"VideoHostWnd";
    RegisterClassExW(&vc);

    RECT work;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const int winW = 1100;
    const int winH = 680;
    const int winX = work.left + (RectWidth(work) - winW) / 2;
    const int winY = work.top + (RectHeight(work) - winH) / 2;

    g_hwnd = CreateWindowExW(
        0, wc.lpszClassName, L"Video Player",
        WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU |
            WS_CLIPCHILDREN,
        winX, winY, winW, winH, nullptr, nullptr, inst, nullptr);
    if (!g_hwnd) {
        MessageBoxW(nullptr, L"Falha ao criar a janela.", L"Video Player", MB_ICONERROR);
        MFShutdown();
        GdiplusShutdown(g_gdiToken);
        CoUninitialize();
        return 1;
    }

    ApplyDwmAttributes(g_hwnd);

    g_videoHwnd = CreateWindowExW(0, vc.lpszClassName, nullptr,
                                 WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN,
                                 0, 0, 100, 100, g_hwnd, nullptr, inst, nullptr);

    DragAcceptFiles(g_hwnd, TRUE);
    if (g_videoHwnd) DragAcceptFiles(g_videoHwnd, TRUE);

    ShowWindow(g_hwnd, nCmdShow);
    UpdateWindow(g_hwnd);

    // ---- argumentos ----
    g_settings = settings::Load();
    g_alwaysOnTop = g_settings.alwaysOnTop;
    if (g_alwaysOnTop) {
        SetWindowPos(g_hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }

    Backend pref = ParseBackend(g_settings.backend);
    std::vector<std::wstring> initialFiles;
    std::wstring updateUrl = updater::kManifestUrl;
    bool autoUpdate = g_settings.autoUpdate;
    bool silentUpdate = !g_settings.updatePrompt;
    bool checkUpdateOnly = false;

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        for (int i = 1; i < argc; ++i) {
            const std::wstring a = argv[i];
            if (a.rfind(L"--backend=", 0) == 0) pref = ParseBackend(a.substr(10));
            else if (a.rfind(L"--update-url=", 0) == 0) updateUrl = a.substr(13);
            else if (a == L"--no-update") autoUpdate = false;
            else if (a == L"--update-prompt") silentUpdate = false;
            else if (a == L"--check-update") checkUpdateOnly = true;
            else initialFiles.push_back(a);
        }
        LocalFree(argv);
    }

    g_backendPref = pref;

    SetTimer(g_hwnd, kTimerRender, 10, nullptr);
    if (!initialFiles.empty()) OpenFiles(initialFiles, 0);
    UpdateCaption();

    if (checkUpdateOnly) {
        const updater::CheckResult r = updater::CheckNow(updateUrl);
        wchar_t msg[768];
        if (!r.ok) {
            swprintf_s(msg, L"Não foi possível verificar atualizações em:\n%s", updateUrl.c_str());
        } else if (r.newer) {
            swprintf_s(msg, L"Nova versão disponível: %s\n(instalada: %s)\n\n%s",
                       r.latestVersion.c_str(), updater::kVersion, r.downloadUrl.c_str());
        } else {
            swprintf_s(msg, L"Você já está na versão mais recente (%s).", updater::kVersion);
        }
        MessageBoxW(g_hwnd, msg, L"Atualizações", MB_ICONINFORMATION);
    } else if (autoUpdate) {
        updater::CheckAsync(g_hwnd, updateUrl, silentUpdate);
    }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    KillTimer(g_hwnd, kTimerRender);
    delete g_player;
    g_player = nullptr;

    MFShutdown();
    GdiplusShutdown(g_gdiToken);
    CoUninitialize();
    return 0;
}
