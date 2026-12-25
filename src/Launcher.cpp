// ViblivionEverywhere: a launcher for viblivion (https://github.com/new-coke/viblivion, built on SurDno's
// tes4decomp-public) on Windows, Linux and macOS, in the style of the original game's launcher.
//
//   ViblivionEverywhere [setup_*.exe]          the launcher; given an installer (or one dropped on the window), it
//                                              starts installing it
//   ViblivionEverywhere --update               brings viblivion in the game folder to its latest release
//   ViblivionEverywhere --update-launcher      puts the latest ViblivionEverywhere release in this one's place
//   ViblivionEverywhere --install setup_*.exe [--force]
//   ViblivionEverywhere --check setup_*.exe    tests the installer's files against their checksums
//   ViblivionEverywhere --parts setup_*.exe    checks the .bin parts are beside it
//   ViblivionEverywhere --to-switch CARD       copies the game and viblivion's latest Switch build to an SD card
//   ViblivionEverywhere --sync-saves [--device ID]  makes the saves here and on the connected devices (a Switch card, iPhones,
//                                             iPads, Android), or only that one, the same
//   ViblivionEverywhere --serve-saves          only the save sync server, until Ctrl+C: viblivion-mobile's Sync saves
//                                              finds it on the network. The window runs it too.
//   ViblivionEverywhere --to-ios [--device UDID]  signs and installs viblivion's iOS build on the connected iPhone or
//                                              iPad (the first one, without --device) and copies the game into it
//                                              (macOS with Xcode)
//   ViblivionEverywhere --to-android [--device SERIAL]  installs viblivion's Android build on the connected device and
//                                             copies the game to it, over USB with adb (downloaded if there's none)
//   ViblivionEverywhere --make-ipa [OUT.ipa]   viblivion's latest iOS build with the game inside, for a sideloading
//                                              tool (any computer)
//   ViblivionEverywhere --render out.bmp       draws the window into a file (the tests)
//   --game DIR                                 the game folder, instead of the launcher's own
//
// It sits in the game folder. Each start it brings viblivion there to its latest release (Net.cpp). Its art is the
// original launcher's, read at run time from the player's own OblivionLauncher.exe (its 640x480 background and button
// bitmaps) with LauncherMusic.wav, so none of the game's art is in this repository. Before the game is installed there
// is no such file: the launcher opens as a small dialog with Install from GOG and Exit, which, once the installer is
// picked, unpacks those two files first and then becomes the launcher, where the game itself unpacks. Labels the
// original has no bitmap for are drawn in Uncial Antiqua (tools/get_deps.py), embedded at build time.
#include "GogInstall.h"
#include "Net.h"
#include "SaveServer.h"

#include <SDL.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <SDL_syswm.h>
#include <shobjidl.h>
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "stb_truetype.h"

namespace fs = std::filesystem;

extern "C" const unsigned char kLauncherFont[];
extern "C" const unsigned int kLauncherFontSize;
extern "C" const unsigned char kLauncherIcon[];
extern "C" const unsigned int kLauncherIconSize;

namespace
{
const int kWidth = 640, kHeight = 480;
// The original launcher's colours (its button bitmaps): text, faded text, parchment.
const SDL_Color kInk = {81, 45, 23, 255}, kFaded = {175, 142, 101, 255}, kParchment = {233, 215, 179, 255};
const SDL_Color kCreditInk = {128, 90, 56, 255};
// OblivionLauncher.exe's bitmap resources: background, and Play and Exit as normal, faded and boxed (selected),
// with where the original drew them: one column at x 302, a row every 40 pixels from Play at y 103 to Exit at 342.
const int kBackground = 257, kPlay[3] = {273, 274, 275}, kExit[3] = {266, 267, 268};
const int kColumnX = 302, kPlayY = 103, kExitY = 342;
// The three entries, in the middle of that column at the original's spacing.
const int kRowY[3] = {182, 222, 262};
// The menu's rows: Play and Exit on the original art's rows (142 and 302); the text rows (Install from GOG, Install to
// Switch, Install to iPhone/iPad on a Mac, Install to Android, Sync my saves, Update viblivion) spread evenly from 182 to above Exit.
const int kPlayRowY = 142, kTextRowY = 182, kExitRowY = 302;
// Data Files: its list's rows (kListRows of kListRowH from kListY), and OK and Cancel under it.
const int kListY = 134, kListRowH = 20, kListRows = 8, kListButtonsY = 302;
// The dialog before the game is installed.
const int kDialogWidth = 460, kDialogHeight = 220;
// On every screen of the launcher.
const char kCredit[] = "viblivion by new-coke, built on SurDno's tes4decomp; launcher by sivikee";

std::string GameDir()
{
    char* p = SDL_GetBasePath();
    std::string k = p ? p : "./";
    SDL_free(p);
    while (k.size() > 1 && (k.back() == '/' || k.back() == '\\'))
        k.pop_back();
    return k;
}

bool g_bMute = false;   // no music (--render)

#ifdef _WIN32
std::string Narrow(const wchar_t* apText)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, apText, -1, nullptr, 0, nullptr, nullptr);
    std::string k(n > 0 ? n - 1 : 0, '\0');
    if (n > 1)
        WideCharToMultiByte(CP_UTF8, 0, apText, -1, &k[0], n, nullptr, nullptr);
    return k;
}

// Windows' own file or folder picker; empty when cancelled.
std::string WinPick(bool abFolder, const wchar_t* apTitle, HWND ahOwner)
{
    std::string kOut;
    HRESULT hInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    IFileOpenDialog* pDialog = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pDialog))))
    {
        DWORD uiOptions = 0;
        pDialog->GetOptions(&uiOptions);
        pDialog->SetOptions(uiOptions | FOS_FORCEFILESYSTEM | (abFolder ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST));
        pDialog->SetTitle(apTitle);
        if (!abFolder)
        {
            const COMDLG_FILTERSPEC kTypes[] = {{L"GOG installer (setup_*.exe)", L"*.exe"}, {L"All files", L"*.*"}};
            pDialog->SetFileTypes(2, kTypes);
        }
        IShellItem* pItem = nullptr;
        PWSTR pPath = nullptr;
        if (SUCCEEDED(pDialog->Show(ahOwner)) && SUCCEEDED(pDialog->GetResult(&pItem)) &&
            SUCCEEDED(pItem->GetDisplayName(SIGDN_FILESYSPATH, &pPath)))
        {
            kOut = Narrow(pPath);
            CoTaskMemFree(pPath);
        }
        if (pItem)
            pItem->Release();
        pDialog->Release();
    }
    if (SUCCEEDED(hInit))
        CoUninitialize();
    return kOut;
}
#endif

std::string GameBinary(const std::string& akDir)
{
#ifdef _WIN32
    std::string k = akDir + "\\Oblivion64.exe";
    std::error_code ec;
    return std::filesystem::is_regular_file(std::filesystem::u8path(k), ec) ? k : std::string();
#else
    std::string k = akDir + "/Oblivion64";
    return access(k.c_str(), X_OK) == 0 ? k : std::string();
#endif
}

// --- OblivionLauncher.exe's bitmaps --------------------------------------------------------------------------

uint32_t U32(const std::vector<uint8_t>& d, size_t o) { return o + 4 <= d.size() ? d[o] | d[o + 1] << 8 | d[o + 2] << 16 | (uint32_t)d[o + 3] << 24 : 0; }
uint16_t U16(const std::vector<uint8_t>& d, size_t o) { return o + 2 <= d.size() ? d[o] | d[o + 1] << 8 : 0; }

// RT_BITMAP resources of a PE file, each with a BITMAPFILEHEADER put in front so SDL_LoadBMP reads it.
std::map<int, SDL_Surface*> LoadBitmaps(const std::string& akPath)
{
    std::map<int, SDL_Surface*> kOut;
    FILE* f = fopen(akPath.c_str(), "rb");
    if (!f)
        return kOut;
    std::vector<uint8_t> d;
    uint8_t ac[65536];
    for (size_t n; (n = fread(ac, 1, sizeof(ac), f)) > 0;)
        d.insert(d.end(), ac, ac + n);
    fclose(f);
    if (d.size() < 0x40 || d[0] != 'M' || d[1] != 'Z')
        return kOut;
    uint32_t pe = U32(d, 0x3c);
    if (U32(d, pe) != 0x4550)
        return kOut;
    uint16_t uiSections = U16(d, pe + 6), uiOpt = U16(d, pe + 20);
    size_t opt = pe + 24;
    size_t dirs = opt + (U16(d, opt) == 0x20b ? 112 : 96);
    uint32_t uiResRva = U32(d, dirs + 2 * 8);
    struct Section { uint32_t va, size, raw; };
    std::vector<Section> kSections;
    for (int i = 0; i < uiSections; ++i)
    {
        size_t s = opt + uiOpt + i * 40;
        kSections.push_back({U32(d, s + 12), std::max(U32(d, s + 8), U32(d, s + 16)), U32(d, s + 20)});
    }
    auto Off = [&](uint32_t rva) -> size_t {
        for (const Section& s : kSections)
            if (rva >= s.va && rva < s.va + s.size)
                return rva - s.va + s.raw;
        return 0;
    };
    size_t base = Off(uiResRva);
    if (!base)
        return kOut;
    // Root -> type 2 (RT_BITMAP) -> id -> first language -> data entry.
    auto Entries = [&](size_t dir, auto&& fn) {
        uint16_t n = U16(d, dir + 12) + U16(d, dir + 14);
        for (int i = 0; i < n; ++i)
            fn(U32(d, dir + 16 + i * 8), U32(d, dir + 20 + i * 8));
    };
    Entries(base, [&](uint32_t uiType, uint32_t uiTypeOff) {
        if (uiType != 2 || !(uiTypeOff & 0x80000000))
            return;
        Entries(base + (uiTypeOff & 0x7fffffff), [&](uint32_t uiId, uint32_t uiIdOff) {
            if ((uiId & 0x80000000) || !(uiIdOff & 0x80000000))
                return;
            size_t lang = base + (uiIdOff & 0x7fffffff);
            uint32_t uiData = U32(d, lang + 20);
            if (uiData & 0x80000000)
                return;
            uint32_t uiRva = U32(d, base + uiData), uiSize = U32(d, base + uiData + 4);
            size_t o = Off(uiRva);
            if (!o || o + uiSize > d.size() || uiSize < 40)
                return;
            uint32_t uiHeader = U32(d, o), uiColours = U32(d, o + 32);
            uint16_t uiBpp = U16(d, o + 14);
            if (!uiColours && uiBpp <= 8)
                uiColours = 1u << uiBpp;
            std::vector<uint8_t> kBmp = {'B', 'M'};
            uint32_t uiFile = 14 + uiSize, uiPixels = 14 + uiHeader + uiColours * 4;
            for (uint32_t v : {uiFile, 0u, uiPixels})
                for (int b = 0; b < 4; ++b)
                    kBmp.push_back(v >> (8 * b) & 0xff);
            kBmp.insert(kBmp.end(), d.begin() + o, d.begin() + o + uiSize);
            if (SDL_Surface* s = SDL_LoadBMP_RW(SDL_RWFromConstMem(kBmp.data(), (int)kBmp.size()), 1))
                kOut[(int)uiId] = s;
        });
    });
    return kOut;
}

// --- Text ------------------------------------------------------------------------------------------------------

struct Font
{
    stbtt_fontinfo kInfo;
    bool bOk = false;
    Font() { bOk = stbtt_InitFont(&kInfo, kLauncherFont, stbtt_GetFontOffsetForIndex(kLauncherFont, 0)) != 0; }

