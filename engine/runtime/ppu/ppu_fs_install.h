/* ppu_fs_install.h -- the game's HDD install without the copy.
 *
 * inFAMOUS 2 is a disc game: at its first start it copies 2.5 GB from the disc to the console's hard drive
 * (/dev_hdd0/game/<ID>_INSTALL: the archives install1 and install2, the text archives, the TV films, the opening
 * film), because the drive is faster than the disc. On a PC both are the same drive. The copy only cost the player
 * 2.5 GB, and minutes of a hard disk's full speed while the game was already playing: a first start that was closed
 * early went on copying under the next start's opening film, which then got a picture every 250 ms (4 a second).
 *
 * The game asks first whether the install is there: it reads <ID>_INSTALL/USRDIR/ne.bv, a small file it writes last
 * ("BVER", 1, 2, six words, an end mark; it only looks that these can be read and that the sixth doesn't say
 * "non-disc"). When that file is missing, the disc's own archives are complete and lie on the same drive, the port
 * answers with a file of its own (port-from-disc.bv, beside it), the game goes on as with a finished install, and
 * every file it then reads from the install comes from the disc folder.
 *
 * As before (the game copies): a disc folder on another drive (it may be a slow one: the console's case), a copy
 * whose archives are not there (unpacked by the Ability Manager), PS3_INSTALL_COPY=1. A finished install (ne.bv is
 * there) is used as it is. PS3_INSTALL_COPY=0: no copy from another drive either (a game folder packed in an AppImage
 * is another "drive"). ne.bv itself is never written here, so an older version of the port still makes its copy.
 *
 * The first inFAMOUS (BCUS98119) does the same with 1.3 GB, into /dev_hdd0/game/BCUS98119: install1, install2, the TV films and part of the
 * streamed music. Its ne.bv holds 16-bit text, and the game compares the sixth of the six words with the version of its own program (0x107FC0:
 * read by 0x106CF8, compared by 0x104DF8): only when they are the same is the install taken as finished. Tests: tests/test_fs_install.cpp.
 */
#ifndef PPU_FS_INSTALL_H
#define PPU_FS_INSTALL_H
#include <atomic>
#include <filesystem>
#include <string>
#ifdef _WIN32
#include <windows.h>
#endif

