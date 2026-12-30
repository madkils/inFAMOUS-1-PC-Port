// json.h -- a small reader for the port's own well-formed files (recomplauncher.json, work/setup.json). What is not there reads as empty.
#pragma once
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

struct Json
{
    enum Type { Null, Bool, Number, String, Array, Object } type = Null;
    bool b = false;
    std::string s;                                    // a String, or a Number as it was written
    std::vector<Json> a;
    std::vector<std::pair<std::string, Json>> o;      // in the file's order

    const Json& operator[](const char* k) const
    {
        static const Json none;
        for (const auto& m : o) if (m.first == k) return m.second;
        return none;
    }
    double Num(double other) const { return type == Number ? std::atof(s.c_str()) : other; }

    static Json Read(const std::string& text)
    {
        const char* p = text.c_str();
        if (text.rfind("\xEF\xBB\xBF", 0) == 0) p += 3;
        return Value(p, text.c_str() + text.size(), 0);
    }

private:
    static void Space(const char*& p, const char* end) { while (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) p++; }
    static bool Eat(const char*& p, const char* end, char c) { Space(p, end); if (p < end && *p == c) { p++; return true; } return false; }

    static void Put(std::string& s, unsigned u)
    {
        if (u < 0x80) s += (char)u;
        else if (u < 0x800) { s += (char)(0xC0 | u >> 6); s += (char)(0x80 | (u & 63)); }
        else if (u < 0x10000) { s += (char)(0xE0 | u >> 12); s += (char)(0x80 | (u >> 6 & 63)); s += (char)(0x80 | (u & 63)); }
        else { s += (char)(0xF0 | u >> 18); s += (char)(0x80 | (u >> 12 & 63)); s += (char)(0x80 | (u >> 6 & 63)); s += (char)(0x80 | (u & 63)); }
    }

    static std::string Text(const char*& p, const char* end)   // after the first quote
    {
        std::string s;
        auto four = [&] { unsigned u = (unsigned)std::strtoul(std::string(p, 4).c_str(), nullptr, 16); p += 4; return u; };
        while (p < end && *p != '"')
        {
            if (*p != '\\') { s += *p++; continue; }
            if (++p >= end) break;
            const char c = *p++;
            if (c == 'n') s += '\n';
            else if (c == 't') s += '\t';
            else if (c == 'r' || c == 'b' || c == 'f') s += ' ';
            else if (c == 'u' && end - p >= 4)
            {
                unsigned u = four();
                if (u >= 0xD800 && u < 0xDC00 && end - p >= 6 && p[0] == '\\' && p[1] == 'u') { p += 2; u = 0x10000 + ((u - 0xD800) << 10) + (four() - 0xDC00); }
                Put(s, u);
            }
            else s += c;
        }
        if (p < end) p++;
        return s;
    }

    static Json Value(const char*& p, const char* end, int deep)
    {
        Json j;
        Space(p, end);
        if (p >= end || deep > 50) { p = end; return j; }
        if (Eat(p, end, '"')) { j.type = String; j.s = Text(p, end); }
        else if (Eat(p, end, '{'))
        {
            j.type = Object;
            while (!Eat(p, end, '}') && p < end)
            {
                if (!Eat(p, end, '"')) { p = end; break; }
                std::string k = Text(p, end);
                Eat(p, end, ':');
                j.o.emplace_back(k, Value(p, end, deep + 1));
                Eat(p, end, ',');
            }
        }
        else if (Eat(p, end, '['))
        {
            j.type = Array;
            while (!Eat(p, end, ']') && p < end) { j.a.push_back(Value(p, end, deep + 1)); Eat(p, end, ','); }
        }
        else
        {
            const char* from = p;
            while (p < end && !std::strchr(",}] \t\r\n", *p)) p++;
            const std::string w(from, p);
            if (w == "true" || w == "false") { j.type = Bool; j.b = w == "true"; }
            else if (w != "null") { j.type = Number; j.s = w; }
            if (p == from) p++;   // never stands still
        }
        return j;
    }
};
