// GullDW - PS4 Multi-Thread Downloader
// ui.cpp - SDL2 dark modern UI (1920x1080, accelerated renderer, DS4 navigation)
//
// Rendering goes through SDL_CreateRenderer (Piglet GLES backend of the
// SDL-PS4 port); the old software window-surface path is unavailable because
// PS4 video drivers provide no window framebuffer. Text rendering uses
// SDL2_ttf when the build links it (GULL_HAVE_SDL2_TTF), otherwise it falls
// back to FreeType (shipped with every OpenOrbis release), rendering glyphs
// into ARGB surfaces. Both paths produce identical output.
#include "ui.hpp"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include <map>
#include <string>
#include <vector>

#include <SDL2/SDL.h>

#include "downloader.hpp"
#include "ime_dialog.hpp"
#include "log.hpp"
#include "orbis_api.hpp"
#include "util.hpp"

#ifdef GULL_HAVE_SDL2_TTF
#include <SDL2/SDL_ttf.h>
#else
#include <ft2build.h>
#include FT_FREETYPE_H

// The OpenOrbis freetype header only carries typedefs/docs; the actual
// functions live in the libSceFreeType system library. Declare what we use.
extern "C" {
int FT_Init_FreeType(FT_Library* library);
int FT_Done_FreeType(FT_Library library);
int FT_New_Face(FT_Library library, const char* filepath, long face_index, FT_Face* aface);
int FT_Done_Face(FT_Face face);
int FT_Set_Pixel_Sizes(FT_Face face, unsigned int width, unsigned int height);
int FT_Load_Char(FT_Face face, unsigned long char_code, int load_flags);
int FT_Render_Glyph(FT_GlyphSlot slot, int render_mode);
}

// Standard FreeType constants (also stripped from the trimmed header).
#ifndef FT_PIXEL_MODE_MONO
#define FT_PIXEL_MODE_MONO 1
#endif
#ifndef FT_LOAD_RENDER
#define FT_LOAD_RENDER 0x4
#endif
#ifndef FT_LOAD_NO_BITMAP
#define FT_LOAD_NO_BITMAP 0x8
#endif
#ifndef FT_RENDER_MODE_NORMAL
#define FT_RENDER_MODE_NORMAL 0
#endif
#endif