namespace fsinst {

static std::atomic<int> g_from_disc{0};     /* 1: the install's files are read from the disc folder */
static const char kMark[] = "port-from-disc.bv";

/* what a title copies: the folders under USRDIR whose files are then read from the install */
struct title { const char* size; const char* tops[4]; bool wide; };
static const title kTitles[2] = {
    { "2.5 GB", { "cache/psarc", "movies", nullptr }, false },              /* inFAMOUS 2: <ID>_INSTALL */
    { "1.3 GB", { "cache/psarc", "movies", "sounds", nullptr }, true },     /* inFAMOUS: <ID> */
};

/* The first inFAMOUS's folder. A build for that game takes any edition's (four letters, five digits); inFAMOUS 2 has its updates in one of that form. */
static bool first_game(const char* id, size_t n)
{
#if defined(PS3_TITLE_INF2) && !PS3_TITLE_INF2
    if (n != 9) return false;
    for (size_t i = 0; i < n; i++) if (i < 4 ? id[i] < 'A' || id[i] > 'Z' : id[i] < '0' || id[i] > '9') return false;
    return true;
#else
    return n == 9 && !strncmp(id, "BCUS98119", n);
#endif
}
/* "/dev_hdd0/game/<ID>_INSTALL/USRDIR/<rel>" or "/dev_hdd0/game/<the first game's ID>/USRDIR/<rel>" -> <rel>, else null */
static const char* rel_of(const char* g, const title** t)
{
    static const char kGame[] = "/dev_hdd0/game/", kInst[] = "_INSTALL", kUsr[] = "/USRDIR/";
    if (strncmp(g, kGame, sizeof kGame - 1)) return nullptr;
    const char* id = g + sizeof kGame - 1;
    const char* s = strchr(id, '/');
    if (!s) return nullptr;
    const size_t n = (size_t)(s - id);
    if (first_game(id, n)) *t = &kTitles[1];
    else if (n >= sizeof kInst && !strncmp(s - (sizeof kInst - 1), kInst, sizeof kInst - 1)) *t = &kTitles[0];
    else return nullptr;
    if (strncmp(s, kUsr, sizeof kUsr - 1) || strstr(s, "..")) return nullptr;
    return s + sizeof kUsr - 1;
}
/* is <rel> in one of the folders that the title copies? */
static bool copied(const title& t, const char* rel)
{
    for (const char* const* top = t.tops; *top; top++) {
        const size_t n = strlen(*top);
        if (!strncmp(rel, *top, n) && rel[n] == '/') return true;
    }
    return false;
}
static bool is_file(const char* p, int64_t least = 1)
{
    fs_stat_t st;
    return FS_STAT(p, &st) == 0 && !(st.st_mode & S_IFDIR) && (int64_t)st.st_size >= least;
}
/* the drive a file or folder is really on (a junction or link followed); false: unknown */
static bool drive_of(const char* p, uint64_t* id)
{
#ifdef _WIN32
    HANDLE h = CreateFileA(p, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION fi;
    const BOOL ok = GetFileInformationByHandle(h, &fi);
    CloseHandle(h);
    if (!ok) return false;
    *id = fi.dwVolumeSerialNumber;
#else
    struct stat st;
    if (stat(p, &st) != 0) return false;
    *id = (uint64_t)st.st_dev;
#endif
    return true;
}
static std::string disc_path(const char* rel)
{
    char out[1100];
    const std::string g = std::string("/dev_bdvd/PS3_GAME/USRDIR/") + rel;
    host_path_mount(out, sizeof out, g.c_str());
    return out;
}
static std::string mark_of(const title& t)
{
    /* (the last one: what the game's own ne.bv has there) */
    static const char* const words[2][6] = { { "PORT", "disc", "1", "read from the disc folder", "", "no copy made" },
                                             { "PORT", "disc", "1", "read from the disc folder", "", "RETAIL build ship" } };
    std::string b(t.wide ? std::string("BVER\0\0\0\0\0\0\0\2", 12) : std::string("BVER\0\0\0\1\0\0\0\2", 12));
    for (const char* w : words[t.wide]) {
        if (t.wide) b += '\0';                               /* 16 bits for the length and for each letter, the high half first */
        b += (char)strlen(w);
        for (; *w; w++) { if (t.wide) b += '\0'; b += *w; }
    }
    return b + "\xBA\xDB\xAD\x13";
}
static bool write_mark(const std::string& at, const title& t)
{
    const std::string b = mark_of(t);
    FILE* f = fopen(at.c_str(), "wb");
    if (!f) return false;
    const bool ok = fwrite(b.data(), 1, b.size(), f) == b.size();
    return fclose(f) == 0 && ok;
}
/* What an unfinished copy left (the game asks the console to remove it here, and would write over it): the files of
 * the copied folders that the disc folder has too. Half an archive must not be taken for the game's. */
static void drop_remains(const std::string& usrdir, const title& t)
{
    namespace fs = std::filesystem;
    uint64_t bytes = 0; int n = 0;
    try {
        for (const char* const* at = t.tops; *at; at++) {
            const char* const top = *at;
            std::error_code ec;
            const fs::path base = fs::path(usrdir) / top;
            std::vector<std::pair<fs::path, fs::path>> gone;
            for (auto it = fs::recursive_directory_iterator(base, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
                std::error_code e2;
                if (!it->is_regular_file(e2)) continue;
                const fs::path src = fs::path(disc_path(top)) / it->path().lexically_relative(base);
                /* (the same file under two names -- a link the player made -- is the disc's own: left alone) */
                if (fs::is_regular_file(src, e2) && !fs::equivalent(src, it->path(), e2) && !e2) gone.push_back({ it->path(), src });
            }
            for (const auto& g : gone) {
                std::error_code e2;
                const uint64_t sz = (uint64_t)fs::file_size(g.first, e2);
                if (fs::remove(g.first, e2)) { n++; bytes += sz; }
            }
        }
    } catch (const std::exception&) {}
    if (n) fprintf(stderr, "[install] removed what an unfinished copy had left: %d files, %llu MB\n", n, (unsigned long long)(bytes >> 20));
}
/* The game asks for ne.bv, which is not there: true = answer with `mark` (host path) */
static bool no_copy(const char* ne_host, std::string& mark, const title& t)
{
    const char* why = nullptr;
    const char* sw = getenv("PS3_INSTALL_COPY");
    const std::string a1 = disc_path("cache/psarc/install1/infamous1.psarc_s"), a2 = disc_path("cache/psarc/install2/infamous2.psarc_s");
    std::string dir(ne_host);
    for (char& c : dir) if (c == '\\') c = '/';     /* (the sys_fs layer's paths) */
    const size_t cut = dir.find_last_of('/');
    dir.resize(cut == std::string::npos ? 0 : cut);
    uint64_t d1 = 0, d2 = 0;
    if (sw && *sw == '1') why = "PS3_INSTALL_COPY=1";
    else if (dir.empty()) why = "its folder is unknown";
    else if (!is_file(a1.c_str(), 1 << 20) || !is_file(a2.c_str(), 1 << 20)) why = "the disc folder has no install1/install2 archives";
    else if (host_mkdir_p(dir.c_str()) != 0) why = "its folder can't be made";
    else if (!drive_of(a2.c_str(), &d1) || !drive_of(dir.c_str(), &d2)) why = "the drives are unknown";
    else if (d1 != d2 && !(sw && *sw == '0')) why = "the disc folder is on another drive (PS3_INSTALL_COPY=0: never)";
    else {
        mark = dir + "/" + kMark;
        /* one that is there already and can't be written is as good (a copy taken out of a read-only folder) */
        if (!write_mark(mark, t) && !is_file(mark.c_str(), 32)) why = "its folder can't be written";
    }
    if (why) { fprintf(stderr, "[install] the game copies its files itself, as on the console (%s)\n", why); return false; }
    drop_remains(dir, t);
    fprintf(stderr, "[install] no %s copy: the game's files are read where they are, from the disc folder\n", t.size);
    return true;
}
/* A copy from the PlayStation Store is installed whole, and its program may read everything from /dev_hdd0/game/<its ID>. The port has such a
 * copy where a disc's is, as PS3_GAME: what the hard disk's folder does not have is read there, and its folders are listed there. Only for
 * reading; what the game writes stays on the hard disk. s_store: the ID of such a copy ("NP..."), else empty. */
static char s_store[10];
static void store_copy(const char* id)
{
    s_store[0] = 0;
    if (id && strlen(id) == 9 && id[0] == 'N' && id[1] == 'P') snprintf(s_store, sizeof s_store, "%s", id);
}
static bool from_store(const char* guest, char* out, size_t cap)
{
    static const char kGame[] = "/dev_hdd0/game/";
    const size_t n = sizeof kGame - 1;
    if (!s_store[0] || strncmp(guest, kGame, n) || strncmp(guest + n, s_store, 9)) return false;
    const char* rel = guest + n + 9;
    if ((*rel && *rel != '/') || strstr(rel, "..") || is_file(out, 0)) return false;
    char there[1100];
    host_path_mount(there, sizeof there, (std::string("/dev_bdvd/PS3_GAME") + rel).c_str());
    fs_stat_t st;
    if (strlen(there) >= cap || FS_STAT(there, &st) != 0) return false;
    snprintf(out, cap, "%s", there);
    return true;
}
/* A file opened to read, or asked for its size: `out` holds the host path and is changed when another file is meant.
 * Shared by both file layers (cellFs here, sys_fs through g_ps3_fs_install). */
static void redirect(const char* guest, char* out, size_t cap)
{
    if (from_store(guest, out, cap)) return;
    const title* t = nullptr;
    const char* rel = rel_of(guest, &t);
    if (!rel) return;
    if (!strcmp(rel, "ne.bv")) {
        std::string mark;
        const bool on = !is_file(out) && no_copy(out, mark, *t);
        if (on && mark.size() < cap) snprintf(out, cap, "%s", mark.c_str());
        g_from_disc.store(on ? 1 : 0, std::memory_order_release);
        return;
    }
    if (!g_from_disc.load(std::memory_order_acquire)) return;
    if (!copied(*t, rel)) return;
    const std::string d = disc_path(rel);
    if (d.size() < cap && is_file(d.c_str(), 0)) snprintf(out, cap, "%s", d.c_str());
}
}   /* namespace fsinst */

#endif
