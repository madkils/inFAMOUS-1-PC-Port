/* The install without a copy (ppu_fs_install.h) without the game: a made-up disc folder and a made-up hard disk.
 *   clang++ -std=c++20 -O1 test_fs_install.cpp -o test_fs_install && ./test_fs_install <an empty folder> [<a ne.bv the game wrote>]
 * The answer for the first inFAMOUS is read the way the game reads it (0x106CF8): "BVER", 0, 2, six texts of 16-bit letters with their
 * length before them, the end mark; the sixth has to be the version of the game's program. With the second argument the same reader
 * looks at a real file, and both sixth texts have to be the same. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <vector>
#ifdef _WIN32
typedef struct _stat64 fs_stat_t;
#  define FS_STAT(p, st) _stat64((p), (st))
#  ifndef S_IFDIR
#    define S_IFDIR _S_IFDIR
#  endif
#  define SETENV(k, v) _putenv_s(k, v)
#else
typedef struct stat fs_stat_t;
#  define FS_STAT(p, st) stat((p), (st))
#  define SETENV(k, v) (*(v) ? setenv(k, v, 1) : unsetenv(k))
#endif

static std::string s_root;
static void host_path_mount(char* out, size_t cap, const char* guest)
{
    if (!strncmp(guest, "/dev_bdvd/", 10)) snprintf(out, cap, "%s/disc/%s", s_root.c_str(), guest + 10);
    else snprintf(out, cap, "%s/hdd0/%s", s_root.c_str(), guest + 10);
}
static int host_mkdir_p(const char* path)
{
    std::error_code ec;
    std::filesystem::create_directories(path, ec);
    return std::filesystem::is_directory(path) ? 0 : -1;
}
#include "../ppu_fs_install.h"
#if defined(PS3_TITLE_INF2) && !PS3_TITLE_INF2
static const bool kAnyEdition = true;       /* built for the first game: the folder of each of its editions */
#else
static const bool kAnyEdition = false;
#endif

static int s_bad, s_done;
#define CHECK(x) do { s_done++; if (!(x)) { s_bad++; printf("line %d: %s\n", __LINE__, #x); } } while (0)

static void put(const std::string& at, size_t bytes, char with)
{
    std::filesystem::create_directories(std::filesystem::path(at).parent_path());
    FILE* f = fopen(at.c_str(), "wb");
    if (!f) { printf("cannot write %s\n", at.c_str()); exit(2); }
    const std::string b(bytes, with);
    fwrite(b.data(), 1, b.size(), f);
    fclose(f);
}
static std::string get(const std::string& at)
{
    std::string b; char part[4096]; size_t n;
    FILE* f = fopen(at.c_str(), "rb");
    while (f && (n = fread(part, 1, sizeof part, f)) > 0) b.append(part, n);
    if (f) fclose(f);
    return b;
}
/* as the game reads it: "" = it would not take the file */
static std::string sixth(const std::string& b)
{
    static const char kHead[] = "BVER\0\0\0\0\0\0\0\2";
    if (b.size() < 12 || memcmp(b.data(), kHead, 12)) return "";
    size_t at = 12;
    std::string text;
    for (int i = 0; i < 6; i++) {
        if (at + 2 > b.size()) return "";
        size_t n = (size_t)(uint8_t)b[at] << 8 | (uint8_t)b[at + 1];
        at += 2;
        text.clear();
        for (; n; n--, at += 2) { if (at + 2 > b.size() || b[at]) return ""; text += b[at + 1]; }
    }
    return b.size() == at + 4 && !memcmp(b.data() + at, "\xBA\xDB\xAD\x13", 4) ? text : "";
}
/* what the port opens for a guest path */
static std::string asked(const std::string& guest)
{
    char out[1100];
    host_path_mount(out, sizeof out, guest.c_str());
    fsinst::redirect(guest.c_str(), out, sizeof out);
    return out;
}
static bool on_disc(const std::string& host) { return host.find("/disc/") != std::string::npos; }