namespace ui {

namespace {

// ---------------- theme ----------------
struct Color {
    uint8_t r, g, b, a;
};
const Color C_BG = {0x0F, 0x12, 0x19, 0xFF};
const Color C_PANEL = {0x17, 0x1C, 0x26, 0xFF};
const Color C_PANEL_SEL = {0x1D, 0x25, 0x33, 0xFF};
const Color C_LINE = {0x2A, 0x33, 0x45, 0xFF};
const Color C_TEXT = {0xE8, 0xEC, 0xF3, 0xFF};
const Color C_MUTED = {0x8B, 0x95, 0xA8, 0xFF};
const Color C_ACCENT = {0xE8, 0x73, 0x4A, 0xFF};
const Color C_ACCENT2 = {0x38, 0xBD, 0xF8, 0xFF};
const Color C_OK = {0x3E, 0xCF, 0x8E, 0xFF};
const Color C_WARN = {0xF5, 0xC5, 0x42, 0xFF};
const Color C_ERR = {0xEF, 0x53, 0x50, 0xFF};
const Color C_TRACK = {0x0C, 0x0F, 0x15, 0xFF};

constexpr int FRAME_W = 1920;
constexpr int FRAME_H = 1080;
constexpr int TOP_H = 92;
constexpr int FOOT_H = 108;
constexpr int ROW_H = 122;
constexpr int ROW_W = 1880;
constexpr int ROW_X = 20;

// DS4 -> SDL joystick button indexes (SDL-PS4 port mapping, see OpenOrbis
// SDL2 sample Game.h):
// 0 Cross, 1 Circle, 2 Square, 3 Triangle, 4 L1, 5 R1,
// 9 Options, 11 L3, 12 R3, 13 Up, 14 Down, 15 Left, 16 Right, 17 Touchpad
constexpr uint8_t BTN_CROSS = 0;
constexpr uint8_t BTN_CIRCLE = 1;
constexpr uint8_t BTN_SQUARE = 2;
constexpr uint8_t BTN_TRIANGLE = 3;
constexpr uint8_t BTN_L1 = 4;
constexpr uint8_t BTN_R1 = 5;
constexpr uint8_t BTN_OPTIONS = 9;
constexpr uint8_t BTN_UP = 13;
constexpr uint8_t BTN_DOWN = 14;

const int THREAD_PRESETS[] = {1, 2, 4, 8, 16};

// ---------------- UI state ----------------
struct UiState {
    int sel = 0;
    int scroll = 0;
    int threadPreset = 3; // index into THREAD_PRESETS (8)
    bool quit = false;
    bool imeWasBusy = false;
    std::vector<dl::JobView> jobs;
    std::string lastError;
    std::string imeError;
    uint32_t frame = 0;
} g_ui;

const char* g_ps4IpStatic = "127.0.0.1";
const Ctx* ctx_ = nullptr;

// ---------------- font abstraction ----------------
struct Font {
    int px = 24;
#ifdef GULL_HAVE_SDL2_TTF
    TTF_Font* ttf = nullptr;
#else
    void* face = nullptr; // FT_Face
#endif
};

bool g_ttfMode = false;
Font g_fTitle, g_fName, g_fMeta, g_fSmall;

#ifdef GULL_HAVE_SDL2_TTF
bool font_init(Font& f, const char* path, int px) {
    f.px = px;
    f.ttf = TTF_OpenFont(path, px);
    if (!f.ttf) {
        LOGE("TTF_OpenFont(%s, %d): %s", path, px, TTF_GetError());
        return false;
    }
    return true;
}
void font_shutdown(Font& f) {
    if (f.ttf) TTF_CloseFont(f.ttf);
    f.ttf = nullptr;
}
#else
// ---- FreeType fallback (identical visual result) ----
FT_Library g_ftLib = nullptr;

bool font_init(Font& f, const char* path, int px) {
    f.px = px;
    FT_Face face = nullptr;
    if (FT_New_Face(g_ftLib, path, 0, &face) != 0) {
        LOGE("FT_New_Face(%s) failed", path);
        return false;
    }
    FT_Set_Pixel_Sizes(face, 0, (FT_UInt)px);
    f.face = (void*)face;
    return true;
}
void font_shutdown(Font& f) {
    if (f.face) FT_Done_Face((FT_Face)f.face);
    f.face = nullptr;
}
#endif

// ---------------- renderer state ----------------
SDL_Window* g_win = nullptr;
SDL_Renderer* g_ren = nullptr;
bool g_textOk = false;

void fill_rect(int x, int y, int w, int h, const Color& c) {
    SDL_Rect r{x, y, w, h};
    SDL_SetRenderDrawBlendMode(g_ren, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(g_ren, c.r, c.g, c.b, c.a);
    SDL_RenderFillRect(g_ren, &r);
}

void draw_bar(int x, int y, int w, int h, double frac, const Color& fill) {
    fill_rect(x, y, w, h, C_TRACK);
    if (frac > 1.0) frac = 1.0;
    if (frac > 0.0) {
        int fw = (int)(w * frac);
        if (fw < 2 && frac > 0) fw = 2;
        // gradient-ish two-tone fill
        fill_rect(x, y, fw, h, fill);
        int half = fw * 55 / 100;
        if (half > 0 && half < fw) {
            Color lighter{fill.r, fill.g, fill.b, 0x80};
            fill_rect(x, y, half, h / 2 > 0 ? h / 2 : 1, lighter);
        }
    }
    SDL_Rect border{x, y, w, h};
    SDL_SetRenderDrawColor(g_ren, C_LINE.r, C_LINE.g, C_LINE.b, 0xFF);
    SDL_RenderDrawRect(g_ren, &border);
}

// ---------------- text ----------------
// decode UTF-8 into Unicode codepoints
static void utf8_to_cps(const std::string& s, std::vector<uint32_t>& cps) {
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = (unsigned char)s[i];
        uint32_t cp = 0;
        int extra = 0;
        if (c < 0x80) { cp = c; extra = 0; }
        else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; extra = 1; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; extra = 2; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; extra = 3; }
        else { cp = '?'; extra = 0; }
        i++;
        for (int k = 0; k < extra && i < s.size(); k++, i++) {
            unsigned char cc = (unsigned char)s[i];
            if ((cc & 0xC0) != 0x80) { cp = '?'; break; }
            cp = (cp << 6) | (cc & 0x3F);
        }
        cps.push_back(cp);
    }
}

#ifdef GULL_HAVE_SDL2_TTF

void draw_text(int x, int y, const std::string& text, Font& f, const Color& c, int align = 0) {
    if (!g_textOk || !f.ttf || text.empty()) return;
    SDL_Color col{c.r, c.g, c.b, c.a};
    SDL_Surface* s = TTF_RenderUTF8_Blended(f.ttf, text.c_str(), col);
    if (!s) return;
    SDL_Texture* tex = SDL_CreateTextureFromSurface(g_ren, s);
    if (tex) {
        int w = s->w, h = s->h;
        if (align == 1) x -= w;         // right-aligned
        if (align == 2) x -= w / 2;     // centered
        SDL_Rect dst{x, y, w, h};
        SDL_RenderCopy(g_ren, tex, nullptr, &dst);
        SDL_DestroyTexture(tex);
    }
    SDL_FreeSurface(s);
}

int text_width(const std::string& text, Font& f) {
    if (!f.ttf || text.empty()) return 0;
    int w = 0, h = 0;
    TTF_SizeUTF8(f.ttf, text.c_str(), &w, &h);
    return w;
}

#else // FreeType fallback

// Renders text into an ARGB surface using FreeType glyph bitmaps.
SDL_Surface* ft_render(const std::string& text, Font& f, const Color& c) {
    FT_Face face = (FT_Face)f.face;
    if (!face || text.empty()) return nullptr;
    std::vector<uint32_t> cps;
    utf8_to_cps(text, cps);

    // measure
    int w = 0, h = f.px + 6;
    for (uint32_t cp : cps) {
        if (FT_Load_Char(face, cp, FT_LOAD_RENDER) != 0) continue;
        FT_GlyphSlot g = face->glyph;
        w += (int)(g->advance.x >> 6);
    }
    if (w <= 0) w = 1;
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!s) return nullptr;
    if (SDL_LockSurface(s) != 0) {
        SDL_FreeSurface(s);
        return nullptr;
    }
    memset(s->pixels, 0, (size_t)s->pitch * (size_t)s->h);