    // akText at fPixels high in akColour, as a surface the size of the text (alpha from the glyph coverage).
    SDL_Surface* Render(const std::string& akText, float fPixels, SDL_Color akColour) const
    {
        if (!bOk)
            return nullptr;
        float fScale = stbtt_ScaleForPixelHeight(&kInfo, fPixels);
        int iAscent, iDescent, iGap;
        stbtt_GetFontVMetrics(&kInfo, &iAscent, &iDescent, &iGap);
        int iBase = (int)std::ceil(iAscent * fScale), iHeight = (int)std::ceil((iAscent - iDescent) * fScale) + 2;
        float fWidth = 0;
        for (size_t i = 0; i < akText.size(); ++i)
        {
            int iAdvance, iLsb;
            stbtt_GetCodepointHMetrics(&kInfo, (unsigned char)akText[i], &iAdvance, &iLsb);
            fWidth += iAdvance * fScale;
            if (i + 1 < akText.size())
                fWidth += fScale * stbtt_GetCodepointKernAdvance(&kInfo, (unsigned char)akText[i], (unsigned char)akText[i + 1]);
        }
        int iWidth = (int)std::ceil(fWidth) + 4;
        std::vector<uint8_t> kAlpha((size_t)iWidth * iHeight, 0);
        float x = 1;
        for (size_t i = 0; i < akText.size(); ++i)
        {
            int c = (unsigned char)akText[i], iAdvance, iLsb, x0, y0, x1, y1;
            stbtt_GetCodepointHMetrics(&kInfo, c, &iAdvance, &iLsb);
            stbtt_GetCodepointBitmapBoxSubpixel(&kInfo, c, fScale, fScale, x - std::floor(x), 0, &x0, &y0, &x1, &y1);
            int w = x1 - x0, h = y1 - y0, ox = (int)std::floor(x) + x0, oy = iBase + y0;
            if (w > 0 && h > 0)
            {
                std::vector<uint8_t> kGlyph((size_t)w * h);
                stbtt_MakeCodepointBitmapSubpixel(&kInfo, kGlyph.data(), w, h, w, fScale, fScale, x - std::floor(x), 0, c);
                for (int gy = 0; gy < h; ++gy)
                    for (int gx = 0; gx < w; ++gx)
                    {
                        int px = ox + gx, py = oy + gy;
                        if (px >= 0 && py >= 0 && px < iWidth && py < iHeight)
                        {
                            uint8_t& a = kAlpha[(size_t)py * iWidth + px];
                            a = (uint8_t)std::min(255, a + kGlyph[(size_t)gy * w + gx]);
                        }
                    }
            }
            x += iAdvance * fScale;
            if (i + 1 < akText.size())
                x += fScale * stbtt_GetCodepointKernAdvance(&kInfo, c, (unsigned char)akText[i + 1]);
        }
        SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, iWidth, iHeight, 32, SDL_PIXELFORMAT_RGBA32);
        if (!s)
            return nullptr;
        for (int y = 0; y < iHeight; ++y)
        {
            uint8_t* row = (uint8_t*)s->pixels + y * s->pitch;
            for (int px = 0; px < iWidth; ++px)
            {
                row[px * 4 + 0] = akColour.r;
                row[px * 4 + 1] = akColour.g;
                row[px * 4 + 2] = akColour.b;
                row[px * 4 + 3] = kAlpha[(size_t)y * iWidth + px];
            }
        }
        return s;
    }
};

// --- The loading bar ---------------------------------------------------------------------------------------------
//
// The game's loading bar, which is its skill ribbon: a brass medallion on a wax splash, a tan track with an olive
// edge and a shadow, a red fill and a small gold ring at the fill's end. Painted here in its 218x43 size (none of the
// game's textures are used), at the display's pixel scale.

const int kRibbonWidth = 218, kRibbonHeight = 43;
const float kTrackX0 = 19, kTrackX1 = 211, kTrackY0 = 14, kTrackY1 = 26;   // the fill's area
const int kSliderWidth = 12, kSliderHeight = 23;

struct Rgba { float r, g, b, a; };

float Clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
float Mix(float a, float b, float t) { return a + (b - a) * t; }
Rgba Mix(Rgba a, Rgba b, float t) { return {Mix(a.r, b.r, t), Mix(a.g, b.g, t), Mix(a.b, b.b, t), Mix(a.a, b.a, t)}; }
float Hash(int i)
{
    uint32_t x = (uint32_t)i * 2654435761u;
    x ^= x >> 15;
    x *= 2246822519u;
    x ^= x >> 13;
    return (x & 0xffff) / 65535.f;
}
float Noise(float x)   // smooth 1D value noise, 0..1
{
    int i = (int)std::floor(x);
    float t = x - i;
    t = t * t * (3 - 2 * t);
    return Mix(Hash(i), Hash(i + 1), t);
}

// An RGBA picture in logical units, painted layer by layer with coverage-based antialiasing.
class Canvas
{
public:
    Canvas(int aiWidth, int aiHeight, float afScale)
        : fScale(afScale), w((int)std::ceil(aiWidth * afScale)), h((int)std::ceil(aiHeight * afScale)),
          kPixels((size_t)w * h, Rgba{0, 0, 0, 0})
    {
    }
    // Coverage of a shape at signed distance d (logical units, negative inside).
    float Cover(float d) const { return Clamp01(0.5f - d * fScale); }

    // fn(u, v) gives a colour and its coverage (alpha) at the logical point (u, v), laid over what is there.
    template <class Fn> void Paint(Fn fn)
    {
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
            {
                Rgba c = fn((x + 0.5f) / fScale, (y + 0.5f) / fScale);
                if (c.a <= 0)
                    continue;
                Rgba& d = kPixels[(size_t)y * w + x];
                float a = c.a + d.a * (1 - c.a);
                d = {(c.r * c.a + d.r * d.a * (1 - c.a)) / a, (c.g * c.a + d.g * d.a * (1 - c.a)) / a,
                     (c.b * c.a + d.b * d.a * (1 - c.a)) / a, a};
            }
    }

    SDL_Texture* Upload(SDL_Renderer* apRenderer) const
    {
        SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_RGBA32);
        if (!s)
            return nullptr;
        for (int y = 0; y < h; ++y)
        {
            uint8_t* row = (uint8_t*)s->pixels + y * s->pitch;
            for (int x = 0; x < w; ++x)
            {
                const Rgba& c = kPixels[(size_t)y * w + x];
                row[x * 4 + 0] = (uint8_t)std::lround(Clamp01(c.r / 255) * 255);
                row[x * 4 + 1] = (uint8_t)std::lround(Clamp01(c.g / 255) * 255);
                row[x * 4 + 2] = (uint8_t)std::lround(Clamp01(c.b / 255) * 255);
                row[x * 4 + 3] = (uint8_t)std::lround(Clamp01(c.a) * 255);
            }
        }
        SDL_Texture* t = SDL_CreateTextureFromSurface(apRenderer, s);
        if (t)
            SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
        SDL_FreeSurface(s);
        return t;
    }

    const float fScale;
    const int w, h;

private:
    std::vector<Rgba> kPixels;
};

float Box(float u, float v, float x0, float y0, float x1, float y1)   // signed distance to a rectangle
{
    float dx = std::max(x0 - u, u - x1), dy = std::max(y0 - v, v - y1);
    return dx > 0 && dy > 0 ? std::sqrt(dx * dx + dy * dy) : std::max(dx, dy);
}
float Ellipse(float u, float v, float cx, float cy, float rx, float ry)
{
    float x = (u - cx) / rx, y = (v - cy) / ry;
    return (std::sqrt(x * x + y * y) - 1) * std::min(rx, ry);
}

const float kMedallionX = 14.f, kMedallionY = 20.f, kMedallionRx = 10.5f, kMedallionRy = 8.3f;

// The empty ribbon: splash, shadow and track.
SDL_Texture* PaintTrack(SDL_Renderer* apRenderer, float afScale)
{
    Canvas c(kRibbonWidth, kRibbonHeight, afScale);
    const float mx = kMedallionX, my = kMedallionY;
    // The wax splash behind the medallion: a ragged blob and a few drops.
    c.Paint([&](float u, float v) {
        float sx = mx - 1, sy = my + 2.5f;   // a little below and left of the medallion
        float a = std::atan2(v - sy, u - sx), d = std::hypot(u - sx, (v - sy) * 0.85f);
        float r = 12.5f + 2.2f * std::sin(5 * a + 0.7f) + 1.4f * std::sin(11 * a + 2.f) + 0.8f * std::sin(17 * a);
        float k = c.Cover(d - r);
        static const float kDrops[][3] = {{2.5f, 11, 1.4f}, {25.5f, 33, 1.7f}, {6, 38, 1.2f}, {21, 6.5f, 1.2f},
                                          {1.2f, 28, 1.0f}, {17, 40, 0.9f}, {27, 29, 0.8f}};
        for (const auto& p : kDrops)
            k = std::max(k, c.Cover(std::hypot(u - p[0], v - p[1]) - p[2]));
        float n = Noise(u * 0.9f + 3) * Noise(v * 0.8f + 11);
        return Rgba{Mix(150, 182, n), Mix(80, 110, n), Mix(62, 88, n), k * (0.62f + 0.3f * n)};
    });
    // The shadow under the track, fading downwards and towards its right end.
    c.Paint([&](float u, float v) {
        float t = Clamp01((v - kTrackY1 - 0.5f) / 5.5f), e = Clamp01((206 - u) / 40) * Clamp01((u - 22) / 4);
        return Rgba{70, 34, 24, v > kTrackY1 ? 0.5f * (1 - t) * (1 - t) * e : 0};
    });
    // The track: an olive edge, then tan with lighter streaks.
    c.Paint([&](float u, float v) {
        return Rgba{120, 110, 72, c.Cover(Box(u, v, kTrackX0 - 1, kTrackY0 - 1, kTrackX1 + 1, kTrackY1 + 1))};
    });
    c.Paint([&](float u, float v) {
        float t = 0.35f + 0.45f * Noise(u * 0.06f + 5) + 0.2f * Noise(u * 0.25f + 40);
        Rgba k = Mix(Rgba{184, 156, 100, 1}, Rgba{244, 224, 162, 1}, Clamp01(t));
        if (v < kTrackY0 + 1.2f)
            k = Mix(k, Rgba{150, 134, 92, 1}, 0.6f);   // the edge's inner lip
        else if (v > kTrackY1 - 1.5f)
            k = Mix(k, Rgba{160, 138, 90, 1}, 0.5f);
        k.a = c.Cover(Box(u, v, kTrackX0, kTrackY0, kTrackX1, kTrackY1));
        return k;
    });
    return c.Upload(apRenderer);
}

// The medallion at the track's start, over the fill: a dark rim, a brass disc lit from the top left, an amber stone.
SDL_Texture* PaintMedallion(SDL_Renderer* apRenderer, float afScale)
{
    Canvas c(kRibbonWidth, kRibbonHeight, afScale);
    const float mx = kMedallionX, my = kMedallionY;
    const float rx = kMedallionRx, ry = kMedallionRy;
    c.Paint([&](float u, float v) { return Rgba{52, 34, 10, c.Cover(Ellipse(u, v, mx, my, rx + 1, ry + 1))}; });
    c.Paint([&](float u, float v) {
        float l = Clamp01(0.5f - ((u - mx) * 0.6f + (v - my) * 0.8f) / 18);
        Rgba k = Mix(Rgba{165, 110, 34, 1}, Rgba{252, 220, 128, 1}, l);
        k.a = c.Cover(Ellipse(u, v, mx, my, rx, ry));
        return k;
    });
    c.Paint([&](float u, float v) { return Rgba{96, 52, 10, c.Cover(Ellipse(u, v, mx, my, 7.4f, 5.0f))}; });
    c.Paint([&](float u, float v) {
        float l = Clamp01(0.75f - (v - my + 4) / 9);
        Rgba k = Mix(Rgba{160, 84, 16, 1}, Rgba{238, 160, 46, 1}, l);
        k.a = c.Cover(Ellipse(u, v, mx, my, 6.3f, 4.0f));
        return k;
    });
    c.Paint([&](float u, float v) {   // the stone's glint
        return Rgba{255, 236, 190, 0.8f * c.Cover(Ellipse(u, v, mx - 2.2f, my - 1.8f, 2.2f, 1.0f))};
    });
    return c.Upload(apRenderer);
}