int main(int argc, char** argv)
{
    if (argc < 2) { printf("usage: %s <an empty folder> [<ne.bv>]\n", argv[0]); return 2; }
    const std::string base = argv[1], first = "/dev_hdd0/game/BCUS98119/USRDIR/", second = "/dev_hdd0/game/BCES01143_INSTALL/USRDIR/";
    const std::string a1 = "cache/psarc/install1/infamous1.psarc_s", a2 = "cache/psarc/install2/infamous2.psarc_s", tv = "movies/tv/a.bik", grain = "sounds/streaming_grains/8/a.mp3";
    for (const std::string& game : { first, second }) {
        const bool one = game == first;
        s_root = base + (one ? "/one" : "/two");
        const std::string disc = s_root + "/disc/PS3_GAME/USRDIR/", hdd = s_root + "/hdd0/game/" + (one ? "BCUS98119" : "BCES01143_INSTALL") + "/USRDIR/";
        std::filesystem::remove_all(s_root);

        /* a disc folder without its archives: the game copies */
        put(disc + tv, 100, 'd'); put(disc + grain, 100, 'd');
        CHECK(asked(game + "ne.bv") == hdd + "ne.bv");
        CHECK(!on_disc(asked(game + tv)));
        put(disc + a1, 2 << 20, 'd'); put(disc + a2, 2 << 20, 'd');

        /* asked for a copy */
        SETENV("PS3_INSTALL_COPY", "1");
        CHECK(asked(game + "ne.bv") == hdd + "ne.bv");
        CHECK(!on_disc(asked(game + a1)));
        SETENV("PS3_INSTALL_COPY", "");

        /* what an unfinished copy left goes, what is not from the disc stays */
        put(hdd + a1, 1000, 'h'); put(hdd + tv, 10, 'h'); put(hdd + "movies/tv/own.bik", 10, 'h');
        const std::string mark = asked(game + "ne.bv");
        CHECK(mark == hdd + "port-from-disc.bv");
        CHECK(!std::filesystem::exists(hdd + a1) && !std::filesystem::exists(hdd + tv) && std::filesystem::exists(hdd + "movies/tv/own.bik"));
        CHECK(!std::filesystem::exists(hdd + "ne.bv"));
        if (one) CHECK(sixth(get(mark)) == "RETAIL build ship");
        else CHECK(!memcmp(get(mark).data(), "BVER\0\0\0\1\0\0\0\2\4PORT", 17));

        /* then everything the disc has is read from there */
        CHECK(asked(game + a1) == disc + a1 && asked(game + a2) == disc + a2 && asked(game + tv) == disc + tv);
        CHECK(on_disc(asked(game + grain)) == one);
        CHECK(!on_disc(asked(game + "movies/tv/own.bik")));
        CHECK(!on_disc(asked(game + "movies/../secret")));
        CHECK(!on_disc(asked(game + "moviesque/a.bik")) && !on_disc(asked(game + "PARAM.SFO")));
        CHECK(!on_disc(asked("/dev_hdd0/game/BCUS98119X/USRDIR/" + a1)) && on_disc(asked("/dev_hdd0/game/BCES01143/USRDIR/" + a1)) == kAnyEdition);
        CHECK(asked(game + "ne.bv") == mark);

        /* a finished install is used as it is */
        put(hdd + "ne.bv", 110, 'n'); put(hdd + a1, 2 << 20, 'h');
        CHECK(asked(game + "ne.bv") == hdd + "ne.bv");
        CHECK(asked(game + a1) == hdd + a1);
    }
    {   /* a copy from the PlayStation Store: its folder of the hard disk is the copy, but for what the game wrote there */
        const std::string copy = s_root + "/disc/PS3_GAME/", hdd = s_root + "/hdd0/game/NPUA80480/", game = "/dev_hdd0/game/NPUA80480/";
        std::filesystem::remove_all(s_root);
        put(copy + "PARAM.SFO", 100, 'd'); put(copy + "USRDIR/ne.bv", 100, 'd'); put(copy + "USRDIR/data/a.bin", 0, 'd'); put(copy + "USRDIR/b.bin", 10, 'd');
        put(hdd + "USRDIR/b.bin", 10, 'h');
        CHECK(!on_disc(asked(game + "USRDIR/data/a.bin")));         /* (a disc's copy: nothing changes) */
        fsinst::store_copy("BCUS98119"); CHECK(!on_disc(asked(game + "USRDIR/data/a.bin")));
        fsinst::store_copy("NPUA80480");
        CHECK(asked(game + "USRDIR/data/a.bin") == copy + "USRDIR/data/a.bin" && asked(game + "PARAM.SFO") == copy + "PARAM.SFO");
        CHECK(asked(game + "USRDIR/ne.bv") == copy + "USRDIR/ne.bv");
        CHECK(asked(game + "USRDIR/b.bin") == hdd + "USRDIR/b.bin");
        CHECK(asked(game + "USRDIR") == copy + "USRDIR" && asked("/dev_hdd0/game/NPUA80480") == s_root + "/disc/PS3_GAME");
        CHECK(!on_disc(asked(game + "USRDIR/none.bin")) && !on_disc(asked(game + "USRDIR/../PARAM.SFO")));
        CHECK(!on_disc(asked("/dev_hdd0/game/NPUA804801/PARAM.SFO")) && !on_disc(asked("/dev_hdd0/game/NPUA80481/PARAM.SFO")));
        fsinst::store_copy("");
    }
    if (argc > 2) CHECK(sixth(get(argv[2])) == sixth(fsinst::mark_of(fsinst::kTitles[1])));
    printf("%d checks, %d failed\n", s_done, s_bad);
    return s_bad != 0;
}
