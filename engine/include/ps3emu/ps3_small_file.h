/* The port's own small files (settings.ini, input.toml, mods.ini): read and written so that no other program and no power cut
 * costs the player what is in them. Needs no <windows.h>. */
#ifndef PS3EMU_SMALL_FILE_H
#define PS3EMU_SMALL_FILE_H
#include <errno.h>
#include <stdio.h>
#ifdef _WIN32
#include <io.h>
#ifdef __cplusplus
extern "C" {
#endif
__declspec(dllimport) int __stdcall MoveFileExA(const char* existing, const char* replacement, unsigned long flags);
__declspec(dllimport) void __stdcall Sleep(unsigned long ms);
#ifdef __cplusplus
}
#endif
#define PS3_SMALL_NAP() Sleep(30)
#define PS3_SMALL_FLUSH(f) (_commit(_fileno(f)) == 0)
#define PS3_SMALL_SWAP(tmp, path) (MoveFileExA((tmp), (path), 0x1u /* REPLACE_EXISTING */ | 0x8u /* WRITE_THROUGH */) != 0)
#else
#include <unistd.h>
#define PS3_SMALL_NAP() usleep(30000)
#define PS3_SMALL_FLUSH(f) (fsync(fileno(f)) == 0)
#define PS3_SMALL_SWAP(tmp, path) (rename((tmp), (path)) == 0)
#endif

/* Open to read. Another program may hold it for a moment (an antivirus, a cloud folder): waited for, up to 1.5 s.
 * NULL with *held = 0: there is no such file. NULL with *held = 1: there is one and it cannot be read; what is in it is not known,
 * so it must not be written anew. */
static inline FILE* ps3_small_open(const char* path, int* held)
{
    FILE* f;
    int i = 0;
    while (!(f = fopen(path, "rb")) && errno == EACCES && i++ < 50) PS3_SMALL_NAP();
    *held = !f && errno != ENOENT;
    return f;
}
/* `f`, written as `tmp`, is closed and takes the place of `path` in one step, on the disk before the old one goes. A held `path` is tried
 * `tries` times, 30 ms apart. 0 = it could not be written: the old file is as it was. */
static inline int ps3_small_done(FILE* f, const char* tmp, const char* path, int tries)
{
    int ok = !ferror(f) && fflush(f) == 0 && PS3_SMALL_FLUSH(f);
    ok = fclose(f) == 0 && ok;
    int there = 0;
    while (ok && !(there = PS3_SMALL_SWAP(tmp, path)) && --tries > 0) PS3_SMALL_NAP();
    if (!there) remove(tmp);
    return there;
}
#endif