// The red fill, the full length of the track; drawn cropped to the progress.
SDL_Texture* PaintFill(SDL_Renderer* apRenderer, float afScale)
{
    Canvas c(kRibbonWidth, kRibbonHeight, afScale);
    c.Paint([&](float u, float v) {
        float t = Clamp01((v - kTrackY0) / (kTrackY1 - kTrackY0));
        Rgba k = Mix(Rgba{224, 92, 80, 1}, Rgba{148, 40, 36, 1}, t);
        if (v > kTrackY0 + 6.5f && v < kTrackY0 + 8.5f)
            k = Mix(k, Rgba{120, 30, 28, 1}, 0.25f);   // the ribbon's darker band
        float n = 0.9f + 0.2f * Noise(u * 0.18f + 7);
        k = {k.r * n, k.g * n, k.b * n, c.Cover(Box(u, v, kTrackX0, kTrackY0, kTrackX1, kTrackY1))};
        return k;
    });
    return c.Upload(apRenderer);
}

// The gold ring at the fill's end.
SDL_Texture* PaintSlider(SDL_Renderer* apRenderer, float afScale)
{
    Canvas c(kSliderWidth, kSliderHeight, afScale);
    c.Paint([&](float u, float v) { return Rgba{30, 18, 6, c.Cover(Box(u, v, 3, 1.5f, 9, 21.5f) - 1)}; });
    c.Paint([&](float u, float v) {
        float t = Clamp01((v - 2) / 19);
        Rgba k = t < 0.25f ? Mix(Rgba{255, 246, 214, 1}, Rgba{246, 176, 60, 1}, t / 0.25f)
                           : Mix(Rgba{236, 150, 40, 1}, Rgba{110, 54, 10, 1}, (t - 0.25f) / 0.75f);
        if (std::fabs(v - 11.5f) < 0.8f || std::fabs(v - 15.5f) < 0.8f)
            k = Mix(k, Rgba{40, 22, 6, 1}, 0.7f);   // the ring's grooves
        float side = std::fabs(u - 6) / 2.6f;
        k = Mix(k, Rgba{60, 32, 8, 1}, Clamp01(side * side * 0.6f));
        k.a = c.Cover(Box(u, v, 4, 2.5f, 8, 20.5f) - 0.5f);
        return k;
    });
    return c.Upload(apRenderer);
}

// --- Window ----------------------------------------------------------------------------------------------------

struct Texture
{
    SDL_Texture* p = nullptr;
    int w = 0, h = 0;   // in pixels of the texture
    void Reset()
    {
        if (p)
            SDL_DestroyTexture(p);
        p = nullptr;
        w = h = 0;
    }
};

enum class Action { Play, Install, Switch, Ios, Ipa, Android, DataFiles, Sync, Update, Exit, Cancel, Toggle, Save, Close };

struct Button
{
    Action eAction;
    std::string kLabel;
    const int* pBitmaps;   // the original's normal, faded and boxed bitmaps, or null to draw kLabel
    SDL_Rect kRect;        // logical 640x480 coordinates
    bool bEnabled = true;
    int iIndex = -1;       // Toggle: the plugin's place in the list
};

class Launcher
{
public:
    explicit Launcher(SDL_Renderer* apRenderer, float afScale) : pRenderer(apRenderer), fScale(afScale) {}
    ~Launcher()
    {
        if (kWorker.joinable())
        {
            kJob.Cancel();
            kWorker.join();
        }
        if (kSelfCheck.joinable())
        {
            kSelfJob.Cancel();
            kSelfCheck.join();
        }
        DropArt();
        kTrack.Reset();
        kFill.Reset();
        kMedallion.Reset();
        kSlider.Reset();
        for (auto& kv : kText)
            kv.second.Reset();
        if (uiAudio)
            SDL_CloseAudioDevice(uiAudio);
        if (pMusic)
            SDL_FreeWAV(pMusic);
        RemoveTemp();
    }

    std::string kGame = GameDir();
    bool bQuit = false;
    std::string kLaunch;   // Oblivion64 to start once the window is gone
    std::string kRelaunch;   // the launcher itself, just updated, to start once the window is gone

    // Serves this computer's saves to viblivion-mobile while the launcher is open, once there is a game.
    void ServeSaves()
    {
        if (pSaveServer || bNoSaveServer || !bHaveGame)
            return;
        try
        {
            pSaveServer.reset(new ve::SaveServer(kGame));
            printf("save sync: on port %d\n", pSaveServer->Port());
        }
        catch (const std::exception& e)
        {
            bNoSaveServer = true;   // once is enough
            printf("%s\n", e.what());
        }
    }

    // abUpdate: bring viblivion to its latest release now.
    void Start(bool abUpdate)
    {
        LoadArt(kGame);
        StartMusic(kGame);
        std::string kHave = ve::InstalledVersion(kGame);
        kStatus = kHave.empty() ? std::string() : "viblivion " + kHave;
        ve::CleanUpLauncherUpdate(ve::LauncherPath());
        if (abUpdate && !ve::Platform().empty())
            BeginUpdate();
        // A newer launcher? Asked behind the menu; Update() offers it once the menu is free. Release builds only.
        if (abUpdate && !ve::Platform().empty() && ve::IsNewerLauncher("v999999", ve::LauncherVersion()))
            kSelfCheck = std::thread([this] {
                try
                {
                    kSelfLatest = ve::LatestLauncher(kSelfJob);
                }
                catch (const std::exception& e)
                {
                    printf("launcher update check: %s\n", e.what());
                }
                bSelfChecked = true;
            });
        Layout();
    }

    void StartInstall(const std::string& akInstaller) { BeginInstall(akInstaller); }
    void OpenDataFiles() { Activate({Action::DataFiles, "", nullptr, {0, 0, 0, 0}}); }

    // The dialog until there is a game or OblivionLauncher.exe's art, then the launcher (on a plain frame when the
    // game came without that file).
    bool Dialog() const { return kArt.count(kBackground) == 0 && !bHaveGame; }
    int Width() const { return Dialog() ? kDialogWidth : kWidth; }
    int Height() const { return Dialog() ? kDialogHeight : kHeight; }

    // A job whose progress the window shows; a quick update check runs behind the menu instead.
    bool Busy() const { return eState == State::Working && (eJob != Job::Update || kJob.bLong || bUpdateShown); }
    bool Checking() const { return eState == State::Working && !Busy(); }
    // On Windows GOG's installer runs as administrator, out of the launcher's reach: its own window has Cancel.
    bool CanCancel() const
    {
#ifdef _WIN32
        if (eJob == Job::Gog)
            return false;
#endif
        return !kJob.bCancel;
    }

    void Layout()
    {
        kButtons.clear();
        const bool bArt = kArt.count(kBackground) != 0;
        const bool bFree = !Checking();
        bLaidOutBusy = Busy();
        bHaveGame = gog::IsGameFolder(kGame);
        Resize();
        if (Dialog())
        {
            if (Busy())
                kButtons.push_back({Action::Cancel, "Cancel", nullptr, {150, 142, 160, 40}, CanCancel()});
            else
            {
                kButtons.push_back({Action::Install, "Install from GOG", nullptr, {20, 118, 250, 40}, bFree});
                kButtons.push_back({Action::Exit, "Exit", nullptr, {290, 118, 150, 40}, true});
            }
        }
        else if (Busy())
            kButtons.push_back({Action::Cancel, "Cancel", nullptr, {kColumnX, kRowY[2] + 40, 250, 40}, CanCancel()});
        else if (bDataFiles)
        {
            for (int i = iTop; i < (int)kPlugins.size() && i < iTop + kListRows; ++i)
                kButtons.push_back({Action::Toggle, kPlugins[i].kName, nullptr,
                                    {kColumnX, kListY + (i - iTop) * kListRowH, 250, kListRowH}, true, i});
            kButtons.push_back({Action::Save, "OK", nullptr, {kColumnX, kListButtonsY, 120, 34}, true});
            kButtons.push_back({Action::Close, "Cancel", nullptr, {kColumnX + 130, kListButtonsY, 120, 34}, true});
        }
        else
        {
            bool bGame = gog::IsGameFolder(kGame);
            bool bPlayable = bGame && !GameBinary(kGame).empty();
            kButtons.push_back({Action::Play, "Play", bArt ? kPlay : nullptr, {kColumnX, kPlayRowY, 250, 40}, bPlayable && bFree});
            struct Row { Action eAction; std::string kLabel; bool bEnabled; };
            std::vector<Row> kRows = {{Action::Install, bGame ? "Reinstall from GOG" : "Install from GOG", bFree},
                                      {Action::Switch, "Install to Switch", bGame && bFree}};
#ifdef __APPLE__
            // Only a Mac with Xcode can sign and install on an iPhone or iPad (it can make the .ipa too).
            kRows.push_back({Action::Ios, "Install to iPhone/iPad", bGame && bFree});
#else
            kRows.push_back({Action::Ipa, "Make an iPhone/iPad .ipa", bGame && bFree});
#endif
            kRows.push_back({Action::Android, "Install to Android", bGame && bFree});
            kRows.push_back({Action::DataFiles, "Data Files", bGame && bFree});
            kRows.push_back({Action::Sync, "Sync my saves", bGame && bFree});
            kRows.push_back({Action::Update, "Update viblivion", bFree && !ve::Platform().empty()});
            const int iStep = (kExitRowY - kTextRowY) / (int)kRows.size();
            for (size_t i = 0; i < kRows.size(); ++i)
                kButtons.push_back({kRows[i].eAction, kRows[i].kLabel, nullptr,
                                    {kColumnX, kTextRowY + (int)i * iStep, 250, iStep}, kRows[i].bEnabled});
            kButtons.push_back({Action::Exit, "Exit", bArt ? kExit : nullptr, {kColumnX, kExitRowY, 250, 40}, true});
        }
        if (iSelected < 0 || iSelected >= (int)kButtons.size() || !kButtons[iSelected].bEnabled)
            iSelected = FirstEnabled(0, 1);
    }

    void Draw()
    {
        SDL_SetRenderDrawColor(pRenderer, kParchment.r, kParchment.g, kParchment.b, 255);
        SDL_RenderClear(pRenderer);
        if (Dialog())
            DrawDialog();
        else
        {
            if (kArt.count(kBackground))
                Blit(Art(kBackground), {0, 0, kWidth, kHeight});
            else
                DrawPlainFrame();
            if (Busy())
                DrawProgress(427, kRowY[0] - 8, 427 - kRibbonWidth / 2, kRowY[1] - 10);
            else if (bDataFiles)
                DrawDataFiles();
            else
            {
                // One line under the menu: what just happened, else the viblivion version.
                if (!kNote.empty())
                    DrawText(kNote, 15, kInk, 427, kExitRowY + 46, true);
                else if (std::string kLine = Checking() ? "Checking for the latest viblivion..." : kStatus; !kLine.empty())
                    DrawText(kLine, 13, kFaded, 427, kExitRowY + 48, true);
                if (pSaveServer)
                    DrawText("Save sync is on for viblivion-mobile", 12, kFaded, 427, kExitRowY + 66, true);
            }
            DrawText(kCredit, 13, kCreditInk, kWidth / 2, 386, true);
        }
        for (size_t i = 0; i < kButtons.size(); ++i)
            DrawButton(kButtons[i], (int)i == iSelected);
        SDL_RenderPresent(pRenderer);
    }

    void Update()
    {
        for (const std::string& s : kJob.TakeLog())
            printf("%s\n", s.c_str());
        // The worker pulled the art out of the installer; the dialog stays a moment so "Unpacking the launcher" can
        // be read (it takes well under a second).
        if (bArtReady && SDL_GetTicks() - uiInstallStart >= 1200 && bArtReady.exchange(false))
        {
            bUnpackingArt = false;
            LoadArt(kTemp);
            StartMusic(kTemp);
            Layout();
        }
        if (pSaveServer)
        {
            ve::SaveServer::Request kRequest;
            if (eState == State::Menu && pSaveServer->TakeRequest(kRequest))
                pSaveServer->Answer(kRequest.kKey, AskAllow(kRequest));
            for (std::string k; pSaveServer->TakeNews(k);)
                kNote = k;
        }
        if (bSelfChecked && !bSelfOffered && eState == State::Menu)
        {
            bSelfOffered = true;
            kSelfCheck.join();
            if (ve::IsNewerLauncher(kSelfLatest, ve::LauncherVersion()))
                OfferLauncherUpdate();
        }
        if (eState == State::Working && !bWorkerDone && Busy() != bLaidOutBusy)
            Layout();   // the update check found a newer viblivion and is downloading it
        if (eState == State::Working && bWorkerDone && eJob != Job::Gog)
        {
            kWorker.join();
            eState = State::Menu;
            bWorkerDone = false;
            FinishJob();
            Layout();
            iSelected = FirstEnabled(0, 1);
        }
        if (eState == State::Working && bWorkerDone)
        {
            kWorker.join();
            eState = State::Menu;
            bUnpackingArt = false;
            bWorkerDone = false;
            if (kError.empty())
            {
                kNote = GameBinary(kGame).empty() ? "Installed. viblivion downloads when you're online."
                                                  : "Oblivion is installed.";
                if (!kArt.count(kBackground))
                    LoadArt(kGame);
                RemoveTemp();
            }
            else if (kError != "Cancelled")
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Installing failed", kError.c_str(), pWindow);
            else
                kNote = "Cancelled.";
            Layout();
            iSelected = FirstEnabled(0, 1);
        }
    }

