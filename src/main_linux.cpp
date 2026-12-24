// Video Player para Linux - SDL2 (janela/UI) + libVLC/FFmpeg (vídeo).
//
// A interface "liquid glass" é desenhada num canvas de software (com blend,
// cantos arredondados com anti-alias, gradientes, blur e texto via SDL_ttf) e
// enviada para a janela SDL como textura.
//
// O vídeo é renderizado numa janela X11 filha (criada com Xlib) embutida na
// janela SDL: libVLC recebe o XID via libvlc_media_player_set_xwindow e o
// backend FFmpeg usa SDL_CreateWindowFrom no mesmo XID.
//
// Atalhos:  Espaço play/pause | ←→ ±5s | Home início | ↑↓ volume | M mudo
//           O abrir | F/F11 tela cheia | Esc sair/fechar
// Arraste um vídeo para a janela para abrir.

#include <SDL.h>
#include <SDL_syswm.h>
#include <SDL_ttf.h>
#include <X11/Xlib.h>
#ifdef HAVE_XSHAPE
#include <X11/extensions/shape.h>
#endif

#include "player.hpp"
#include "settings.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

// ---------------------------------------------------------------------------
// Constantes / estado
// ---------------------------------------------------------------------------
constexpr int kMargin = 12;
constexpr int kBarHeight = 92;
constexpr float kBarRadius = 18.0f;
// layout flutuante estilo YouTube (overlay sobre o vídeo)
constexpr int kTopScrimH = 68;
constexpr int kBottomScrimH = 104;
constexpr int kProgressH = 4;
constexpr int kProgressHoverH = 6;
constexpr Uint32 kHoverTimeoutMs = 2400;

constexpr uint32_t kWindowBg = 0xFF0C0C10;
constexpr uint32_t kPanelTop = 0xD6282A38;
constexpr uint32_t kPanelBottom = 0xC412131B;
constexpr uint32_t kBorder = 0x38FFFFFF;
constexpr uint32_t kTextColor = 0xFFECEEF5;
constexpr uint32_t kMutedColor = 0xAAAAA6B9;
constexpr uint32_t kIconColor = 0xC8DCDEE8;
constexpr uint32_t kAccentA = 0xFF8B5CF6;
constexpr uint32_t kAccentB = 0xFF22D3EE;

SDL_Window* g_window = nullptr;
SDL_Renderer* g_renderer = nullptr;
SDL_Texture* g_texture = nullptr;
int g_winW = 1100;
int g_winH = 680;

IVideoPlayer* g_player = nullptr;
std::string g_filePath;
std::string g_fileName;
std::vector<std::string> g_playlist;
int g_playlistIndex = -1;
std::string g_backendPref = "auto";  // auto | vlc | ffmpeg
bool g_subtitleLoaded = false;
bool g_alwaysOnTop = false;
bool g_endHandled = false;
bool g_loading = false;
std::string g_loadingName;
Uint32 g_lastResumeSave = 0;

bool g_settingsOpen = false;
int g_settingsHover = -1;
constexpr int kSettingsRowCount = 4;
SDL_Rect g_settingsCard{};
SDL_Rect g_settingsRows[kSettingsRowCount]{};

// definidas mais abaixo
void Redraw(bool barOnly);
void ToggleSettings();
void RenderOverlay();
void PositionOverlay();
void UpdateControlsVisibility();
void ShowControls();
IVideoPlayer* CreateBackend();

struct X11Video {
    Display* display = nullptr;
    Window parent = 0;
    Window child = 0;
    int x = 0, y = 0, w = 100, h = 100;
} g_x11;

TTF_Font* g_font = nullptr;
TTF_Font* g_fontBold = nullptr;
TTF_Font* g_fontSmall = nullptr;

bool g_fullscreen = false;

enum class Hit { Nothing, Play, Next, Open, Settings, Fullscreen, Minimize, Close, Seek, Volume, CenterPlay };
Hit g_hover = Hit::Nothing;
bool g_dragSeek = false;
bool g_dragVolume = false;
bool g_controlsShown = true;
Uint32 g_lastActivity = 0;

struct UiLayout {
    SDL_Rect bar{};
    SDL_Rect top{};
    SDL_Rect bottom{};
    SDL_Rect title{};
    SDL_Rect video{};
    SDL_Rect play{};
    SDL_Rect next{};
    SDL_Rect open{};
    SDL_Rect settings{};
    SDL_Rect fullscreen{};
    SDL_Rect minimize{};
    SDL_Rect close{};
    SDL_Rect seek{};
    SDL_Rect volume{};
    SDL_Rect centerPlay{};
    bool visible = true;
};
UiLayout g_layout;

// janela de overlay X11 (override-redirect, ARGB 32 bits) sobre o vídeo
bool g_overlayMode = false;
Display* g_ovlDisplay = nullptr;  // conexão própria (não disputa a fila do SDL)
Visual* g_ovlVisual = nullptr;
Window g_ovlWin = 0;
Colormap g_ovlColormap = 0;
GC g_ovlGc = nullptr;
XImage* g_ovlImage = nullptr;
int g_ovlW = 0;
int g_ovlH = 0;
Uint32 g_pendingClickAt = 0;  // clique simples aguardando (toggle play)
Uint32 g_lastClickAt = 0;     // último clique vazio (duplo clique = tela cheia)

// ---------------------------------------------------------------------------
// Helpers de cor / texto
// ---------------------------------------------------------------------------
uint32_t LerpColor(uint32_t a, uint32_t b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    auto ch = [&](int shift) {
        const int ca = (a >> shift) & 255;
        const int cb = (b >> shift) & 255;
        return static_cast<uint32_t>(ca + (cb - ca) * t);
    };
    return (ch(24) << 24) | (ch(16) << 16) | (ch(8) << 8) | ch(0);
}

std::wstring Utf8ToWide(const std::string& s) {
    std::wstring out;
    size_t i = 0;
    while (i < s.size()) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        uint32_t cp = c;
        int extra = 0;
        if (c >= 0xF0) { cp = c & 0x07; extra = 3; }
        else if (c >= 0xE0) { cp = c & 0x0F; extra = 2; }
        else if (c >= 0xC0) { cp = c & 0x1F; extra = 1; }
        for (int k = 0; k < extra && i + 1 + k < s.size(); ++k)
            cp = (cp << 6) | (static_cast<unsigned char>(s[i + 1 + k]) & 0x3F);
        out += static_cast<wchar_t>(cp);
        i += 1 + extra;
    }
    return out;
}

std::string FormatTime(double seconds) {
    if (!std::isfinite(seconds) || seconds < 0) seconds = 0;
    const int total = static_cast<int>(seconds + 0.5);
    char buf[32];
    if (total >= 3600) std::snprintf(buf, sizeof(buf), "%d:%02d:%02d", total / 3600, (total % 3600) / 60, total % 60);
    else std::snprintf(buf, sizeof(buf), "%d:%02d", total / 60, total % 60);
    return buf;
}

std::string ExeDir() {
    char buf[4096] = {};
    const ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return ".";
    std::string path(buf, static_cast<size_t>(n));
    const size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? "." : path.substr(0, slash);
}

TTF_Font* LoadFont(const std::vector<std::string>& candidates, int size) {
    for (const auto& path : candidates) {
        if (TTF_Font* f = TTF_OpenFont(path.c_str(), size)) return f;
    }
    return nullptr;
}

void InitFonts() {
    const std::string exe = ExeDir();
    std::vector<std::string> regular = {
        exe + "/fonts/DejaVuSans.ttf",
        exe + "/../share/video-player/fonts/DejaVuSans.ttf",
        "/usr/share/video-player/fonts/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
    };
    std::vector<std::string> bold;
    for (const auto& p : regular) {
        std::string b = p;
        const size_t pos = b.find("DejaVuSans.ttf");
        if (pos != std::string::npos) b.replace(pos, 14, "DejaVuSans-Bold.ttf");
        bold.push_back(b);
    }

    g_font = LoadFont(regular, 14);
    g_fontBold = LoadFont(bold, 15);
    g_fontSmall = LoadFont(regular, 12);
    if (!g_fontBold) g_fontBold = g_font;
    if (!g_fontSmall) g_fontSmall = g_font;
}

// ---------------------------------------------------------------------------
// Canvas de software
// ---------------------------------------------------------------------------
struct Canvas {
    int w = 0;
    int h = 0;
    std::vector<uint32_t> px;

    void Resize(int nw, int nh) {
        if (nw == w && nh == h) return;
        w = nw;
        h = nh;
        px.assign(static_cast<size_t>(w) * h, kWindowBg);
    }

    void Clear(uint32_t c) { std::fill(px.begin(), px.end(), c); }

    void Blend(int x, int y, uint32_t c, uint8_t cov = 255) {
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        const uint32_t a = (((c >> 24) & 255) * cov) / 255;
        if (!a) return;
        uint32_t& dst = px[static_cast<size_t>(y) * w + x];
        const uint32_t da = (dst >> 24) & 255;
        const uint32_t ia = 255 - a;
        if (da == 255) {
            const uint32_t r = (((c >> 16) & 255) * a + ((dst >> 16) & 255) * ia) / 255;
            const uint32_t g = (((c >> 8) & 255) * a + ((dst >> 8) & 255) * ia) / 255;
            const uint32_t b = ((c & 255) * a + (dst & 255) * ia) / 255;
            dst = 0xFF000000 | (r << 16) | (g << 8) | b;
            return;
        }
        // destino translúcido (canvas do overlay ARGB): composição src-over real
        const uint32_t outA = a + da * ia / 255;
        if (!outA) { dst = 0; return; }
        const uint32_t kx = da * ia / 255;
        const uint32_t r = (((c >> 16) & 255) * a + ((dst >> 16) & 255) * kx) / outA;
        const uint32_t g = (((c >> 8) & 255) * a + ((dst >> 8) & 255) * kx) / outA;
        const uint32_t b = ((c & 255) * a + (dst & 255) * kx) / outA;
        dst = (outA << 24) | (r << 16) | (g << 8) | b;
    }