    int penX = 0;
    for (uint32_t cp : cps) {
        if (FT_Load_Char(face, cp, FT_LOAD_RENDER) != 0) continue;
        FT_GlyphSlot g = face->glyph;
        FT_Bitmap& bm = g->bitmap;
        int gx = penX + g->bitmap_left;
        // FT bitmaps are top-down (row 0 = glyph top) and bitmap_top counts
        // UP from the baseline; with y growing downward the glyph top sits at
        // baseline_y - bitmap_top and rows advance downward. Baseline is at
        // 3 + px (surface height = px + 6, 3px margins). Drawing rows with
        // dy = top - row mirrors every glyph vertically.
        int yTop = 3 + f.px - g->bitmap_top;
        for (int row = 0; row < (int)bm.rows; row++) {
            int dy = yTop + row;
            if (dy < 0 || dy >= s->h) continue;
            uint8_t* src = bm.buffer + row * bm.pitch;
            uint32_t* dst = (uint32_t*)((uint8_t*)s->pixels + (size_t)dy * (size_t)s->pitch);
            for (int col = 0; col < (int)bm.width; col++) {
                int dx = gx + (int)col;
                if (dx < 0 || dx >= s->w) continue;
                uint8_t a = bm.pixel_mode == FT_PIXEL_MODE_MONO
                                ? ((src[col / 8] >> (7 - (col % 8))) & 1) * 255
                                : src[col];
                if (a == 0) continue;
                uint32_t* p = &dst[dx];
                uint8_t na = (uint8_t)((a * c.a) / 255);
                *p = ((uint32_t)na << 24) | ((uint32_t)c.r << 16) | ((uint32_t)c.g << 8) | c.b;
            }
        }
        penX += (int)(g->advance.x >> 6);
    }
    SDL_UnlockSurface(s);
    return s;
}