    void Event(const SDL_Event& e)
    {
        switch (e.type)
        {
        case SDL_QUIT:
            bQuit = true;
            break;
        case SDL_MOUSEMOTION:
            if (int i = HitButton(e.motion.x, e.motion.y); i >= 0)
                iSelected = i;
            break;
        case SDL_MOUSEBUTTONUP:
            if (e.button.button == SDL_BUTTON_LEFT)
                if (int i = HitButton(e.button.x, e.button.y); i >= 0)
                    Activate(kButtons[i]);
            break;
        case SDL_MOUSEWHEEL:
            if (bDataFiles && e.wheel.y)
                Scroll(e.wheel.y > 0 ? -1 : 1);
            break;
        case SDL_KEYDOWN:
            switch (e.key.keysym.sym)
            {
            case SDLK_UP: Move(-1); break;
            case SDLK_DOWN:
            case SDLK_TAB: Move(1); break;
            case SDLK_RETURN:
            case SDLK_KP_ENTER:
            case SDLK_SPACE: ActivateSelected(); break;
            case SDLK_ESCAPE: Back(); break;
            default: break;
            }
            break;
        case SDL_CONTROLLERDEVICEADDED:
            SDL_GameControllerOpen(e.cdevice.which);
            break;
        case SDL_CONTROLLERBUTTONDOWN:
            switch (e.cbutton.button)
            {
            case SDL_CONTROLLER_BUTTON_DPAD_UP: Move(-1); break;
            case SDL_CONTROLLER_BUTTON_DPAD_DOWN: Move(1); break;
            case SDL_CONTROLLER_BUTTON_A: ActivateSelected(); break;
            case SDL_CONTROLLER_BUTTON_B: Back(); break;
            default: break;
            }
            break;
        case SDL_DROPFILE:
            if (e.drop.file)
            {
                if (eState == State::Menu)
                    BeginInstall(e.drop.file);
                SDL_free(e.drop.file);
            }
            break;
        default:
            break;
        }
    }

    // Window drag: anywhere but a button moves the borderless window, as the original's frame does.
    static SDL_HitTestResult HitTest(SDL_Window*, const SDL_Point* p, void* user)
    {
        return static_cast<Launcher*>(user)->HitButton(p->x, p->y) >= 0 ? SDL_HITTEST_NORMAL : SDL_HITTEST_DRAGGABLE;
    }

    SDL_Window* pWindow = nullptr;

private:
    enum class State { Menu, Working };
    SDL_Renderer* pRenderer;
    float fScale;
    std::map<int, Texture> kArt;
    std::map<std::string, Texture> kText;
    std::vector<Button> kButtons;
    int iSelected = 0;
    State eState = State::Menu;
    int iShownWidth = 0, iShownHeight = 0;
    enum class Job { Gog, Update, Switch, Ios, Ipa, Android, SyncLook, Sync, Launcher } eJob = Job::Gog;
    // The launcher's own update check (Start): its thread, the latest release's tag once bSelfChecked, and whether
    // the player was asked.
    std::thread kSelfCheck;
    gog::Job kSelfJob;
    std::unique_ptr<ve::SaveServer> pSaveServer;   // ServeSaves
    bool bNoSaveServer = getenv("VIBLIVION_NO_SAVE_SERVER") != nullptr;
    std::atomic<bool> bSelfChecked{false};
    std::string kSelfLatest, kLauncherTag;
    bool bSelfOffered = false;
    ve::SyncDevices kSyncDevices;   // what Sync my saves found connected
    std::string kSyncReport;   // what Sync my saves did
    std::string kIosTag;   // the iOS build Install to iPhone put on the device
    std::string kAndroidTag;       // the Android build Install to Android put on the device
    bool bAndroidKeptGame = false;   // the game was there already
    std::string kIpa;      // the .ipa Make an iPhone/iPad .ipa wrote
    bool bDataFiles = false;           // the Data Files list is up
    std::vector<ve::Plugin> kPlugins;  // ...its plugins, as the player is setting them
    int iTop = 0;                      // ...the first one shown
    bool bIosKeptGame = false;   // ...as an update: the game was there already
    std::string kStatus, kWarning;   // the viblivion version line; the Switch copy's warning
    bool bUpdated = false, bLaidOutBusy = false, bHaveGame = false, bUpdateShown = false;
    Texture kTrack, kFill, kMedallion, kSlider;   // the loading bar, painted on first use
    Uint32 uiInstallStart = 0;
    std::string kNote, kError, kTemp;
    gog::Job kJob;
    std::thread kWorker;
    std::atomic<bool> bWorkerDone{false}, bArtReady{false};
    std::atomic<bool> bUnpackingArt{false};   // the dialog's step: OblivionLauncher.exe out of the installer
    SDL_AudioDeviceID uiAudio = 0;
    Uint8* pMusic = nullptr;
    Uint32 uiMusicLen = 0;

    const Texture& Art(int iId) { return kArt[iId]; }

    void DropArt()
    {
        for (auto& kv : kArt)
            kv.second.Reset();
        kArt.clear();
    }

    void LoadArt(const std::string& akDir)
    {
        std::string kExe = gog::Child(akDir, "OblivionLauncher.exe");
        if (kExe.empty())
            return;
        std::map<int, SDL_Surface*> kBitmaps = LoadBitmaps(kExe);
        if (!kBitmaps.count(kBackground))
        {
            for (auto& kv : kBitmaps)
                SDL_FreeSurface(kv.second);
            return;
        }
        DropArt();
        // The button bitmaps carry the parchment from where the original drew them; keep only what differs from the
        // background there, so the lettering sits on the parchment wherever this launcher puts it.
        SDL_Surface* pBack = SDL_ConvertSurfaceFormat(kBitmaps[kBackground], SDL_PIXELFORMAT_RGBA32, 0);
        for (const auto& kSet : {std::make_pair(kPlay, kPlayY), std::make_pair(kExit, kExitY)})
            for (int i = 0; i < 3; ++i)
                if (kBitmaps.count(kSet.first[i]) && pBack)
                {
                    SDL_Surface*& s = kBitmaps[kSet.first[i]];
                    SDL_Surface* m = SDL_ConvertSurfaceFormat(s, SDL_PIXELFORMAT_RGBA32, 0);
                    SDL_FreeSurface(s);
                    s = m;
                    if (m)
                        Matte(m, pBack, kColumnX, kSet.second);
                }
        SDL_FreeSurface(pBack);
        for (auto& kv : kBitmaps)
        {
            Texture t;
            t.p = SDL_CreateTextureFromSurface(pRenderer, kv.second);
            if (t.p)
                SDL_SetTextureBlendMode(t.p, kv.first == kBackground ? SDL_BLENDMODE_NONE : SDL_BLENDMODE_BLEND);
            t.w = kv.second->w;
            t.h = kv.second->h;
            SDL_FreeSurface(kv.second);
            if (t.p)
                kArt[kv.first] = t;
        }
    }

    static void Matte(SDL_Surface* s, SDL_Surface* back, int x0, int y0)
    {
        for (int y = 0; y < s->h; ++y)
        {
            uint8_t* p = (uint8_t*)s->pixels + y * s->pitch;
            const uint8_t* b = (const uint8_t*)back->pixels + std::min(back->h - 1, y0 + y) * back->pitch;
            for (int x = 0; x < s->w; ++x)
            {
                const uint8_t* q = b + std::min(back->w - 1, x0 + x) * 4;
                int d = std::max({std::abs(p[x * 4] - q[0]), std::abs(p[x * 4 + 1] - q[1]), std::abs(p[x * 4 + 2] - q[2])});
                p[x * 4 + 3] = (uint8_t)std::min(255, d * 255 / 40);
            }
        }
    }

    void StartMusic(const std::string& akDir)
    {
        if (uiAudio || g_bMute || getenv("VIBLIVION_LAUNCHER_MUTE"))
            return;
        std::string kWav = gog::Child(akDir, "LauncherMusic.wav");
        SDL_AudioSpec kSpec;
        if (kWav.empty() || !SDL_LoadWAV(kWav.c_str(), &kSpec, &pMusic, &uiMusicLen))
            return;
        uiAudio = SDL_OpenAudioDevice(nullptr, 0, &kSpec, nullptr, 0);
        if (!uiAudio)
            return;
        SDL_QueueAudio(uiAudio, pMusic, uiMusicLen);
        SDL_PauseAudioDevice(uiAudio, 0);
    }

public:
    void LoopMusic()
    {
        if (uiAudio && SDL_GetQueuedAudioSize(uiAudio) == 0)
            SDL_QueueAudio(uiAudio, pMusic, uiMusicLen);
    }

private:
    void RemoveTemp()
    {
        if (kTemp.empty())
            return;
        std::error_code ec;
        fs::remove_all(kTemp, ec);
        kTemp.clear();
    }

    void Blit(const Texture& t, SDL_Rect r)
    {
        if (t.p)
            SDL_RenderCopy(pRenderer, t.p, nullptr, &r);
    }

    // Text at fPx logical pixels, rendered at the display's scale; centred on x when abCentre, else from x.
    void DrawText(const std::string& akText, float fPx, SDL_Color c, int x, int y, bool abCentre)
    {
        char acKey[64];
        snprintf(acKey, sizeof(acKey), "|%.1f|%02x%02x%02x", fPx, c.r, c.g, c.b);
        std::string kKey = akText + acKey;
        Texture& t = kText[kKey];
        if (!t.p)
        {
            static const Font s_kFont;
            SDL_Surface* s = s_kFont.Render(akText, fPx * fScale, c);
            if (!s)
                return;
            t.p = SDL_CreateTextureFromSurface(pRenderer, s);
            SDL_SetTextureBlendMode(t.p, SDL_BLENDMODE_BLEND);
            t.w = s->w;
            t.h = s->h;
            SDL_FreeSurface(s);
        }
        int w = (int)std::lround(t.w / fScale), h = (int)std::lround(t.h / fScale);
        Blit(t, {abCentre ? x - w / 2 : x, y, w, h});
    }

    void Fill(SDL_Rect r, SDL_Color c)
    {
        SDL_SetRenderDrawColor(pRenderer, c.r, c.g, c.b, c.a);
        SDL_RenderFillRect(pRenderer, &r);
    }

    // The launcher for a game without OblivionLauncher.exe: parchment in a leather-brown frame.
    void DrawPlainFrame()
    {
        Fill({0, 0, kWidth, kHeight}, {92, 58, 30, 255});
        Fill({8, 8, kWidth - 16, kHeight - 16}, {121, 79, 43, 255});
        Fill({40, 40, kWidth - 80, kHeight - 80}, {81, 45, 23, 255});
        Fill({43, 43, kWidth - 86, kHeight - 86}, kParchment);
        DrawText("Oblivion", 46, kInk, 175, 190, true);
    }

