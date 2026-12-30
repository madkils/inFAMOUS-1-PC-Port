// comic.h -- the comic look: the burst, the captions, the panels, and the picture on the left. The shapes and colours are those of the
// inFAMOUS 2 port's window. Everything takes design pixels (the window is 1100 x 640 of them); Comic::Begin sets the scale.
#pragma once
#include "fonts.h"
#include "imgui.h"
#include <string>

namespace Comic
{
const ImU32 Ink = IM_COL32(17, 17, 17, 255), Yellow = IM_COL32(246, 226, 122, 255), Paper = IM_COL32(243, 236, 220, 255),
            PaperDeep = IM_COL32(232, 222, 199, 255), Red = IM_COL32(217, 38, 28, 255), RedHot = IM_COL32(240, 62, 44, 255),
            RedInk = IM_COL32(176, 24, 16, 255), Blue = IM_COL32(43, 141, 224, 255), BlueLight = IM_COL32(95, 180, 255, 255),
            BlueInk = IM_COL32(18, 84, 160, 255), GreenInk = IM_COL32(28, 120, 58, 255), Muted = IM_COL32(84, 74, 60, 255),
            White = IM_COL32(255, 255, 255, 255);

struct Rect
{
    float x, y, w, h;
    bool Has(ImVec2 p) const { return p.x >= x && p.x < x + w && p.y >= y && p.y < y + h; }
};

void Begin(ImDrawList* list, float scale);
void Fill(Rect r, ImU32 c);
void Border(Rect r, ImU32 c, float thick);                   // inside r
float Text(FontId f, float em, float x, float y, ImU32 c, const std::string& s, float wrap = 0);   // returns its height
ImVec2 TextSize(FontId f, float em, const std::string& s, float wrap = 0);
void TextMiddle(FontId f, float em, Rect r, ImU32 c, const std::string& s);                        // centred by its ink
void TextOutlined(FontId f, float em, float x, float y, ImU32 c, ImU32 line, float thick, const std::string& s);
std::string Shorten(const std::string& s, FontId f, float em, float width, bool front);            // its start (front) or its end cut away to fit
std::string Shown(const std::string& s);                     // a path or a script's line: Arabic names in it joined and in the order they are read
std::string Upper(std::string s);

bool BurstHit(Rect r, ImVec2 p);
void Burst(Rect r, const char* word, bool hover, bool press, bool focus);     // '\n' starts a second line
float CaptionHeight(const std::string& s, float w, bool bar);
void Caption(Rect r, float deg, ImU32 bg, ImU32 fg, const std::string& s, double part, float phase);   // part < 0: no bar
void Frame(Rect r);                                          // a panel of the page: paper, ink border, hard shadow
void Tag(float x, float y, const char* s);                   // a panel's yellow tag
void TiltedTag(float x, float y, const std::string& s, float deg);
void Tick(float x, float y, float size, ImU32 c, float thick);
void FocusRing(Rect r);

// The left side (picture.cpp): a city at night and a bolt of lightning, drawn by this code. w x h device pixels, opaque RGBA; scale: device
// pixels per design pixel.
void Picture(unsigned char* rgba, int w, int h, float scale);
}
