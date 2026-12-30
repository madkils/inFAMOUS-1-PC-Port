// script.h -- runs the port's own scripts (tools\*.ps1, and *.py with the Python that comes with the download) and follows what they say. The scripts do all the work; this program only starts them,
// in a console window of their own, minimized to the taskbar, and reads their lines.
#pragma once
#include <map>
#include <string>
#include <vector>

struct Script
{
    bool running = false;
    int code = -1;                     // when it is over: its exit code
    unsigned long error = 0;           // Windows' own error when it could not be started
    std::vector<std::string> lines;    // everything it said, without the progress lines
    // "progress <0..1> <title>[: <detail>]" and "wrong-input <id> <reason>" (tools\recomplauncher.ps1)
    double part = 0;
    std::vector<std::string> titles;   // all there were
    std::string title, detail, stopped, wrong, wrongId;

    // keep: it goes on when this program ends, or lets go of it (the game). python: what runs a .py
    bool Start(const std::string& root, const std::string& script, const std::vector<std::string>& args, const std::map<std::string, std::string>& environment = {},
               bool keep = false, const std::string& python = "");
    bool Poll();                       // reads what is there; true when something changed
    void Stop();                       // the script, and all it started
    std::string Value(const std::string& name) const;   // "title: BCES00220" -> "BCES00220", the last one; "" when there is none
    std::string Last() const;          // what it said after its last empty line: there the scripts say why they stop
    unsigned long long Minutes(bool quiet) const;   // since its start, or since its last new word
#ifdef PORT_WINDOW_TEST
    void TestClock(unsigned minutes, unsigned quiet);
#endif
    ~Script() { Stop(); }

private:
    void *process = nullptr, *job = nullptr, *pipe = nullptr;
    unsigned long long since = 0, said = 0;   // in milliseconds: its start, its last new word
    bool kept = false;
    std::string rest;                  // a line that is not whole yet
    size_t blank = 0;                  // how many lines there were at the last empty one
    void Read();
    void Line(std::string l);
    void Close();
};

std::wstring Wide(const std::string& utf8);
bool StartProgram(const std::string& exe, const std::string& args, const std::string& folder);
bool GameWindowIsUp();                 // the game's own window
