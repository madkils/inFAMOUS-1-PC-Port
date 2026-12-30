// main.cpp -- "inFAMOUS.exe": the port's installer and launcher in one window (SDL3, and Dear ImGui's draw lists). It lies in the port's
// folder, beside tools\. Not built yet: choose the game, INSTALL!, then PLAY!. Built: PLAY!, settings, update, a report.
//
// The port's own scripts do the work (script.cpp starts them): tools\check_game.ps1, recomplauncher.ps1, start_game.ps1, update_port.ps1,
// report.ps1, shortcut.ps1, steam_shortcut.py. What can be ticked and set, and what it says about it, stands in recomplauncher.json. This
// program downloads nothing, writes only the settings.ini that the game's own menu writes, too, and changes nothing in Windows. (Shortcuts
// and the entry in Steam are made by those scripts, when the player presses the button for it.)
//
// Mouse, keyboard (Tab, arrows, Enter, Esc) and gamepad (d-pad or left stick, A, B).
//   --folder <port>   another folder than the program's own      --game <folder or file>   chooses the game
//   --update          updates at once                            --updated                 started by the program it replaces, after an update
// Only in the test build (build.py --test, PORT_WINDOW_TEST): see "for tests" below.

#include "comic.h"
#include "json.h"
#include "lang.h"
#include "render_sdl.h"
#include "script.h"
#include "settings.h"
#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <initializer_list>

using namespace Comic;
namespace fs = std::filesystem;

static const char* const Title = "inFAMOUS - Beta 2 PC, por Matheus Walysson";
static const char* const Program = "inFAMOUS.exe";
static const int BaseW = 1100, BaseH = 640, SideW = 600;
static const float PageX = SideW + 30, PageW = BaseW - SideW - 66;
static const char* const Intro = "Builds the game from your own copy. Your copy is not changed, and nothing is installed in Windows.";
static const char* const Welcome = "Your game is ready. Point at a setting to see what it does.";

// Setup's steps in the player's words. The scripts' own titles come with every progress line (tools\setup.ps1); one that is not here is
// shown as it is. tools\tests\test_window.ps1 checks that they are still the same.
struct Phase { const char *title, *text; };
static const Phase Phases[] = {
    { "Looking at this PC and your game", "Look at this PC and your game" },
    { "The game's files", "Copy the game's files" },
    { "The game's program and the system modules", "Unlock the game's program" },
    { "The engine", "Put the engine in place" },
    { "Translating and compiling the game", "Build the game (the long part)" },
    { "Preparing the shaders for this PC's graphics card", "Prepare the shaders for your graphics card" } };

// what to do about it, for the exit codes that recomplauncher.json lists; for the others its own text is shown
static const struct { int code; const char* text; } Advice[] = {
    { 69, "Close the game, or let the other setup finish. Then press Try again." },
    { 70, "Unpack the whole zip again, into this folder. Then start this program again." },
    { 73, "Make room on that drive, then press Try again: what is done so far is kept." },
    { 74, "Check the internet connection, then press Try again: it goes on where it stopped." },
    { 79, "Press Try again: what is done so far is kept. If it stops here again, restart the PC and try once more, or report the problem." },
    { 80, "Press Back, then Install again." },
    { 81, "Start it once more. If it stops again, report the problem: the report holds what the game wrote." },
    { 82, "Update the graphics driver, then try again. If that does not help, report the problem." },
    { 83, "Look in your antivirus program for what it took away, and why. If you decide to allow it, press Try again. On a PC of work or school, ask whoever manages it." } };

enum class Page { Broken, Install, Working, Failed, Home, Update };
enum class Work { Install, Update, Play };

static SDL_Window* window;
static SDL_Renderer* renderer;
static SDL_Texture* picture;
static float scale = 1, forcedScale;
static int areaW, areaH;                 // for tests: a screen of this size
static Uint32 pickEvent;

static std::string root, dataFolder;     // the port's folder; the player's own files
static Json launcher;                    // recomplauncher.json
static Settings settings;
static Page page = Page::Install;
static Work work = Work::Install;        // what the pages Working and Failed are about
static Script job, check, report, extra; // the long one; the look at the chosen copy; the report; Steam or the shortcuts
static enum { ToSteam, ToClosedSteam, Shortcuts } extraIs;
static std::string python;               // the one that comes with the download ("": there is none)
static bool canShortcut;                 // tools\shortcut.ps1 is there
static std::string why, broken, caption = T(Intro), help, reportSays, reportZip;
static int code;                         // the exit code of what stopped
static bool gameUp;                      // the game's window was there

static std::string pick, keyFile;        // the chosen copy ("": the one in the port's folder, when own is set), and its key or license file
static bool own, pickGood;
static std::string pickWhat, pickNote, pickNeeds;   // what tools\check_game.ps1 said; pickNeeds: "disc-key" or "rap"
static bool pickingKey, running = true;  // the file window is for the key, not for the game
static fs::file_time_type exeTime;       // this program's file, as it was at the start

// ---------------------------------------------------------------- the port's folder (only read)

static bool IsFile(const std::string& p, bool notEmpty = false)
{
    SDL_PathInfo i;
    return SDL_GetPathInfo(p.c_str(), &i) && i.type == SDL_PATHTYPE_FILE && (!notEmpty || i.size > 0);
}
static bool Exists(const std::string& p) { return !p.empty() && SDL_GetPathInfo(p.c_str(), nullptr); }