void draw_text(int x, int y, const std::string& text, Font& f, const Color& c, int align = 0) {
    if (!g_textOk || !f.face || text.empty()) return;
    SDL_Surface* s = ft_render(text, f, c);
    if (!s) return;
    SDL_Texture* tex = SDL_CreateTextureFromSurface(g_ren, s);
    if (tex) {
        int w = s->w, h = s->h;
        if (align == 1) x -= w;
        if (align == 2) x -= w / 2;
        SDL_Rect dst{x, y, w, h};
        SDL_RenderCopy(g_ren, tex, nullptr, &dst);
        SDL_DestroyTexture(tex);
    }
    SDL_FreeSurface(s);
}

int text_width(const std::string& text, Font& f) {
    if (!f.face || text.empty()) return 0;
    FT_Face face = (FT_Face)f.face;
    std::vector<uint32_t> cps;
    utf8_to_cps(text, cps);
    int w = 0;
    for (uint32_t cp : cps) {
        if (FT_Load_Char(face, cp, FT_LOAD_NO_BITMAP) != 0) continue;
        w += (int)(face->glyph->advance.x >> 6);
    }
    return w;
}

#endif // GULL_HAVE_SDL2_TTF

int rows_visible() { return (FRAME_H - TOP_H - FOOT_H) / ROW_H; }

void clamp_selection() {
    int n = (int)g_ui.jobs.size();
    if (g_ui.sel >= n) g_ui.sel = n - 1;
    if (g_ui.sel < 0) g_ui.sel = 0;
    int vis = rows_visible();
    if (g_ui.sel < g_ui.scroll) g_ui.scroll = g_ui.sel;
    if (g_ui.sel >= g_ui.scroll + vis) g_ui.scroll = g_ui.sel - vis + 1;
    if (g_ui.scroll < 0) g_ui.scroll = 0;
    if (n == 0) g_ui.scroll = 0;
}

Color state_color(dl::State s) {
    switch (s) {
    case dl::State::Running: return C_ACCENT2;
    case dl::State::Done: return C_OK;
    case dl::State::Failed: return C_ERR;
    case dl::State::Stopped: return C_WARN;
    case dl::State::Installing: return C_ACCENT2;
    case dl::State::Installed: return C_OK;
    case dl::State::InstallFailed: return C_ERR;
    case dl::State::Queued: return C_MUTED;
    }
    return C_MUTED;
}

const char* state_label(dl::State s) {
    switch (s) {
    case dl::State::Running: return "DOWNLOADING";
    case dl::State::Done: return "READY TO INSTALL";
    case dl::State::Failed: return "FAILED";
    case dl::State::Stopped: return "STOPPED - RESUMABLE";
    case dl::State::Installing: return "INSTALLING";
    case dl::State::Installed: return "INSTALLED";
    case dl::State::InstallFailed: return "INSTALL FAILED";
    case dl::State::Queued: return "STARTING";
    }
    return "";
}