    static float RoundCov(float x, float y, float l, float t, float r, float b, float radius) {
        const float cx = (l + r) / 2;
        const float cy = (t + b) / 2;
        const float hx = (r - l) / 2 - radius;
        const float hy = (b - t) / 2 - radius;
        const float dx = std::max(std::abs(x - cx) - hx, 0.0f);
        const float dy = std::max(std::abs(y - cy) - hy, 0.0f);
        const float dist = std::sqrt(dx * dx + dy * dy) - radius;
        return std::clamp(0.5f - dist, 0.0f, 1.0f);
    }

    void FillRound(int x0, int y0, int x1, int y1, float radius, uint32_t color) {
        for (int y = y0; y < y1; ++y) {
            for (int x = x0; x < x1; ++x) {
                const float cov = RoundCov(x + 0.5f, y + 0.5f,
                                           (float)x0, (float)y0, (float)x1, (float)y1, radius);
                if (cov > 0) Blend(x, y, color, static_cast<uint8_t>(cov * 255 + 0.5f));
            }
        }
    }

    void VGradRound(int x0, int y0, int x1, int y1, float radius,
                    uint32_t top, uint32_t bottom) {
        for (int y = y0; y < y1; ++y) {
            const float t = static_cast<float>(y - y0) / std::max(1, y1 - y0);
            const uint32_t c = LerpColor(top, bottom, t);
            for (int x = x0; x < x1; ++x) {
                const float cov = RoundCov(x + 0.5f, y + 0.5f,
                                           (float)x0, (float)y0, (float)x1, (float)y1, radius);
                if (cov > 0) Blend(x, y, c, static_cast<uint8_t>(cov * 255 + 0.5f));
            }
        }
    }
};

Canvas g_canvas;
Canvas g_ovlCanvas;  // ARGB transparente do overlay

