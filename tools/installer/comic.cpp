// comic.cpp -- see comic.h.
#include "comic.h"
#include "imgui_internal.h"
#include "../../engine/libs/video/vk_overlay_ar.h"
#include <algorithm>
#include <cmath>

namespace Comic
{
static ImDrawList* L;
static float K = 1;
static bool smooth;   // what will be tilted gets soft edges (an upright box's are sharp on the pixels)

static ImVec2 P(float x, float y) { return ImVec2(x * K, y * K); }

void Begin(ImDrawList* list, float scale) { L = list; K = scale; }

void Fill(Rect r, ImU32 c)
{
    if (!smooth) { L->AddRectFilled(P(r.x, r.y), P(r.x + r.w, r.y + r.h), c); return; }
    const ImVec2 p[4] = { P(r.x, r.y), P(r.x + r.w, r.y), P(r.x + r.w, r.y + r.h), P(r.x, r.y + r.h) };
    L->AddConvexPolyFilled(p, 4, c);
}

void Border(Rect r, ImU32 c, float t)
{
    Fill({ r.x, r.y, r.w, t }, c);
    Fill({ r.x, r.y + r.h - t, r.w, t }, c);
    Fill({ r.x, r.y + t, t, r.h - 2 * t }, c);
    Fill({ r.x + r.w - t, r.y + t, t, r.h - 2 * t }, c);
}

// ---------------------------------------------------------------- text

std::string Upper(std::string s)
{
    for (size_t i = 0; i < s.size(); i++)
    {
        if (s[i] >= 'a' && s[i] <= 'z') s[i] = (char)(s[i] - 32);
        else if ((unsigned char)s[i] == 0xC3 && i + 1 < s.size() && (unsigned char)s[i + 1] >= 0xA0 && (unsigned char)s[i + 1] != 0xB7 && (unsigned char)s[i + 1] != 0xBF) { i++; s[i] = (char)(s[i] - 32); }   // (a with an accent ...)
    }
    return s;
}

std::string Shown(const std::string& s)
{
    if (!ar_has(s.data(), s.data() + s.size())) return s;
    std::string out, part;
    for (size_t i = 0; i <= s.size(); i++)   // (a path is read from the left, each Arabic name in it from the right)
    {
        if (i < s.size() && s[i] != '\\' && s[i] != '/') { part += s[i]; continue; }
        if (ar_has(part.data(), part.data() + part.size())) { part = ar_join(part.data(), part.data() + part.size()); part = ar_line(part.data(), part.data() + part.size(), true, false); }
        out += part;
        if (i < s.size()) out += s[i];
        part.clear();
    }
    return out;
}

ImVec2 TextSize(FontId f, float em, const std::string& s, float wrap)
{
    const ImVec2 z = Fonts_Get(f)->CalcTextSizeA(Fonts_Size(f, em * K), FLT_MAX, wrap * K, s.c_str(), s.c_str() + s.size());
    return ImVec2(z.x / K, z.y / K);
}

float Text(FontId f, float em, float x, float y, ImU32 c, const std::string& s, float wrap)
{
    L->AddText(Fonts_Get(f), Fonts_Size(f, em * K), P(x, y), c, s.c_str(), s.c_str() + s.size(), wrap * K);
    return TextSize(f, em, s, wrap).y;
}

std::string Shorten(const std::string& s, FontId f, float em, float width, bool front)
{
    if (TextSize(f, em, s).x <= width) return s;
    for (size_t n = 1; n < s.size(); n++)
    {
        const size_t at = front ? n : s.size() - n;
        if (((unsigned char)s[at] & 0xC0) == 0x80) continue;   // (never inside a letter)
        const std::string t = front ? "..." + s.substr(at) : s.substr(0, at) + "...";
        if (TextSize(f, em, t).x <= width) return t;
    }
    return "";
}

// the ink of capital letters in a line drawn at y = 0 (design px)
static void Caps(FontId f, float em, float* top, float* bottom)
{
    ImFontBaked* b = Fonts_Get(f)->GetFontBaked(Fonts_Size(f, em * K));
    const ImFontGlyph* g = b->FindGlyph('H');
    const float scale = Fonts_Size(f, em * K) / b->Size / K;
    *top = g->Y0 * scale;
    *bottom = g->Y1 * scale;
}

void TextMiddle(FontId f, float em, Rect r, ImU32 c, const std::string& s)
{
    float t, b;
    Caps(f, em, &t, &b);
    Text(f, em, r.x + (r.w - TextSize(f, em, s).x) / 2, r.y + r.h / 2 - (t + b) / 2, c, s);
}

void TextOutlined(FontId f, float em, float x, float y, ImU32 c, ImU32 line, float thick, const std::string& s)
{
    for (int i = 0; i < 16; i++)
    {
        const float a = (float)i * 6.2831853f / 16;
        Text(f, em, x + std::cos(a) * thick, y + std::sin(a) * thick, line, s);
    }
    Text(f, em, x, y, c, s);
}

// what was added to the list since `from`, turned around (x, y)
static void Turn(int from, float x, float y, float deg)
{
    const float a = deg * 3.14159265f / 180;
    const ImVec2 p = P(x, y);
    ImGui::ShadeVertsTransformPos(L, from, L->VtxBuffer.Size, p, std::cos(a), std::sin(a), p);
}

// ---------------------------------------------------------------- the burst

static const float BurstPts[][2] = { { 50, 0 }, { 61, 22 }, { 85, 8 }, { 78, 33 }, { 100, 40 }, { 80, 55 }, { 95, 78 }, { 68, 72 }, { 62, 100 }, { 48, 78 },
                                     { 30, 96 }, { 30, 72 }, { 4, 82 }, { 18, 58 }, { 0, 42 }, { 22, 34 }, { 12, 10 }, { 38, 22 } };
static const int BurstN = IM_ARRAYSIZE(BurstPts);

static void BurstShape(Rect r, float grow, float off, ImVec2* out)
{
    for (int i = 0; i < BurstN; i++)
        out[i] = P(r.x + r.w / 2 + (BurstPts[i][0] / 100 - 0.5f) * r.w * grow + off, r.y + r.h / 2 + (BurstPts[i][1] / 100 - 0.5f) * r.h * grow + off);
}

bool BurstHit(Rect r, ImVec2 p)
{
    bool in = false;
    for (int i = 0, j = BurstN - 1; i < BurstN; j = i++)
    {
        const float xi = r.x + BurstPts[i][0] / 100 * r.w, yi = r.y + BurstPts[i][1] / 100 * r.h;
        const float xj = r.x + BurstPts[j][0] / 100 * r.w, yj = r.y + BurstPts[j][1] / 100 * r.h;
        if ((yi > p.y) != (yj > p.y) && p.x < (xj - xi) * (p.y - yi) / (yj - yi) + xi) in = !in;
    }
    return in;
}

// a word with a gap between its letters; c = 0: only measured
static float Word(const std::string& s, float em, float gap, float x, float y, ImU32 c)
{
    const float from = x;
    for (char ch : s)
    {
        const std::string one(1, ch);
        if (c) Text(FontHead, em, x, y, c, one);
        x += TextSize(FontHead, em, one).x + gap;
    }
    return x - from - gap;
}

void Burst(Rect r, const char* word, bool hover, bool press, bool focus)
{
    const float grow = press ? 0.98f : hover ? 1.06f : 1.0f, off = press ? 3.0f : 0.0f;
    ImVec2 p[BurstN];
    BurstShape(r, grow, off + (press ? 2.0f : 6.0f), p);
    L->AddConcavePolyFilled(p, BurstN, IM_COL32(17, 17, 17, 230));
    BurstShape(r, grow, off, p);
    L->AddConcavePolyFilled(p, BurstN, hover && !press ? RedHot : Red);
    L->AddPolyline(p, BurstN, Ink, ImDrawFlags_Closed, 3.2f * K);
    if (focus)
    {
        BurstShape(r, grow * 0.86f, off, p);
        L->AddPolyline(p, BurstN, Yellow, ImDrawFlags_Closed, 2.5f * K);
    }

    std::string lines[2];
    int n = 1;
    for (const char* c = word; *c; c++) { if (*c == '\n') n = 2; else lines[n - 1] += *c; }
    float em = 44 * grow, wide = 1, top, bottom;
    for (int i = 0; i < n; i++) wide = std::max(wide, Word(lines[i], em, 2.5f, 0, 0, 0));
    Caps(FontHead, em, &top, &bottom);
    // the word stays inside the burst's middle
    const float k = std::min(1.0f, std::min(r.w * 0.60f * grow / wide, r.h * 0.46f * grow / (bottom - top + (float)(n - 1) * em * 1.02f)));
    em *= k; top *= k; bottom *= k;
    const float tall = bottom - top + (float)(n - 1) * em * 1.02f, gap = 2.5f * k, line = 2.4f * std::max(0.6f, k);
    float y = r.y + r.h / 2 + off + 2 - tall / 2 - top;
    for (int i = 0; i < n; i++, y += em * 1.02f)
    {
        const float x = r.x + r.w / 2 + off - Word(lines[i], em, gap, 0, 0, 0) / 2;
        Word(lines[i], em, gap, x + 3, y + 3, Ink);
        for (int a = 0; a < 16; a++) Word(lines[i], em, gap, x + std::cos((float)a * 0.3926991f) * line, y + std::sin((float)a * 0.3926991f) * line, Ink);
        Word(lines[i], em, gap, x, y, White);
    }
}

// ---------------------------------------------------------------- captions, panels

static const float CaptionEm = 15;

float CaptionHeight(const std::string& s, float w, bool bar) { return std::ceil(TextSize(FontBody, CaptionEm, Upper(s), w - 30).y) + 22 + (bar ? 26.0f : 0.0f); }

static void Bar(Rect r, double part, float phase)
{
    Fill(r, Ink);
    const Rect in = { r.x + 3, r.y + 3, r.w - 6, r.h - 6 };
    Fill(in, White);
    const float end = in.x + in.w * (float)std::min(1.0, std::max(0.03, part));   // (never empty: the stripes that move say it is at work)
    const Rect full = { in.x, in.y, end - in.x, in.h };
    Fill(full, BlueLight);
    L->PushClipRect(P(full.x, full.y), P(end, full.y + full.h), true);
    for (float x = in.x - in.h - 16 + std::fmod(phase, 16.0f); x < end; x += 16)
    {
        const ImVec2 q[4] = { P(x + in.h, in.y), P(x + in.h + 8, in.y), P(x + 8, in.y + in.h), P(x, in.y + in.h) };
        L->AddConvexPolyFilled(q, 4, Blue);
    }
    L->PopClipRect();
}

void Caption(Rect r, float deg, ImU32 bg, ImU32 fg, const std::string& s, double part, float phase)
{
    const int from = L->VtxBuffer.Size;
    smooth = deg != 0;
    Fill({ r.x + 5, r.y + 5, r.w, r.h }, Ink);
    Fill(r, Ink);
    Fill({ r.x + 3, r.y + 3, r.w - 6, r.h - 6 }, bg);
    smooth = false;
    Text(FontBody, CaptionEm, r.x + 15, r.y + 10, fg, Upper(s), r.w - 30);
    if (part >= 0) Bar({ r.x + 17, r.y + r.h - 30, r.w - 34, 18 }, part, phase);
    if (deg != 0) Turn(from, r.x + r.w / 2, r.y + r.h / 2, deg);
}

void Frame(Rect r)
{
    Fill({ r.x + 5, r.y + 5, r.w, r.h }, Ink);
    Fill(r, Paper);
    Border(r, Ink, 3);
}

void Tag(float x, float y, const char* s)
{
    const Rect r = { x, y, std::ceil(TextSize(FontHead, 20, s).x) + 18, 27 };
    Fill(r, Yellow);
    Border(r, Ink, 1);
    TextMiddle(FontHead, 20, r, Ink, s);
}

void TiltedTag(float x, float y, const std::string& s, float deg)
{
    const int from = L->VtxBuffer.Size;
    const Rect r = { x, y, std::ceil(TextSize(FontHead, 17, s).x) + 20, 31 };
    smooth = true;
    Fill({ r.x + 4, r.y + 4, r.w, r.h }, Ink);
    Fill(r, Ink);
    Fill({ r.x + 2.5f, r.y + 2.5f, r.w - 5, r.h - 5 }, Yellow);
    smooth = false;
    TextMiddle(FontHead, 17, r, Ink, s);
    Turn(from, x, y, deg);
}

void Tick(float x, float y, float z, ImU32 c, float thick)
{
    const ImVec2 p[3] = { P(x, y + z * 0.55f), P(x + z * 0.36f, y + z * 0.88f), P(x + z, y + z * 0.1f) };
    L->AddPolyline(p, 3, c, 0, thick * K);
}

void FocusRing(Rect r) { Border({ r.x - 4, r.y - 4, r.w + 8, r.h + 8 }, BlueInk, 2.5f); }
}