void draw_button_hint(int& x, const char* sym, const char* label, const Color& c) {
    // small filled "button" with symbol, then label
    int bw = text_width(sym, g_fSmall) + 18;
    if (bw < 34) bw = 34;
    int bh = 34;
    SDL_Rect r{x, FRAME_H - FOOT_H + 34, bw, bh};
    SDL_SetRenderDrawColor(g_ren, c.r, c.g, c.b, 0xC0);
    SDL_RenderFillRect(g_ren, &r);
    draw_text(x + bw / 2, FRAME_H - FOOT_H + 40, sym, g_fSmall, C_BG, 2);
    x += bw + 10;
    draw_text(x, FRAME_H - FOOT_H + 42, label, g_fSmall, C_TEXT);
    x += text_width(label, g_fSmall) + 34;
}

void render() {
    // background
    fill_rect(0, 0, FRAME_W, FRAME_H, C_BG);
    fill_rect(0, 0, FRAME_W, TOP_H, C_PANEL);

    // top bar
    draw_text(36, 22, "Gull", g_fTitle, C_TEXT);
    int gx = 36 + text_width("Gull", g_fTitle);
    draw_text(gx, 22, "DW", g_fTitle, C_ACCENT);
    draw_text(38, 60, "PS4 Multi-Thread Downloader", g_fSmall, C_MUTED);

    std::string web = "Web remote: http://" + util::html_escape(g_ps4IpStatic) + ":8080";
    draw_text(FRAME_W - 40, 22, web, g_fMeta, C_ACCENT2, 1);
    int thr = THREAD_PRESETS[g_ui.threadPreset];
    std::string thrText = "Y: add with " + std::to_string(thr) + " connections (L1/R1)";
    draw_text(FRAME_W - 40, 58, thrText, g_fSmall, C_MUTED, 1);

    fill_rect(0, TOP_H - 2, FRAME_W, 2, C_LINE);

    // job rows
    int vis = rows_visible();
    for (int row = 0; row < vis; row++) {
        int idx = g_ui.scroll + row;
        if (idx >= (int)g_ui.jobs.size()) break;
        const dl::JobView& j = g_ui.jobs[(size_t)idx];
        int y = TOP_H + 10 + row * ROW_H;

        bool selected = idx == g_ui.sel;
        fill_rect(ROW_X, y, ROW_W, ROW_H - 12, selected ? C_PANEL_SEL : C_PANEL);
        if (selected) {
            fill_rect(ROW_X, y, 6, ROW_H - 12, C_ACCENT);
            SDL_Rect b{ROW_X, y, ROW_W, ROW_H - 12};
            SDL_SetRenderDrawColor(g_ren, C_LINE.r, C_LINE.g, C_LINE.b, 0xFF);
            SDL_RenderDrawRect(g_ren, &b);
        }

        int px = ROW_X + 26;
        int py = y + 14;
        // name (truncate to fit)
        std::string name = j.name;
        int maxNameW = 1180;
        while (!name.empty() && text_width(name, g_fName) > maxNameW) name.pop_back();
        if (name != j.name) name += "...";
        draw_text(px, py, name, g_fName, C_TEXT);

        // state badge
        const char* sl = state_label(j.state);
        Color sc = state_color(j.state);
        int tw = text_width(sl, g_fSmall);
        fill_rect(FRAME_W - 56 - tw - 26, py + 2, tw + 24, 32, sc);
        draw_text(FRAME_W - 56 - tw - 14, py + 6, sl, g_fSmall, C_BG);

        // progress bar
        double frac = 0;
        if (j.state == dl::State::Installing) {
            frac = j.total > 0 ? (double)j.downloaded / 100.0 : 0;
        } else if (j.total > 0) {
            frac = (double)j.downloaded / (double)j.total;
        }
        draw_bar(px, py + 46, 1440, 16, frac, j.state == dl::State::Failed ? C_ERR : C_ACCENT);

        // meta line
        std::string meta;
        if (j.state == dl::State::Installing) {
            meta = util::sprintf_str("install progress %.0f%%  (check PS4 notification center)",
                                     frac * 100.0);
        } else if (j.state == dl::State::Done) {
            meta = util::sprintf_str("%s  complete  -  press X to install",
                                     util::human_size(j.total).c_str());
        } else if (j.state == dl::State::Running) {
            meta = util::sprintf_str("%s / %s  (%.1f%%)   %s   ETA %s   %d conn",
                                     util::human_size(j.downloaded).c_str(),
                                     util::human_size(j.total).c_str(), frac * 100.0,
                                     util::human_speed(j.speedBps).c_str(),
                                     util::human_eta(j.etaSec).c_str(), j.threads);
        } else if (j.state == dl::State::Stopped) {
            meta = util::sprintf_str("%s / %s  stopped  -  press X to resume",
                                     util::human_size(j.downloaded).c_str(),
                                     util::human_size(j.total).c_str());
        } else if (j.state == dl::State::Failed) {
            meta = std::string("error: ") + (j.error.empty() ? "download failed" : j.error);
        } else if (j.state == dl::State::Queued) {
            meta = "connecting...";
        } else if (j.state == dl::State::Installed) {
            meta = std::string("installed from ") + dl::PKG_DIR;
        } else if (j.state == dl::State::InstallFailed) {
            meta = std::string("install failed: ") +
                   (j.error.empty() ? "see log" : j.error);
        }
        draw_text(px, py + 68, meta.substr(0, 220), g_fSmall, j.state == dl::State::Failed ? C_ERR : C_MUTED);

        // per-thread mini bars
        if (j.state == dl::State::Running && !j.workers.empty()) {
            int bx = px;
            int by = py + 90;
            int n = (int)j.workers.size();
            if (n > 16) n = 16;
            for (int wi = 0; wi < n; wi++) {
                const dl::WorkerView& w = j.workers[(size_t)wi];
                double f = w.segTotal > 0 ? (double)w.segDone / (double)w.segTotal : 0;
                Color fc = w.active ? C_ACCENT2 : C_LINE;
                draw_bar(bx, by, 42, 8, f, fc);
                bx += 48;
            }
        }
    }

    if (g_ui.jobs.empty()) {
        draw_text(FRAME_W / 2, TOP_H + 120,
                  "No downloads yet - press Y for keyboard or open the web UI:", g_fMeta, C_MUTED, 2);
        std::string url = "http://" + util::html_escape(g_ps4IpStatic) + ":8080";
        draw_text(FRAME_W / 2, TOP_H + 160, url, g_fMeta, C_ACCENT2, 2);
    }

    // footer hints
    fill_rect(0, FRAME_H - FOOT_H, FRAME_W, FOOT_H, C_PANEL);
    fill_rect(0, FRAME_H - FOOT_H, FRAME_W, 2, C_LINE);
    int hx = 36;
    draw_button_hint(hx, "X", "install / resume", C_OK);
    draw_button_hint(hx, "Y", "add URL", C_WARN);
    draw_button_hint(hx, "SQ", "stop", C_ERR);
    draw_button_hint(hx, "O", "remove", C_MUTED);
    draw_button_hint(hx, "OPTIONS", "exit", C_ACCENT2);

    // IME overlay
    if (ime::busy()) {
        Color dim{0, 0, 0, 150};
        fill_rect(0, 0, FRAME_W, FRAME_H, dim);
        draw_text(FRAME_W / 2, FRAME_H / 2 - 30, "On-screen keyboard open...", g_fTitle, C_TEXT, 2);
        draw_text(FRAME_W / 2, FRAME_H / 2 + 24,
                  "Type or paste the URL on the PS4 keyboard, then choose Go", g_fMeta, C_MUTED, 2);
    }
    if (!g_ui.imeError.empty()) {
        draw_text(FRAME_W / 2, FRAME_H / 2 + 70, "Keyboard error: " + g_ui.imeError, g_fMeta, C_ERR, 2);
    }
    if (!g_ui.lastError.empty()) {
        draw_text(36, FRAME_H - FOOT_H - 40, g_ui.lastError, g_fSmall, C_ERR);
    }
}

