// script.cpp -- see script.h.
#include "script.h"
#include <algorithm>
#include <cstdlib>
#include <initializer_list>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

std::wstring Wide(const std::string& s)
{
    std::wstring w((size_t)MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), (int)w.size());
    return w;
}

// an argument quoted the way Windows splits them again
static std::string Arg(const std::string& s)
{
    std::string o = " \"";
    size_t slashes = 0;
    for (char c : s)
    {
        if (c == '\\') { slashes++; continue; }
        o.append(c == '"' ? slashes * 2 + 1 : slashes, '\\');
        o += c;
        slashes = 0;
    }
    o.append(slashes * 2, '\\');
    return o + "\"";
}

// this program's variables, with these changed ("" takes one out)
static std::wstring Environment(const std::map<std::string, std::string>& changes)
{
    std::map<std::wstring, std::wstring> all;
    wchar_t* const from = GetEnvironmentStringsW();
    for (const wchar_t* p = from; p && *p; p += wcslen(p) + 1)
        if (const wchar_t* eq = wcschr(p + 1, L'=')) all[std::wstring(p, eq)] = eq + 1;   // (p + 1: "=C:=..." is one, too)
    if (from) FreeEnvironmentStringsW(from);
    for (const auto& c : changes)
    {
        const std::wstring name = Wide(c.first);
        for (auto i = all.begin(); i != all.end();) i = _wcsicmp(i->first.c_str(), name.c_str()) ? std::next(i) : all.erase(i);
        if (!c.second.empty()) all[name] = Wide(c.second);
    }
    std::wstring block;
    for (const auto& v : all) { block += v.first + L"=" + v.second; block += L'\0'; }
    return block + L'\0';
}

bool Script::Start(const std::string& root, const std::string& script, const std::vector<std::string>& args, const std::map<std::string, std::string>& environment, bool keep,
                   const std::string& python)
{
    Stop();
    code = -1; error = 0; part = 0; kept = keep;
    lines.clear();
    titles.clear();
    blank = 0;
    title = detail = stopped = wrong = wrongId = rest = "";
    since = said = GetTickCount64();

    wchar_t sys[MAX_PATH];
    const std::wstring exe = python.empty() ? std::wstring(sys, GetSystemDirectoryW(sys, MAX_PATH)) + L"\\WindowsPowerShell\\v1.0\\powershell.exe" : Wide(python);
    std::string words;
    for (const std::string& a : args) words += Arg(a);
    // -ExecutionPolicy Bypass is for this one start, as in Setup.cmd: Windows runs no script file otherwise
    std::wstring line = L"\"" + exe + (python.empty() ? L"\" -NoProfile -ExecutionPolicy Bypass -File" : L"\" -I") + Wide(Arg(root + "\\tools\\" + script) + words);
    std::wstring name = Wide("inFAMOUS PC port: at work (closing this window stops it)"), env = Environment(environment);

    // what it says comes through a pipe. Only the pipe's end goes to the script, no other handle of this program
    SECURITY_ATTRIBUTES sa = { sizeof sa, nullptr, TRUE };
    HANDLE in = nullptr, out = nullptr;
    if (!CreatePipe(&in, &out, &sa, 1 << 20)) { error = GetLastError(); return false; }
    SetHandleInformation(in, HANDLE_FLAG_INHERIT, 0);
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<char> list(size);
    STARTUPINFOEXW si = {};
    si.StartupInfo.cb = sizeof si;
    si.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)list.data();
    InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &size);
    UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &out, sizeof out, nullptr, nullptr);
    si.StartupInfo.lpTitle = name.data();
    si.StartupInfo.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
    si.StartupInfo.wShowWindow = SW_SHOWMINNOACTIVE;
    si.StartupInfo.hStdOutput = si.StartupInfo.hStdError = out;
    PROCESS_INFORMATION pi = {};
    const BOOL ok = CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, TRUE, CREATE_NEW_CONSOLE | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT,
                                   env.data(), Wide(root).c_str(), &si.StartupInfo, &pi);
    error = ok ? 0 : GetLastError();
    DeleteProcThreadAttributeList(si.lpAttributeList);
    CloseHandle(out);
    if (!ok) { CloseHandle(in); return false; }

    // the script and all it starts in one group: "Stop", or the end of this program, ends all of it
    if (!keep) job = CreateJobObjectW(nullptr, nullptr);
    if (job)
    {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION info = {};
        info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject((HANDLE)job, JobObjectExtendedLimitInformation, &info, sizeof info);
        AssignProcessToJobObject((HANDLE)job, pi.hProcess);
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    process = pi.hProcess;
    pipe = in;
    return running = true;
}

void Script::Close()
{
    for (void** h : { &pipe, &job, &process }) { if (*h) CloseHandle((HANDLE)*h); *h = nullptr; }
    running = false;
}

void Script::Stop()
{
    if (running && !kept) { if (job) TerminateJobObject((HANDLE)job, 1); else TerminateProcess((HANDLE)process, 1); WaitForSingleObject((HANDLE)process, 3000); }
    Close();
}

