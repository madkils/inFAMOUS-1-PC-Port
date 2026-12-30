// settings.h -- the launcher's settings: recomplauncher.json says which there are, settings.ini holds them. The game's own menu (F2) writes
// the same file: "KEY=value" lines. Lines this program does not know stay as they are.
#pragma once
#include "json.h"
#include <map>
#include <string>
#include <vector>

struct Setting
{
    struct Choice { std::string label; std::map<std::string, std::string> set; };
    std::string group, label, help;
    std::vector<Choice> choices;                 // empty: a slider
    std::string key;                             // of the slider
    double min = 0, max = 0, step = 1;
    std::map<std::string, std::string> defaults;
};

class Settings
{
public:
    std::vector<Setting> rows;                   // in the file's order, one group after the other

    void Load(const Json& launcher, const std::string& dataFolder);
    void Reread();                               // (the game may have changed the file)
    std::string Value(const Setting& s) const;   // what the row shows
    bool Step(const Setting& s, int dir);        // the next (+1) or the previous (-1) value, saved at once; false: it could not be written
    bool Reset();                                // these rows back to their defaults

private:
    std::string folder;
    std::vector<std::string> lines;
    std::string Get(const Setting& s, const std::string& key) const;
    int Chosen(const Setting& s) const;          // -1: a value that is none of the choices
    void Put(const std::string& key, const std::string& value);
    bool Save();
};