void handle_action_button(uint8_t btn) {
    const auto& jobs = g_ui.jobs;
    bool hasSel = g_ui.sel < (int)jobs.size() && g_ui.sel >= 0;

    switch (btn) {
    case BTN_UP:
        g_ui.sel--;
        clamp_selection();
        break;
    case BTN_DOWN:
        g_ui.sel++;
        clamp_selection();
        break;
    case BTN_L1: {
        if (g_ui.threadPreset > 0) g_ui.threadPreset--;
        break;
    }
    case BTN_R1: {
        if (g_ui.threadPreset < 4) g_ui.threadPreset++;
        break;
    }
    case BTN_TRIANGLE: {
        if (ime::busy()) break;
        std::string err;
        if (!ime::open("Add download URL", "", err)) g_ui.imeError = err;
        else g_ui.imeError.clear();
        break;
    }
    case BTN_OPTIONS:
        g_ui.quit = true;
        break;
    case BTN_CROSS: {
        if (!hasSel) break;
        const dl::JobView& j = jobs[(size_t)g_ui.sel];
        std::string err;
        if (j.state == dl::State::Done || j.state == dl::State::InstallFailed) {
            if (!ctx_->dl->install(j.id, err)) g_ui.lastError = err;
            else g_ui.lastError.clear();
        } else if (j.state == dl::State::Stopped || j.state == dl::State::Failed) {
            if (!ctx_->dl->resume(j.id, err)) g_ui.lastError = err;
            else g_ui.lastError.clear();
        }
        break;
    }
    case BTN_SQUARE: {
        if (!hasSel) break;
        const dl::JobView& j = jobs[(size_t)g_ui.sel];
        std::string err;
        if (j.state == dl::State::Running || j.state == dl::State::Queued) {
            if (!ctx_->dl->stop(j.id, err)) g_ui.lastError = err;
        }
        break;
    }
    case BTN_CIRCLE: {
        if (!hasSel) break;
        const dl::JobView& j = jobs[(size_t)g_ui.sel];
        std::string err;
        if (j.state != dl::State::Running && j.state != dl::State::Queued) {
            if (!ctx_->dl->remove(j.id, err)) g_ui.lastError = err;
            else clamp_selection();
        }
        break;
    }
    default:
        break;
    }
}

