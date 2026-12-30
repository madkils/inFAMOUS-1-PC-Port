/* inf1_archive.h -- PS3_PC_ARCHIVE (libs/game/inf1_archive.c) and what it needs from the file layer (runtime/ppu/ppu_fs.cpp). */
#ifndef INF1_ARCHIVE_H
#define INF1_ARCHIVE_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Once, before the game runs. waits: is the game doing nothing but wait for its files? (then helper threads unpack too) */
void inf1_archive_install(int (*waits)(void));

/* The i-th different .psarc file the game has opened for reading: its host path. 0 = there is none. */
int  ps3_fs_archive_path(int i, char* out, int size);
/* Around the PC's own writing of file bytes to the game's memory, as cellFsRead does it: 0 before, 1 after. */
void ps3_fs_host_write(uint32_t ea, uint32_t bytes, int end);
/* ... and when it is finished: counts it as a read, and wakes who waits for the file thread. */
void ps3_fs_host_done(uint64_t bytes);

#ifdef __cplusplus
}
#endif
#endif
