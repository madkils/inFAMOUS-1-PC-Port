/* title_camera.h -- the camera of the picture, told to the draw engine by the title's own code.
 *
 * Motion vectors, and with them DLSS, FSR 2/3 and the temporal SMAA, need to know from where the scene is seen, for exactly
 * the picture being drawn: the draw engine works a frame or more behind the game, so it cannot look into the game's memory.
 * The engine's other way, PS3_UP_CAMERA=<address>, reads the two camera slots of one engine (rsx_draw_engine.c, eng_camera_send).
 * A title without such slots sets PS3_UP_CAMERA=title before the backend starts and sends its camera itself:
 *
 *   once for each picture, before the scene's first draw, it calls title_camera_send and puts the number it gets into the
 *   command stream: a NO_OPERATION with the two words TCAM_TOKEN and the number (to the graphics chip it is nothing).
 *
 * The draw engine takes it with the first scene draw behind that place (rsx_title_camera.inc). A picture that is put together
 * without one (a menu, a loading screen) and the first one after it start a new history.  The arithmetic: title_camera_math.h
 *
 * THINGS THAT MOVE in one piece (cars, crates, doors): the camera says nothing about them. While g_title_movers is not 0 a title may
 * put into the picture's commands, for a thing whose matrix is another one than in its last picture, a NO_OPERATION with TMOV_WORDS
 * words: TMOV_TOKEN, the thing's name (any number that stays its own), 12 floats: the x, y and z axis and the place in the world minus
 * the eye, 3: the eye, 6: its box in its own space, least and most, 2: any number that stands for the matrix of its last picture and for
 * this one. Once a picture is enough. Where it was the engine knows from the last time it was told, if that was with the first of the two
 * numbers: at 240 pictures a second a thing that is moved 60 times stands still in three of four, and is not told of in these
 * (rsx_title_camera.inc). What is done with it stands in vk_mover_motion.h. */
#ifndef PS3EMU_TITLE_CAMERA_H
#define PS3EMU_TITLE_CAMERA_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

enum { TCAM_TOKEN = 0x5443414D };       /* 'TCAM' */
enum { TMOV_TOKEN = 0x544D4F56, TMOV_WORDS = 25,        /* 'TMOV' */
       TMOV_MAX = 512 };                                /* boxes a picture on the way to the graphics card */

typedef struct title_camera {
    uint32_t number;                    /* title_camera_send sets it */
    uint32_t cut;                       /* 1 = the title says so: this view has nothing to do with the one before. Asked again
                                         * with the numbers (title_camera_cut), a view that did not move keeps its history */
    float vp[16];                       /* (place - eye, 1) as a row vector times this is the clip space of the scene's vertex programs */
    float eye[3];
    float znear, zfar, tan_x, tan_y;    /* of the same projection; tan: of half the angle */
} title_camera;

uint32_t title_camera_send(const title_camera* c);      /* one thread; the number */
/* THINGS WHOSE TEXTURE MOVES (signs, screens, water that scrolls or plays a sheet) stand still for every motion vector, and an upscaler
 * lays the texture's old places over the new one. Where the game writes each object's own number into the stencil (0 to 7), such a thing
 * has this bit as well, and the reactive mask reads it (vk_fsr2.inc), as does the temporal SMAA (vk_smaat.inc). The game's own tests never
 * look at it. PS3_PC_MOVING_TEX=<0 to 1>: how much of the mask they get; 0 (the default) = no bit, nothing written that was not before.
 * WATER is one of them that never stands still, so it has a bit and a share of its own: its surface is flat and in its place, but what it
 * mirrors and lets through is moved by waves, a small texture made anew for every picture. The game draws it last of all solid things and
 * without a stencil value; the main thread's code (natives/main/draw_materials.cpp) puts the bit around it. PS3_PC_WATER_MASK=<0 to 1>, 0.5; 0 = no bit.
 * The game writes only the three low bits of the stencil and clears it by half: PS3RECOMP_STENCIL_MARKS=<all such bits>,<those that every
 * solid thing writes, so that one without it takes it away> (port/camera_view.cpp) lets the bits into the buffer, and out of it again. */
#define TITLE_STENCIL_SLIDES 0x40u
#define TITLE_STENCIL_WATER  0x20u

/* SMALL PIECES that fly (chips of stone, wood, glass) are drawn as copies of one model: the graphics card reads a record of TMOV_COPY bytes
 * for each, three rows of a matrix and a colour. In front of the first record the title may lay where the ones that fly were in the last
 * picture (this machine's byte order), and the draw engine makes boxes of them when it meets that draw (rsx_title_camera.inc): in front
 * of the records a tmov_pieces, and in front of that tmov_piece[n], the first one last. Only their way counts, not how they tumble. */
enum { TMOV_PIECES = 0x53504D54, TMOV_PIECES_MAX = 64, TMOV_COPY = 52 };
typedef struct { uint32_t k; float was[3]; } tmov_piece;        /* which record, and where it was in the emitter's space */
typedef struct {
    uint32_t magic, n, copies;          /* TMOV_PIECES; how many tmov_piece; how many records */
    float reach;                        /* a copy of size 1 reaches so far from its middle */
    float place[4][3];                  /* the emitter's space -> the world: three axes and the place */
    float eye[3], nothing;
} tmov_pieces;                          /* 80 bytes */

extern volatile uint32_t g_title_movers;                /* a temporal method is on: moving things are asked for (PS3_PC_MOVER_MV=0: never) */

#ifdef __cplusplus
}
#endif
#endif