void poll_ime() {
    if (!ime::busy()) {
        g_ui.imeWasBusy = false;
        return;
    }
    g_ui.imeWasBusy = true;
    std::string url;
    ime::Poll p = ime::poll(url);
    if (p == ime::Poll::Done) {
        if (!url.empty()) {
            std::string err;
            int thr = ctx_->defaultThreads;
            uint64_t id = ctx_->dl->add(url, thr, "", err);
            if (id == 0) g_ui.lastError = err;
            else g_ui.lastError.clear();
        }
    } else if (p == ime::Poll::Error) {
        g_ui.imeError = "dialog error";
    }
}

const char* find_font() {
    static const char* paths[] = {
        "/app0/assets/fonts/DejaVuSans.ttf",
        "/app0/assets/fonts/VeraMono.ttf",
        "/app0/assets/fonts/Bebas-Regular.ttf",
        "/data/gulldw/DejaVuSans.ttf",
    };
    for (const char* p : paths)
        if (util::file_exists(p)) return p;
    return nullptr;
}

bool init_text() {
#ifdef GULL_HAVE_SDL2_TTF
    if (TTF_Init() != 0) {
        LOGE("TTF_Init failed: %s", TTF_GetError());
        return false;
    }
    g_ttfMode = true;
#else
    // load freetype sysmodule (libSceFreeTypeOl) like the OpenOrbis SDL sample
    sceSysmoduleLoadModule(orbis::SYSMODULE_FREETYPE_OL);
    if (FT_Init_FreeType(&g_ftLib) != 0) {
        LOGE("FT_Init_FreeType failed");
        return false;
    }
#endif

    const char* font = find_font();
    if (!font) {
        LOGE("no font found in /app0/assets/fonts/ - text will be unavailable");
        return false;
    }
    bool ok = true;
    ok &= font_init(g_fTitle, font, 44);
    ok &= font_init(g_fName, font, 30);
    ok &= font_init(g_fMeta, font, 26);
    ok &= font_init(g_fSmall, font, 21);
    if (!ok) {
        LOGE("failed to load font faces from %s", font);
        return false;
    }
    g_textOk = true;
    LOGI("text ready (font: %s, %s)", font, g_ttfMode ? "SDL2_ttf" : "FreeType");
    return true;
}