static std::string ReadText(const std::string& file)
{
    std::ifstream f(fs::u8path(file), std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

static bool Built()
{
    const std::string b = root + "\\work\\port\\build\\";
    return IsFile(b + "InfamousRecomp.exe", true) && (IsFile(b + "InfamousGame.dll", true) || IsFile(b + "InfamousGame_v2.dll", true)) && IsFile(root + "\\eboot\\EBOOT.elf", true);
}

static bool HasCopy() { return IsFile(root + "\\game\\disc\\PS3_GAME\\PARAM.SFO"); }

static bool CanWrite()
{
    const fs::path t = fs::u8path(root + "\\write-test.tmp");
    bool ok;
    { std::ofstream f(t, std::ios::binary); f << "x"; f.flush(); ok = f.good(); }
    std::error_code e;
    fs::remove(t, e);
    return ok;
}

static std::string Version()   // "v0.1.0" out of port-version.txt's first line
{
    const std::string s = ReadText(root + "\\port-version.txt"), line = s.substr(0, s.find_first_of("\r\n"));
    const size_t v = line.find(" v");
    return v == std::string::npos ? "" : line.substr(v + 1, line.find(' ', v + 1) - v - 1);
}

// "" when everything is there that this program needs
static std::string Missing()
{
    for (const char* f : { "recomplauncher.json", "tools\\recomplauncher.ps1", "tools\\setup.ps1", "tools\\start_game.ps1" })
        if (!IsFile(root + "\\" + f)) return f;
    return launcher["settings"].a.empty() ? "recomplauncher.json" : "";
}

static void ReadPort()
{
    launcher = Json::Read(ReadText(root + "\\recomplauncher.json"));
    // the same place as tools\start_game.ps1: recompdata is there when RecompLauncher installed the port
    SDL_PathInfo i;
    const char* appdata = SDL_getenv("APPDATA");
    dataFolder = root + "\\recompdata";
    if (appdata && *appdata && !(SDL_GetPathInfo(dataFolder.c_str(), &i) && i.type == SDL_PATHTYPE_DIRECTORY)) dataFolder = std::string(appdata) + "\\inFAMOUS-port";
    settings.Load(launcher, dataFolder);
    // (tools\setup_lib.ps1, Get-PortPython)
    python = Json::Read(ReadText(root + "\\config.local.json"))["python"].s;
    if (!IsFile(python)) python = root + "\\ready\\python\\python.exe";
    if (!IsFile(python) || !IsFile(root + "\\tools\\steam_shortcut.py")) python.clear();
    canShortcut = IsFile(root + "\\tools\\shortcut.ps1");
}

// ---------------------------------------------------------------- the player's copy

// Which copy is it, and what is missing? tools\check_game.ps1 only looks, for some seconds; Setup checks it again, all of it.
static void LookAtPick()
{
    pickGood = own || Exists(pick);
    pickWhat = pickNote = pickNeeds = "";
    if (!own && pick.empty()) return;
    if (!pickGood) { pickWhat = T("This can't be opened."); return; }
    pickWhat = own ? T("The copy in the port's folder") : T("Your copy");
    std::vector<std::string> args = { "-Game", own ? root + "\\game\\disc" : pick };
    if (!keyFile.empty()) { args.push_back("-Key"); args.push_back(keyFile); }
    if (IsFile(root + "\\tools\\check_game.ps1")) check.Start(root, "check_game.ps1", args);
}

static void LookedAtPick()
{
    const std::string result = check.Value("result"), what = check.Value("name"), id = check.Value("title"), region = check.Value("region");
    if (result.empty()) return;   // (it did not get that far: Setup looks at the copy itself)
    // the folder around the chosen file, or the only disc image in the chosen folder: that is what was meant
    if (const std::string use = check.Value("use"); !use.empty() && !own && use != pick) { pick = use; LookAtPick(); return; }
    pickGood = result != "no";
    pickNote = T(check.Value("note"));
    pickNeeds = result == "needs" ? check.Value("needs") : "";
    pickNeeds = pickNeeds.substr(0, pickNeeds.find(' '));
    if (result == "ok") pickWhat = T("Ready: ") + (what.empty() ? T("your copy") : what) + (id.empty() ? "" : ", " + id) + (region.empty() ? "" : " (" + region + ")");
    else if (!check.Value("problem").empty()) pickWhat = T(check.Value("problem"));
}

static void SetPick(std::string p)
{
    std::replace(p.begin(), p.end(), '/', '\\');
    while (p.size() > 3 && p.back() == '\\') p.pop_back();
    pick = p; own = false; keyFile.clear();
    caption = T(Intro);
    LookAtPick();
}

static void SetKey(const std::string& p) { keyFile = p; LookAtPick(); }

// The copy to start with: the one that a Setup which was stopped had been given (tools\setup.ps1 keeps it in work\setup.json until the game
// is built), or the one in the port's folder.
static void FindPick()
{
    const Json was = Json::Read(ReadText(root + "\\work\\setup.json"));
    pick = was["game"].s; keyFile = was["key"].s; own = false;
    if (!Exists(keyFile)) keyFile.clear();
    if (Exists(pick)) caption = T("Setup was stopped before it was done. Press Install: it goes on from there.");
    else { pick.clear(); own = Built() || HasCopy(); }
    if (own && !HasCopy()) { pickGood = true; pickWhat = T("The copy in the port's folder"); return; }
    LookAtPick();
}

// ---------------------------------------------------------------- the work

struct Control { int id; Rect r; bool burst, row; };
static std::vector<Control> controls;    // this frame's, in Tab order
static int focus, hot, held, clicked;    // ids, 0: none
static int clickDir = 1;                 // a setting: -1 goes back (right click, left arrow)
static bool showFocus;                   // the ring: only after a key or a pad button
static ImVec2 pointer(-1, -1);           // the mouse, in design pixels

enum { IdBurst = 1, IdFolder, IdFile, IdKey, IdOwn, IdStop, IdLog, IdBack, IdReport, IdIssues, IdUpdate, IdAgain, IdReset, IdSaves, IdLogs, IdSteam, IdShortcut, IdRow = 200 };

static void GoHome(const std::string& say) { page = Page::Home; caption = say; settings.Reread(); }

static void GoInstall(const std::string& say)
{
    page = Page::Install;
    FindPick();
    if (!say.empty()) caption = say;
}

static void Fail(const std::string& reason, int exitCode) { page = Page::Failed; why = reason; code = exitCode; reportSays = reportZip = ""; }

static void Begin(Work what, const char* script, const std::vector<std::string>& args)
{
    work = what;
    // the player's files stay in their own folder (--own-folders); PORT_WINDOW=1: a start that fails ends with one of the known exit
    // codes. (Not RECOMPLAUNCHER=1: that one sees to new versions by itself, and the port then offers none)
    const std::map<std::string, std::string> env = { { "PORT_WINDOW", "1" }, { "RECOMPLAUNCHER", "" }, { "RECOMPLAUNCHER_DATA", "" }, { "RECOMPLAUNCHER_MODE", "" } };
    if (!IsFile(root + "\\tools\\" + script)) { Fail(std::string(T("A file of the port is missing: tools\\")) + script, 70); return; }
    if (job.Start(root, script, args, env, what == Work::Play)) { if (what != Work::Play) page = Page::Working; }
    else Fail(T("Windows PowerShell could not be started (error ") + std::to_string(job.error) + ").", 83);
}

static void ChooseFile(bool key);

static void StartInstall()
{
    if (job.running) return;
    if (!pickNeeds.empty() && keyFile.empty()) { ChooseFile(true); return; }   // (known already: no need to begin and stop)
    if (!pickGood) { caption = pick.empty() ? T("First choose your game, on the right.") : T("This copy can't be used. Choose another one."); return; }
    std::vector<std::string> args = { "--prepare", "--own-folders" };
    if (!own) args.push_back("--game=" + pick);
    if (!own && !keyFile.empty()) args.push_back("--disc-key=" + keyFile);
    check.Stop();
    Begin(Work::Install, "recomplauncher.ps1", args);
}

static void StartUpdate() { if (!job.running) Begin(Work::Update, "update_port.ps1", {}); }

static void StartPlay()
{
    if (job.running) return;
    if (GameWindowIsUp()) { caption = T("The game is already open."); return; }
    page = Page::Home;
    caption = T("Here we go! Starting the game...");
    gameUp = false;
    Begin(Work::Play, "start_game.ps1", { "-Answer", "yes" });
}

static void OpenAddress(const std::string& address)
{
#ifdef PORT_WINDOW_TEST
    std::ofstream(fs::u8path(root + "\\opened.txt"), std::ios::app) << address << "\n";   // (a test opens nothing)
#else
    SDL_OpenURL(address.c_str());
#endif
}
static void OpenPage(const std::string& address) { if (address.rfind("https://", 0) == 0) OpenAddress(address); }

// a file or folder, in the program that Windows opens it with
static void OpenPath(const std::string& path)
{
    std::string url = "file:///";
    for (const char ch : path)
    {
        const unsigned char c = (unsigned char)ch;
        char b[4];
        if (c == '\\') url += '/';
        else if (SDL_isalnum(c) || (c && SDL_strchr("/:._-", c))) url += ch;
        else { SDL_snprintf(b, sizeof b, "%%%02X", c); url += b; }
    }
    OpenAddress(url);
}

// one of the player's folders; made when the game has not been started yet
static void OpenFolder(const std::string& below)
{
    std::error_code e;
    fs::create_directories(fs::u8path(dataFolder + below), e);
    OpenPath(dataFolder + below);
}

static bool Ask(const char* what, const char* yes, const char* no)
{
#ifdef PORT_WINDOW_TEST
    return what && yes && no;   // (nobody is there to answer)
#else
    const SDL_MessageBoxButtonData b[2] = { { SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 0, no }, { 0, 1, yes } };
    const SDL_MessageBoxData d = { SDL_MESSAGEBOX_INFORMATION, window, Title, what, 2, b, nullptr };
    int id = 0;
    return SDL_ShowMessageBox(&d, &id) && id == 1;
#endif
}

// The game in the player's Steam library, or a shortcut to this program on the desktop and in the Start menu: only when they ask for it.
// Not stopped halfway: Steam may be closed at that moment, and is started again at its end.
static void AddToSteam(bool close)
{
    if (extra.running) return;
    std::vector<std::string> args = { "add" };
    if (close) args.push_back("--close-steam");
    extraIs = close ? ToClosedSteam : ToSteam;
    caption = extra.Start(root, "steam_shortcut.py", args, {}, true, python) ? T("Adding the game to Steam...") : T("It could not be added to Steam.");
}

static void MakeShortcuts()
{
    if (extra.running) return;
    extraIs = Shortcuts;
    caption = extra.Start(root, "shortcut.ps1", { "-Desktop", "-StartMenu" }, {}, true) ? T("One moment...") : T("The shortcuts could not be made.");
}

static void ExtraDone()
{
    if (extraIs == ToSteam && extra.code == 3)   // (Steam is running)
    {
        if (Ask(T("Steam is running. It has to be closed for a moment to add the game.\n\nClose Steam now, and start it again afterwards?"), T("Close Steam"), T("Not now"))) { AddToSteam(true); return; }
        caption = T("Not added. It works while Steam is closed.");
        return;
    }
    if (extraIs == Shortcuts && extra.code == 0) caption = T("Made: \"inFAMOUS (PC port)\" on your desktop and in the Start menu.");
    else caption = extra.lines.empty() ? T("That did not work.") : extra.lines.back();
}

static bool StopWork()   // false: the player wants it to go on
{
    if (!job.running || work == Work::Play) return true;
    if (!Ask(T("It is still working. Stop it?\n\nWhat is done so far is kept: start it again to go on."), T("Stop it"), T("Keep going"))) return false;
    job.Stop();
    if (work == Work::Update) { page = Page::Update; caption = T("Stopped. Press Update to go on."); }
    else GoInstall(T("Stopped. Press Install to go on."));
    return true;
}

static void Finished()
{
    code = job.code;
    const bool newProgram = work == Work::Update && exeTime != fs::file_time_type();
    if (work == Work::Play)
    {
        if (code == 0) { running = false; return; }
        SDL_ShowWindow(window);
        SDL_RaiseWindow(window);
        Fail(job.Last(), code == 1 ? 83 : code);
        return;
    }
    if (code == 0 && newProgram)
    {
        // the update brought a new version of this program: that one goes on
        std::error_code e;
        const fs::file_time_type now = fs::last_write_time(fs::u8path(root + "\\" + Program), e);
        if (!e && now != exeTime && StartProgram(root + "\\" + Program, "--updated", root)) { running = false; return; }
    }
    if (code == 0) ReadPort();
    if (code == 0 && Built()) { GoHome(work == Work::Update ? T("Up to date. Press Play!") : T("Done! Your game is ready. Press Play!")); return; }
    if (code == 0 && work == Work::Update) { GoInstall(T("The new version is here. Press Install.")); return; }
    std::string reason = !job.stopped.empty() ? job.stopped : !job.wrong.empty() ? job.wrong : job.Last();
    if (code == 0) { reason = T("The game was built, but its files are gone from work\\port\\build again."); code = 83; }
    // 1 is PowerShell's own: it was not allowed to run the script, or it was closed
    else if (code == 1 && job.lines.empty() && job.title.empty()) { reason = T("Windows did not let the port's script run."); code = 83; }
    else if (job.stopped.empty() && job.wrong.empty() && launcher["exit_codes"][std::to_string(code).c_str()].s.empty()) { reason = T("The script was closed before it was done."); code = 79; }
    Fail(reason, code);
}

// true when something on the screen changed
static bool FollowWork()
{
    bool changed = false;
    if (check.running && check.Poll()) { changed = true; if (!check.running) LookedAtPick(); }
    if (report.running && report.Poll())
    {
        changed = true;
        if (!report.running)
        {
            reportZip = report.code == 0 ? report.Value("The report") : "";
            reportSays = report.code == 0 ? T("The report is ready, a zip on your desktop. Look into it, then attach it to a new issue on the port's page.") :
                                            T("The report could not be made. Please add the file work\\logs\\setup.log to your issue yourself.");
        }
    }
    if (extra.running && extra.Poll()) { changed = true; if (!extra.running) ExtraDone(); }
    if (!job.running) return changed;
    if (work == Work::Play && !gameUp && GameWindowIsUp()) { gameUp = true; SDL_HideWindow(window); }   // it comes back when the game stops with an error
    changed = job.Poll() || changed;
    if (!job.running) { Finished(); return true; }
    return changed;
}

// ---------------------------------------------------------------- the controls

// true when it was pressed since the last frame
static bool Add(int id, Rect r, bool burst = false, bool row = false)
{
    controls.push_back({ id, r, burst, row });
    if (clicked != id) return false;
    clicked = 0;
    return true;
}

static int HitTest()
{
    for (size_t i = controls.size(); i-- > 0;)
        if (controls[i].burst ? BurstHit(controls[i].r, pointer) : controls[i].r.Has(pointer)) return controls[i].id;
    return 0;
}

static const Control* Find(int id)
{
    for (const Control& c : controls) if (c.id == id) return &c;
    return nullptr;
}

static void Press(int id, int dir) { clicked = id; clickDir = dir; }

static void MoveFocus(int dx, int dy, bool byTab)
{
    if (controls.empty()) return;
    const Control* from = Find(focus);
    if (from && from->row && dx && !byTab && showFocus) { Press(focus, dx); return; }   // a setting: the next or the previous value
    showFocus = true;
    if (!from) { focus = controls[0].id; return; }
    if (byTab)
    {
        const int n = (int)controls.size(), i = (int)(from - controls.data());
        focus = controls[(size_t)((i + dx + n) % n)].id;
        return;
    }
    // the nearest one that way. What is off to the side counts double, but not what is straight above or below: a setting's row is as
    // wide as the page, and its middle far from a button's
    float best = 1e9f;
    const float x = from->r.x + from->r.w / 2, y = from->r.y + from->r.h / 2;
    for (const Control& c : controls)
    {
        const float cx = c.r.x + c.r.w / 2 - x, cy = c.r.y + c.r.h / 2 - y;
        const float ahead = cx * (float)dx + cy * (float)dy, aside = std::fabs(dx ? cy : cx);
        if (&c == from || ahead < 4) continue;
        const float far = ahead + aside * (dy && aside < (from->r.w + c.r.w) / 2 ? 0.1f : 2.0f);
        if (far < best) { best = far; focus = c.id; }
    }
}

static bool Focused(int id) { return focus == id && showFocus; }

static bool Button(int id, Rect r, const char* text)
{
    const bool press = Add(id, r), down = held == id && hot == id;
    const float o = down ? 2.0f : 0.0f;
    if (Focused(id)) FocusRing(r);
    if (!down) Fill({ r.x + 3, r.y + 3, r.w, r.h }, IM_COL32(17, 17, 17, 110));
    Fill({ r.x + o, r.y + o, r.w, r.h }, Ink);
    TextMiddle(FontHead, 16, { r.x + o, r.y + o, r.w, r.h }, hot == id ? Yellow : Paper, text);
    return press;
}

static bool Link(int id, float x, float y, const std::string& text)
{
    const ImVec2 z = TextSize(FontBody, 13.5f, text);
    const bool press = Add(id, { x - 2, y - 3, z.x + 4, z.y + 6 });
    const ImU32 c = hot == id ? RedInk : BlueInk;
    Text(FontBody, 13.5f, x, y, c, text);
    Fill({ x, y + z.y - 1, z.x, 1 }, c);
    if (Focused(id)) FocusRing({ x, y, z.x, z.y });
    return press;
}

// ---------------------------------------------------------------- the left side

static void LeftSide()
{
    TextOutlined(FontHead, 64, 33, 16, IM_COL32(245, 245, 245, 255), Ink, 3, "inFAMOUS");
    const std::string v = Version();
    TiltedTag(40, 112, T("PC PORT") + (v.empty() ? std::string() : " " + Upper(v)), -2);
    TextOutlined(FontHead, 17, 40, 150, Yellow, Ink, 2, "por Matheus Walysson");
    TextOutlined(FontBold, 12.5f, 40, 176, White, Ink, 1.5f, T("Based on the port by SamiEnazi"));

    const float w = 334, bottom = BaseH - 16;
    if (page == Page::Working)
    {
        const Uint64 now = SDL_GetTicks();
        const std::string doing = !job.detail.empty() ? job.detail : !job.title.empty() ? job.title : T("Getting ready");
        const std::string s = std::to_string((int)(job.part * 100)) + "%: " + Shorten(Shown(T(doing)), FontBody, 15, 520, false);
        const float h = CaptionHeight(s, w, true);
        Caption({ 30, bottom - h, w, h }, 0, White, Ink, s, job.part, (float)(now % 100000) * 0.024f);
        const Uint64 minutes = job.Minutes(false), quiet = job.Minutes(true);
        std::string t = work == Work::Update ? T("Your saves and settings stay.") : T("You can use your PC meanwhile. If you close this, it goes on from there the next time.");
        if (minutes) t += T(" So far: ") + std::to_string(minutes) + " min.";
        if (quiet >= 15) t = T("No news for ") + std::to_string(quiet) + T(" minutes. On a slow or busy PC that can happen. If it stays so, press Stop, then start it again: it goes on from there.");
        const float th = CaptionHeight(t, w, false);
        Caption({ 30, bottom - h - th - 14, w, th }, -1.5f, Yellow, Ink, t, -1, 0);
        return;
    }
    const bool bad = page == Page::Failed || page == Page::Broken;
    const std::string s = page == Page::Broken ? T("This program can't work here yet.") : !bad ? (help.empty() ? caption : help) :
                          work == Work::Play ? T("The reason is on the right.") : T("It stopped. The reason is on the right. What is done so far is kept.");
    const float h = CaptionHeight(s, w, false);
    Caption({ 30, bottom - h - 4, w, h }, help.empty() || bad ? -1.5f : 0, bad ? RedInk : help.empty() ? Yellow : White, bad ? White : Ink, s, -1, 0);

    const Rect r = { 374, 428, 204, 182 };
    const bool press = Add(IdBurst, r, true), busy = job.running;
    Burst(r, page == Page::Home ? T("PLAY!") : page == Page::Update ? T("UPDATE!") : page == Page::Broken ? T("CLOSE") : bad ? T("TRY\nAGAIN!") : T("INSTALL!"),
          hot == IdBurst, (held == IdBurst && hot == IdBurst) || busy, Focused(IdBurst));
    if (!press) return;
    if (page == Page::Broken) running = false;
    else if (page == Page::Home || (bad && work == Work::Play)) StartPlay();
    else if (page == Page::Update || (bad && work == Work::Update)) StartUpdate();
    else StartInstall();
}

// ---------------------------------------------------------------- the right side

// SDL may call this on another thread: the path goes back to the window as an event
static void SDLCALL OnPicked(void*, const char* const* files, int)
{
    if (!files || !files[0]) return;
    SDL_Event e;
    SDL_zero(e);
    e.type = pickEvent;
    e.user.data1 = SDL_strdup(files[0]);
    SDL_PushEvent(&e);
}

static void ChooseFile(bool key)
{
    static const SDL_DialogFileFilter game[] = { { T("Disc image or PSN package"), "iso;pkg" }, { T("All files"), "*" } },
                                      keys[] = { { T("Disc key or license"), "dkey;ird;key;rap" }, { T("All files"), "*" } };
    pickingKey = key;
    SDL_ShowOpenFileDialog(OnPicked, nullptr, window, key ? keys : game, 2, nullptr, false);
}

static void Heading(const std::string& text) { Text(FontHead, 30, PageX, 34, Ink, text); }

static float Panel(float y, float h, const char* tag)   // returns where its text begins
{
    Frame({ PageX, y + 13, PageW, h });
    Tag(PageX + 4, y, tag);
    return y + 36;
}

static float GamePanel(float y)   // returns where it ends
{
    const float x = PageX + 18, wide = PageW - 36;
    const bool wrong = !check.running && (!pickGood || (!pickNeeds.empty() && keyFile.empty())), none = pick.empty() && !own;
    const std::string what = check.running ? T("Looking at your game...") : pickWhat, note = check.running ? "" : pickNote;
    const std::string where = Shorten(Shown(!keyFile.empty() ? keyFile : pick), FontBody, 14, wide, true);
    float h = 44;
    const char* const drop = T("Drop it on this window, or choose it: the folder that holds PS3_GAME, a disc image (.iso), or a PSN package (.pkg).");
    if (none) h += TextSize(FontBody, 15, drop, wide).y + 6;
    else h += TextSize(FontBold, 15, what, wide).y + 6 + (where.empty() ? 0 : 22) + (note.empty() ? 0 : TextSize(FontBody, 13.5f, note, wide).y + 6);
    const float buttons = y + h - 2;
    float t = Panel(y, h + 42, T("YOUR GAME"));
    if (none) Text(FontBody, 15, x, t, Ink, drop, wide);
    else
    {
        t += Text(FontBold, 15, x, t, check.running ? Muted : wrong ? RedInk : GreenInk, what, wide) + 6;
        if (!where.empty()) { Text(FontBody, 14, x, t, Muted, where); t += 22; }
        if (!note.empty()) Text(FontBody, 13.5f, x, t, Muted, note, wide);
    }
    if (!pickNeeds.empty() && keyFile.empty()) { if (Button(IdKey, { x, buttons, 176, 38 }, T("CHOOSE THE FILE"))) ChooseFile(true); }
    else if (Button(IdFolder, { x, buttons, 176, 38 }, T("CHOOSE A FOLDER"))) { pickingKey = false; SDL_ShowOpenFolderDialog(OnPicked, nullptr, window, nullptr, false); }
    if (Button(IdFile, { x + 188, buttons, 210, 38 }, T("CHOOSE AN .ISO OR .PKG"))) ChooseFile(false);
    return y + 13 + h + 42;
}

static std::string Sentence(std::string s)
{
    if (!s.empty() && s[0] >= 'a' && s[0] <= 'z' && s.substr(0, s.find(' ')).find_first_of("/\\.") == std::string::npos) s[0] = (char)(s[0] - 32);   // (not a file's name)
    if (!s.empty() && !SDL_strchr(".!?:", s.back())) s += '.';
    return s;
}

static void InstallPage()
{
    Heading(T("Built from your own game"));
    float y = GamePanel(82) + 16;
    const float x = PageX + 18;

    // what will happen, before it does. The words are recomplauncher.json's: "<what it does>: <time and downloads>", "About 13 GB while ..."
    static std::string time, space;
    static bool full;
    static Uint64 looked;
    if (!looked || SDL_GetTicks() - looked > 3000)   // (space may be freed meanwhile)
    {
        looked = SDL_GetTicks();
        const std::string label = T(launcher["prepare"]["label"].s), needs = T(launcher["system"]["minimum"]["storage"].s);
        std::error_code e;
        const double free = (double)fs::space(fs::u8path(root), e).available / 1073741824.0;
        const size_t digit = needs.find_first_of("0123456789");
        time = Sentence(label.find(": ") == std::string::npos ? label : label.substr(label.find(": ") + 2));
        full = !e && !Built() && digit != std::string::npos && free < std::atof(needs.c_str() + digit);
        space = Sentence(needs) + (e ? "" : T(" There ") + std::string(full ? T("are only ") : T("are ")) + std::to_string((int)free) + T(" GB free."));
    }
    const float wide = PageW - 36, timeH = TextSize(FontBody, 13.5f, time, wide).y, spaceH = TextSize(FontBody, 13.5f, space, wide).y;
    if (y + 13 + timeH + spaceH + 38 + 16 + 13 < BaseH - 14)   // (a copy with much to say about needs the room)
    {
        const float t = Panel(y, timeH + spaceH + 38, T("WHAT WILL HAPPEN"));
        Text(FontBody, 13.5f, x, t, Ink, time, wide);
        Text(FontBody, 13.5f, x, t + timeH + 5, full ? RedInk : Ink, space, wide);
        y += 13 + timeH + spaceH + 38 + 16;
    }
    if (Built() && y < BaseH - 20 && Link(IdBack, PageX, BaseH - 24, T("Back"))) GoHome(T(Welcome));
}

static void WorkingPage()
{
    Heading(work == Work::Update ? T("Updating") : T("Building your game"));
    // the steps that were there, then the known ones that are still to come
    struct Row { std::string text; bool done, now; };
    std::vector<Row> rows;
    size_t next = 0;
    for (const std::string& t : job.titles)
    {
        if (t == "Getting ready" || t == "Ready to play") continue;
        std::string text = T(t);
        for (size_t k = 0; k < SDL_arraysize(Phases); k++) if (t == Phases[k].title) { text = T(Phases[k].text); next = std::max(next, k + 1); }
        rows.push_back({ text, t != job.title, t == job.title });
    }
    if (work == Work::Install) for (; next < SDL_arraysize(Phases); next++) rows.push_back({ T(Phases[next].text), false, false });
    if (rows.empty()) rows.push_back({ T("Getting ready"), false, true });
    if (rows.size() > 9) rows.erase(rows.begin(), rows.end() - 9);

    const float tall = 26 * (float)rows.size() + 32;
    float t = Panel(82, tall, T("THE STEPS"));
    for (const Row& r : rows)
    {
        Fill({ PageX + 18, t, 18, 18 }, Ink);
        Fill({ PageX + 20.5f, t + 2.5f, 13, 13 }, r.done ? Yellow : r.now ? BlueLight : White);
        if (r.done) Tick(PageX + 21.5f, t + 2.5f, 11, Ink, 2.8f);
        Text(r.now ? FontBold : FontBody, 15, PageX + 48, t, r.done || r.now ? Ink : Muted, Shorten(r.text, FontBold, 15, PageW - 70, false));
        t += 26;
    }
    const float y = 82 + 13 + tall + 16, line = 15;
    const size_t fit = (size_t)((BaseH - 34 - y - 13 - 30) / line);
    float l = Panel(y, (float)fit * line + 30, T("WHAT THE SCRIPT SAYS")) - 4;
    for (size_t i = job.lines.size() > fit ? job.lines.size() - fit : 0; i < job.lines.size(); i++, l += line)
        Text(FontBody, 12, PageX + 16, l, Muted, Shorten(Shown(T(job.lines[i])), FontBody, 12, PageW - 34, false));
    if (Link(IdStop, PageX, BaseH - 24, T("Stop"))) StopWork();
}

static void FailedPage()
{
    const bool game = code == 71 || code == 72, key = code == 84, play = work == Work::Play;
    Heading(play ? (code == 81 ? T("The game stopped") : T("The game did not start")) : work == Work::Update ? T("The update stopped") : game ? T("This copy can't be used") : T("The install stopped"));
    std::string say = Sentence(T(why)), todo;
    const std::string known = T(launcher["exit_codes"][std::to_string(code).c_str()].s);
    for (const auto& a : Advice) if (a.code == code) todo = T(a.text);
    if (say.empty()) say = known.empty() ? T("It ended without a reason (") + std::to_string(code) + ")." : known;
    else if (todo.empty() && (play || code == 77 || code == 78)) todo = known;
    const float wide = PageW - 36;
    while (TextSize(FontBody, 15, say, wide).y > 260) say = say.substr(0, say.find_last_of(' ')) + "...";
    const float h = TextSize(FontBody, 15, say, wide).y;
    float t = Panel(92, h + 44, T("WHAT HAPPENED"));
    Text(FontBody, 15, PageX + 18, t, Ink, say, wide);
    float y = 92 + 13 + h + 44 + 16;
    if (!todo.empty())
    {
        const float th = TextSize(FontBody, 15, todo, wide).y;
        t = Panel(y, th + 44, T("WHAT TO DO"));
        Text(FontBody, 15, PageX + 18, t, Ink, todo, wide);
        y += 13 + th + 44 + 16;
    }
    y += 8;
    float x = PageX;
    if (game && Button(IdFile, { x, y, 210, 38 }, T("CHOOSE ANOTHER COPY"))) { page = Page::Install; caption = T(Intro); own = false; pick.clear(); keyFile.clear(); LookAtPick(); }
    if (key && Button(IdKey, { x, y, 176, 38 }, T("CHOOSE THE FILE"))) ChooseFile(true);
    if (!game && !key && Button(IdReport, { x, y, 210, 38 }, report.running ? T("ONE MOMENT...") : T("REPORT THE PROBLEM")) && !report.running)
        if (!report.Start(root, "report.ps1", {})) reportSays = T("The report could not be made.");
    x += key ? 190.0f : 224.0f;
    if (Button(IdLog, { x, y, 150, 38 }, T("OPEN THE LOG"))) OpenPath(play ? dataFolder + "\\logs\\start.log" : root + (work == Work::Update ? "\\work\\logs\\update.log" : "\\work\\logs\\setup.log"));
    y += 62;
    if (!reportSays.empty()) y += 8 + Text(FontBody, 13.5f, PageX, y, GreenInk, reportSays, PageW);
    else if (!game && !key) y += 8 + Text(FontBody, 13.5f, PageX, y, Muted, T("The report is a zip with the logs, without your name and folders. Nothing is sent by itself."), PageW);
    if (!reportSays.empty()) { if (Link(IdIssues, PageX, y, T("Open the port's page for reports"))) OpenPage("https://github.com/" + launcher["repo"].s + "/issues"); y += 26; }
    if (Link(IdBack, PageX, BaseH - 24, T("Back"))) { if (Built()) GoHome(T(Welcome)); else GoInstall(T(Intro)); }
}

static void UpdatePage()
{
    Heading(T("Update"));
    const char* const text = T("Gets the newest version of the port from its page on GitHub and builds the game again from the copy in this folder. That takes some minutes. Your saves and settings are not touched.");
    const float h = TextSize(FontBody, 15, text, PageW - 36).y;
    Text(FontBody, 15, PageX + 18, Panel(92, h + 44, T("WHAT IT DOES")), Ink, text, PageW - 36);
    if (Link(IdBack, PageX, BaseH - 24, T("Back"))) { if (Built()) GoHome(T(Welcome)); else GoInstall(T(Intro)); }
}

static void BrokenPage()
{
    Heading(broken.empty() ? T("Move it to another folder") : T("Unpack the whole zip first"));
    const std::string text = broken.empty() ? T("Windows does not let the port write in this folder:\n") + Shown(root) + T("\n\nClose this window and move the whole folder into one of your own, for example C:\\Games\\inFAMOUS. Don't use Program Files. Then start this program again from there.")
                                            : T("A file of the port is not beside this program: ") + broken + T("\n\nRight-click the zip you downloaded, choose \"Extract All\", and start this program from the new folder.\n\nUse a folder of your own, for example C:\\Games\\inFAMOUS.");
    const float h = TextSize(FontBody, 15, text, PageW - 36).y;
    Text(FontBody, 15, PageX + 18, Panel(92, h + 44, T("WHAT TO DO")), Ink, text, PageW - 36);
}

static void HomePage()
{
    Heading(T("Settings"));
    const float again = PageX + PageW - TextSize(FontBody, 13.5f, T("Install again")).x, up = again - 24 - TextSize(FontBody, 13.5f, T("Update")).x;
    if (Link(IdUpdate, up, 50, T("Update"))) { page = Page::Update; caption = T("Your saves, settings and controls stay."); }
    if (Link(IdAgain, again, 50, T("Install again"))) { GoInstall(T("Builds the game again. Your saves and settings stay.")); return; }
    float y = 84;
    std::string group;
    for (size_t i = 0; i < settings.rows.size(); i++)
    {
        const Setting& s = settings.rows[i];
        const int id = IdRow + (int)i;
        if (s.group != group)
        {
            group = s.group;
            const float w = TextSize(FontHead, 15, Upper(T(group))).x;
            y += i ? 14 : 0;
            Text(FontHead, 15, PageX, y, RedInk, Upper(T(group)));
            Fill({ PageX + w + 10, y + 12, PageW - w - 10, 2 }, RedInk);
            y += 28;
        }
        const Rect box = { PageX - 4, y, PageW + 8, 32 };
        if (Add(id, box, false, true)) caption = settings.Step(s, clickDir) ? T("Saved. The game uses it when it starts.") : T("The settings could not be saved in ") + Shown(dataFolder);
        if (hot == id) Fill(box, PaperDeep);
        if (hot == id || Focused(id)) help = T(s.help);
        Text(FontBody, 15, PageX, y + 6, Ink, T(s.label));
        const std::string v = Upper(Shorten(T(settings.Value(s)), FontHead, 15, 220, false));
        const float w = std::max(54.0f, TextSize(FontHead, 15, v).x + 22);
        const Rect pill = { PageX + PageW - w, y + 4, w, 24 };
        Fill(pill, Ink);
        TextMiddle(FontHead, 15, pill, Yellow, v);
        for (float x = PageX; x < pill.x - 8; x += 8) Fill({ x, y + 31, 4, 1 }, IM_COL32(17, 17, 17, 70));
        if (Focused(id)) FocusRing({ box.x + 4, box.y + 3, box.w - 8, box.h - 6 });
        y += 32;
    }
    y += 10;
    Text(FontBody, 13, PageX, y, Muted, T("Click: next value.  Right click: back."));
    static Uint64 armed;
    const bool sure = armed && SDL_GetTicks() - armed < 4000;
    if (Link(IdReset, PageX + PageW - TextSize(FontBody, 13.5f, sure ? T("Sure? Press again") : T("Back to the defaults")).x, y, sure ? T("Sure? Press again") : T("Back to the defaults")))
    {
        if (sure) caption = settings.Reset() ? T("These settings are back to their defaults.") : T("The settings could not be saved.");
        armed = sure ? 0 : SDL_GetTicks();
    }
    y += 26;
    Text(FontBody, 13.5f, PageX, y, Muted, T("All other settings are in the game's own menu: press F2 there."), PageW);

    // along the bottom: ways to start it, the player's folders, and help
    float x = PageX, line = BaseH - 102;
    auto button = [&](int id, const char* text, float w) { const bool p = Button(id, { x, line, w, 34 }, text); x += w + 10; return p; };
    if (!python.empty() && button(IdSteam, T("ADD TO STEAM"), 150)) AddToSteam(false);
    if (canShortcut && button(IdShortcut, T("MAKE SHORTCUTS"), 170)) MakeShortcuts();
    x = PageX; line += 44;
    if (button(IdSaves, T("SAVES"), 84)) OpenFolder("\\gamedata\\dev_hdd0\\home\\00000001\\savedata");
    if (button(IdLogs, T("LOGS"), 78)) OpenFolder("\\logs");
    if (button(IdReport, report.running ? T("ONE MOMENT...") : T("REPORT A PROBLEM"), 190) && !report.running && !report.Start(root, "report.ps1", {})) reportSays = T("The report could not be made.");
    if (!reportSays.empty())
    {
        help = reportSays;
        if (Link(IdIssues, PageX, line - 72, T("Open the port's page for reports"))) OpenPage("https://github.com/" + launcher["repo"].s + "/issues");
    }
}

static void RightSide()
{
    Fill({ SideW, 0, BaseW - SideW, BaseH }, Paper);
    Fill({ SideW, 0, 6, BaseH }, Ink);
    help.clear();
    switch (page)
    {
    case Page::Broken: BrokenPage(); break;
    case Page::Install: InstallPage(); break;
    case Page::Working: WorkingPage(); break;
    case Page::Failed: FailedPage(); break;
    case Page::Home: HomePage(); break;
    case Page::Update: UpdatePage(); break;
    }
}

// ---------------------------------------------------------------- the window

static void FitWindow()
{
    const SDL_DisplayID d = SDL_GetDisplayForWindow(window);
    SDL_Rect area = { 0, 0, areaW, areaH };
    float s = forcedScale > 0 ? forcedScale : SDL_GetDisplayContentScale(d), density = SDL_GetWindowPixelDensity(window);
    if (s <= 0) s = 1;
    if (density <= 0) density = 1;
    // a small screen (a handheld at 150 %): the whole window still fits, its title bar, too
    if (areaW || (forcedScale <= 0 && SDL_GetDisplayUsableBounds(d, &area))) s = std::min(s, std::min((float)area.w * density / BaseW, (float)(area.h - 40) * density / BaseH));
    SDL_SetWindowSize(window, (int)std::lround(BaseW * s / density), (int)std::lround(BaseH * s / density));
}

static void MakePicture()
{
    const int w = (int)std::lround(SideW * scale), h = (int)std::lround(BaseH * scale);
    std::vector<unsigned char> px((size_t)w * (size_t)h * 4);
    Comic::Picture(px.data(), w, h, scale);
    if (picture) SDL_DestroyTexture(picture);
    picture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, w, h);
    if (picture) SDL_UpdateTexture(picture, nullptr, px.data(), w * 4);
}

static void Draw(float dt)
{
    int w = 0, h = 0;
    SDL_GetCurrentRenderOutputSize(renderer, &w, &h);
    if (w < 1 || h < 1) return;
    const float s = std::min((float)w / BaseW, (float)h / BaseH);
    if (s != scale || !picture) { scale = s; MakePicture(); }

    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2((float)w, (float)h);
    io.DeltaTime = std::max(dt, 0.0001f);
    ImGui::NewFrame();
    Comic::Begin(ImGui::GetBackgroundDrawList(), scale);
    controls.clear();
    // (the page first: what is under the mouse there says its help in the left side's caption)
    const Page was = page;
    RightSide();
    if (page == was) LeftSide();
    clicked = 0;
    hot = HitTest();
    if (!Find(focus)) focus = IdBurst;
    ImGui::Render();

    SDL_SetRenderDrawColor(renderer, 12, 11, 10, 255);
    SDL_RenderClear(renderer);
    const SDL_FRect side = { 0, 0, std::round(SideW * scale), std::round(BaseH * scale) };
    if (picture) SDL_RenderTexture(renderer, picture, nullptr, &side);
    RenderSdl_Draw(ImGui::GetDrawData(), renderer);
}

static void Show(float dt)
{
    // again when a click led to another page or the mouse is over something new, so nothing shows a frame late
    for (int i = 0; i < 3; i++)
    {
        const Page was = page;
        const int washot = hot;
        const bool click = clicked != 0;
        Draw(dt);
        if (page == was && hot == washot && !click) break;
        dt = 0.001f;
    }
    SDL_RenderPresent(renderer);
}

static void Back()
{
    if (page == Page::Working) StopWork();
    else if (page == Page::Home || page == Page::Broken || (page == Page::Install && !Built())) running = false;
    else if (Built()) GoHome(T(Welcome));
    else GoInstall(T(Intro));
}

static void OnEvent(const SDL_Event& e)
{
    static bool stickAway;
    if (e.type == pickEvent)
    {
        const std::string p = (const char*)e.user.data1;
        SDL_free(e.user.data1);
        if (pickingKey) { SetKey(p); if (page == Page::Failed) { pickNeeds.clear(); StartInstall(); } }
        else if (page == Page::Install) SetPick(p);
        return;
    }
    switch (e.type)
    {
    case SDL_EVENT_QUIT: if (StopWork()) running = false; break;
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
    case SDL_EVENT_WINDOW_DISPLAY_CHANGED: FitWindow(); break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED: if (page == Page::Home) settings.Reread(); break;
    case SDL_EVENT_RENDER_DEVICE_RESET: RenderSdl_Reset(); MakePicture(); break;
    case SDL_EVENT_WINDOW_MOUSE_LEAVE: pointer = ImVec2(-1, -1); break;
    case SDL_EVENT_MOUSE_MOTION:
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
    {
        const float density = SDL_GetWindowPixelDensity(window);
        const bool motion = e.type == SDL_EVENT_MOUSE_MOTION;
        pointer = ImVec2((motion ? e.motion.x : e.button.x) * density / scale, (motion ? e.motion.y : e.button.y) * density / scale);
        if (motion) break;
        const int over = HitTest();
        const Control* c = Find(over);
        const bool left = e.button.button == SDL_BUTTON_LEFT, right = e.button.button == SDL_BUTTON_RIGHT;
        if (!left && !(right && c && c->row)) break;
        showFocus = false;
        if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN) held = over;
        else { if (held && held == over) { Press(over, right ? -1 : 1); focus = over; } held = 0; }
        break;
    }
    case SDL_EVENT_DROP_FILE:
    {
        const std::string p = e.drop.data;
        const char* dot = SDL_strrchr(p.c_str(), '.');
        const bool key = dot && (!SDL_strcasecmp(dot, ".dkey") || !SDL_strcasecmp(dot, ".ird") || !SDL_strcasecmp(dot, ".key") || !SDL_strcasecmp(dot, ".rap"));
        if (page == Page::Install && key && !pick.empty()) SetKey(p);
        else if (page == Page::Install) SetPick(p);
        break;
    }
    case SDL_EVENT_KEY_DOWN:
        switch (e.key.key)
        {
        case SDLK_TAB: MoveFocus(e.key.mod & SDL_KMOD_SHIFT ? -1 : 1, 0, true); break;
        case SDLK_LEFT: MoveFocus(-1, 0, false); break;
        case SDLK_RIGHT: MoveFocus(1, 0, false); break;
        case SDLK_UP: MoveFocus(0, -1, false); break;
        case SDLK_DOWN: MoveFocus(0, 1, false); break;
        case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE: if (!e.key.repeat) Press(focus, 1); break;
        case SDLK_ESCAPE: if (!e.key.repeat) Back(); break;
        default: break;
        }
        break;
    case SDL_EVENT_GAMEPAD_ADDED: SDL_OpenGamepad(e.gdevice.which); break;
    case SDL_EVENT_GAMEPAD_REMOVED: if (SDL_Gamepad* g = SDL_GetGamepadFromID(e.gdevice.which)) SDL_CloseGamepad(g); break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        if (gameUp) break;   // (it is the game's now)
        switch (e.gbutton.button)
        {
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: MoveFocus(-1, 0, false); break;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: MoveFocus(1, 0, false); break;
        case SDL_GAMEPAD_BUTTON_DPAD_UP: MoveFocus(0, -1, false); break;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: MoveFocus(0, 1, false); break;
        case SDL_GAMEPAD_BUTTON_SOUTH: Press(focus, 1); break;
        case SDL_GAMEPAD_BUTTON_EAST: if (page != Page::Home && page != Page::Working) Back(); break;
        default: break;
        }
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        if (!gameUp && (e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX || e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY))
        {
            SDL_Gamepad* g = SDL_GetGamepadFromID(e.gaxis.which);
            const int x = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTX), y = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY), far = std::max(std::abs(x), std::abs(y));
            if (far < 12000) stickAway = false;
            else if (far > 20000 && !stickAway)
            {
                stickAway = true;
                if (std::abs(x) > std::abs(y)) MoveFocus(x > 0 ? 1 : -1, 0, false); else MoveFocus(0, y > 0 ? 1 : -1, false);
            }
        }
        break;
    default: break;
    }
}

