/* ppu_fs_preload.h without the game: which archives are read whole, what is read ahead of one without room, and which single files.
 *   clang++ -std=c++20 -D_CRT_SECURE_NO_WARNINGS engine/runtime/ppu/tests/test_fs_preload.cpp -o t.exe && t.exe <an empty folder> && t.exe <an empty folder> room */
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#ifdef _WIN32
#  define NOMINMAX
#  include <windows.h>
#  define setenv(n, v, o) _putenv_s(n, v)
#else
#  include <fcntl.h>
#  include <unistd.h>
#endif
#define FS_MAX 64
namespace fsc {
static std::atomic<int64_t> later{0};                    /* the test's own hurry */
static int64_t now_us() { return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() + later; }
static void ram_mb(uint64_t* total, uint64_t* left) { *total = 8192; *left = 2000; }
}
#include "../ppu_fs_preload.h"

static int bad;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); bad++; } } while (0)
template <class F> static bool soon(F f) { for (int i = 0; i < 500; i++) { if (f()) return true; std::this_thread::sleep_for(std::chrono::milliseconds(10)); } return false; }
static std::string make(const std::string& path, int64_t size)
{
    std::filesystem::create_directories(std::filesystem::path(path).parent_path());
    if (FILE* f = fopen(path.c_str(), "wb")) { fputc(1, f); fclose(f); }
    std::filesystem::resize_file(path, (uintmax_t)size);
    return path;
}
static fpl::Img* image(const char* key) { for (int i = 0; i < fpl::g_nimg; i++) if (fpl::g_img[i].key == key) return &fpl::g_img[i]; return nullptr; }

int main(int argc, char** argv)
{
    if (argc < 2) return 2;
    const std::string usr = std::string(argv[1]) + "/USRDIR/";
    const int64_t MB = 1 << 20;
    const std::string one = make(usr + "cache/psarc/install1/a.psarc_s", 40 * MB), two = make(usr + "cache/psarc/install2/b.psarc_s", 290 * MB);
    const std::string voices = make(usr + "dialog/archive/english.psarc", 30 * MB), music = make(usr + "sounds/music/m.mp3", 3 * MB);
    const std::string grain = make(usr + "sounds/streaming_grains/8/day.mp3", 2 * MB), night = make(usr + "sounds/streaming_grains/8/night.mp3", 2 * MB);
    make(usr + "sounds/streaming_grains/8/tiny.mp3", 1000);
    const std::string film = make(usr + "movies/tv/feed.bik", 59 * MB), scene = make(usr + "movies/cutscene/long.bik", 70 * MB);
    const bool room = argc > 2;                          /* 300 MB: all but the big archive; 50 (under 256): no archive is read whole */
    setenv("PS3_PRELOAD_MB", room ? "300" : "50", 1);
    static uint8_t buf[65536];

    fpl::on_open(3, music.c_str());
    CHECK(fpl::g_nimg == 0);                             /* nothing before the first archive */
    fpl::on_open(4, one.c_str());
    fpl::on_open(5, two.c_str());
    fpl::on_open(6, voices.c_str());
    const char* const keys[3] = { "install1/a.psarc_s", "install2/b.psarc_s", "archive/english.psarc" };
    for (int i = 0; i < 3; i++) {
        fpl::Img* m = image(keys[i]);
        const bool whole = room && i != 1;
        CHECK(m && m->wanted == (whole ? 1 : 2));
        CHECK(m && (whole ? soon([&] { return m->nready == m->nchunks; }) : m->nready == 0));
    }
    fpl::Img* const b = image(keys[1]);
    if (bad) return printf("%d failed\n", bad), 1;

    /* a read of an archive without room: that chunk and the next, no more, once */
    CHECK(fpl::serve(5, 41 * MB, buf, sizeof buf) == -1);
    CHECK(soon([&] { return b->nready == 2; }) && b->ready[10] && b->ready[11] && !b->ready[12] && !b->ready[0]);
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    CHECK(b->nready == 2);

    /* single files: whole, once; a film of over 64 MB is left alone, a folder of sounds comes with its others (not the tiny one) */
    fpl::on_open(7, film.c_str()); fpl::on_open(8, film.c_str()); fpl::on_open(9, scene.c_str());
    CHECK(soon([] { return fpl::s_files == 1; }) && fpl::s_file_bytes == (uint64_t)(59 * MB));
    fpl::on_open(10, grain.c_str());
    const unsigned n = room ? 3 : 2;                     /* the others only where there is room */
    CHECK(soon([&] { return fpl::s_files == n; }));
    fpl::on_open(10, grain.c_str()); if (room) fpl::on_open(11, night.c_str());
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    CHECK(fpl::s_files == n && fpl::s_file_bytes == (uint64_t)((57 + 2 * n) * MB));
    fsc::later = 200 * 1000000ll;                        /* minutes later: read again, and what was ahead counts as gone */
    fpl::on_open(10, grain.c_str());
    CHECK(soon([&] { return fpl::s_files == n + 1; }));
    CHECK(soon([&] { return b->nready == 0; }));
    CHECK(fpl::serve(5, 41 * MB, buf, sizeof buf) == -1 && soon([&] { return b->nready == 2; }));

    printf(bad ? "%d failed\n" : "test_fs_preload: ok\n", bad);
    fflush(stdout);
    _exit(bad != 0);
}