void shutdown_text() {
#ifdef GULL_HAVE_SDL2_TTF
    font_shutdown(g_fTitle);
    font_shutdown(g_fName);
    font_shutdown(g_fMeta);
    font_shutdown(g_fSmall);
    TTF_Quit();
#else
    font_shutdown(g_fTitle);
    font_shutdown(g_fName);
    font_shutdown(g_fMeta);
    font_shutdown(g_fSmall);
    if (g_ftLib) FT_Done_FreeType(g_ftLib);
    g_ftLib = nullptr;
#endif
}

} // namespace

int run(const Ctx& ctx) {
    ctx_ = &ctx;
    g_ps4IpStatic = ctx.ps4Ip.c_str();

    // map the initial defaultThreads to a preset index
    g_ui.threadPreset = 3;
    for (int i = 0; i < 5; i++)
        if (THREAD_PRESETS[i] == ctx.defaultThreads) g_ui.threadPreset = i;

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK) != 0) {
        LOGE("SDL_Init failed: %s", SDL_GetError());
        return 1;
    }

    g_win = SDL_CreateWindow("GullDW", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, FRAME_W,
                             FRAME_H, 0);
    if (!g_win) {
        LOGE("SDL_CreateWindow failed: %s", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    // Accelerated renderer (Piglet GLES via the SDL-PS4 port): the PS4 video
    // drivers expose no window framebuffer, so SDL_GetWindowSurface /
    // SDL_CreateSoftwareRenderer are unavailable - render() draws through
    // g_ren and the loop presents with SDL_RenderPresent.
    g_ren = SDL_CreateRenderer(g_win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!g_ren) {
        LOGW("accelerated renderer failed (%s) - trying any backend", SDL_GetError());
        g_ren = SDL_CreateRenderer(g_win, -1, 0);
    }
    if (!g_ren) {
        LOGE("SDL_CreateRenderer failed: %s", SDL_GetError());
        SDL_DestroyWindow(g_win);
        g_win = nullptr;
        SDL_Quit();
        return 1;
    }

    init_text();

    if (SDL_NumJoysticks() < 1)
        LOGW("no controller detected - connect a DualShock 4");
    SDL_Joystick* joy = nullptr;
    if (SDL_NumJoysticks() >= 1) {
        joy = SDL_JoystickOpen(0);
        if (!joy) LOGW("SDL_JoystickOpen(0) failed: %s", SDL_GetError());
    }

    LOGI("UI loop starting");
    uint32_t lastTick = SDL_GetTicks();
    while (!g_ui.quit) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) g_ui.quit = true;
            if (ev.type == SDL_JOYBUTTONDOWN && ev.jbutton.which == 0)
                handle_action_button(ev.jbutton.button);
        }

        poll_ime();

        g_ui.jobs = ctx.dl->list();
        clamp_selection();

        uint32_t now = SDL_GetTicks();
        uint32_t dt = now - lastTick;
        if (dt < 60) {
            SDL_Delay(60 - dt);
        }
        lastTick = SDL_GetTicks();

        SDL_RenderClear(g_ren);
        render();
        SDL_RenderPresent(g_ren);
        g_ui.frame++;
    }

    if (joy) SDL_JoystickClose(joy);
    shutdown_text();
    if (g_ren) SDL_DestroyRenderer(g_ren);
    SDL_Quit();
    LOGI("UI loop ended");
    return 0;
}

} // namespace ui