// ---------------------------------------------------------------- for tests

#ifdef PORT_WINDOW_TEST
// --scale 1.5, --area 1280x720 (as if the screen were that large), --page <name> (a made-up state), --do <list> (below),
// --shot <file.bmp> (the window is never shown: it draws into the file and ends), --say <file> (what the window knows at its end)
static void TestPage(const std::string& name)
{
    auto pickIs = [](const char* path, const char* what, bool good) { own = false; pick = path; pickWhat = T(std::string(what)); pickGood = good; page = Page::Install; caption = T(Intro); };
    auto lines = [](std::vector<std::string> l) { job.lines = l; };
    if (name == "first") { pickIs("", "", false); keyFile.clear(); }
    if (name == "ready") pickIs("C:\\Games\\PS3\\inFAMOUS.iso", "Ready: inFAMOUS, BCES00220 (Europe)", true);
    if (name == "needs") { pickIs("C:\\Games\\PS3\\inFAMOUS.iso", "This disc image is encrypted, and its key is not beside it. Choose the key file: .dkey or .ird. It was made when the disc was copied.", true); pickNeeds = "disc-key"; }
    if (name == "wrong") pickIs("C:\\Games\\PS3\\inFAMOUS 2", "This is inFAMOUS 2 (BCES01143). This port is for the first inFAMOUS.", false);
    if (name == "working" || name == "quiet")
    {
        page = Page::Working; work = Work::Install;
        job.titles.clear();
        for (int i = 0; i < 5; i++) job.titles.push_back(Phases[i].title);
        job.title = job.titles.back(); job.part = 0.62; job.detail = "compiling the game: 1204 of 2980 files";
        job.TestClock(name == "quiet" ? 41 : 7, name == "quiet" ? 17 : 0);
        lines({ "  translating the game's program: done (3 min)", "  translating the system modules: done (1 min)", "  translating the SPU programs: done (1 min)", "  translating the SPU jobs: done (1 min)",
                "  compiling the engine: done (4 min)" });
    }
    if (name == "failed") { work = Work::Install; Fail("There is not enough space: 6 GB more are needed on this drive.", 73); }
    if (name == "stopped") { work = Work::Install; Fail("This step did not work: compiling the game\nninja: build stopped: subcommand failed.\nMore about it: C:\\Games\\inFAMOUS\\work\\logs\\module.log\nStart Setup again to go on from this step.", 79); }
    if (name == "badcopy") { work = Work::Install; Fail("cache/psarc/install2/infamous2.psarc_s is missing in this copy. The folder was C:\\Games\\PS3\\inFAMOUS", 72); }
    if (name == "key") { work = Work::Install; Fail("The disc image is encrypted, and its key was not found.", 84); }
    if (name == "crash") { work = Work::Play; Fail("The game stopped with an error (0xC0000005).\nWhat it wrote is in the folder logs", 81); }
    if (name == "done") GoHome(T("Done! Your game is ready. Press Play!"));
    if (name == "home") GoHome(T(Welcome));
    if (name == "again") GoInstall(T("Builds the game again. Your saves and settings stay."));
    if (name == "update") { page = Page::Update; caption = T("Your saves, settings and controls stay."); }
    if (name == "readonly") { page = Page::Broken; broken.clear(); }
}