// ---------------------------------------------------------------------------
// Blur (aurora atrás do vidro)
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
    for (int pass = 0; pass < 3; ++pass) {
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

void DrawAurora(Canvas& c, const SDL_Rect& area) {
    const int aw = std::max(2, area.w / 4);
    const int ah = std::max(2, area.h / 4);

    // cache: a aurora só depende do tamanho da área
    static std::vector<uint32_t> aur;
    static int cachedW = 0;
    static int cachedH = 0;
    if (cachedW != aw || cachedH != ah || aur.empty()) {
        aur.assign(static_cast<size_t>(aw) * ah, 0xFF000000);

        auto add = [](uint32_t& p, int shift, uint32_t v, float k) {
            const int cur = (p >> shift) & 255;
            const int nv = std::min(255, cur + static_cast<int>(v * k));
            p = (p & ~(255u << shift)) | (static_cast<uint32_t>(nv) << shift);
        };
        auto blob = [&](float bx, float by, float brx, float bry, uint32_t color) {
            for (int y = 0; y < ah; ++y) {
                for (int x = 0; x < aw; ++x) {
                    const float dx = (x - bx) / brx;
                    const float dy = (y - by) / bry;
                    const float d2 = dx * dx + dy * dy;
                    if (d2 >= 1.0f) continue;
                    const float fall = (1.0f - d2) * (1.0f - d2) * 0.65f;
                    uint32_t& p = aur[static_cast<size_t>(y) * aw + x];
                    add(p, 16, (color >> 16) & 255, fall);
                    add(p, 8, (color >> 8) & 255, fall);
                    add(p, 0, color & 255, fall);
                }
            }
        };
        blob(aw * 0.18f, ah * 0.5f, aw * 0.55f, ah * 1.5f, kAccentA);
        blob(aw * 0.85f, ah * 0.2f, aw * 0.60f, ah * 1.3f, kAccentB);

        BlurARGB(aur, aw, ah, 5);
        cachedW = aw;
        cachedH = ah;
    }

    for (int y = area.y; y < area.y + area.h; ++y) {
        for (int x = area.x; x < area.x + area.w; ++x) {
            const float fx = (x - area.x) * (aw - 1) / static_cast<float>(std::max(1, area.w - 1));
            const float fy = (y - area.y) * (ah - 1) / static_cast<float>(std::max(1, area.h - 1));
            const int ix = static_cast<int>(fx), iy = static_cast<int>(fy);
            const int ix1 = std::min(ix + 1, aw - 1), iy1 = std::min(iy + 1, ah - 1);
            const float tx = fx - ix, ty = fy - iy;
            const uint32_t p00 = aur[static_cast<size_t>(iy) * aw + ix];
            const uint32_t p10 = aur[static_cast<size_t>(iy) * aw + ix1];
            const uint32_t p01 = aur[static_cast<size_t>(iy1) * aw + ix];
            const uint32_t p11 = aur[static_cast<size_t>(iy1) * aw + ix1];
            const uint32_t top = LerpColor(p00, p10, tx);
            const uint32_t bot = LerpColor(p01, p11, tx);
            c.Blend(x, y, 0x66000000 | (LerpColor(top, bot, ty) & 0xFFFFFF));
        }
    }
}

// ---------------------------------------------------------------------------
// Texto
// ---------------------------------------------------------------------------
void DrawText(Canvas& c, TTF_Font* font, const std::string& text, int x, int y,
              uint32_t color, bool rightAlign = false) {
    if (!font || text.empty()) return;
    const SDL_Color col = { static_cast<Uint8>(color >> 16), static_cast<Uint8>(color >> 8),
                            static_cast<Uint8>(color), 255 };
    SDL_Surface* surf = TTF_RenderUTF8_Blended(font, text.c_str(), col);
    if (!surf) return;
    SDL_Surface* conv = SDL_ConvertSurfaceFormat(surf, SDL_PIXELFORMAT_ARGB8888, 0);
    SDL_FreeSurface(surf);
    if (!conv) return;

    const int ox = rightAlign ? x - conv->w : x;
    SDL_LockSurface(conv);
    const auto* pixels = static_cast<const uint32_t*>(conv->pixels);
    const int pitch = conv->pitch / 4;
    for (int yy = 0; yy < conv->h; ++yy) {
        for (int xx = 0; xx < conv->w; ++xx) {
            const uint32_t src = pixels[yy * pitch + xx];
            const uint32_t a = src >> 24;
            if (a) c.Blend(ox + xx, y + yy, (a << 24) | (src & 0xFFFFFF));
        }
    }
    SDL_UnlockSurface(conv);
    SDL_FreeSurface(conv);
}

// ---------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------
bool PtIn(const SDL_Rect& r, int x, int y) {
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

void LayoutUi(int w, int h) {
    UiLayout L;

    SDL_Rect video{ 0, 0, w, h };
    if (g_overlayMode) {
        // vídeo ocupa a janela inteira; controles flutuam sobre ele
        L.visible = !g_settingsOpen;
        L.video = video;
        L.top = { 0, 0, w, kTopScrimH };
        L.bottom = { 0, h - kBottomScrimH, w, h };
        L.title = { 18, 14, std::max(0, w - 110), 20 };
        L.close = { w - 48, 10, 36, 36 };
        L.minimize = { w - 90, 10, 36, 36 };

        const int cy = h - 36;
        L.play = { 16, cy - 20, 40, 40 };
        L.next = { 68, cy - 14, 28, 28 };
        L.volume = { 130, cy - 3, 72, 6 };

        int x = w - 16;
        auto rightBtn = [&](SDL_Rect& r) {
            r = { x - 32, cy - 16, 32, 32 };
            x -= 40;
        };
        rightBtn(L.fullscreen);
        rightBtn(L.settings);
        rightBtn(L.open);

        const int ph = (g_hover == Hit::Seek || g_dragSeek) ? kProgressHoverH : kProgressH;
        L.seek = { 0, h - ph, w, ph };
        L.centerPlay = { w / 2 - 38, h / 2 - 38, 76, 76 };
    } else if (!g_fullscreen) {
        L.visible = true;
        L.bar = { kMargin, h - kMargin - kBarHeight, w - kMargin * 2, kBarHeight };
        video = { kMargin, kMargin, w - kMargin * 2, L.bar.y - 8 - kMargin };

        const int pad = 18;
        const int cy = L.bar.y + L.bar.h - 34;

        L.play = { L.bar.x + pad, cy - 22, 44, 44 };

        int x = L.bar.x + L.bar.w - pad;
        auto nextBtn = [&](SDL_Rect& r) {
            r = { x - 26, cy - 13, 26, 26 };
            x -= 26 + 14;
        };
        nextBtn(L.close);
        nextBtn(L.fullscreen);
        nextBtn(L.open);

        L.volume = { x - 84, cy - 3, 84, 6 };
        x -= 84 + 12;

        L.seek = { L.play.x + L.play.w + 18, cy - 3, x - 14, 6 };
    } else {
        L.visible = false;  // tela cheia sem overlay (fallback)
    }

    g_layout = L;

    // cartão de ajustes (centralizado na área de vídeo)
    constexpr int kCardW = 480;
    constexpr int kRowH = 46;
    constexpr int kHeaderH = 56;
    const int cardH = kHeaderH + kSettingsRowCount * kRowH + 14;
    const int cardX = video.x + video.w / 2 - kCardW / 2;
    const int cardY = video.y + video.h / 2 - cardH / 2;
    g_settingsCard = { cardX, cardY, kCardW, cardH };
    int rowY = g_settingsCard.y + kHeaderH;
    for (int i = 0; i < kSettingsRowCount; ++i) {
        g_settingsRows[i] = { g_settingsCard.x + 14, rowY, g_settingsCard.w - 28, kRowH - 6 };
        rowY += kRowH;
    }

    g_x11.x = video.x;
    g_x11.y = video.y;
    g_x11.w = std::max(1, video.w);
    g_x11.h = std::max(1, video.h);
    if (g_x11.child) {
        XMoveResizeWindow(g_x11.display, g_x11.child, g_x11.x, g_x11.y,
                          static_cast<unsigned>(g_x11.w), static_cast<unsigned>(g_x11.h));
        XFlush(g_x11.display);
    }
    if (g_overlayMode) PositionOverlay();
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

    if (g_player && !g_filePath.empty()) {
        settings::SaveResume(Utf8ToWide(g_filePath), g_player->Position());
    }

    const int size = static_cast<int>(g_playlist.size());
    g_playlistIndex = ((index % size) + size) % size;
    const std::string& path = g_playlist[static_cast<size_t>(g_playlistIndex)];

    if (!g_player) g_player = CreateBackend();
    if (!g_player) {
        std::fprintf(stderr, "Nenhum backend disponível\n");
        return;
    }

    // mostra "Abrindo..." enquanto o backend inicializa (pode demorar)
    g_loadingName = path;
    g_loading = true;
    Redraw(false);
    const bool opened = g_player->Open(Utf8ToWide(path));
    g_loading = false;

    if (!opened) {
        std::fprintf(stderr, "não consegui abrir: %s\n", path.c_str());
        return;
    }

    g_filePath = path;
    const size_t slash = path.find_last_of('/');
    g_fileName = slash == std::string::npos ? path : path.substr(slash + 1);
    g_subtitleLoaded = false;
    g_endHandled = false;

    if (resume) {
        const double pos = settings::LoadResume(Utf8ToWide(path));
        const double dur = g_player->Duration();
        if (pos > 3.0 && (dur <= 0.0 || pos < dur - 3.0)) g_player->SeekTo(pos);
    }
}

void OpenFiles(const std::vector<std::string>& files, size_t startIndex) {
    if (files.empty()) return;
    g_playlist = files;
    PlayIndex(static_cast<int>(startIndex));
}

void OpenFile(const std::string& path) {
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
    SDL_SetWindowAlwaysOnTop(g_window, g_alwaysOnTop ? SDL_TRUE : SDL_FALSE);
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
    FILE* f = popen("zenity --file-selection --title='Abrir legenda' --file-filter='Legendas | *.srt *.vtt *.ass *.ssa *.sub' 2>/dev/null", "r");
    std::string path;
    if (f) {
        char buf[4096] = {};
        while (fgets(buf, sizeof(buf), f)) path += buf;
        pclose(f);
    }
    while (!path.empty() && (path.back() == '\n' || path.back() == '\r')) path.pop_back();
    if (!path.empty()) g_subtitleLoaded = g_player->AddSubtitle(Utf8ToWide(path));
}

void TakeSnapshot() {
    if (!g_player || !g_player->SupportsSnapshot() || g_filePath.empty()) return;

    std::string dir = g_filePath;
    std::string base = dir;
    const size_t slash = dir.find_last_of('/');
    if (slash != std::string::npos) {
        base = dir.substr(slash + 1);
        dir = dir.substr(0, slash);
    } else {
        dir = ".";
    }
    const size_t dot = base.find_last_of('.');
    if (dot != std::string::npos) base = base.substr(0, dot);

    const time_t now = time(nullptr);
    struct tm tmv;
    localtime_r(&now, &tmv);
    char file[2048];
    std::snprintf(file, sizeof(file), "%s/%s_%04d%02d%02d_%02d%02d%02d.%s",
                  dir.c_str(), base.c_str(), tmv.tm_year + 1900, tmv.tm_mon + 1,
                  tmv.tm_mday, tmv.tm_hour, tmv.tm_min, tmv.tm_sec,
                  g_player->SnapshotExtension() == std::wstring(L"bmp") ? "bmp" : "png");
    g_player->TakeSnapshot(Utf8ToWide(file));
}

void OpenFileDialog() {
    // tenta zenity (GNOME) e kdialog (KDE)
    FILE* f = popen("zenity --file-selection --title='Abrir video' 2>/dev/null", "r");
    std::string path;
    if (f) {
        char buf[4096] = {};
        while (fgets(buf, sizeof(buf), f)) path += buf;
        pclose(f);
    }
    if (path.empty()) {
        f = popen("kdialog --getopenfilename . 2>/dev/null", "r");
        if (f) {
            char buf[4096] = {};
            while (fgets(buf, sizeof(buf), f)) path += buf;
            pclose(f);
        }
    }
    while (!path.empty() && (path.back() == '\n' || path.back() == '\r')) path.pop_back();
    if (!path.empty()) OpenFile(path);
}

void ToggleFullscreen() {
    g_fullscreen = !g_fullscreen;
    SDL_SetWindowFullscreen(g_window, g_fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
    int w = 0, h = 0;
    SDL_GetWindowSize(g_window, &w, &h);
    LayoutUi(w, h);
}

void SeekToX(int x) {
    if (!g_player || g_layout.seek.w <= 0) return;
    const double dur = g_player->Duration();
    if (dur <= 0) return;
    const double frac = std::clamp(static_cast<double>(x - g_layout.seek.x) / g_layout.seek.w, 0.0, 1.0);
    g_player->SeekTo(frac * dur);
}

float VolumeAt(int x) {
    if (g_layout.volume.w <= 0) return 1.0f;
    return static_cast<float>(
        std::clamp(static_cast<double>(x - g_layout.volume.x) / g_layout.volume.w, 0.0, 1.0));
}

bool ShouldShowControls() {
    if (g_settingsOpen) return false;
    if (!g_player || !g_player->IsPlaying()) return true;
    if (g_dragSeek || g_dragVolume || g_hover != Hit::Nothing) return true;
    return SDL_GetTicks() - g_lastActivity < kHoverTimeoutMs;
}

void UpdateControlsVisibility() {
    const bool shown = ShouldShowControls();
    if (shown != g_controlsShown) {
        g_controlsShown = shown;
        if (!shown) g_hover = Hit::Nothing;
        RenderOverlay();
    }
}

// marca atividade do mouse e mostra os controles (não usar no timer:
// lá só UpdateControlsVisibility, senão o timeout nunca vence)
void ShowControls() {
    g_lastActivity = SDL_GetTicks();
    UpdateControlsVisibility();
}

Hit HitTestControls(int x, int y) {
    if (!g_layout.visible) return Hit::Nothing;
    if (g_overlayMode) {
        if (PtIn(g_layout.close, x, y)) return Hit::Close;
        if (PtIn(g_layout.minimize, x, y)) return Hit::Minimize;
    } else {
        if (PtIn(g_layout.close, x, y)) return Hit::Close;
    }

    // a linha de progresso é sempre clicável (mesmo com os controles ocultos)
    SDL_Rect s;
    if (g_overlayMode) {
        s = { 0, g_layout.video.h - 12, g_layout.video.w, 12 };
    } else {
        s = g_layout.seek;
        s.y -= 8;
        s.h += 16;
    }
    if (PtIn(s, x, y)) return Hit::Seek;

    if (g_overlayMode && !g_controlsShown) return Hit::Nothing;

    if (PtIn(g_layout.play, x, y)) return Hit::Play;
    if (g_overlayMode && PtIn(g_layout.next, x, y)) return Hit::Next;
    if (PtIn(g_layout.open, x, y)) return Hit::Open;
    if (g_overlayMode && PtIn(g_layout.settings, x, y)) return Hit::Settings;
    if (PtIn(g_layout.fullscreen, x, y)) return Hit::Fullscreen;
    SDL_Rect v = g_layout.volume;
    v.y -= 10;
    v.h += 20;
    if (PtIn(v, x, y)) return Hit::Volume;
    if (g_overlayMode && (!g_player || !g_player->IsPlaying()) &&
        PtIn(g_layout.centerPlay, x, y)) {
        return Hit::CenterPlay;
    }
    return Hit::Nothing;
}

void DoAction(Hit h) {
    switch (h) {
    case Hit::Play:
    case Hit::CenterPlay: TogglePlay(); break;
    case Hit::Next: PlayNext(); break;
    case Hit::Open: OpenFileDialog(); break;
    case Hit::Settings: ToggleSettings(); break;
    case Hit::Fullscreen: ToggleFullscreen(); break;
    case Hit::Minimize: SDL_MinimizeWindow(g_window); break;
    case Hit::Close: SDL_Event q; q.type = SDL_QUIT; SDL_PushEvent(&q); break;
    default: break;
    }
}

// ---------------------------------------------------------------------------
// Ajustes
// ---------------------------------------------------------------------------
void SwitchBackend() {
    const std::string path = g_filePath;
    double pos = 0.0;
    if (g_player) {
        pos = g_player->Position();
        delete g_player;
        g_player = nullptr;
    }
    g_player = CreateBackend();
    if (!g_player) return;
    if (!path.empty() && g_player->Open(Utf8ToWide(path)) && pos > 0.5) g_player->SeekTo(pos);
}

void RegisterAssociations() {
    // depende do video-player.desktop instalado (vem nos pacotes)
    const char* mimes[] = {
        "video/mp4", "video/x-matroska", "video/x-msvideo", "video/quicktime",
        "video/webm", "video/mpeg", "video/x-ms-wmv", "video/x-flv", "video/mp2t",
        "video/3gpp", "video/ogg", "video/x-ms-asf", "video/mp4v-es",
    };
    for (const char* m : mimes) {
        const std::string cmd =
            std::string("xdg-mime default video-player.desktop ") + m + " >/dev/null 2>&1";
        const int rc = std::system(cmd.c_str());
        (void)rc;
    }
}

void SettingsClick(int row) {
    switch (row) {
    case 0: {
        static const char* order[] = { "auto", "vlc", "ffmpeg" };
        int idx = 0;
        for (int i = 0; i < 3; ++i) {
            if (g_backendPref == order[i]) {
                idx = i;
                break;
            }
        }
        g_backendPref = order[(idx + 1) % 3];
        SwitchBackend();
        break;
    }
    case 1: ToggleAlwaysOnTop(); break;
    case 2: RegisterAssociations(); break;
    default:
        ToggleSettings();
        return;
    }
    Redraw(false);
}

void ToggleSettings() {
    g_settingsOpen = !g_settingsOpen;
    g_settingsHover = -1;
    if (g_x11.child) {
        if (g_settingsOpen) XUnmapWindow(g_x11.display, g_x11.child);
        else XMapWindow(g_x11.display, g_x11.child);
        XFlush(g_x11.display);
    }
    if (g_overlayMode) {
        if (g_settingsOpen) {
            XUnmapWindow(g_x11.display, g_ovlWin);
            XFlush(g_x11.display);
        } else {
            ShowControls();
            PositionOverlay();
        }
    }
    Redraw(false);
}

// ---------------------------------------------------------------------------
// Desenho da barra
// ---------------------------------------------------------------------------
void DrawGlassPill(Canvas& c, const SDL_Rect& r, float radius, float frac) {
    if (frac > 0.001f) {
        const int filled = static_cast<int>(r.w * frac + 0.5f);
        for (int y = r.y; y < r.y + r.h; ++y) {
            const float t = static_cast<float>(y - r.y) / std::max(1, r.h);
            const uint32_t col = LerpColor(kAccentA, kAccentB, t);
            for (int x = r.x; x < r.x + filled; ++x) {
                const float cov = Canvas::RoundCov(x + 0.5f, y + 0.5f, (float)r.x, (float)r.y,
                                                   (float)(r.x + r.w), (float)(r.y + r.h), radius);
                if (cov > 0) c.Blend(x, y, col, static_cast<uint8_t>(cov * 200.0f));
            }
        }
    }
    c.VGradRound(r.x, r.y, r.x + r.w, r.y + r.h, radius, 0x3CFFFFFF, 0x16FFFFFF);
    // aro
    for (int y = r.y; y < r.y + r.h; ++y) {
        for (int x = r.x; x < r.x + r.w; ++x) {
            const float cov = Canvas::RoundCov(x + 0.5f, y + 0.5f, (float)r.x, (float)r.y,
                                               (float)(r.x + r.w), (float)(r.y + r.h), radius);
            const float inner = Canvas::RoundCov(x + 0.5f, y + 0.5f, r.x + 1.0f, r.y + 1.0f,
                                                 r.x + r.w - 1.0f, r.y + r.h - 1.0f,
                                                 std::max(0.0f, radius - 1.0f));
            const float ring = std::max(0.0f, cov - inner);
            if (ring > 0) c.Blend(x, y, kBorder, static_cast<uint8_t>(std::clamp(ring, 0.0f, 1.0f) * 255));
        }
    }
}

void DrawGlassKnob(Canvas& c, float cx, float cy, float d) {
    const SDL_Rect r{ static_cast<int>(cx - d / 2), static_cast<int>(cy - d / 2),
                      static_cast<int>(d), static_cast<int>(d) };
    c.VGradRound(r.x, r.y, r.x + r.w, r.y + r.h, d / 2, 0xFFFFFFFF, 0xE0D2D8ED);
}

void DrawPlayButton(Canvas& c, const SDL_Rect& r, bool playing, bool hover) {
    const float d = static_cast<float>(r.h);
    const float cx = r.x + d / 2;
    const float cy = r.y + d / 2;

    // halo
    for (int i = 8; i >= 1; --i) {
        const float rad = d / 2 + static_cast<float>(i) * 1.6f;
        const uint8_t a = static_cast<uint8_t>((hover ? 16 : 8) * (9 - i) / 8.0f);
        for (int y = static_cast<int>(cy - rad); y <= static_cast<int>(cy + rad); ++y) {
            for (int x = static_cast<int>(cx - rad); x <= static_cast<int>(cx + rad); ++x) {
                const float dx = x - cx, dy = y - cy;
                const float dist = std::sqrt(dx * dx + dy * dy);
                if (dist <= rad) c.Blend(x, y, (static_cast<uint32_t>(a) << 24) | 0x8B5CF6);
            }
        }
    }

    // corpo de vidro
    const int x0 = r.x, y0 = r.y, x1 = r.x + r.h, y1 = r.y + r.h;
    c.VGradRound(x0, y0, x1, y1, d / 2,
                 hover ? 0x64FFFFFF : 0x4AFFFFFF,
                 hover ? 0x24FFFFFF : 0x18FFFFFF);
    // tinta de acento
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            const float dx = (x - cx) / (d / 2), dy = (y - cy) / (d / 2);
            const float dist = std::sqrt(dx * dx + dy * dy);
            if (dist > 1.0f) continue;
            const float k = (1.0f - dist) * 0.35f;
            c.Blend(x, y, (static_cast<uint32_t>(80 * k) << 24) | 0x8B5CF6);
        }
    }
    // aro superior
    for (int x = x0; x < x1; ++x) {
        for (int y = y0; y < y0 + 2; ++y) {
            const float cov = Canvas::RoundCov(x + 0.5f, y + 0.5f, (float)x0, (float)y0, (float)x1, (float)y1, d / 2);
            if (cov > 0) c.Blend(x, y, 0x8CFFFFFF, static_cast<uint8_t>(cov * 120));
        }
    }

    // ícone
    if (playing) {
        const int bw = std::max(3, static_cast<int>(d * 0.12f));
        const int bh = static_cast<int>(d * 0.42f);
        c.FillRound(static_cast<int>(cx - bw * 2), static_cast<int>(cy - bh / 2),
                    static_cast<int>(cx - bw), static_cast<int>(cy + bh / 2), 2.0f, 0xFFFFFFFF);
        c.FillRound(static_cast<int>(cx + bw), static_cast<int>(cy - bh / 2),
                    static_cast<int>(cx + bw * 2), static_cast<int>(cy + bh / 2), 2.0f, 0xFFFFFFFF);
    } else {
        const float t = d * 0.21f;
        const int px0 = static_cast<int>(cx - t * 0.45f);
        const int px1 = static_cast<int>(cx + t * 0.9f);
        const int pyTop = static_cast<int>(cy - t);
        const int pyBot = static_cast<int>(cy + t);
        for (int y = pyTop; y < pyBot; ++y) {
            const float tt = (y - pyTop) / static_cast<float>(std::max(1, pyBot - 1 - pyTop));
            const float right = px0 + (1.0f - std::abs(tt * 2.0f - 1.0f)) * (px1 - px0);
            for (int x = px0; x <= static_cast<int>(right); ++x) c.Blend(x, y, 0xFFFFFFFF);
        }
    }
}

enum class IconKind { Open, Fullscreen, Close, Settings, Minimize };

void DrawIconButton(Canvas& c, const SDL_Rect& r, IconKind kind, bool hover) {    if (hover) c.FillRound(r.x, r.y, r.x + r.w, r.y + r.h, 8.0f, 0x24FFFFFF);

    const uint32_t col = hover ? 0xFFFFFFFF : kIconColor;
    const int cx = r.x + r.w / 2;
    const int cy = r.y + r.h / 2;
    const int s = 5;

    auto line = [&](int x0, int y0, int x1, int y1) {
        const int steps = std::max(std::abs(x1 - x0), std::abs(y1 - y0));
        for (int i = 0; i <= steps; ++i) {
            const float t = steps ? static_cast<float>(i) / steps : 0.0f;
            const int x = static_cast<int>(x0 + (x1 - x0) * t + 0.5f);
            const int y = static_cast<int>(y0 + (y1 - y0) * t + 0.5f);
            c.Blend(x, y, col);
            c.Blend(x + 1, y, col, 90);
            c.Blend(x, y + 1, col, 90);
        }
    };

    switch (kind) {
    case IconKind::Close:
        line(cx - s, cy - s, cx + s, cy + s);
        line(cx + s, cy - s, cx - s, cy + s);
        break;
    case IconKind::Fullscreen:
        line(cx - s, cy - s + 3, cx - s, cy - s);
        line(cx - s, cy - s, cx - s + 3, cy - s);
        line(cx + s - 3, cy - s, cx + s, cy - s);
        line(cx + s, cy - s, cx + s, cy - s + 3);
        line(cx - s, cy + s - 3, cx - s, cy + s);
        line(cx - s, cy + s, cx - s + 3, cy + s);
        line(cx + s - 3, cy + s, cx + s, cy + s);
        line(cx + s, cy + s, cx + s, cy + s - 3);
        break;
    case IconKind::Open:
        line(cx - s, cy - 2, cx + s, cy - 2);
        line(cx - s, cy - 2, cx - s, cy + s);
        line(cx - s, cy + s, cx + s, cy + s);
        line(cx + s, cy + s, cx + s, cy - 2);
        line(cx - s, cy - 2, cx - s + 3, cy - s);
        line(cx - s + 3, cy - s, cx + 1, cy - s);
        line(cx + 1, cy - s, cx + 3, cy - 2);
        break;
    case IconKind::Minimize:
        line(cx - s, cy, cx + s, cy);
        break;
    case IconKind::Settings: {
        // engrenagem: aro circular + 6 raios + miolo
        const float rad = static_cast<float>(s) * 0.72f;
        for (int i = 0; i < 40; ++i) {
            const float a0 = static_cast<float>(i) / 40.0f * 6.2831853f;
            const int px = static_cast<int>(cx + std::cos(a0) * rad + 0.5f);
            const int py = static_cast<int>(cy + std::sin(a0) * rad + 0.5f);
            c.Blend(px, py, col);
            c.Blend(px + 1, py, col, 90);
        }
        for (int k = 0; k < 6; ++k) {
            const float a = static_cast<float>(k) / 6.0f * 6.2831853f + 0.26f;
            line(static_cast<int>(cx + std::cos(a) * rad + 0.5f),
                 static_cast<int>(cy + std::sin(a) * rad + 0.5f),
                 static_cast<int>(cx + std::cos(a) * (rad + 2.5f) + 0.5f),
                 static_cast<int>(cy + std::sin(a) * (rad + 2.5f) + 0.5f));
        }
        c.FillRound(cx - 1, cy - 1, cx + 2, cy + 2, 1.5f, col);
        break;
    }
    }
}

void DrawNextIcon(Canvas& c, const SDL_Rect& r, bool hover) {
    const uint32_t col = hover ? 0xFFFFFFFF : kIconColor;
    const int cx = r.x + r.w / 2;
    const int cy = r.y + r.h / 2;
    const int hw = 4;   // meia-largura do triângulo
    const int hh = 6;   // meia-altura
    // triângulo apontando para a direita
    for (int y = cy - hh; y <= cy + hh; ++y) {
        const float t = hh ? std::abs(static_cast<float>(y - cy)) / hh : 0.0f;
        const int right = static_cast<int>(cx - 2 + (1.0f - t) * (hw * 2));
        for (int x = cx - 2; x <= right; ++x) {
            c.Blend(x, y, col);
            c.Blend(x, y + 1, col, 90);
        }
    }
    // barra vertical
    c.FillRound(cx + hw - 1, cy - hh, cx + hw + 2, cy + hh, 1.0f, col);
}

void DrawSpeaker(Canvas& c, int cx, int cy, float vol, bool muted) {
    for (int y = -3; y <= 3; ++y) {
        for (int x = -6; x <= -2; ++x) c.Blend(cx + x, cy + y, kIconColor);
    }
    for (int y = -7; y <= 7; ++y) {
        const int half = std::max(0, 7 - std::abs(y));
        for (int x = -2; x <= 3; ++x) {
            if (x <= half) c.Blend(cx + x, cy + y, kIconColor);
        }
    }
    if (muted) {
        for (int i = -3; i <= 3; ++i) {
            c.Blend(cx + 6 + i, cy - 3 + i, 0xFFFFFFFF);
            c.Blend(cx + 6 + i, cy + 3 - i, 0xFFFFFFFF);
        }
    } else if (vol > 0.02f) {
        for (int i = 0; i < 8; ++i) {
            const float t = i / 7.0f;
            const int x = cx + 5 + i / 2;
            const int yd = static_cast<int>(3 + t * 4);
            c.Blend(x, cy - yd, kIconColor, 160);
            c.Blend(x, cy + yd, kIconColor, 160);
        }
    }
}

// ---------------------------------------------------------------------------
// Overlay flutuante (desenhado no canvas ARGB transparente)
// ---------------------------------------------------------------------------
void DrawScrim(Canvas& c, int y0, int hgt, int aTop, int aBottom) {
    for (int y = y0; y < y0 + hgt; ++y) {
        const float t = hgt > 1 ? static_cast<float>(y - y0) / (hgt - 1) : 0.0f;
        const uint32_t a = static_cast<uint32_t>(aTop + (aBottom - aTop) * t + 0.5f);
        const uint32_t col = (a << 24);
        for (int x = 0; x < c.w; ++x) c.Blend(x, y, col);
    }
}

void DrawOverlayProgress(Canvas& c, bool hovered) {
    const int w = c.w, h = c.h;
    const int ph = hovered ? kProgressHoverH : kProgressH;
    const int y0 = h - ph;
    for (int y = y0; y < h; ++y)
        for (int x = 0; x < w; ++x) c.Blend(x, y, 0x50FFFFFF);

    double pos = 0, dur = 0;
    if (g_player) {
        pos = g_player->Position();
        dur = g_player->Duration();
    }
    const float frac =
        dur > 0 ? static_cast<float>(std::clamp(pos / dur, 0.0, 1.0)) : 0.0f;
    const int fillW = static_cast<int>(w * frac + 0.5f);
    for (int x = 0; x < fillW; ++x) {
        const uint32_t col = LerpColor(kAccentA, kAccentB, w ? static_cast<float>(x) / w : 0.0f);
        for (int y = y0; y < h; ++y) c.Blend(x, y, col);
    }

    if (hovered) {
        const float cx = static_cast<float>(fillW);
        const float cy = static_cast<float>(y0) + ph / 2.0f;
        for (int i = 10; i >= 1; --i) {
            const float rad = 5.0f + static_cast<float>(i);
            const uint8_t a = static_cast<uint8_t>((255 - i * 20) * 0.35f);
            for (int y = static_cast<int>(cy - rad); y <= static_cast<int>(cy + rad); ++y) {
                for (int x = static_cast<int>(cx - rad); x <= static_cast<int>(cx + rad); ++x) {
                    const float dx = x - cx, dy = y - cy;
                    if (std::sqrt(dx * dx + dy * dy) <= rad)
                        c.Blend(x, y, (static_cast<uint32_t>(a) << 24) | (kAccentA & 0xFFFFFF));
                }
            }
        }
        const int kx = static_cast<int>(cx + 0.5f), ky = static_cast<int>(cy + 0.5f);
        c.FillRound(kx - 6, ky - 6, kx + 7, ky + 7, 6.5f, 0xFFFFFFFF);
    }
}

void DrawOverlayTitle(Canvas& c) {
    std::string title = g_fileName.empty() ? "Video Player" : g_fileName;
    if (g_loading) title = "Abrindo " + g_loadingName + "…";
    const int maxW = g_layout.title.w;
    if (g_fontBold && maxW > 0) {
        int tw = 0;
        TTF_SizeUTF8(g_fontBold, title.c_str(), &tw, nullptr);
        while (tw > maxW && title.size() > 4) {
            title.pop_back();
            TTF_SizeUTF8(g_fontBold, title.c_str(), &tw, nullptr);
        }
        if (tw > maxW) title += "…";
    }
    DrawText(c, g_fontBold, title, 18, 17, 0xFFFFFFFF);
}

void DrawOverlay(Canvas& c) {
    c.Resize(g_winW, g_winH);
    c.Clear(0x00000000);

    const bool shown = ShouldShowControls();
    if (shown) {
        DrawScrim(c, 0, kTopScrimH, 175, 0);
        DrawScrim(c, g_layout.bottom.y, g_layout.bottom.h, 0, 215);

        DrawOverlayTitle(c);
        DrawIconButton(c, g_layout.minimize, IconKind::Minimize, g_hover == Hit::Minimize);
        DrawIconButton(c, g_layout.close, IconKind::Close, g_hover == Hit::Close);

        const bool playing = g_player && g_player->IsPlaying();
        DrawPlayButton(c, g_layout.play, playing, g_hover == Hit::Play);
        DrawNextIcon(c, g_layout.next, g_hover == Hit::Next);

        {
            const float vol = g_player ? g_player->Volume() : 1.0f;
            const bool muted = g_player && g_player->Mute();
            DrawSpeaker(c, g_layout.volume.x - 16, g_layout.volume.y + g_layout.volume.h / 2,
                        vol, muted);
            DrawGlassPill(c, g_layout.volume, 3.0f, vol);
            if (g_hover == Hit::Volume || g_dragVolume) {
                DrawGlassKnob(c, g_layout.volume.x + g_layout.volume.w * vol,
                              g_layout.volume.y + g_layout.volume.h / 2, 12.0f);
            }
        }

        DrawIconButton(c, g_layout.open, IconKind::Open, g_hover == Hit::Open);
        DrawIconButton(c, g_layout.settings, IconKind::Settings, g_hover == Hit::Settings);
        DrawIconButton(c, g_layout.fullscreen, IconKind::Fullscreen,
                       g_hover == Hit::Fullscreen);

        if (g_player && !playing) {
            DrawPlayButton(c, g_layout.centerPlay, false, g_hover == Hit::CenterPlay);
        }
    }

    // linha de progresso fina, sempre visível
    DrawOverlayProgress(c, shown && (g_hover == Hit::Seek || g_dragSeek));
}

void DrawBar(Canvas& c) {
    const SDL_Rect b = g_layout.bar;

    // sombra
    c.FillRound(b.x - 4, b.y - 2, b.x + b.w + 4, b.y + b.h + 6, kBarRadius + 4, 0x1A000000);
    c.FillRound(b.x - 2, b.y - 1, b.x + b.w + 2, b.y + b.h + 4, kBarRadius + 2, 0x22000000);

    // aurora + vidro
    DrawAurora(c, b);
    c.VGradRound(b.x, b.y, b.x + b.w, b.y + b.h, kBarRadius, kPanelTop, kPanelBottom);

    // aro
    for (int y = b.y; y < b.y + b.h; ++y) {
        for (int x = b.x; x < b.x + b.w; ++x) {
            const float cov = Canvas::RoundCov(x + 0.5f, y + 0.5f, (float)b.x, (float)b.y,
                                               (float)(b.x + b.w), (float)(b.y + b.h), kBarRadius);
            const float inner = Canvas::RoundCov(x + 0.5f, y + 0.5f, b.x + 1.0f, b.y + 1.0f,
                                                 b.x + b.w - 1.0f, b.y + b.h - 1.0f, kBarRadius - 1.0f);
            const float ring = std::max(0.0f, cov - inner);
            if (ring > 0) c.Blend(x, y, kBorder, static_cast<uint8_t>(std::clamp(ring, 0.0f, 1.0f) * 255));
        }
    }

    // título
    std::string title = g_fileName.empty() ? "Nenhum vídeo aberto" : g_fileName;
    if (g_loading) {
        title = "Abrindo " + g_loadingName + "…";
    } else if (g_player) {
        title += std::string("  ·  ") + g_player->Name();
    }
    if (g_playlist.size() > 1) {
        title += "  (" + std::to_string(g_playlistIndex + 1) + "/" +
                 std::to_string(g_playlist.size()) + ")";
    }
    if (g_player && g_player->SupportsRate() && std::abs(g_player->Rate() - 1.0f) > 0.01f) {
        char rb[32];
        std::snprintf(rb, sizeof(rb), "  ·  %.2gx", static_cast<double>(g_player->Rate()));
        title += rb;
    }
    DrawText(c, g_fontBold, title, b.x + 20, b.y + 10, kTextColor);

    // tempo
    if (g_player) {
        const std::string t = FormatTime(g_player->Position()) + " / " + FormatTime(g_player->Duration());
        DrawText(c, g_fontSmall, t, b.x + b.w - 20, b.y + 12, kMutedColor, true);
    }

    DrawPlayButton(c, g_layout.play, g_player && g_player->IsPlaying(), g_hover == Hit::Play);

    // seek
    {
        const double pos = g_player ? g_player->Position() : 0.0;
        const double dur = g_player ? g_player->Duration() : 0.0;
        const float frac = dur > 0 ? static_cast<float>(std::clamp(pos / dur, 0.0, 1.0)) : 0.0f;
        DrawGlassPill(c, g_layout.seek, 3.0f, frac);
        if (g_hover == Hit::Seek || g_dragSeek) {
            DrawGlassKnob(c, g_layout.seek.x + g_layout.seek.w * frac,
                          g_layout.seek.y + g_layout.seek.h / 2.0f, 12.0f);
        }
    }

    // volume
    {
        const float vol = g_player ? g_player->Volume() : 1.0f;
        const bool muted = g_player && g_player->Mute();
        DrawSpeaker(c, g_layout.volume.x - 16, g_layout.volume.y + g_layout.volume.h / 2, vol, muted);
        DrawGlassPill(c, g_layout.volume, 3.0f, vol);
        if (g_hover == Hit::Volume || g_dragVolume) {
            DrawGlassKnob(c, g_layout.volume.x + g_layout.volume.w * vol,
                          g_layout.volume.y + g_layout.volume.h / 2.0f, 12.0f);
        }
    }

    DrawIconButton(c, g_layout.open, IconKind::Open, g_hover == Hit::Open);
    DrawIconButton(c, g_layout.fullscreen, IconKind::Fullscreen, g_hover == Hit::Fullscreen);
    DrawIconButton(c, g_layout.close, IconKind::Close, g_hover == Hit::Close);
}

// ---------------------------------------------------------------------------
// Painel de ajustes
// ---------------------------------------------------------------------------
std::string BackendLabel() {
    if (g_backendPref == "vlc") return "libVLC";
    if (g_backendPref == "ffmpeg") return "FFmpeg + SDL2";
    return "Automático";
}

std::string SettingsRowLabel(int row) {
    switch (row) {
    case 0: return "Backend de reprodução";
    case 1: return "Sempre no topo";
    case 2: return "Associar arquivos de vídeo";
    default: return "Fechar";
    }
}

std::string SettingsRowValue(int row) {
    switch (row) {
    case 0: return BackendLabel();
    case 1: return g_alwaysOnTop ? "Sim" : "Não";
    case 2: return "Abrir configurações  ›";
    default: return "Esc";
    }
}

void DrawSettings(Canvas& c) {
    const SDL_Rect card = g_settingsCard;

    // sombra + vidro
    c.FillRound(card.x - 4, card.y - 2, card.x + card.w + 4, card.y + card.h + 6,
                24.0f, 0x1A000000);
    c.FillRound(card.x - 2, card.y - 1, card.x + card.w + 2, card.y + card.h + 4,
                22.0f, 0x22000000);
    DrawAurora(c, card);
    c.VGradRound(card.x, card.y, card.x + card.w, card.y + card.h, 20.0f,
                 kPanelTop, kPanelBottom);

    // aro
    for (int y = card.y; y < card.y + card.h; ++y) {
        for (int x = card.x; x < card.x + card.w; ++x) {
            const float cov = Canvas::RoundCov(x + 0.5f, y + 0.5f, (float)card.x,
                                               (float)card.y, (float)(card.x + card.w),
                                               (float)(card.y + card.h), 20.0f);
            const float inner = Canvas::RoundCov(x + 0.5f, y + 0.5f, card.x + 1.0f,
                                                 card.y + 1.0f, card.x + card.w - 1.0f,
                                                 card.y + card.h - 1.0f, 19.0f);
            const float ring = std::max(0.0f, cov - inner);
            if (ring > 0) {
                c.Blend(x, y, kBorder, static_cast<uint8_t>(std::clamp(ring, 0.0f, 1.0f) * 255));
            }
        }
    }

    DrawText(c, g_fontBold, "Ajustes", card.x + 24, card.y + 16, kTextColor);
    DrawText(c, g_fontSmall, "Esc para fechar", card.x + card.w - 24, card.y + 18,
             kMutedColor, true);

    for (int i = 0; i < kSettingsRowCount; ++i) {
        const SDL_Rect r = g_settingsRows[i];
        if (g_settingsHover == i) c.FillRound(r.x, r.y, r.x + r.w, r.y + r.h, 10.0f, 0x20FFFFFF);
        DrawText(c, g_font, SettingsRowLabel(i), r.x + 12, r.y + 9, kTextColor);
        DrawText(c, g_fontSmall, SettingsRowValue(i), r.x + r.w - 12, r.y + 10,
                 kMutedColor, true);
    }
}

// ---------------------------------------------------------------------------
// Redesenho + upload
// ---------------------------------------------------------------------------
void EnsureTexture() {
    if (g_texture) SDL_DestroyTexture(g_texture);
    g_texture = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ARGB8888,
                                 SDL_TEXTUREACCESS_STREAMING, g_winW, g_winH);
}

