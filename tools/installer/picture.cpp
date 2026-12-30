// picture.cpp -- the picture on the left: a city on the water at night, and lightning in its tallest tower. All of it is drawn here, out of
// boxes, lines and dots; nothing of any game is in it. The places are design pixels (600 x 640), so it is as sharp at every scale.
#include "comic.h"
#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <vector>

namespace
{
struct Color { float r, g, b; };
const Color Bolt = { 120, 196, 255 }, Lamp = { 255, 214, 120 };
const float SkyW = 600, SkyH = 640, TipX = 440, TipY = 214;   // where the lightning strikes

std::vector<Color> canvas;
std::vector<float> glow, core;
int W, H;
float S;
unsigned seed;

float Random() { seed = seed * 1664525u + 1013904223u; return (float)(seed >> 8) / 16777216.0f; }   // the same picture every time
float Random(float a, float b) { return a + (b - a) * Random(); }
float Clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
float ToTip(float x, float y) { return std::sqrt((x - TipX) * (x - TipX) + (y - TipY) * (y - TipY)); }

void Mix(Color& c, Color n, float a) { c.r += (n.r - c.r) * a; c.g += (n.g - c.g) * a; c.b += (n.b - c.b) * a; }

// every pixel whose middle may be in the box; f gets the place in design pixels
template <class F> void Each(float x0, float y0, float x1, float y1, F f)
{
    const int ax = std::max(0, (int)std::floor(x0 * S)), bx = std::min(W, (int)std::ceil(x1 * S) + 1);
    const int ay = std::max(0, (int)std::floor(y0 * S)), by = std::min(H, (int)std::ceil(y1 * S) + 1);
    for (int y = ay; y < by; y++)
        for (int x = ax; x < bx; x++) f((size_t)y * (size_t)W + (size_t)x, ((float)x + 0.5f) / S, ((float)y + 0.5f) / S);
}

// how much of a pixel at p lies between a and b
float Between(float p, float a, float b) { return Clamp01((p - a) * S + 0.5f) * Clamp01((b - p) * S + 0.5f); }

void Box(float x0, float y0, float x1, float y1, Color c, float a = 1)
{
    Each(x0, y0, x1, y1, [&](size_t i, float x, float y) { Mix(canvas[i], c, a * Between(x, x0, x1) * Between(y, y0, y1)); });
}

float ToLine(float x, float y, float ax, float ay, float bx, float by)
{
    const float dx = bx - ax, dy = by - ay, t = Clamp01(((x - ax) * dx + (y - ay) * dy) / std::max(0.0001f, dx * dx + dy * dy));
    return std::sqrt((x - ax - t * dx) * (x - ax - t * dx) + (y - ay - t * dy) * (y - ay - t * dy));
}

void Line(float ax, float ay, float bx, float by, float thick, Color c, float a = 1)
{
    const float r = thick / 2 + 1;
    Each(std::min(ax, bx) - r, std::min(ay, by) - r, std::max(ax, bx) + r, std::max(ay, by) + r,
         [&](size_t i, float x, float y) { Mix(canvas[i], c, a * Clamp01((thick / 2 - ToLine(x, y, ax, ay, bx, by)) * S + 0.5f)); });
}

// ---------------------------------------------------------------- the sky

void Sky()
{
    const float step = 9;
    Each(0, 0, SkyW, SkyH, [&](size_t i, float x, float y) {
        const float t = Clamp01(y / 470), dist = ToTip(x, y);
        Color c = { 15 + 50 * t * t, 21 + 78 * t * t, 46 + 92 * t };
        // rays from the strike, as wide as the gaps between them, their edges one pixel soft
        const float turn = std::atan2(y - TipY, x - TipX) / 6.2831853f * 20, f = turn - std::floor(turn);
        const float soft = std::min(std::min(f, 1 - f), std::fabs(f - 0.5f)) * dist * S * 6.2831853f / 20;
        Mix(c, { 120, 180, 245 }, 0.13f * (f < 0.5f ? Clamp01(0.5f + soft) : Clamp01(0.5f - soft)));
        // blue dots, larger towards the strike
        const int row = (int)(y / step);
        const float ox = (float)(row % 2) * step / 2, gx = (std::floor((x - ox) / step) + 0.5f) * step + ox, gy = ((float)row + 0.5f) * step;
        const float rad = step * 0.46f * std::max(0.0f, 1 - ToTip(gx, gy) / 330);
        if (rad > 0.4f) Mix(c, Bolt, 0.42f * Clamp01((rad - std::sqrt((x - gx) * (x - gx) + (y - gy) * (y - gy))) * S + 0.5f));
        Mix(c, { 170, 220, 255 }, 0.55f * std::max(0.0f, 1 - dist / 210) * std::max(0.0f, 1 - dist / 210));
        canvas[i] = c;
    });
}

// a bank of clouds along the top, lit from below where the lightning comes out of it
void Clouds()
{
    struct Puff { float x, y, r; };
    std::vector<Puff> puffs;
    for (float x = -20; x < SkyW + 40; x += Random(26, 44)) puffs.push_back({ x, Random(-26, -4), Random(30, 52) });
    for (const float lit : { 1.0f, 0.0f })   // the lit edge first, the cloud a little higher over it
        for (const Puff& p : puffs)
            Each(p.x - p.r - 1, p.y - p.r - 1, p.x + p.r + 1, p.y + p.r + 5, [&](size_t i, float x, float y) {
                const float d = std::sqrt((x - p.x) * (x - p.x) + (y - p.y - 3 * lit) * (y - p.y - 3 * lit));
                const Color edge = { 90, 130, 180 }, dark = { 24, 31, 56 };
                Mix(canvas[i], lit > 0 ? edge : dark, Clamp01((p.r - d) * S + 0.5f) * (lit > 0 ? 0.35f + 0.65f * std::max(0.0f, 1 - std::fabs(x - 512) / 200) : 1.0f));
            });
}

// ---------------------------------------------------------------- the city

// one house: its wall, the edge that the lightning lights, its windows
void House(float x0, float y0, float x1, Color wall, float light, float lamps)
{
    Box(x0, y0, x1, SkyH, wall);
    const float near0 = std::max(0.0f, 1 - ToTip((x0 + x1) / 2, y0) / 420) * light;
    Box(x0, y0, x1, y0 + 1.6f, Bolt, near0);
    if ((x0 + x1) / 2 < TipX) Box(x1 - 2, y0, x1, SkyH, Bolt, near0 * 0.8f); else Box(x0, y0, x0 + 2, SkyH, Bolt, near0 * 0.8f);
    if (lamps <= 0) return;
    const float gap = 8, left = x0 + 5 + std::fmod(x1 - x0 - 10, gap) / 2;
    for (float y = y0 + 8; y < SkyH; y += 10)
        for (float x = left; x + 4 < x1 - 3; x += gap)
        {
            const float dice = Random();
            if (dice < lamps) Box(x, y, x + 4, y + 5.5f, Lamp, 0.55f + 0.4f * Random());
            else if (dice < 0.8f) Box(x, y, x + 4, y + 5.5f, { wall.r + 16, wall.g + 20, wall.b + 28 }, 0.7f);
        }
}

void Row(float low, float high, float narrow, float wide, Color wall, float light, float lamps, float roofs)
{
    for (float x = -10; x < SkyW + 10;)
    {
        const float w = Random(narrow, wide), y = Random(high, low);
        if (Random() < roofs)   // a step on the roof, or a water tank on legs
        {
            const float m = x + w / 2;
            if (Random() < 0.5f) House(x + w * 0.22f, y - Random(8, 16), x + w * 0.78f, wall, light, 0);
            else { Box(m - 7, y - 20, m + 7, y - 7, wall); Line(m - 7, y - 20, m, y - 25, 2, wall); Line(m, y - 25, m + 7, y - 20, 2, wall); Box(m - 6, y - 8, m - 4, y, wall); Box(m + 4, y - 8, m + 6, y, wall); }
        }
        House(x, y, x + w, wall, light, lamps);
        x += w + Random(-2, 3);
    }
}

void Bridge(Color c)
{
    const float deck = 452, top = 330, towers[] = { 62, 236 };
    for (float y : { 0.0f, 5.0f }) Line(-10, deck + y, 420, deck + y - 6, 3, c);
    for (float x : towers)
    {
        Box(x - 9, top, x - 4, SkyH, c); Box(x + 4, top, x + 9, SkyH, c);
        for (float y = top + 6; y < deck; y += 27) { Box(x - 6, y, x + 6, y + 4, c); Line(x - 6, y + 4, x + 6, y + 27, 1.6f, c); Line(x + 6, y + 4, x - 6, y + 27, 1.6f, c); }
        Box(x - 2, top - 7, x + 2, top - 3, { 255, 90, 70 });   // its warning light
    }
    auto cable = [&](float x) {   // hung between the towers
        const float mid = (towers[0] + towers[1]) / 2, half = (towers[1] - towers[0]) / 2;
        const float u = x < towers[0] ? (towers[0] - x) / half : x > towers[1] ? (x - towers[1]) / half : 1 - std::fabs(x - mid) / half;
        return top + (deck - 10 - top) * (x < towers[0] || x > towers[1] ? std::min(1.0f, u * 0.95f) : 1 - (1 - u) * (1 - u));
    };
    for (float x = -10; x < 330; x += 4) Line(x, cable(x), x + 4, cable(x + 4), 2.4f, c);
    for (float x = -8; x < 330; x += 11) Line(x, cable(x), x, deck, 1, c, 0.8f);
}

void Tower(Color wall)
{
    House(400, 380, 482, wall, 1, 0.16f);
    House(410, 322, 472, wall, 1.1f, 0.2f);
    House(421, 284, 461, wall, 1.3f, 0.2f);
    House(431, 262, 451, wall, 1.4f, 0);
    Line(441, 264, TipX, TipY, 3, wall);
    Line(442, 262, TipX, TipY, 1, Bolt);
}

// ---------------------------------------------------------------- the lightning

void Spark(float ax, float ay, float bx, float by, float thick)
{
    const float r = 15 + thick * 9;
    Each(std::min(ax, bx) - r, std::min(ay, by) - r, std::max(ax, bx) + r, std::max(ay, by) + r, [&](size_t i, float x, float y) {
        const float d = ToLine(x, y, ax, ay, bx, by), g = Clamp01(1 - d / r);
        glow[i] = std::max(glow[i], g * g * Clamp01(0.35f + thick * 0.16f));
        core[i] = std::max(core[i], Clamp01((thick / 2 - d) * S + 0.5f));
    });
}

void Lightning(float ax, float ay, float bx, float by, float thick, float wild, int branches)
{
    std::vector<ImVec2> p = { { ax, ay }, { bx, by } };
    for (float bend = wild; p.size() < 34; bend *= 0.55f)
    {
        std::vector<ImVec2> q;
        for (size_t i = 0; i + 1 < p.size(); i++)
        {
            const float dx = p[i + 1].x - p[i].x, dy = p[i + 1].y - p[i].y, off = Random(-bend, bend) / std::max(1.0f, std::sqrt(dx * dx + dy * dy));
            q.push_back(p[i]);
            q.push_back({ (p[i].x + p[i + 1].x) / 2 - dy * off, (p[i].y + p[i + 1].y) / 2 + dx * off });
        }
        q.push_back(p.back());
        p = q;
    }
    for (size_t i = 0; i + 1 < p.size(); i++)
    {
        const float left = 1 - (float)i / (float)p.size();
        Spark(p[i].x, p[i].y, p[i + 1].x, p[i + 1].y, branches ? thick : std::max(0.8f, thick * left));   // (a branch runs out)
    }
    for (int i = 0; i < branches; i++)
    {
        const ImVec2 from = p[(size_t)((float)p.size() * (0.12f + 0.7f * (float)i / (float)branches))];
        const float side = i % 2 ? 1.0f : -1.0f, far = Random(70, 130);
        Lightning(from.x, from.y, from.x + side * far * 0.8f, from.y + far * Random(0.5f, 0.95f), thick * 0.45f, 22, 0);
    }
}

// the inner shadow's darkness at a distance from the edge
float Edge(float e) { return 0.9f / (1 + std::exp((e - 26) / 26)); }
}