// what a player does, one after the other, with commas between: click:x:y, rclick:x:y, hover:x:y (design pixels), a key (left, right, up, down,
// tab, enter, esc), pad-a, pad-down ..., drop=<path>, key=<path> (the file window's answer), press=<id> (a control), wait (until no script runs),
// or wait=<ms>
static void TestInput(const std::string& all)
{
    static const struct { const char* name; SDL_Keycode key; } keys[] = { { "left", SDLK_LEFT }, { "right", SDLK_RIGHT }, { "up", SDLK_UP }, { "down", SDLK_DOWN },
        { "tab", SDLK_TAB }, { "enter", SDLK_RETURN }, { "esc", SDLK_ESCAPE } };
    static const struct { const char* name; int button; } pad[] = { { "pad-left", SDL_GAMEPAD_BUTTON_DPAD_LEFT }, { "pad-right", SDL_GAMEPAD_BUTTON_DPAD_RIGHT },
        { "pad-up", SDL_GAMEPAD_BUTTON_DPAD_UP }, { "pad-down", SDL_GAMEPAD_BUTTON_DPAD_DOWN }, { "pad-a", SDL_GAMEPAD_BUTTON_SOUTH }, { "pad-b", SDL_GAMEPAD_BUTTON_EAST } };
    const float density = SDL_GetWindowPixelDensity(window);
    for (size_t at = 0; at < all.size();)
    {
        const size_t end = std::min(all.find(',', at), all.size());
        const std::string one = all.substr(at, end - at), value = one.find('=') == std::string::npos ? "" : one.substr(one.find('=') + 1);
        at = end + 1;
        float x = 0, y = 0;
        SDL_Event e;
        SDL_zero(e);
        for (const auto& k : keys) if (one == k.name) { e.type = SDL_EVENT_KEY_DOWN; e.key.key = k.key; OnEvent(e); }
        for (const auto& k : pad) if (one == k.name) { e.type = SDL_EVENT_GAMEPAD_BUTTON_DOWN; e.gbutton.button = (Uint8)k.button; OnEvent(e); }
        if (one.rfind("drop=", 0) == 0) { e.type = SDL_EVENT_DROP_FILE; e.drop.data = value.c_str(); OnEvent(e); }
        if (one.rfind("key=", 0) == 0) { pickingKey = true; e.type = pickEvent; e.user.data1 = SDL_strdup(value.c_str()); OnEvent(e); }
        if (one.rfind("press=", 0) == 0) Press(SDL_atoi(value.c_str()), 1);
        if (one.rfind("wait", 0) == 0)
        {
            const Uint64 from = SDL_GetTicks(), most = value.empty() ? 45000 : (Uint64)SDL_atoi(value.c_str());
            for (; running && SDL_GetTicks() - from < most && (!value.empty() || check.running || report.running || extra.running || job.running); SDL_Delay(30)) FollowWork();
        }
        if (SDL_sscanf(one.c_str(), "%*[a-z]:%f:%f", &x, &y) == 2)
        {
            e.type = SDL_EVENT_MOUSE_MOTION; e.motion.x = x * scale / density; e.motion.y = y * scale / density;
            OnEvent(e);
            Draw(0.016f);
            for (const Uint32 t : { SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP })
            {
                if (one[0] == 'h') break;
                SDL_zero(e);
                e.type = t; e.button.button = one[0] == 'r' ? SDL_BUTTON_RIGHT : SDL_BUTTON_LEFT; e.button.x = x * scale / density; e.button.y = y * scale / density;
                OnEvent(e);
            }
        }
        for (int i = 0; i < 3; i++) Draw(0.016f);
    }
}