// recomplauncher.ps1 and check_game.ps1 write UTF-8, the others in the code page of a console
static std::string Utf8(const std::string& s)
{
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), nullptr, 0)) return s;
    DWORD page = 437;
    GetLocaleInfoEx(LOCALE_NAME_SYSTEM_DEFAULT, LOCALE_IDEFAULTCODEPAGE | LOCALE_RETURN_NUMBER, (LPWSTR)&page, sizeof page / sizeof(wchar_t));
    std::wstring w((size_t)MultiByteToWideChar(page, 0, s.data(), (int)s.size(), nullptr, 0), L'\0');
    MultiByteToWideChar(page, 0, s.data(), (int)s.size(), w.data(), (int)w.size());
    std::string o((size_t)WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), o.data(), (int)o.size(), nullptr, nullptr);
    return o;
}

void Script::Line(std::string l)
{
    while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
    if (const size_t over = l.rfind('\r'); over != std::string::npos) l.erase(0, over + 1);   // (a line written over)
    if (l.empty()) { blank = lines.size(); return; }
    l = Utf8(l);
    if (l.rfind("progress ", 0) == 0)
    {
        char* end = nullptr;
        part = std::min(1.0, std::max(part, std::strtod(l.c_str() + 9, &end)));
        while (*end == ' ') end++;
        const std::string text = end;
        if (text.rfind("Stopped: ", 0) == 0) { stopped = text.substr(9); return; }
        const size_t colon = text.find(": ");
        title = text.substr(0, colon);
        detail = colon == std::string::npos ? "" : text.substr(colon + 2);
        if (std::find(titles.begin(), titles.end(), title) == titles.end()) titles.push_back(title);
        return;
    }
    if (l.rfind("wrong-input ", 0) == 0)
    {
        const size_t space = l.find(' ', 12);
        wrongId = l.substr(12, space == std::string::npos ? space : space - 12);
        wrong = space == std::string::npos ? "" : l.substr(space + 1);
        return;
    }
    lines.push_back(l);
    if (lines.size() > 4000) { lines.erase(lines.begin(), lines.begin() + 1000); blank = blank > 1000 ? blank - 1000 : 0; }
}

void Script::Read()
{
    char part_[16384];
    for (DWORD there = 0, got = 0; PeekNamedPipe((HANDLE)pipe, nullptr, 0, nullptr, &there, nullptr) && there;)
    {
        if (!ReadFile((HANDLE)pipe, part_, std::min<DWORD>(there, sizeof part_), &got, nullptr) || !got) break;
        rest.append(part_, got);
    }
    for (size_t at; (at = rest.find('\n')) != std::string::npos; rest.erase(0, at + 1)) Line(rest.substr(0, at));
}

// "(3 min)" counts on by itself while a tool says nothing: that is no new word
static std::string NoClock(std::string s)
{
    const size_t a = s.rfind('('), b = s.rfind(" min");
    return a != std::string::npos && b != std::string::npos && b > a ? s.substr(0, a) : s;
}

bool Script::Poll()
{
    if (!running) return false;
    const size_t had = lines.size();
    const std::string was = title + NoClock(detail), wasAll = title + detail;
    const bool over = WaitForSingleObject((HANDLE)process, 0) == WAIT_OBJECT_0;   // first: what it said at its end is then in the pipe
    Read();
    if (lines.size() != had || title + NoClock(detail) != was) said = GetTickCount64();
    if (over)
    {
        DWORD c = 0;
        GetExitCodeProcess((HANDLE)process, &c);
        code = (int)c;
        if (!rest.empty()) Line(rest);
        rest.clear();
        Close();
    }
    return over || lines.size() != had || title + detail != wasAll;
}

unsigned long long Script::Minutes(bool quiet) const { return (GetTickCount64() - (quiet ? said : since)) / 60000; }
#ifdef PORT_WINDOW_TEST
void Script::TestClock(unsigned minutes, unsigned quiet) { since = GetTickCount64() - minutes * 60000ull; said = GetTickCount64() - quiet * 60000ull; }
#endif

std::string Script::Value(const std::string& name) const
{
    for (size_t i = lines.size(); i-- > 0;) if (lines[i].rfind(name + ": ", 0) == 0) return lines[i].substr(name.size() + 2);
    return "";
}

std::string Script::Last() const
{
    std::string s;
    for (size_t i = std::min(blank, lines.size()); i < lines.size(); i++) if (lines[i].rfind("Details: ", 0)) s += (s.empty() ? "" : "\n") + lines[i];
    return s;
}

bool StartProgram(const std::string& exe, const std::string& args, const std::string& folder)
{
    std::wstring line = L"\"" + Wide(exe) + L"\" " + Wide(args);
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(Wide(exe).c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, Wide(folder).c_str(), &si, &pi)) return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

bool GameWindowIsUp()
{
    bool up = false;
    EnumWindows([](HWND w, LPARAM found) -> BOOL {
        DWORD pid = 0;
        wchar_t name[MAX_PATH * 4] = L"";
        DWORD n = ARRAYSIZE(name);
        if (!IsWindowVisible(w)) return TRUE;
        GetWindowThreadProcessId(w, &pid);
        const HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!p) return TRUE;
        if (!QueryFullProcessImageNameW(p, 0, name, &n)) name[0] = 0;
        CloseHandle(p);
        const wchar_t* file = wcsrchr(name, L'\\');
        *(bool*)found = file && !_wcsicmp(file + 1, L"InfamousRecomp.exe");
        return !*(bool*)found;
    }, (LPARAM)&up);
    return up;
}