void Comic::Picture(unsigned char* out, int w, int h, float scale)
{
    W = w; H = h; S = scale; seed = 2024;
    const size_t n = (size_t)w * (size_t)h;
    canvas.assign(n, {});
    glow.assign(n, 0);
    core.assign(n, 0);

    Sky();
    Clouds();
    Row(420, 350, 26, 52, { 46, 70, 108 }, 0.45f, 0.05f, 0.3f);
    Bridge({ 30, 45, 76 });
    Row(470, 392, 34, 66, { 27, 38, 66 }, 0.8f, 0.12f, 0.6f);
    Tower({ 20, 27, 48 });
    Row(556, 486, 44, 84, { 13, 17, 31 }, 0.9f, 0.1f, 0.7f);
    seed = 77;
    Lightning(520, -12, TipX, TipY, 5, 60, 5);

    Each(0, 0, SkyW, SkyH, [&](size_t i, float x, float y) {
        Color& c = canvas[i];
        Mix(c, Bolt, 0.85f * glow[i]);
        Mix(c, { 250, 253, 255 }, core[i]);
        // the halftone's black dots every 5 px, and the dark edges
        const float hx = std::fmod(x, 5.0f) - 2.5f, hy = std::fmod(y, 5.0f) - 2.5f;
        const float dot = 0.32f * Clamp01((1.6f - std::sqrt(hx * hx + hy * hy)) / 0.6f) * (1 - core[i]);
        const float dark = 1 - (1 - Edge(std::min(x, SkyW - x))) * (1 - Edge(std::min(y, SkyH - y)));
        Mix(c, { 0, 0, 0 }, 1 - (1 - dot) * (1 - dark * 0.8f));
        const float rgb[] = { c.r, c.g, c.b };
        for (int k = 0; k < 3; k++) out[i * 4 + (size_t)k] = (unsigned char)(Clamp01(rgb[k] / 255) * 255 + 0.5f);
        out[i * 4 + 3] = 255;
    });
    canvas = {}; glow = {}; core = {};
}