static void TestSay(const std::string& file)
{
    static const char* const names[] = { "broken", "install", "working", "failed", "home", "update" };
    std::ofstream f(fs::u8path(file), std::ios::binary);
    f << "page: " << names[(int)page] << "\nclosed: " << (running ? "no" : "yes") << "\ncode: " << code << "\nwhy: " << why << "\ncaption: " << caption << "\npick: " << pick << "\nwhat: " << pickWhat
      << "\nneeds: " << pickNeeds << "\ngood: " << (pickGood ? "yes" : "no") << "\nreport: " << reportSays << "\ndata: " << dataFolder << "\nbroken: " << broken << "\n";
    for (const Control& c : controls) f << "button: " << c.id << "\n";
    for (const std::string& s : job.titles) f << "step: " << s << "\n";
    for (const Setting& s : settings.rows) f << "setting: " << s.label << " = " << settings.Value(s) << "\n";
}
#endif

// ---------------------------------------------------------------- start and end

static int Trouble(const char* what)
{
    const std::string s = std::string(what) + "\n\n" + SDL_GetError();
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, Title, s.c_str(), window);
    return 1;
}

static int Main(int argc, char** argv)
{
    std::string game, shot, testPage, todo, say;
    bool update = false, updated = false;
    if (const char* b = SDL_GetBasePath()) root = b;
    for (int i = 1; i < argc; i++)
    {
        const std::string a = argv[i], v = i + 1 < argc ? argv[i + 1] : "";
        if (a == "--update") { update = true; continue; }
        if (a == "--updated") { updated = true; continue; }
        if (a == "--folder") root = v;
        else if (a == "--game") game = v;
#ifdef PORT_WINDOW_TEST
        else if (a == "--scale") forcedScale = (float)SDL_atof(v.c_str());
        else if (a == "--area") SDL_sscanf(v.c_str(), "%dx%d", &areaW, &areaH);
        else if (a == "--page") testPage = v;
        else if (a == "--do") todo = v;
        else if (a == "--shot") shot = v;
        else if (a == "--say") say = v;
#endif
        i++;
    }
    std::replace(root.begin(), root.end(), '/', '\\');
    while (root.size() > 3 && root.back() == '\\') root.pop_back();
    // (only when this program is the port folder's own: an update may put a newer one in its place)
    std::error_code e;
    if (fs::equivalent(fs::u8path(SDL_GetBasePath() ? SDL_GetBasePath() : ""), fs::u8path(root), e) && !e) { exeTime = fs::last_write_time(fs::u8path(root + "\\" + Program), e); if (e) exeTime = {}; }

    SDL_SetAppMetadata(Title, "1.0", "io.github.samienazi.infamousport");
    SDL_SetHint(SDL_HINT_WINDOWS_INTRESOURCE_ICON, "1");
    SDL_SetHint(SDL_HINT_WINDOWS_INTRESOURCE_ICON_SMALL, "1");
    SDL_SetHint(SDL_HINT_RENDER_VSYNC, "1");
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");   // the click that brings the window to the front counts
    if (!SDL_Init(SDL_INIT_VIDEO)) return Trouble("The window can't be opened.");
    SDL_InitSubSystem(SDL_INIT_GAMEPAD);   // (without it there is still the mouse)
    pickEvent = SDL_RegisterEvents(1);
    window = SDL_CreateWindow(Title, BaseW, BaseH, SDL_WINDOW_HIDDEN | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!window) return Trouble("The window can't be opened.");
    FitWindow();
    SDL_SyncWindow(window);
    SDL_SetWindowPosition(window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    renderer = SDL_CreateRenderer(window, nullptr);
    if (!renderer) renderer = SDL_CreateRenderer(window, SDL_SOFTWARE_RENDERER);
    if (!renderer) return Trouble("The window can't be drawn.");

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;   // no files
    ImGui::GetIO().LogFilename = nullptr;
    RenderSdl_Init();
    if (!Fonts_Load()) return Trouble("A font is missing from this program.");

    ReadPort();
    broken = Missing();
    if (!broken.empty() || !CanWrite()) page = Page::Broken;
    else
    {
        FindPick();
        if (!game.empty()) SetPick(game);
        if (update) StartUpdate();
        else if (Built() && game.empty()) GoHome(updated ? "Up to date. Press Play!" : Welcome);
        else if (updated) caption = "The new version is here. Press Install.";
    }

    int result = 0;
#ifdef PORT_WINDOW_TEST
    if (!shot.empty() || !say.empty())
    {
        if (!testPage.empty()) TestPage(testPage);
        for (int i = 0; i < 2; i++) Draw(0.016f);   // (the first one makes the letters)
        TestInput(todo);
        for (int i = 0; i < 2; i++) Draw(0.016f);
        if (!say.empty()) TestSay(say);
        SDL_Surface* s = shot.empty() ? nullptr : SDL_RenderReadPixels(renderer, nullptr);
        result = shot.empty() || (s && SDL_SaveBMP(s, shot.c_str())) ? 0 : 1;
        SDL_DestroySurface(s);
        running = false;
    }
    else
#endif
    { Show(0.016f); SDL_ShowWindow(window); }

    for (Uint64 last = SDL_GetTicks(); running;)
    {
        // a still page waits for something to happen; only the bar of a long work moves by itself
        SDL_Event event;
        if (SDL_WaitEventTimeout(&event, page == Page::Working ? 33 : check.running ? 60 : job.running || report.running || extra.running ? 250 : 1000))
            do OnEvent(event); while (SDL_PollEvent(&event));
        const Uint64 now = SDL_GetTicks();
        const float dt = std::min(0.1f, (float)(now - last) / 1000.0f);
        last = now;
        FollowWork();
        if (running && !(gameUp && job.running)) Show(dt);
    }
    job.Stop(); check.Stop(); report.Stop(); extra.Stop();
    RenderSdl_Shutdown();
    ImGui::DestroyContext();
    if (picture) SDL_DestroyTexture(picture);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return result;
}

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#undef CreateWindow
// Started from inside the zip, only this one file is there: that is said in plain words. (SDL3.dll is loaded at its first use.)
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    std::wstring dll(32768, L'\0');
    dll.resize(GetModuleFileNameW(nullptr, dll.data(), 32768));
    dll.resize(dll.find_last_of(L"\\/") + 1);
    dll += L"SDL3.dll";
    if (GetFileAttributesW(dll.c_str()) == INVALID_FILE_ATTRIBUTES)
    {
        MessageBoxW(nullptr, L"Unpack the whole zip first: right-click it and choose \"Extract All\". Then start inFAMOUS from the new folder.\n\n(SDL3.dll is not beside this program.)",
                    L"inFAMOUS PC port", MB_OK | MB_ICONINFORMATION);
        return 1;
    }
    SDL_SetMainReady();
    return SDL_RunApp(0, nullptr, Main, nullptr);
}
