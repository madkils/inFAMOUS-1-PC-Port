// settings.cpp -- see settings.h. The rules for a line are those of the game's menu (engine/libs/video/vk_overlay.cpp).
#include "settings.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
namespace fs = std::filesystem;

static std::string Trim(const std::string& s)
{
    const size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

static std::map<std::string, std::string> Pairs(const Json& j)
{
    std::map<std::string, std::string> m;
    for (const auto& p : j.o) m[p.first] = p.second.s;
    return m;
}

void Settings::Load(const Json& launcher, const std::string& dataFolder)
{
    folder = dataFolder;
    rows.clear();
    for (const Json& g : launcher["groups"].a)
        for (const Json& j : launcher["settings"].a)
        {
            if (j["group"].s != g["id"].s) continue;
            Setting s;
            s.group = g["id"].s; s.label = j["label"].s; s.help = j["help"].s;
            for (const Json& c : j["choices"].a) s.choices.push_back({ c["label"].s, Pairs(c["set"]) });
            const Json& slider = j["slider"];
            s.key = slider["key"].s;
            s.min = slider["min"].Num(0); s.max = slider["max"].Num(100); s.step = std::max(1.0, slider["step"].Num(1));
            s.defaults = Pairs(j["defaults"]);
            if (!s.choices.empty() || !s.key.empty()) rows.push_back(s);
        }
    Reread();
}

void Settings::Reread()
{
    lines.clear();
    std::ifstream f(fs::u8path(folder + "/settings.ini"), std::ios::binary);
    for (std::string l; std::getline(f, l);)
    {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        lines.push_back(l);
    }
}

// the key of a line; "" for a comment, a heading, or no line at all
static std::string KeyOf(const std::string& line)
{
    const std::string t = Trim(line);
    const size_t eq = t.find('=');
    return t.empty() || t[0] == '#' || t[0] == ';' || t[0] == '[' || eq == std::string::npos ? "" : Trim(t.substr(0, eq));
}

std::string Settings::Get(const Setting& s, const std::string& key) const
{
    std::string v;
    for (const std::string& l : lines) if (KeyOf(l) == key) v = Trim(l.substr(l.find('=') + 1));   // (the last one counts)
    if (!v.empty()) return v;
    const auto d = s.defaults.find(key);
    return d == s.defaults.end() ? "" : d->second;
}

void Settings::Put(const std::string& key, const std::string& value)
{
    bool there = false;
    for (std::string& l : lines) if (KeyOf(l) == key) { l = key + "=" + value; there = true; }
    if (!there) lines.push_back(key + "=" + value);
}

// written beside it and then put in its place, so it is never half a file
bool Settings::Save()
{
    std::error_code e;
    fs::create_directories(fs::u8path(folder), e);
    const fs::path to = fs::u8path(folder + "/settings.ini"), part = fs::u8path(folder + "/settings.ini.new");
    bool good;
    {
        std::ofstream f(part, std::ios::binary | std::ios::trunc);
        for (const std::string& l : lines) f << l << "\r\n";
        f.flush();
        good = f.good();
    }
    if (good) { fs::rename(part, to, e); good = !e; }
    if (!good) fs::remove(part, e);
    return good;
}

int Settings::Chosen(const Setting& s) const
{
    for (size_t i = 0; i < s.choices.size(); i++)
    {
        bool all = true;
        for (const auto& w : s.choices[i].set) all = all && Get(s, w.first) == w.second;
        if (all) return (int)i;
    }
    return -1;
}

std::string Settings::Value(const Setting& s) const
{
    if (s.choices.empty()) return Get(s, s.key);
    const int i = Chosen(s);
    return i < 0 ? "Your own" : s.choices[(size_t)i].label;   // (set in the game's menu or by hand)
}

bool Settings::Step(const Setting& s, int dir)
{
    Reread();
    if (s.choices.empty())
    {
        const double v = std::atof(Get(s, s.key).c_str()), next = (dir > 0 ? std::floor(v / s.step + 1e-6) + 1 : std::ceil(v / s.step - 1e-6) - 1) * s.step;
        char text[32];
        std::snprintf(text, sizeof text, "%.0f", next > s.max ? s.min : next < s.min ? s.max : next);   // (round again at its end)
        Put(s.key, text);
    }
    else
    {
        const int n = (int)s.choices.size(), i = Chosen(s);
        for (const auto& w : s.choices[(size_t)(i < 0 ? 0 : (i + dir + n) % n)].set) Put(w.first, w.second);
    }
    return Save();
}

bool Settings::Reset()
{
    Reread();
    for (const Setting& s : rows) for (const auto& w : s.defaults) Put(w.first, w.second);
    return Save();
}
