/* A character piece drawn by the main thread itself (j2e6aac_gpu.h does it, natives/main/character_pieces.cpp asks).
 *
 * The game packs each piece into a job: commands, a list of 14 to 50 places in memory, a gap in the command buffer that the graphics
 * chip waits at. The job then only finds the piece's mesh, which is kept from its first time, and sends the graphics card a draw
 * list. When the mesh is there already, the main thread can send that list at the moment the piece is to be drawn: no job, no gap.
 *
 *   skin_main_able   could it? (no recording; the renderer takes lists)
 *   skin_main_on     .. and shall it (PS3_PC_SKIN_MAIN=1)
 *   skin_main_find   1: the piece's mesh is there. It is held until one of the next two is called. 0: a job has to make it, or draw
 *   skin_main_send   sends the list -> its number, to be put into the command buffer at once; 0 = refused, nothing sent
 *   skin_main_drop   not drawn after all
 *
 * The check (PS3_PC_MAIN1_CHECK=1): every piece stays a job, and each job asks for what the main thread said about its piece before.
 *   skin_main_note   what it would have drawn: the job has to find the same mesh and the same matrices
 *   skin_main_left   a piece it would have left to its job, and why; at: where the piece's first matrix lies (0: not known)
 */
#ifndef NATIVES_SPU_SKIN_MAIN_H
#define NATIVES_SPU_SKIN_MAIN_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* where a piece lies in the game's memory (addresses of the game; 0 for an array of size 0) */
typedef struct skin_main_piece {
    int picture;                                    /* 1: position, normal, tangent; 0 (shadow maps): position */
    uint32_t vertices, triangles;
    uint32_t layout_out, layout_in;                 /* each begins with its size, 16 bits */
    uint32_t kinds, shared, each, weights, indices;
    uint32_t kinds_size, shared_size, each_size, weights_size;
    uint32_t packed[3];                             /* packed positions, normals, tangents */
    uint32_t attributes;                            /* 16 bytes: what each vertex attribute of the graphics chip is */
    uint32_t matrices, runs, run_count;             /* 64 bytes a matrix; {first, how many} of 16 bits each */
    const uint8_t* matrix;                          /* not NULL: the only matrix is here (64 bytes, as the game would have it) */
} skin_main_piece;

enum { SKIN_MAIN_RUNS = 64 };
typedef struct skin_main_draw {
    void* mesh;
    uint32_t key, register_count, registers[4];
    uint32_t bones, runs;                           /* matrices all together, and where they are */
    struct { const uint8_t* at; uint32_t count; } run[SKIN_MAIN_RUNS];
} skin_main_draw;

enum { SKIN_MAIN_WORDS = 4 };                       /* what stands for a list in the command buffer: skin_main_token */
int skin_main_able(void);
int skin_main_on(void);
int skin_main_find(const skin_main_piece* piece, skin_main_draw* to);
uint32_t skin_main_send(const skin_main_draw* d);
void skin_main_drop(const skin_main_draw* d);
void skin_main_token(uint32_t list, uint32_t to[SKIN_MAIN_WORDS]);      /* as it lies in memory */
void skin_main_note(const skin_main_draw* d);       /* and drops it */
enum { SKIN_LEFT_COMMANDS, SKIN_LEFT_FORM, SKIN_LEFT_ROOM, SKIN_LEFT_MESH, SKIN_LEFT_THREAD, SKIN_LEFT_N };
void skin_main_left(int why, uint32_t at);

#ifdef __cplusplus
}
#endif
#endif