    // Before the game (and its OblivionLauncher.exe) is in: parchment with a thin dark edge.
    void DrawDialog()
    {
        Fill({0, 0, kDialogWidth, kDialogHeight}, {81, 45, 23, 255});
        Fill({2, 2, kDialogWidth - 4, kDialogHeight - 4}, kParchment);
        DrawText(kCredit, 12, kCreditInk, kDialogWidth / 2, kDialogHeight - 26, true);
        if (Busy())
        {
            DrawProgress(kDialogWidth / 2, 30, (kDialogWidth - kRibbonWidth) / 2, 64,
                         bUnpackingArt ? "Unpacking the launcher..." : nullptr);
            return;
        }
        DrawText("Oblivion is not installed here", 24, kInk, kDialogWidth / 2, 30, true);
        std::string kLine = Checking()        ? "Checking for the latest viblivion..."
                            : !kNote.empty()  ? kNote
                                              : "Install it from GOG's offline installer.";
        DrawText(kLine, 15, kFaded, kDialogWidth / 2, 70, true);
    }

    // The window's size follows the mode: the dialog, or the launcher at the original's 640x480.
    void Resize()
    {
        if (iShownWidth == Width() && iShownHeight == Height())
            return;
        iShownWidth = Width();
        iShownHeight = Height();
        if (!pWindow)
            return;
        SDL_SetWindowSize(pWindow, iShownWidth, iShownHeight);
        SDL_SetWindowPosition(pWindow, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
        SDL_RenderSetLogicalSize(pRenderer, iShownWidth, iShownHeight);
    }

    // The original's boxed (selected) look: a white box with a thin top edge, a dark border and a brown shadow.
    void DrawBox(int cx, int cy, int w, int h)
    {
        SDL_Rect r = {cx - w / 2, cy - h / 2, w, h};
        Fill({r.x + 2, r.y + 2, r.w, r.h}, {152, 129, 91, 255});
        Fill({r.x, r.y, r.w, r.h}, {62, 41, 14, 255});
        Fill({r.x + 1, r.y + 1, r.w - 2, r.h - 3}, {255, 255, 255, 255});
        Fill({r.x + 1, r.y, r.w - 2, 1}, {147, 124, 93, 255});
    }

    static bool IsMainMaster(const std::string& akName)
    {
        std::string k = akName;
        std::transform(k.begin(), k.end(), k.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        return k == "oblivion.esm";   // the game itself: always on
    }

    void CloseDataFiles()
    {
        bDataFiles = false;
        kPlugins.clear();
        Layout();
        iSelected = FirstEnabled(0, 1);
        for (size_t i = 0; i < kButtons.size(); ++i)   // back on Data Files in the menu
            if (kButtons[i].eAction == Action::DataFiles)
                iSelected = (int)i;
    }

    // Data Files, as the original launcher's: each plugin in load order with a box that says whether it loads.
    void DrawDataFiles()
    {
        DrawText("Data Files", 24, kInk, 427, kListY - 44, true);
        if (kPlugins.empty())
        {
            DrawText("No plugins in Data.", 15, kFaded, 427, kListY + 20, true);
            return;
        }
        if ((int)kPlugins.size() > kListRows)
        {
            char ac[48];
            snprintf(ac, sizeof(ac), "%d-%d of %d", iTop + 1, std::min((int)kPlugins.size(), iTop + kListRows),
                     (int)kPlugins.size());
            DrawText(ac, 12, kFaded, 427, kListY - 16, true);
        }
    }

    void DrawToggle(const Button& b, bool abSelected)
    {
        const ve::Plugin& p = kPlugins[b.iIndex];
        SDL_Rect r = b.kRect;
        if (abSelected)   // the original's boxed look
            DrawBox(r.x + r.w / 2, r.y + r.h / 2, r.w, r.h);
        SDL_Rect kBox = {r.x + 6, r.y + (r.h - 12) / 2, 12, 12};
        Fill(kBox, kInk);
        Fill({kBox.x + 1, kBox.y + 1, kBox.w - 2, kBox.h - 2}, kParchment);
        if (p.bActive)
            Fill({kBox.x + 3, kBox.y + 3, kBox.w - 6, kBox.h - 6}, IsMainMaster(p.kName) ? kFaded : kInk);
        std::string kName = p.kName.size() > 28 ? p.kName.substr(0, 26) + "..." : p.kName;
        DrawText(kName, 15, p.bActive ? kInk : kFaded, r.x + 26, r.y + 1, false);
    }

    void DrawButton(const Button& b, bool abSelected)
    {
        if (b.eAction == Action::Toggle)
            return DrawToggle(b, abSelected);
        const bool bBoxed = abSelected && b.bEnabled;
        if (b.pBitmaps)
        {
            int iId = b.pBitmaps[!b.bEnabled ? 1 : bBoxed ? 2 : 0];
            Blit(Art(iId), b.kRect);
            return;
        }
        // 26 px on a full row; smaller on the narrower rows between Play and Exit.
        const float fPx = b.kRect.h >= 40 ? 26.f : b.kRect.h * 0.84f;
        static const Font s_kMeasure;
        int cx = b.kRect.x + b.kRect.w / 2, cy = b.kRect.y + b.kRect.h / 2;
        if (bBoxed)
        {
            // Width of the label at fPx, for the box (the font's advance widths at that size).
            SDL_Surface* s = s_kMeasure.Render(b.kLabel, fPx, kInk);
            int w = s ? s->w : 200;
            SDL_FreeSurface(s);
            DrawBox(cx, cy, w + 16, (int)(fPx * 1.27f));
        }
        DrawText(b.kLabel, fPx, b.bEnabled ? kInk : kFaded, cx, cy - (int)(fPx * 0.69f), true);
    }

    // The job's stage over the game's loading bar (its top left at x, y) and the percentage under it; or apStage,
    // with a stretch of fill that sweeps along the bar.
    void DrawProgress(int cx, int iStageY, int x, int y, const char* apStage = nullptr)
    {
        float f = apStage ? -1.f : kJob.fProgress.load();
        std::string kStage = apStage ? apStage : kJob.Stage();
        DrawText(kStage.empty() ? "Starting..." : kStage, 16, kInk, cx, iStageY, true);
        if (!kTrack.p)
        {
            auto Make = [&](Texture& t, SDL_Texture* p, int w, int h) {
                t.p = p;
                t.w = (int)std::ceil(w * fScale);
                t.h = (int)std::ceil(h * fScale);
            };
            Make(kTrack, PaintTrack(pRenderer, fScale), kRibbonWidth, kRibbonHeight);
            Make(kFill, PaintFill(pRenderer, fScale), kRibbonWidth, kRibbonHeight);
            Make(kMedallion, PaintMedallion(pRenderer, fScale), kRibbonWidth, kRibbonHeight);
            Make(kSlider, PaintSlider(pRenderer, fScale), kSliderWidth, kSliderHeight);
        }
        // The fill from a to b (logical x within the ribbon), the ring at b.
        float a = kTrackX0, b;
        const float fLength = kTrackX1 - kTrackX0;
        if (f >= 0)
            b = kTrackX0 + fLength * std::min(1.f, f);
        else
        {
            float t = (SDL_GetTicks() % 2400) / 2400.f;
            t = t < 0.5f ? t * 2 : 2 - t * 2;   // there and back
            t = t * t * (3 - 2 * t);
            b = kTrackX0 + 40 + (fLength - 40) * t;
            a = b - 40;
        }
        Blit(kTrack, {x, y, kRibbonWidth, kRibbonHeight});
        if (b > a && kFill.p)
        {
            SDL_Rect kSrc = {(int)std::lround(a * fScale), 0, (int)std::lround((b - a) * fScale), kFill.h};
            SDL_FRect kDst = {x + a, (float)y, b - a, (float)kRibbonHeight};
            SDL_RenderCopyF(pRenderer, kFill.p, &kSrc, &kDst);
        }
        Blit(kMedallion, {x, y, kRibbonWidth, kRibbonHeight});
        if (kSlider.p)
        {
            SDL_FRect kDst = {x + b - kSliderWidth / 2.f, y + 8.5f, (float)kSliderWidth, (float)kSliderHeight};
            SDL_RenderCopyF(pRenderer, kSlider.p, nullptr, &kDst);
        }
        if (f >= 0)
        {
            char ac[16];
            snprintf(ac, sizeof(ac), "%d%%", (int)(std::min(1.f, f) * 100));
            DrawText(ac, 22, kInk, cx, y + kRibbonHeight - 2, true);
        }
    }

    int HitButton(int x, int y) const
    {
        SDL_Point p = {x, y};
        for (size_t i = 0; i < kButtons.size(); ++i)
            if (kButtons[i].bEnabled && SDL_PointInRect(&p, &kButtons[i].kRect))
                return (int)i;
        return -1;
    }

    int FirstEnabled(int iFrom, int iStep) const
    {
        int n = (int)kButtons.size();
        for (int k = 0; k < n; ++k)
        {
            int i = ((iFrom + k * iStep) % n + n) % n;
            if (kButtons[i].bEnabled)
                return i;
        }
        return 0;
    }

    void Move(int iStep)
    {
        // In Data Files, past the first or last row shown the list scrolls.
        if (bDataFiles && iSelected >= 0 && iSelected < (int)kButtons.size() &&
            kButtons[iSelected].eAction == Action::Toggle)
        {
            int i = kButtons[iSelected].iIndex + iStep;
            if (i >= 0 && i < (int)kPlugins.size() && (i < iTop || i >= iTop + kListRows))
            {
                Scroll(iStep);
                for (size_t b = 0; b < kButtons.size(); ++b)
                    if (kButtons[b].iIndex == i)
                        iSelected = (int)b;
                return;
            }
        }
        iSelected = FirstEnabled(iSelected + iStep, iStep);
    }

    void Scroll(int iStep)
    {
        int iMax = std::max(0, (int)kPlugins.size() - kListRows);
        int iNew = std::min(iMax, std::max(0, iTop + iStep));
        if (iNew == iTop)
            return;
        int iWas = iSelected < (int)kButtons.size() ? kButtons[iSelected].iIndex : -1;
        iTop = iNew;
        Layout();
        if (iWas >= 0)   // the same plugin stays picked while it is in view
            for (size_t b = 0; b < kButtons.size(); ++b)
                if (kButtons[b].iIndex == iWas)
                    iSelected = (int)b;
    }
    void ActivateSelected()
    {
        if (iSelected >= 0 && iSelected < (int)kButtons.size() && kButtons[iSelected].bEnabled)
            Activate(kButtons[iSelected]);
    }
    void Back()
    {
        if (Busy())
            Activate(kButtons[0]);
        else if (bDataFiles)
            CloseDataFiles();
        else
            bQuit = true;
    }

    void Activate(const Button& b)
    {
        switch (b.eAction)
        {
        case Action::Play:
            kLaunch = GameBinary(kGame);
            bQuit = !kLaunch.empty();
            break;
        case Action::Exit:
            bQuit = true;
            break;
        case Action::Cancel:
            kJob.Cancel();
            kJob.SetStage("Cancelling...");
            Layout();
            break;
        case Action::Install:
            if (std::string k = PickInstaller(); !k.empty())
                BeginInstall(k);
            break;
        case Action::Switch:
            if (std::string k = PickCard(); !k.empty())
                BeginSwitch(k);
            break;
        case Action::Android:
            BeginAndroid();
            break;
        case Action::Ios:
            BeginIos();
            break;
        case Action::Ipa:
            BeginIpa();
            break;
        case Action::DataFiles:
            kNote.clear();
            kPlugins = ve::ListPlugins(kGame);
            iTop = 0;
            bDataFiles = true;
            Layout();
            iSelected = 0;
            break;
        case Action::Toggle:
            if (b.iIndex >= 0 && b.iIndex < (int)kPlugins.size() && !IsMainMaster(kPlugins[b.iIndex].kName))
                kPlugins[b.iIndex].bActive = !kPlugins[b.iIndex].bActive;
            break;
        case Action::Save:
            try
            {
                ve::SavePlugins(kGame, kPlugins);
                int n = 0;
                for (const ve::Plugin& p : kPlugins)
                    n += p.bActive;
                kNote = "Data Files saved: " + std::to_string(n) + " on.";
            }
            catch (const std::exception& e)
            {
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Data Files", e.what(), pWindow);
                break;
            }
            CloseDataFiles();
            break;
        case Action::Close:
            CloseDataFiles();
            break;
        case Action::Sync:
            kNote.clear();
            StartJob(Job::SyncLook, [this] { kSyncDevices = ve::FindSyncDevices(kGame, kJob); });   // then PickSync
            break;
        case Action::Update:
            kNote.clear();
            BeginUpdate(true);
            break;
        }
    }

    // What a finished update or Switch copy leaves on screen.
    void FinishJob()
    {
        const bool bCancelled = kError == "Cancelled";
        if (eJob == Job::Update)
        {
            std::string kHave = ve::InstalledVersion(kGame);
            if (bUpdateShown)   // asked for with Update viblivion: say what came of it
                kNote = bCancelled       ? "Cancelled."
                        : !kError.empty() ? "Couldn't reach viblivion's releases."
                        : bUpdated       ? "Updated to viblivion " + kHave + "."
                                         : "viblivion " + kHave + " is the latest.";
            bUpdateShown = false;
            if (kError.empty())
                kStatus = "viblivion " + kHave + (bUpdated ? ", just downloaded" : ", the latest");
            else
            {
                kStatus = kHave.empty() ? std::string(bCancelled ? "viblivion not downloaded" : "Couldn't download viblivion")
                                        : "viblivion " + kHave + (bCancelled ? "" : " (couldn't check for a newer one)");
                printf("viblivion update: %s\n", kError.c_str());
            }
            return;
        }
        if (eJob == Job::Launcher)
        {
            if (bCancelled)
                kNote = "Cancelled.";
            else if (!kError.empty())
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Update ViblivionEverywhere", kError.c_str(), pWindow);
            else
            {
                kRelaunch = ve::LauncherPath();   // the new one starts as this one closes
                bQuit = true;
            }
            return;
        }
        if (eJob == Job::SyncLook && kError.empty())
            return PickSync();
        if (eJob == Job::Sync || eJob == Job::SyncLook)
        {
            kSyncDevices = ve::SyncDevices();
            if (bCancelled)
                kNote = "Cancelled.";
            else if (!kError.empty())
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_WARNING, "Sync my saves", kError.c_str(), pWindow);
            else
            {
                kNote = "Saves synced.";
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "Sync my saves", kSyncReport.c_str(), pWindow);
            }
            return;
        }
        if (eJob == Job::Ipa)
        {
            if (bCancelled)
                kNote = "Cancelled.";
            else if (!kError.empty())
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Make an iPhone/iPad .ipa", kError.c_str(), pWindow);
            else
            {
                kNote = "The .ipa is in the game folder.";
                std::string kMsg = "Made " + kIpa + ".\n\nSign and install it with a sideloading tool (Sideloadly, "
                                   "AltStore and others) from any computer. The game is inside the app, so there's "
                                   "nothing to copy afterwards; your saves and settings stay in its Documents folder.";
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "Make an iPhone/iPad .ipa", kMsg.c_str(), pWindow);
            }
            return;
        }
        if (eJob == Job::Android)
        {
            if (bCancelled)
                kNote = "Cancelled.";
            else if (!kError.empty())
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Install to Android", kError.c_str(), pWindow);
            else
            {
                kNote = bAndroidKeptGame ? "Updated on your device." : "Installed on your device.";
                std::string kMsg = bAndroidKeptGame
                    ? "Oblivion on your Android device now runs viblivion " + kAndroidTag +
                          ". Its game files and saves there were kept."
                    : "Oblivion (viblivion " + kAndroidTag + ") is on your Android device: start it from the app list.\n\n"
                          "Without a controller it shows touch controls; connecting one hides them.";
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "Install to Android", kMsg.c_str(), pWindow);
            }
            return;
        }
        if (eJob == Job::Ios)
        {
            if (bCancelled)
                kNote = "Cancelled.";
            else if (!kError.empty())
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Install to iPhone/iPad", kError.c_str(), pWindow);
            else if (bIosKeptGame)
            {
                kNote = "Updated on your device.";
                std::string kMsg = "Oblivion on your iPhone or iPad now runs viblivion " + kIosTag +
                                   ". Its game files and saves there were kept.";
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "Install to iPhone/iPad", kMsg.c_str(), pWindow);
            }
            else
            {
                kNote = "Installed on your device.";
                std::string kMsg = "Oblivion (viblivion " + kIosTag + ") is on your iPhone or iPad. The first time, "
                                   "trust your developer certificate there (Settings, General, VPN & Device "
                                   "Management), then start Oblivion from the Home Screen.\n\nWithout a controller "
                                   "it shows touch controls; connecting one hides them.";
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "Install to iPhone/iPad", kMsg.c_str(), pWindow);
            }
            return;
        }
        if (bCancelled)
            kNote = "Cancelled.";
        else if (!kError.empty())
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Install to Switch", kError.c_str(), pWindow);
        else
        {
            kNote = "Copied to the SD card.";
            std::string kMsg = "Oblivion is on the SD card. Eject it, put it in the Switch and start Oblivion from the "
                               "Homebrew Menu (hold R while starting a game).";
            if (!kWarning.empty())
                kMsg += "\n\n" + kWarning;
            SDL_ShowSimpleMessageBox(kWarning.empty() ? SDL_MESSAGEBOX_INFORMATION : SDL_MESSAGEBOX_WARNING,
                                     "Install to Switch", kMsg.c_str(), pWindow);
        }
    }

    // Runs akWork on the worker thread as job aeJob, its failure in kError.
    void StartJob(Job aeJob, std::function<void()> akWork)
    {
        if (kWorker.joinable())
            kWorker.join();
        eJob = aeJob;
        kJob.bCancel = false;
        kJob.bLong = false;
        kJob.fProgress = -1.f;
        kError.clear();
        kWarning.clear();
        bWorkerDone = false;
        eState = State::Working;
        kWorker = std::thread([this, akWork] {
            try
            {
                akWork();
            }
            catch (const std::exception& e)
            {
                kError = kJob.bCancel ? "Cancelled" : e.what();
            }
            bWorkerDone = true;
        });
        Layout();
        iSelected = FirstEnabled(0, 1);
    }

    // Sync my saves, once its devices are found: with more than one, asks which to sync with.
    void PickSync()
    {
        const auto& kDevices = kSyncDevices.kDevices;
        std::string kOnly;
        if (kDevices.size() > 1)
        {
            std::vector<SDL_MessageBoxButtonData> kChoice = {{SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "All devices"}};
            for (size_t i = 0; i < kDevices.size(); ++i)
                kChoice.push_back({0, (int)i + 2, kDevices[i].second.c_str()});
            kChoice.push_back({SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Cancel"});
            SDL_MessageBoxData kData = {SDL_MESSAGEBOX_INFORMATION, pWindow, "Sync my saves",
                                        "More than one device is connected. Which one should your saves be synced with?",
                                        (int)kChoice.size(), kChoice.data(), nullptr};
            int iPressed = 0;
            if (SDL_ShowMessageBox(&kData, &iPressed) || iPressed < 1 || iPressed > (int)kDevices.size() + 1)
            {
                kSyncDevices = ve::SyncDevices();
                kNote = "Cancelled.";
                return;
            }
            if (iPressed > 1)
                kOnly = kDevices[iPressed - 2].first;
        }
        StartJob(Job::Sync, [this, kOnly] { kSyncReport = ve::SyncSaves(kGame, kSyncDevices, kOnly, kJob); });
    }

    // A device asks to sync saves for the first time.
    bool AskAllow(const ve::SaveServer::Request& akRequest)
    {
        const SDL_MessageBoxButtonData kChoice[] = {{SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Don't allow"},
                                                    {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Allow"}};
        std::string kMsg = "\"" + akRequest.kName + "\" wants to sync its Oblivion saves with this computer.\n\nAllow it only "
                           "if it's your device and shows the code " + akRequest.kCode + ". You won't be asked about it again.";
        SDL_MessageBoxData kData = {SDL_MESSAGEBOX_INFORMATION, pWindow, "Sync saves", kMsg.c_str(), 2, kChoice, nullptr};
        int iPressed = 0;
        if (pWindow)
            SDL_RaiseWindow(pWindow);
        return !SDL_ShowMessageBox(&kData, &iPressed) && iPressed == 1;
    }

    // A newer ViblivionEverywhere is out: update now (it restarts when done), or later.
    void OfferLauncherUpdate()
    {
        const SDL_MessageBoxButtonData kChoice[] = {{SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Later"},
                                                    {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Update"}};
        std::string kMsg = "ViblivionEverywhere " + kSelfLatest + " is out (this is " + ve::LauncherVersion() +
                           "). Update now? It downloads the new launcher, puts it in this one's place and starts it.";
        SDL_MessageBoxData kData = {SDL_MESSAGEBOX_INFORMATION, pWindow, "Update ViblivionEverywhere", kMsg.c_str(), 2,
                                    kChoice, nullptr};
        int iPressed = 0;
        if (SDL_ShowMessageBox(&kData, &iPressed) || iPressed != 1)
            return;
        kNote.clear();
        StartJob(Job::Launcher, [this] { kLauncherTag = ve::UpdateLauncher(ve::LauncherPath(), kJob); });
    }

    // abShown: asked for with the button, so its progress shows even while it only checks.
    void BeginUpdate(bool abShown = false)
    {
        bUpdated = false;
        bUpdateShown = abShown;
        StartJob(Job::Update, [this] { ve::Update(kGame, kJob, &bUpdated); });
    }

    void BeginSwitch(const std::string& akCard)
    {
        if (!ve::LooksLikeSwitchCard(akCard))
        {
            const SDL_MessageBoxButtonData kChoice[] = {{SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Cancel"},
                                                        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Copy"}};
            std::string kMsg = akCard + " has no Nintendo or switch folder, so it may not be a Switch's SD card. "
                                        "Copy Oblivion (about 5 GB) there anyway?";
            SDL_MessageBoxData kData = {SDL_MESSAGEBOX_WARNING, pWindow, "Install to Switch", kMsg.c_str(), 2, kChoice,
                                        nullptr};
            int iPressed = 0;
            if (SDL_ShowMessageBox(&kData, &iPressed) || iPressed != 1)
                return;
        }
        kNote.clear();
        StartJob(Job::Switch, [this, akCard] { kWarning = ve::InstallToSwitch(kGame, akCard, kJob); });
    }

    void BeginAndroid()
    {
        const SDL_MessageBoxButtonData kChoice[] = {{SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Cancel"},
                                                    {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Install"}};
        const char kMsg[] = "Install Oblivion on your Android phone or tablet? Connect it with a USB cable, unlock it and "
                            "turn on USB debugging (Settings, About phone, tap Build number seven times; then Developer "
                            "options, USB debugging). Tap Allow when it asks about this computer.\n\n"
                            "It installs viblivion's latest Android build and copies the game to the device (about 5.5 GB). "
                            "Already there? Then it only updates the app, and the game files and saves there stay.\n\n"
                            "It uses adb, Google's tool for this; if this computer has none, it's downloaded and removed again afterwards.";
        SDL_MessageBoxData kData = {SDL_MESSAGEBOX_INFORMATION, pWindow, "Install to Android", kMsg, 2, kChoice, nullptr};
        int iPressed = 0;
        if (SDL_ShowMessageBox(&kData, &iPressed) || iPressed != 1)
            return;
        std::string kDevice;
        if (!PickDevice("Install to Android", "More than one Android device is connected. Which one should Oblivion go on?",
                        ve::AndroidDevices, kDevice))
            return;
        kNote.clear();
        StartJob(Job::Android, [this, kDevice] {
            kAndroidTag = ve::InstallToAndroid(kGame, kJob, kDevice, &bAndroidKeptGame);
        });
    }

    void BeginIos()
    {
#ifdef __APPLE__
        const SDL_MessageBoxButtonData kChoice[] = {{SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Cancel"},
                                                    {0, 2, "Make an .ipa"},
                                                    {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Install"}};
        const char kMsg[] = "Install Oblivion on your iPhone or iPad? Connect it with a cable and unlock it.\n\n"
                            "It downloads viblivion's latest iOS build, signs it with your Apple ID's developer "
                            "profile (Xcode, signed in to your account) and copies the game to the device (about "
                            "5.5 GB). Already there? Then it only updates the app, and the game files and saves "
                            "there stay.\n\nOr make an .ipa with the game inside, for a sideloading tool.";
        SDL_MessageBoxData kData = {SDL_MESSAGEBOX_INFORMATION, pWindow, "Install to iPhone/iPad", kMsg, 3, kChoice,
                                    nullptr};
        int iPressed = 0;
        if (SDL_ShowMessageBox(&kData, &iPressed) || iPressed == 0)
            return;
        if (iPressed == 2)
            return StartIpa();
        std::string kDevice;
        if (!PickDevice("Install to iPhone/iPad", "More than one iPhone or iPad is connected. Which one should Oblivion go on?",
                        ve::IosDevices, kDevice))
            return;
        kNote.clear();
        StartJob(Job::Ios, [this, kDevice] { kIosTag = ve::InstallToIos(kGame, kJob, kDevice, &bIosKeptGame); });
#endif
    }

    // Make an iPhone/iPad .ipa: asks first, as it writes about 5.5 GB.
    void BeginIpa()
    {
        const SDL_MessageBoxButtonData kChoice[] = {{SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Cancel"},
                                                    {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Make"}};
        const char kMsg[] = "Make an .ipa of Oblivion for your iPhone or iPad?\n\nIt downloads viblivion's latest "
                            "iOS build and puts this game inside the app (about 5.5 GB, written to the game folder). "
                            "Sign and install it with a sideloading tool such as Sideloadly or AltStore; no Mac or "
                            "Xcode needed.";
        SDL_MessageBoxData kData = {SDL_MESSAGEBOX_INFORMATION, pWindow, "Make an iPhone/iPad .ipa", kMsg, 2, kChoice,
                                    nullptr};
        int iPressed = 0;
        if (SDL_ShowMessageBox(&kData, &iPressed) || iPressed != 1)
            return;
        StartIpa();
    }

    void StartIpa()
    {
        kNote.clear();
        StartJob(Job::Ipa, [this] { kIpa = ve::MakeIosIpa(kGame, std::string(), kJob); });
    }

    // With more than one device connected (apList), asks which one gets the game. akDevice: its ID, or empty when there
    // is one or none (the install then takes it, or says none is connected). False: cancelled.
    bool PickDevice(const char* apTitle, const char* apQuestion,
                    std::vector<std::pair<std::string, std::string>> (*apList)(gog::Job&), std::string& akDevice)
    {
        akDevice.clear();
        std::vector<std::pair<std::string, std::string>> kDevices;
        try
        {
            gog::Job kList;
            kDevices = apList(kList);
        }
        catch (const std::exception&)
        {
            return true;   // the install itself says what's wrong
        }
        if (kDevices.size() < 2)
            return true;
        std::vector<std::string> kNames;
        for (const auto& d : kDevices)
            kNames.push_back(d.second);
        std::vector<SDL_MessageBoxButtonData> kButtonData;
        for (size_t i = 0; i < kNames.size(); ++i)
            kButtonData.push_back({i == 0 ? (Uint32)SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT : 0u, (int)i + 1,
                                   kNames[i].c_str()});
        kButtonData.push_back({SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Cancel"});
        SDL_MessageBoxData kData = {SDL_MESSAGEBOX_INFORMATION, pWindow, apTitle, apQuestion,
                                    (int)kButtonData.size(), kButtonData.data(), nullptr};
        int iPressed = 0;
        if (SDL_ShowMessageBox(&kData, &iPressed) || iPressed < 1 || iPressed > (int)kDevices.size())
            return false;
        akDevice = kDevices[iPressed - 1].first;
        return true;
    }

#ifdef _WIN32
    HWND Hwnd()
    {
        SDL_SysWMinfo kInfo;
        SDL_VERSION(&kInfo.version);
        return pWindow && SDL_GetWindowWMInfo(pWindow, &kInfo) ? kInfo.info.win.window : nullptr;
    }
#endif

    // The Switch's SD card, through the system's folder picker.
    std::string PickCard()
    {
#ifdef _WIN32
        return WinPick(true, L"Pick the Switch SD card", Hwnd());
#else
        std::string kCmd;
#ifdef __APPLE__
        kCmd = "osascript -e 'activate' -e 'POSIX path of (choose folder with prompt \"Pick the Switch SD card\" "
               "default location \"/Volumes\")' 2>/dev/null";
#else
        std::string kUser = getenv("USER") ? getenv("USER") : "";
        std::string kStart = !gog::Child("/run/media", kUser).empty() ? "/run/media/" + kUser + "/"
                             : !gog::Child("/media", kUser).empty()   ? "/media/" + kUser + "/"
                                                                      : std::string("/media/");
        if (system("command -v zenity >/dev/null 2>&1") == 0)
            kCmd = "zenity --file-selection --directory --title='The Switch SD card' --filename='" + kStart +
                   "' 2>/dev/null";
        else if (system("command -v kdialog >/dev/null 2>&1") == 0)
            kCmd = "kdialog --title 'The Switch SD card' --getexistingdirectory '" + kStart + "' 2>/dev/null";
        else
        {
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "Install to Switch",
                                     "No folder picker here (zenity or kdialog would add one). From a terminal: "
                                     "ViblivionEverywhere --to-switch /path/to/the/card",
                                     pWindow);
            return std::string();
        }
#endif
        std::string kOut;
        if (FILE* p = popen(kCmd.c_str(), "r"))
        {
            char ac[4096];
            while (fgets(ac, sizeof(ac), p))
                kOut += ac;
            pclose(p);
        }
        while (!kOut.empty() && (kOut.back() == '\n' || kOut.back() == '\r' || kOut.back() == '/'))
            kOut.pop_back();
        return kOut;
#endif
    }

    void BeginInstall(const std::string& akInstaller)
    {
        try
        {
            gog::FindParts(akInstaller);
#ifndef _WIN32   // Windows runs GOG's own installer
            gog::FindInnoextract();
#endif
        }
        catch (const gog::Failure& e)
        {
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_WARNING, "Install from GOG", e.what(), pWindow);
            return;
        }
        const bool bReinstall = gog::IsGameFolder(kGame);
        if (bReinstall)
        {
            const SDL_MessageBoxButtonData kChoice[] = {{SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Cancel"},
                                                        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Reinstall"}};
            std::string kMsg = "Reinstall Oblivion from GOG into " + kGame +
                               "? The game's files are replaced with the installer's; saves and settings stay.";
            SDL_MessageBoxData kData = {SDL_MESSAGEBOX_INFORMATION, pWindow, "Reinstall from GOG", kMsg.c_str(), 2,
                                        kChoice, nullptr};
            int iPressed = 0;
            if (SDL_ShowMessageBox(&kData, &iPressed) || iPressed != 1)
                return;
        }
        if (kWorker.joinable())
            kWorker.join();
        eJob = Job::Gog;
        kJob.bCancel = false;
        kJob.bLong = false;
        kJob.fProgress = -1.f;
        kJob.SetStage("Opening the installer...");
        kNote.clear();
        kError.clear();
#ifdef _WIN32
        bool bNeedArt = false;   // the art comes with the game, which GOG's installer puts in
#else
        bool bNeedArt = !kArt.count(kBackground);
#endif
        if (bNeedArt)
        {
#ifndef _WIN32
            const char* pTmp = getenv("TMPDIR");
            std::string kTemplate = std::string(pTmp && *pTmp ? pTmp : "/tmp") + "/viblivion-launcher-XXXXXX";
            std::vector<char> ac(kTemplate.begin(), kTemplate.end());
            ac.push_back(0);
            if (const char* t = mkdtemp(ac.data()))
                kTemp = t;
            else
                bNeedArt = false;
#endif
        }
        eState = State::Working;
        Layout();
        iSelected = 0;
        uiInstallStart = SDL_GetTicks();
        bUnpackingArt = bNeedArt;
        if (bNeedArt)
            kJob.SetStage("Unpacking the launcher...");
        kWorker = std::thread([this, akInstaller, bNeedArt, bReinstall] {
            try
            {
                if (bNeedArt)
                {
                    try
                    {
                        gog::ExtractLauncherFiles(akInstaller, kTemp, kJob);
                        bArtReady = true;
                        kJob.fProgress = -1.f;
                        kJob.SetStage("Opening the installer...");
                    }
                    catch (const gog::Failure& e)
                    {
                        bUnpackingArt = false;   // the game installs in the dialog, then
                        if (kJob.bCancel)
                            throw;
                        kJob.Log(std::string("No launcher art from the installer: ") + e.what());
                    }
                }
                gog::Install(akInstaller, kGame, bReinstall, kJob);   // a reinstall replaces the files there
            }
            catch (const std::exception& e)
            {
                kError = kJob.bCancel ? "Cancelled" : e.what();
            }
            bWorkerDone = true;
        });
    }

    // The system's file picker: AppleScript on macOS, zenity or kdialog elsewhere.
    std::string PickInstaller()
    {
#ifdef _WIN32
        return WinPick(false, L"Pick the GOG Oblivion installer (setup_*.exe); its .bin parts must be beside it", Hwnd());
#else
        std::string kStart = std::string(getenv("HOME") ? getenv("HOME") : "") + "/Downloads";
        std::string kCmd;
#ifdef __APPLE__
        kCmd = "osascript -e 'activate' -e 'POSIX path of (choose file with prompt \"Pick the GOG Oblivion installer "
               "(setup_*.exe). Its .bin parts must be in the same folder.\")' 2>/dev/null";
#else
        if (system("command -v zenity >/dev/null 2>&1") == 0)
            kCmd = "zenity --file-selection --title='GOG Oblivion installer (setup_*.exe)' "
                   "--file-filter='GOG installer | *.exe *.EXE' --filename=\"$HOME/Downloads/\" 2>/dev/null";
        else if (system("command -v kdialog >/dev/null 2>&1") == 0)
            kCmd = "kdialog --title 'GOG Oblivion installer' --getopenfilename \"$HOME/Downloads\" "
                   "'*.exe *.EXE|GOG installer' 2>/dev/null";
        else
        {
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "Install from GOG",
                                     "Drag the GOG installer's setup_*.exe onto this window (no file picker here: "
                                     "zenity or kdialog would add one).",
                                     pWindow);
            return std::string();
        }
#endif
        (void)kStart;
        std::string kOut;
        if (FILE* p = popen(kCmd.c_str(), "r"))
        {
            char ac[4096];
            while (fgets(ac, sizeof(ac), p))
                kOut += ac;
            pclose(p);
        }
        while (!kOut.empty() && (kOut.back() == '\n' || kOut.back() == '\r'))
            kOut.pop_back();
        return kOut;
#endif
    }
};

// Starts Oblivion64 in its folder, detached from the launcher.
void LaunchGame(const std::string& akExe)
{
    std::string kDir = akExe.substr(0, akExe.find_last_of("/\\"));
#ifdef _WIN32
    std::string kCmd = "\"" + akExe + "\"";
    std::vector<char> ac(kCmd.begin(), kCmd.end());
    ac.push_back(0);
    STARTUPINFOA kSi = {};
    kSi.cb = sizeof(kSi);
    PROCESS_INFORMATION kPi = {};
    if (CreateProcessA(akExe.c_str(), ac.data(), nullptr, nullptr, FALSE, 0, nullptr, kDir.c_str(), &kSi, &kPi))
    {
        CloseHandle(kPi.hThread);
        CloseHandle(kPi.hProcess);
    }
#else
    pid_t pid = fork();
    if (pid == 0)
    {
        setsid();
        if (chdir(kDir.c_str()) == 0)
            execl(akExe.c_str(), akExe.c_str(), (char*)nullptr);
        _exit(127);
    }
#endif
}

// The window's icon, which on a Mac is the Dock's: the .ico's first image, 256x256, stored as an uncompressed 32-bit
// bitmap, bottom row first.
void SetIcon(SDL_Window* apWindow)
{
    auto U32 = [](unsigned int o) {
        const unsigned char* p = kLauncherIcon + o;
        return p[0] | p[1] << 8 | p[2] << 16 | (unsigned int)p[3] << 24;
    };
    const unsigned int uiImage = U32(6 + 12), uiPixels = uiImage + U32(uiImage);
    const int n = (int)U32(uiImage + 4);
    if (uiPixels + n * n * 4u > kLauncherIconSize)
        return;
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, n, n, 32, SDL_PIXELFORMAT_BGRA32);
    if (!s)
        return;
    for (int y = 0; y < n; ++y)
        memcpy((unsigned char*)s->pixels + y * s->pitch, kLauncherIcon + uiPixels + (n - 1 - y) * n * 4, n * 4);
    SDL_SetWindowIcon(apWindow, s);
    SDL_FreeSurface(s);
}

int RunWindow(const std::string& akInstaller)
{
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "best");
    SDL_SetHint("SDL_WINDOWS_DPI_SCALING", "1");   // Windows: 640x480 in points, drawn sharp at the display's scale
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0)
    {
        fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window* pWindow = SDL_CreateWindow("Viblivion Everywhere", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, kWidth, kHeight,
                                           SDL_WINDOW_BORDERLESS | SDL_WINDOW_ALLOW_HIGHDPI | SDL_WINDOW_HIDDEN);
    SDL_Renderer* pRenderer = pWindow ? SDL_CreateRenderer(pWindow, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC)
                                      : nullptr;
    if (!pRenderer && pWindow)
        pRenderer = SDL_CreateRenderer(pWindow, -1, 0);
    if (pWindow)
        SetIcon(pWindow);
    if (!pRenderer)
    {
        fprintf(stderr, "SDL: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    int iPixels = kWidth;
    SDL_GetRendererOutputSize(pRenderer, &iPixels, nullptr);
    SDL_RenderSetLogicalSize(pRenderer, kWidth, kHeight);
    std::string kLaunch, kRelaunch;
    {
        Launcher kLauncher(pRenderer, std::max(1.f, (float)iPixels / kWidth));
        kLauncher.pWindow = pWindow;
        SDL_SetWindowHitTest(pWindow, &Launcher::HitTest, &kLauncher);
        // Sizes the window (the dialog or the launcher) and starts the update, unless it opens on an installer.
        kLauncher.Start(akInstaller.empty() && !getenv("VIBLIVION_NO_UPDATE"));
        kLauncher.Draw();
        SDL_ShowWindow(pWindow);
        SDL_RaiseWindow(pWindow);   // in front even when started from a terminal
        if (!akInstaller.empty())
        {
            kLauncher.Draw();
            kLauncher.StartInstall(akInstaller);
        }
        while (!kLauncher.bQuit)
        {
            SDL_Event e;
            if (SDL_WaitEventTimeout(&e, 33))
                do
                    kLauncher.Event(e);
                while (!kLauncher.bQuit && SDL_PollEvent(&e));
            kLauncher.ServeSaves();
            kLauncher.Update();
            kLauncher.LoopMusic();
            kLauncher.Draw();
        }
        kLaunch = kLauncher.kLaunch;
        kRelaunch = kLauncher.kRelaunch;
        SDL_SetWindowHitTest(pWindow, nullptr, nullptr);
    }
    SDL_DestroyRenderer(pRenderer);
    SDL_DestroyWindow(pWindow);
    SDL_Quit();
    if (!kLaunch.empty())
        LaunchGame(kLaunch);
    if (!kRelaunch.empty())
        LaunchGame(kRelaunch);   // the updated launcher, in its folder
    return 0;
}

// Draws the window (the dialog or the launcher) into a BMP with SDL's software renderer: no display needed.
int Render(const std::string& akOut)
{
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, kWidth, kHeight, 32, SDL_PIXELFORMAT_RGBA32);
    SDL_Renderer* r = s ? SDL_CreateSoftwareRenderer(s) : nullptr;
    if (!r)
    {
        fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return 1;
    }
    int w = kWidth, h = kHeight;
    {
        Launcher kLauncher(r, 1.f);
        g_bMute = true;
        kLauncher.Start(false);
        if (const char* p = getenv("VE_RENDER_SCREEN"); p && !strcmp(p, "data-files"))   // the tests
            kLauncher.OpenDataFiles();
        else if (p && !strcmp(p, "save-sync"))
            kLauncher.ServeSaves();
        kLauncher.Draw();
        w = kLauncher.Width();
        h = kLauncher.Height();
    }
    SDL_DestroyRenderer(r);
    SDL_Surface* kOut = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_RGBA32);
    SDL_Rect kArea = {0, 0, w, h};
    int iResult = kOut ? SDL_BlitSurface(s, &kArea, kOut, nullptr) : -1;
    if (!iResult)
        iResult = SDL_SaveBMP(kOut, akOut.c_str());
    SDL_FreeSurface(kOut);
    SDL_FreeSurface(s);
    if (iResult)
        fprintf(stderr, "SDL: %s\n", SDL_GetError());
    return iResult ? 1 : 0;
}

std::atomic<bool> g_bInterrupted{false};

// Only the save server, for a computer without the window up. New devices are allowed from the terminal.
int ServeSaves(const std::string& akGame)
{
    if (!gog::IsGameFolder(akGame))
        throw gog::Failure("No Oblivion in " + akGame + ".");
    signal(SIGINT, [](int) { g_bInterrupted = true; });
    signal(SIGTERM, [](int) { g_bInterrupted = true; });
    ve::SaveServer kServer(akGame);
    printf("Serving the saves in %s on port %d. In viblivion-mobile, tap Sync saves in the main or pause menu. Ctrl+C "
           "stops.\n", ve::LocalSavesFolder(akGame).c_str(), kServer.Port());
    while (!g_bInterrupted)
    {
        ve::SaveServer::Request kRequest;
        if (kServer.TakeRequest(kRequest))
        {
            printf("\"%s\" (code %s) wants to sync saves. Allow it from now on? [y/N]\n", kRequest.kName.c_str(),
                   kRequest.kCode.c_str());
            char ac[16] = {};
            if (!fgets(ac, sizeof(ac), stdin))
                ac[0] = 0;
            const bool bAllow = ac[0] == 'y' || ac[0] == 'Y';
            kServer.Answer(kRequest.kKey, bAllow);
            printf("%s\n", bAllow ? "Allowed." : "Not allowed.");
        }
        for (std::string k; kServer.TakeNews(k);)
            printf("%s\n", k.c_str());
        SDL_Delay(100);
    }
    return 0;
}

int Usage()
{
    fprintf(stderr, "usage: ViblivionEverywhere [setup_*.exe]\n"
                    "       ViblivionEverywhere --update | --update-launcher | --install setup_*.exe [--force] |\n"
                    "                           --check setup_*.exe |\n"
                    "                           --parts setup_*.exe | --to-switch CARD | --to-ios [--device UDID] |\n"
                    "                           --sync-saves [--device ID] |\n"
                    "                           --to-android [--device SERIAL] |\n"
                    "                           --serve-saves |\n"
                    "                           --make-ipa [OUT.ipa] |\n"
                    "                           --render out.bmp  [--game DIR]\n");
    return 2;
}
}

int main(int argc, char** argv)
{
#ifdef _WIN32
    // A GUI program has no console: from a terminal, write to the one it was started from (pipes and files given
    // as its output stay as they are).
    if (argc > 1 && !GetStdHandle(STD_ERROR_HANDLE) && AttachConsole(ATTACH_PARENT_PROCESS))
    {
        freopen("CONOUT$", "w", stdout);
        freopen("CONOUT$", "w", stderr);
    }
#endif
#ifdef _WIN32
    setvbuf(stdout, nullptr, _IONBF, 0);   // MSVC buffers _IOLBF fully: unbuffered, so the log arrives as it goes
#else
    setvbuf(stdout, nullptr, _IOLBF, 0);   // its log reaches a file or pipe line by line
#endif
    std::vector<std::string> kArgs(argv + 1, argv + argc);
    if (kArgs.empty() || kArgs[0].compare(0, 4, "-psn") == 0)   // -psn_*: macOS Finder's process serial number
        return RunWindow(std::string());
    if (kArgs.size() == 1 && kArgs[0].compare(0, 2, "--") != 0)
        return RunWindow(kArgs[0]);
    std::string kMode = kArgs[0], kInstaller, kDest = GameDir(), kDevice;
    bool bForce = false;
    for (size_t i = 1; i < kArgs.size(); ++i)
    {
        if ((kArgs[i] == "--game" || kArgs[i] == "--dest") && i + 1 < kArgs.size())
            kDest = kArgs[++i];
        else if (kArgs[i] == "--device" && i + 1 < kArgs.size())
            kDevice = kArgs[++i];
        else if (kArgs[i] == "--force")
            bForce = true;
        else if (kInstaller.empty())
            kInstaller = kArgs[i];
        else
            return Usage();
    }
    if (kInstaller.empty() && kMode != "--update" && kMode != "--to-ios" && kMode != "--to-android" && kMode != "--sync-saves" &&
        kMode != "--serve-saves" &&
        kMode != "--update-launcher" && kMode != "--make-ipa")
        return Usage();
    if (kMode == "--render")
        return Render(kInstaller);
    gog::Job kJob;
    kJob.bEcho = true;
    try
    {
        if (kMode == "--update")
        {
            bool bUpdated = false;
            std::string kTag = ve::Update(kDest, kJob, &bUpdated);
            printf("viblivion %s is in %s%s\n", kTag.c_str(), kDest.c_str(), bUpdated ? " (downloaded)" : " (the latest)");
        }
        else if (kMode == "--update-launcher")
        {
            // A build of one's own ("dev") takes the latest release; a release build only a newer one.
            std::string kLatest = ve::LatestLauncher(kJob);
            const char* pMine = ve::LauncherVersion();
            if (ve::IsNewerLauncher(kLatest, pMine) || !ve::IsNewerLauncher("v999999", pMine))
                printf("ViblivionEverywhere %s is in %s (it was %s)\n",
                       ve::UpdateLauncher(ve::LauncherPath(), kJob).c_str(), ve::LauncherPath().c_str(), pMine);
            else
                printf("ViblivionEverywhere %s is the latest\n", pMine);
        }
        else if (kMode == "--sync-saves")
            printf("%s\n", ve::SyncSaves(kDest, ve::FindSyncDevices(kDest, kJob), kDevice, kJob).c_str());
        else if (kMode == "--serve-saves")
            return ServeSaves(kDest);
        else if (kMode == "--to-android")
        {
            bool bKept = false;
            std::string kTag = ve::InstallToAndroid(kDest, kJob, kDevice, &bKept);
            printf(bKept ? "Oblivion on your device now runs viblivion %s (its game files and saves there were kept).\n"
                         : "Oblivion (viblivion %s) is on your device: start it from the app list.\n", kTag.c_str());
        }
        else if (kMode == "--to-ios")
        {
            bool bKept = false;
            std::string kTag = ve::InstallToIos(kDest, kJob, kDevice, &bKept);
            if (bKept)
                printf("Oblivion on your device now runs viblivion %s (its game files and saves there were kept).\n",
                       kTag.c_str());
            else
                printf("Oblivion (viblivion %s) is on your device. The first time, trust your developer certificate "
                       "there (Settings, General, VPN & Device Management).\n", kTag.c_str());
        }
        else if (kMode == "--make-ipa")
            printf("Made %s. Sign and install it with a sideloading tool (Sideloadly, AltStore and others).\n",
                   ve::MakeIosIpa(kDest, kInstaller, kJob).c_str());
        else if (kMode == "--to-switch")
        {
            std::string kWarning = ve::InstallToSwitch(kDest, kInstaller, kJob);
            printf("Oblivion is on the card in switch/oblivion. Eject it, then start Oblivion from the Homebrew Menu.\n");
            if (!kWarning.empty())
                fprintf(stderr, "warning: %s\n", kWarning.c_str());
        }
        else if (kMode == "--parts")
            printf("%s\n", gog::Describe(gog::FindParts(kInstaller)).c_str());
        else if (kMode == "--check")
            printf("%s\n", gog::Check(kInstaller, kJob).c_str());
        else if (kMode == "--install")
        {
            gog::Install(kInstaller, kDest, bForce, kJob);
            printf("Oblivion is ready in %s.%s\n", kDest.c_str(),
                   GameBinary(kDest).empty() ? " Run ViblivionEverywhere there to get viblivion and play." : " Run ViblivionEverywhere there to play.");
        }
        else
            return Usage();
    }
    catch (const gog::Failure& e)
    {
        fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    catch (const std::exception& e)
    {
        fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    return 0;
}