void Redraw(bool barOnly) {
    g_canvas.Resize(g_winW, g_winH);

    SDL_Rect dirty{ 0, 0, g_winW, g_winH };
    if (barOnly && !g_overlayMode && g_layout.visible && !g_settingsOpen) {
        // repinta só a região da barra (com margem para a sombra)
        dirty = { g_layout.bar.x - 8, g_layout.bar.y - 8,
                  g_layout.bar.w + 16, g_layout.bar.h + 20 };
        if (dirty.x < 0) dirty.x = 0;
        if (dirty.y < 0) dirty.y = 0;
        if (dirty.x + dirty.w > g_winW) dirty.w = g_winW - dirty.x;
        if (dirty.y + dirty.h > g_winH) dirty.h = g_winH - dirty.y;

        for (int y = dirty.y; y < dirty.y + dirty.h; ++y) {
            auto begin = g_canvas.px.begin() + static_cast<size_t>(y) * g_canvas.w + dirty.x;
            std::fill(begin, begin + dirty.w, kWindowBg);
        }
        DrawBar(g_canvas);
    } else {
        g_canvas.Clear(kWindowBg);
        if (!g_overlayMode && g_layout.visible) DrawBar(g_canvas);
        if (g_settingsOpen) DrawSettings(g_canvas);
    }

    SDL_UpdateTexture(g_texture, &dirty,
                      &g_canvas.px[static_cast<size_t>(dirty.y) * g_canvas.w + dirty.x],
                      g_canvas.w * 4);
    SDL_RenderClear(g_renderer);
    SDL_RenderCopy(g_renderer, g_texture, nullptr, nullptr);
    SDL_RenderPresent(g_renderer);

    // diagnóstico: VIDEO_PLAYER_DUMP=/caminho.bmp salva o primeiro frame
    if (const char* dump = std::getenv("VIDEO_PLAYER_DUMP")) {
        static bool saved = false;
        if (!saved) {
            saved = true;
            if (SDL_Surface* surf = SDL_CreateRGBSurfaceWithFormatFrom(
                    g_canvas.px.data(), g_canvas.w, g_canvas.h, 32, g_canvas.w * 4,
                    SDL_PIXELFORMAT_ARGB8888)) {
                SDL_SaveBMP(surf, dump);
                SDL_FreeSurface(surf);
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Janela X11 do vídeo
// ---------------------------------------------------------------------------
bool CreateVideoWindow(SDL_Window* win) {
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (!SDL_GetWindowWMInfo(win, &info) || info.subsystem != SDL_SYSWM_X11) {
        std::fprintf(stderr, "X11 indisponível - vídeo abrirá em janela separada\n");
        return false;
    }
    g_x11.display = info.info.x11.display;
    g_x11.parent = info.info.x11.window;
    g_x11.child = XCreateSimpleWindow(g_x11.display, g_x11.parent, g_x11.x, g_x11.y,
                                     static_cast<unsigned>(g_x11.w), static_cast<unsigned>(g_x11.h),
                                     0, 0, 0);
    XMapWindow(g_x11.display, g_x11.child);
    XFlush(g_x11.display);
    return true;
}

// ---------------------------------------------------------------------------
// Janela de overlay X11 (ARGB, override-redirect) sobre o vídeo
// ---------------------------------------------------------------------------
void EnsureOverlayImage(int w, int h) {
    if (g_ovlImage && g_ovlW == w && g_ovlH == h) return;
    if (g_ovlImage) {
        XDestroyImage(g_ovlImage);  // libera também o buffer (malloc nosso)
        g_ovlImage = nullptr;
    }
    g_ovlW = w;
    g_ovlH = h;
    if (w <= 0 || h <= 0) return;
    void* data = std::calloc(static_cast<size_t>(w) * h, 4);
    g_ovlImage = XCreateImage(g_ovlDisplay, g_ovlVisual, 32, ZPixmap, 0,
                              static_cast<char*>(data), w, h, 32, 0);
}

void RenderOverlay() {
    if (!g_ovlWin || g_settingsOpen || g_winW <= 0 || g_winH <= 0) return;
    EnsureOverlayImage(g_winW, g_winH);
    if (!g_ovlImage) return;

    DrawOverlay(g_ovlCanvas);

    const size_t rowBytes = static_cast<size_t>(g_winW) * 4;
    for (int y = 0; y < g_winH; ++y) {
        std::memcpy(g_ovlImage->data + static_cast<size_t>(y) * g_ovlImage->bytes_per_line,
                    &g_ovlCanvas.px[static_cast<size_t>(y) * g_winW], rowBytes);
    }
    XPutImage(g_ovlDisplay, g_ovlWin, g_ovlGc, g_ovlImage, 0, 0, 0, 0, g_winW, g_winH);
    XFlush(g_ovlDisplay);
}

void PositionOverlay() {
    if (!g_ovlWin || !g_ovlDisplay || !g_x11.parent) return;
    int rx = 0, ry = 0;
    Window child = 0;
    XTranslateCoordinates(g_ovlDisplay, g_x11.parent, DefaultRootWindow(g_ovlDisplay),
                          0, 0, &rx, &ry, &child);
    XMoveResizeWindow(g_ovlDisplay, g_ovlWin, rx, ry, static_cast<unsigned>(std::max(1, g_winW)),
                      static_cast<unsigned>(std::max(1, g_winH)));
#ifdef HAVE_XSHAPE
    {
        // deixa as bordas de 6px livres para o WM redimensionar a janela
        XRectangle rects[1];
        if (!g_fullscreen && g_winW > 24 && g_winH > 24) {
            rects[0] = { 6, 6, static_cast<unsigned short>(g_winW - 12),
                         static_cast<unsigned short>(g_winH - 12) };
        } else {
            rects[0] = { 0, 0, static_cast<unsigned short>(g_winW),
                         static_cast<unsigned short>(g_winH) };
        }
        XShapeCombineRectangles(g_ovlDisplay, g_ovlWin, ShapeInput, 0, 0, rects, 1,
                                ShapeSet, Unsorted);
    }
#endif
    const bool hidden = g_settingsOpen ||
                        (g_window && (SDL_GetWindowFlags(g_window) & SDL_WINDOW_MINIMIZED));
    if (hidden) XUnmapWindow(g_ovlDisplay, g_ovlWin);
    else XMapRaised(g_ovlDisplay, g_ovlWin);
    XFlush(g_ovlDisplay);
    RenderOverlay();
}

int g_ovlErrCount = 0;
int OverlayErrorHandler(Display*, XErrorEvent*) {
    ++g_ovlErrCount;
    return 0;
}

bool CreateOverlayWindow() {
    g_ovlDisplay = XOpenDisplay(nullptr);
    if (!g_ovlDisplay || !g_x11.parent) return false;

    // alguns servidores (XWayland/Xvfb) rejeitam janela depth-32 sob root 24:
    // captura o erro e cai para o layout antigo em vez de encerrar o app
    auto* prevHandler = XSetErrorHandler(OverlayErrorHandler);
    g_ovlErrCount = 0;

    XVisualInfo templ{};
    templ.depth = 32;
    templ.c_class = TrueColor;
    templ.screen = DefaultScreen(g_ovlDisplay);
    int nvis = 0;
    XVisualInfo* vis = XGetVisualInfo(g_ovlDisplay,
                                      VisualDepthMask | VisualClassMask | VisualScreenMask,
                                      &templ, &nvis);
    Window win = 0;
    if (vis && nvis > 0) {
        g_ovlVisual = vis->visual;
        const int depth = vis->depth;

        g_ovlColormap = XCreateColormap(g_ovlDisplay, DefaultRootWindow(g_ovlDisplay),
                                        g_ovlVisual, AllocNone);
        XSetWindowAttributes attr{};
        attr.override_redirect = True;
        attr.colormap = g_ovlColormap;
        attr.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask |
                          PointerMotionMask | LeaveWindowMask | StructureNotifyMask;

        int rx = 0, ry = 0;
        Window child = 0;
        XTranslateCoordinates(g_ovlDisplay, g_x11.parent, DefaultRootWindow(g_ovlDisplay),
                              0, 0, &rx, &ry, &child);
        win = XCreateWindow(g_ovlDisplay, DefaultRootWindow(g_ovlDisplay), rx, ry,
                            static_cast<unsigned>(std::max(1, g_winW)),
                            static_cast<unsigned>(std::max(1, g_winH)),
                            0, depth, InputOutput, g_ovlVisual,
                            CWOverrideRedirect | CWColormap | CWEventMask, &attr);
    }
    XSync(g_ovlDisplay, False);
    XSetErrorHandler(prevHandler);
    if (vis) XFree(vis);

    if (!win || g_ovlErrCount > 0) {
        std::fprintf(stderr, "overlay ARGB indisponível (%d erros) - layout clássico\n",
                     g_ovlErrCount);
        if (g_ovlColormap) XFreeColormap(g_ovlDisplay, g_ovlColormap);
        g_ovlColormap = 0;
        g_ovlVisual = nullptr;
        XCloseDisplay(g_ovlDisplay);
        g_ovlDisplay = nullptr;
        return false;
    }
    g_ovlWin = win;

    // o WM não deve focar esta janela: o teclado fica na janela SDL
    XWMHints hints{};
    hints.flags = InputHint;
    hints.input = False;
    XSetWMHints(g_ovlDisplay, g_ovlWin, &hints);

    g_ovlGc = XCreateGC(g_ovlDisplay, g_ovlWin, 0, nullptr);
    g_overlayMode = true;
    PositionOverlay();
    return true;
}

void PollOverlayEvents() {
    if (!g_ovlWin || !g_ovlDisplay) return;
    while (XPending(g_ovlDisplay) > 0) {
        XEvent ev;
        XNextEvent(g_ovlDisplay, &ev);
        if (ev.xany.window != g_ovlWin) continue;
        switch (ev.type) {
        case Expose:
            if (ev.xexpose.count == 0) RenderOverlay();
            break;
        case ConfigureNotify:
            break;  // gerado pelo nosso próprio XMoveResizeWindow
        case MotionNotify: {
            const int x = ev.xmotion.x;
            const int y = ev.xmotion.y;
            ShowControls();
            if (g_dragSeek) {
                SeekToX(x);
                RenderOverlay();
            } else if (g_dragVolume) {
                if (g_player) g_player->SetVolume(VolumeAt(x));
                RenderOverlay();
            } else {
                const Hit h = HitTestControls(x, y);
                if (h != g_hover) {
                    g_hover = h;
                    RenderOverlay();
                }
            }
            break;
        }
        case LeaveNotify:
            g_hover = Hit::Nothing;
            RenderOverlay();
            break;
        case ButtonPress: {
            if (ev.xbutton.button == 4 || ev.xbutton.button == 5) {
                if (g_player) {
                    g_player->SetVolume(g_player->Volume() +
                                        (ev.xbutton.button == 4 ? 0.05f : -0.05f));
                    ShowControls();
                    RenderOverlay();
                }
                break;
            }
            if (ev.xbutton.button != 1) break;
            // mantém o foco de teclado na janela SDL
            XSetInputFocus(g_ovlDisplay, g_x11.parent, RevertToParent, CurrentTime);
            ShowControls();
            const int x = ev.xbutton.x;
            const int y = ev.xbutton.y;
            const Hit h = HitTestControls(x, y);
            if (h == Hit::Seek) {
                g_dragSeek = true;
                XGrabPointer(g_ovlDisplay, g_ovlWin, False,
                             PointerMotionMask | ButtonReleaseMask, GrabModeAsync,
                             GrabModeAsync, None, None, CurrentTime);
                SeekToX(x);
                RenderOverlay();
            } else if (h == Hit::Volume) {
                g_dragVolume = true;
                XGrabPointer(g_ovlDisplay, g_ovlWin, False,
                             PointerMotionMask | ButtonReleaseMask, GrabModeAsync,
                             GrabModeAsync, None, None, CurrentTime);
                if (g_player) g_player->SetVolume(VolumeAt(x));
                RenderOverlay();
            } else if (h != Hit::Nothing) {
                DoAction(h);
            } else {
                const Uint32 now = SDL_GetTicks();
                if (now - g_lastClickAt < 350) {
                    g_lastClickAt = 0;
                    g_pendingClickAt = 0;
                    ToggleFullscreen();
                } else {
                    g_lastClickAt = now;
                    g_pendingClickAt = now;
                }
            }
            break;
        }
        case ButtonRelease:
            if (ev.xbutton.button == 1 && (g_dragSeek || g_dragVolume)) {
                g_dragSeek = false;
                g_dragVolume = false;
                XUngrabPointer(g_ovlDisplay, CurrentTime);
                RenderOverlay();
            }
            break;
        default:
            break;
        }
    }
}

// ---------------------------------------------------------------------------
// Backend
// ---------------------------------------------------------------------------
IVideoPlayer* CreateBackend() {
    const auto xid = static_cast<uintptr_t>(g_x11.child);
    void* window = xid ? reinterpret_cast<void*>(xid) : nullptr;

#ifdef HAVE_VLC
    if (g_backendPref == "auto" || g_backendPref == "vlc") {
        if (IVideoPlayer* p = CreateVLCPlayer(window)) return p;
    }
#endif
#ifdef HAVE_FFMPEG
    if (g_backendPref == "auto" || g_backendPref == "ffmpeg") {
        if (IVideoPlayer* p = CreateFFmpegPlayer(window)) return p;
    }
#endif
    return nullptr;
}

// ---------------------------------------------------------------------------
// Teclado
// ---------------------------------------------------------------------------
void HandleKey(SDL_Keycode key) {
    switch (key) {
    case SDLK_SPACE: TogglePlay(); break;
    case SDLK_LEFT: if (g_player) g_player->SeekTo(g_player->Position() - 5.0); break;
    case SDLK_RIGHT: if (g_player) g_player->SeekTo(g_player->Position() + 5.0); break;
    case SDLK_HOME: if (g_player) g_player->SeekTo(0.0); break;
    case SDLK_UP: if (g_player) g_player->SetVolume(g_player->Volume() + 0.1f); break;
    case SDLK_DOWN: if (g_player) g_player->SetVolume(g_player->Volume() - 0.1f); break;
    case SDLK_m: if (g_player) g_player->SetMute(!g_player->Mute()); break;
    case SDLK_n: PlayNext(); break;
    case SDLK_p: PlayPrev(); break;
    case SDLK_LEFTBRACKET: CycleRate(-1); break;
    case SDLK_RIGHTBRACKET: CycleRate(1); break;
    case SDLK_v: ToggleSubtitle(); break;
    case SDLK_c: TakeSnapshot(); break;
    case SDLK_t: ToggleAlwaysOnTop(); break;
    case SDLK_s: ToggleSettings(); break;
    case SDLK_o: OpenFileDialog(); break;
    case SDLK_f:
    case SDLK_F11: ToggleFullscreen(); break;
    case SDLK_ESCAPE:
        if (g_settingsOpen) ToggleSettings();
        else if (g_fullscreen) ToggleFullscreen();
        else { SDL_Event q; q.type = SDL_QUIT; SDL_PushEvent(&q); }
        break;
    default: break;
    }
}

}  // namespace

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------
int main(int argc, char* argv[]) {
    if (!getenv("SDL_VIDEODRIVER")) setenv("SDL_VIDEODRIVER", "x11", 0);

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_TIMER) != 0) {
        std::fprintf(stderr, "SDL_Init falhou: %s\n", SDL_GetError());
        return 1;
    }
    if (TTF_Init() != 0) {
        std::fprintf(stderr, "TTF_Init falhou: %s\n", TTF_GetError());
    }
    InitFonts();

    g_window = SDL_CreateWindow("Video Player",
                               SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                               g_winW, g_winH,
                               SDL_WINDOW_RESIZABLE | SDL_WINDOW_SHOWN);
    if (!g_window) {
        std::fprintf(stderr, "CreateWindow falhou: %s\n", SDL_GetError());
        return 1;
    }

    g_renderer = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_ACCELERATED);
    if (!g_renderer) g_renderer = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_SOFTWARE);
    if (!g_renderer) {
        std::fprintf(stderr, "CreateRenderer falhou: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetRenderDrawColor(g_renderer, 12, 12, 16, 255);

    SDL_GetWindowSize(g_window, &g_winW, &g_winH);
    LayoutUi(g_winW, g_winH);
    CreateVideoWindow(g_window);
    LayoutUi(g_winW, g_winH);
    if (CreateOverlayWindow()) {
        LayoutUi(g_winW, g_winH);  // refaz com o vídeo em tela cheia + overlay
        PositionOverlay();
    }
    g_lastActivity = SDL_GetTicks();
    EnsureTexture();

    {
        const settings::AppSettings s = settings::Load();
        g_alwaysOnTop = s.alwaysOnTop;
        if (g_alwaysOnTop) SDL_SetWindowAlwaysOnTop(g_window, SDL_TRUE);
    }

    std::vector<std::string> initialFiles;
    for (int i = 1; i < argc; ++i) {
        if (argv[i][0] != '-') initialFiles.push_back(argv[i]);
    }
    if (!initialFiles.empty()) OpenFiles(initialFiles, 0);

    if (getenv("VIDEO_PLAYER_SETTINGS")) ToggleSettings();

    bool running = true;
    bool dirtyFull = true;
    bool dirtyBar = false;
    Uint32 lastProgress = SDL_GetTicks();
    while (running) {
        SDL_Event e;
        const int has = SDL_WaitEventTimeout(&e, 10);
        if (has) {
            switch (e.type) {
            case SDL_QUIT:
                running = false;
                break;
            case SDL_WINDOWEVENT:
                if (e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED ||
                    e.window.event == SDL_WINDOWEVENT_EXPOSED) {
                    SDL_GetWindowSize(g_window, &g_winW, &g_winH);
                    LayoutUi(g_winW, g_winH);
                    EnsureTexture();
                    dirtyFull = true;
                } else if (e.window.event == SDL_WINDOWEVENT_MOVED ||
                           e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED ||
                           e.window.event == SDL_WINDOWEVENT_RESTORED ||
                           e.window.event == SDL_WINDOWEVENT_MAXIMIZED) {
                    if (g_overlayMode) PositionOverlay();
                } else if (e.window.event == SDL_WINDOWEVENT_MINIMIZED) {
                    if (g_overlayMode) PositionOverlay();
                }
                break;
            case SDL_KEYDOWN:
                if (!e.key.repeat) HandleKey(e.key.keysym.sym);
                dirtyFull = true;
                break;
            case SDL_MOUSEMOTION:
                if (g_overlayMode && !g_settingsOpen) break;  // overlay X11 cuida disso
                if (g_dragSeek) {
                    SeekToX(e.motion.x);
                    dirtyBar = true;
                } else if (g_dragVolume) {
                    if (g_player) g_player->SetVolume(VolumeAt(e.motion.x));
                    dirtyBar = true;
                } else {
                    const Hit h = HitTestControls(e.motion.x, e.motion.y);
                    if (h != g_hover) {
                        g_hover = h;
                        dirtyBar = true;
                    }
                    int row = -1;
                    if (g_settingsOpen) {
                        for (int i = 0; i < kSettingsRowCount; ++i) {
                            if (PtIn(g_settingsRows[i], e.motion.x, e.motion.y)) {
                                row = i;
                                break;
                            }
                        }
                    }
                    if (row != g_settingsHover) {
                        g_settingsHover = row;
                        dirtyFull = true;
                    }
                }
                break;
            case SDL_MOUSEBUTTONDOWN:
                if (g_overlayMode && !g_settingsOpen) break;  // overlay X11 cuida disso
                if (e.button.button == SDL_BUTTON_LEFT) {
                    bool handled = false;
                    if (g_settingsOpen) {
                        for (int i = 0; i < kSettingsRowCount; ++i) {
                            if (PtIn(g_settingsRows[i], e.button.x, e.button.y)) {
                                SettingsClick(i);
                                handled = true;
                                break;
                            }
                        }
                    }
                    if (!handled) {
                        const Hit h = HitTestControls(e.button.x, e.button.y);
                        if (h == Hit::Seek) {
                            g_dragSeek = true;
                            SeekToX(e.button.x);
                        } else if (h == Hit::Volume) {
                            g_dragVolume = true;
                            if (g_player) g_player->SetVolume(VolumeAt(e.button.x));
                        } else if (h != Hit::Nothing) {
                            DoAction(h);
                        }
                    }
                    dirtyFull = true;
                }
                break;
            case SDL_MOUSEBUTTONUP:
                g_dragSeek = false;
                g_dragVolume = false;
                dirtyFull = true;
                break;
            case SDL_MOUSEWHEEL:
                if (g_overlayMode && !g_settingsOpen) break;  // overlay X11 cuida disso
                if (g_player) {
                    g_player->SetVolume(g_player->Volume() + (e.wheel.y > 0 ? 0.05f : -0.05f));
                    dirtyFull = true;
                }
                break;
            case SDL_DROPFILE:
                OpenFile(e.drop.file);
                SDL_free(e.drop.file);
                dirtyFull = true;
                break;
            default:
                break;
            }
        }

        if (g_overlayMode) PollOverlayEvents();

        if (g_player) g_player->Render();

        const Uint32 now = SDL_GetTicks();

        // clique simples no vídeo: alterna play/pause após 200 ms
        // (um segundo clique dentro de 350 ms cancela e vira tela cheia)
        if (g_pendingClickAt && now - g_pendingClickAt >= 200) {
            g_pendingClickAt = 0;
            TogglePlay();
            if (g_overlayMode) RenderOverlay();
            else dirtyFull = true;
        }

        // fim do vídeo: avança a playlist (uma vez só)
        if (g_player && g_player->AtEnd()) {
            if (!g_endHandled) {
                g_endHandled = true;
                if (!g_filePath.empty()) settings::SaveResume(Utf8ToWide(g_filePath), 0.0);
                if (g_playlist.size() > 1) PlayNext();
            }
        } else {
            g_endHandled = false;
            if (g_player && g_player->IsPlaying() && now - g_lastResumeSave >= 15000 &&
                !g_filePath.empty()) {
                g_lastResumeSave = now;
                settings::SaveResume(Utf8ToWide(g_filePath), g_player->Position());
            }
        }

        if (g_overlayMode) {
            UpdateControlsVisibility();
            if (g_player && g_player->IsPlaying() && now - lastProgress >= 100) {
                lastProgress = now;
                RenderOverlay();
            }
        } else if (g_player && g_player->IsPlaying() && now - lastProgress >= 100) {
            lastProgress = now;
            dirtyBar = true;
        }
        if (dirtyFull) {
            Redraw(false);
            dirtyFull = false;
            dirtyBar = false;
        } else if (dirtyBar) {
            if (g_layout.visible) Redraw(true);
            dirtyBar = false;
        }
    }

    if (g_player && !g_filePath.empty()) {
        settings::SaveResume(Utf8ToWide(g_filePath), g_player->Position());
    }
    delete g_player;
    g_player = nullptr;

    if (g_ovlWin && g_ovlDisplay) {
        if (g_ovlImage) XDestroyImage(g_ovlImage);
        if (g_ovlGc) XFreeGC(g_ovlDisplay, g_ovlGc);
        XDestroyWindow(g_ovlDisplay, g_ovlWin);
        if (g_ovlColormap) XFreeColormap(g_ovlDisplay, g_ovlColormap);
        XCloseDisplay(g_ovlDisplay);
    }
    if (g_x11.child) XDestroyWindow(g_x11.display, g_x11.child);
    if (g_texture) SDL_DestroyTexture(g_texture);
    if (g_renderer) SDL_DestroyRenderer(g_renderer);
    if (g_window) SDL_DestroyWindow(g_window);
    if (g_font) TTF_CloseFont(g_font);
    if (g_fontBold) TTF_CloseFont(g_fontBold);
    if (g_fontSmall) TTF_CloseFont(g_fontSmall);
    TTF_Quit();
    SDL_Quit();
    return 0;
}
