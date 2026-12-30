// fonts.cpp -- the fonts are plain resources of the program (installer.rc). Letters they do not have (a folder in Russian, Arabic or Japanese)
// come from Windows' own fonts.
#include "fonts.h"
#include "imgui.h"
#include <SDL3/SDL.h>
#include <cstdint>
#include <cstring>
#include <string>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

static ImFont* g_font[FontCount];
static float g_ratio[FontCount];

static unsigned U16(const unsigned char* p) { return (unsigned)p[0] << 8 | p[1]; }
static uint32_t U32(const unsigned char* p) { return (uint32_t)U16(p) << 16 | U16(p + 2); }

// (ascent - descent) / units per em, from the font's head and hhea tables: ImGui sizes a font by that height
static float Ratio(const unsigned char* data, size_t size)
{
    float upm = 0, height = 0;
    if (size < 12) return 1;
    for (unsigned i = 0, n = U16(data + 4); i < n && 12 + (i + 1) * 16 <= size; i++)
    {
        const unsigned char* t = data + 12 + i * 16;
        const uint32_t off = U32(t + 8);
        if (off > size - 36) continue;
        if (!memcmp(t, "head", 4)) upm = (float)U16(data + off + 18);
        if (!memcmp(t, "hhea", 4)) height = (float)((int16_t)U16(data + off + 4) - (int16_t)U16(data + off + 6));
    }
    return upm > 0 && height > 0 ? height / upm : 1;
}

struct WindowsFont { void* data = nullptr; size_t size = 0; };
static WindowsFont FromWindows(const char* file)
{
    WindowsFont f;
    wchar_t dir[MAX_PATH];
    char path[MAX_PATH * 4];
    const UINT n = GetWindowsDirectoryW(dir, MAX_PATH);
    if (n && WideCharToMultiByte(CP_UTF8, 0, dir, -1, path, sizeof path, nullptr, nullptr)) f.data = SDL_LoadFile((std::string(path) + "\\Fonts\\" + file).c_str(), &f.size);
    return f;
}

bool Fonts_Load()
{
    // the many thousand letters of East Asia are only read on a PC that uses them
    static const struct { WORD language; const char* file; } east[] = { { LANG_JAPANESE, "YuGothR.ttc" }, { LANG_CHINESE, "msyh.ttc" }, { LANG_KOREAN, "malgun.ttf" } };
    WindowsFont more[2] = { FromWindows("segoeui.ttf"), {} };
    for (const auto& e : east) if (PRIMARYLANGID(GetUserDefaultUILanguage()) == e.language) more[1] = FromWindows(e.file);

    ImFontAtlas* atlas = ImGui::GetIO().Fonts;
    for (int i = 0; i < FontCount; i++)
    {
        HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(100 + i), MAKEINTRESOURCEW(10) /* RT_RCDATA */);
        HGLOBAL h = r ? LoadResource(nullptr, r) : nullptr;
        void* data = h ? LockResource(h) : nullptr;
        if (!data) return false;
        const int size = (int)SizeofResource(nullptr, r);
        ImFontConfig c;
        c.FontDataOwnedByAtlas = false;
        g_font[i] = atlas->AddFontFromMemoryTTF(data, size, 16.0f, &c);
        if (!g_font[i]) return false;
        g_ratio[i] = Ratio((const unsigned char*)data, (size_t)size);
        c.MergeMode = true;
        for (const WindowsFont& m : more) if (m.data) atlas->AddFontFromMemoryTTF(m.data, (int)m.size, 16.0f, &c);
    }
    return true;
}

ImFont* Fonts_Get(FontId id) { return g_font[id]; }
float Fonts_Size(FontId id, float em) { return em * g_ratio[id]; }
