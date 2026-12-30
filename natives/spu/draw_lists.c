/* draw_lists.c -- the draw list job on the game's memory: one bucket of visible objects -> GPU commands (draw_list.h says what is
 * worked out and written; jobmod_e8de8458194f.c is the older way, inside the translated job).
 *
 * WHAT IS NO LONGER DONE
 *   - the 1.4 KB of view and class, the 9 KB of the fog's sheet and the 3 KB of the fragment program are read where they are, not
 *     gathered first; a program is copied only if the job writes into it.
 *   - materials, objects, instances, geometry headers and matrices are not copied: the material before is compared by its address. Most
 *     passes that only need depth have materials without textures and constants; theirs are not looked at at all.
 *   - a third of the jobs have nothing to draw. They end after the directory: 256 bytes per walk that ran, two lines of each.
 *   - an item that is switched off costs a look at two flags, not its material's commands.
 *   - no local store: no notes about code that is overwritten, no job manager calls, no interrupt windows, no blocks sent.
 *
 * WHAT COSTS: memory, not arithmetic. An item names three things and the object three more, each somewhere else. So the items are
 * looked at in two steps ahead of the one that is drawn, across the lists' borders: twelve ahead the object and its instance are asked
 * for, six ahead what the object points to.
 *
 * OBJECTS WITH HIDDEN PARTS are drawn by the runs of their visible triangles from the start (draw_hidden.h). On the PS3 each was drawn
 * whole, left a record, and a second round of jobs wrote it a shorter index list. PS3_PC_HIDDEN_RUNS=0: records as before. An object
 * that also wants its triangles tested against the view has its record in any case.
 *
 * LIMITS. The same draws in the same order, the same counts in the result. Numbers for the vertex programs are rounded to nearest, a
 * product and a sum each by itself, where the PS3 cut off and joined the two: a matrix differs in the last digit or two of its
 * largest term (0.0005 for a place 5,000 away), colours and texture coordinates in the last digit. Every pass of a picture has
 * the same matrix for the same object, and the static city makes its own the same way: depths that have to be equal are.
 * So a matrix may also be sent once more, or once less, than on the PS3, where two objects have one place from different numbers; the draws
 * are the same (draw_check.h, which the check in the running game asks: PS3_PC_JOBS_VERIFY=220).
 * The place of a lamp, and with it the way into its shadow map, is right to the same 0.0005: 0.0015 of the largest number for a small
 * lamp far from the world's origin.
 * Two things differ on purpose. A material that writes into the fragment program: the PS3 took it for sent when its first lamp was
 * switched off, and drew the next one with the program before; here that lamp gets its own. And jobs that share a pass's lamps out
 * sent a new copy of the program with every lamp; here with every new material. So the count of programs in the result (words 3 and 4)
 * may be another one.
 * AS A LIST OF THE DRAW ENGINE'S (PS3_PC_DRAW_DIRECT, default 1; 0 = as commands). draw_lists_direct.c is this file once more with
 * LIST_OPS set: the same objects, matrices and numbers, but handed to the draw engine as its own list, with only the list's number
 * in the command memory. No thread has to read and take apart the ~70 words of commands a draw had. What differs:
 *   - an object with hidden parts is one draw for each run of its visible triangles. More than RUNS_MAX of them: the whole job goes
 *     the way of the commands.
 *   - no object records, so the hidden parts job finds none of these draws. The one other thing a record could ask for, a test of
 *     each triangle against the view, saves nothing here: the card does it.
 *   - each draw comes with a number for its matrix: the engine sorts draws, but two layers of one surface have to stay in order.
 *   - passes that read what they draw (IN_BARRIERS) stay with the commands, and so does all of it while the engine takes no lists.
 *   - what the list leaves behind for the commands after it -- the last value of every register and constant it wrote -- goes with
 *     it (rsx_pcr_list_submit_fin).
 *   - a lamp's program is not a patched copy but its constants alone ("A lamp's program" below).
 * If the engine refuses the list, or something of the above comes up in its middle, the job is done again as commands. Nothing of the
 * first try is left but some command and program memory, which starts over with every picture anyway; a thing that moved in between
 * has the camera's motion vectors in that picture. PS3_DRAW_LIST_STATS=1 counts both.
 *
 * A replay writes the records, one lamp's program at a time, and every item's commands, as the PS3 did.
 *
 * PS3_PC_DRAW_JOB=0 turns it off. It hands back, before anything is written: inputs of other sizes than the game's, a layout or a
 * material class that no job has (known_class in draw_list.h), a lamp's program that does not fit, a class that names places far behind
 * its materials (material_fits).
 */
#define LIST_PC 1
#ifndef LIST_OPS
#define LIST_OPS 0
#endif
#include "draw_job.h"
#include "draw_hidden.h"
#include "draw_list.h"
#if LIST_OPS
#include "ps3emu/pc_material.h"
#endif

enum { INSTANCE = 32, MATERIAL_MAX = 512, PROGRAM_ROOM = 4096, VIEW = 768, CLASS = 640, SHARE = 16, SHEET = 9216, USES = 256 };

/* ------------------------------------------------------------------------------------------------------------------ */
/* Main memory                                                                                                         */
/* ------------------------------------------------------------------------------------------------------------------ */
/* [ea, ea + size) where it is; NULL: it cannot be read. */
INLINE const uint8_t* there(const job_t* j, uint32_t ea, uint32_t size)
{
    if (likely(j->live)) return likely(spu_native_ea_ok(ea, size)) ? vm_base + ea : NULL;
    return j->nj->read(j->nj, ea, size);
}

INLINE void ask(const uint8_t* p, uint32_t size)        /* up to three lines */
{
    _mm_prefetch((const char*)p, _MM_HINT_T0);
    if (size > 64) _mm_prefetch((const char*)p + 64, _MM_HINT_T0);
    _mm_prefetch((const char*)p + size - 1, _MM_HINT_T0);
}
INLINE void ask_ea(uint32_t ea, uint32_t size) { if (likely(ea >= 0x10000u)) ask(vm_base + ea, size); }

/* Room for what cannot be written in its place, one per thread: a block, the program with this job's constants, and for a replay
 * their marks. */
int draw_lists_direct(wws_njob* nj);                    /* draw_lists_direct.c: 1 = done; 0 = to be done as commands */

enum { ROOM_BLOCK, ROOM_PROGRAM, ROOM_BLOCK_MARKS, ROOM_PROGRAM_MARKS, ROOMS };
static uint8_t* room(int which)
{
    static SPU_THREAD_LOCAL uint8_t* t_room;
    if (unlikely(!t_room)) t_room = _mm_malloc((size_t)ROOMS * 4096, 64);
    return t_room ? t_room + (size_t)which * 4096 : NULL;                 /* (a job asks once before it writes anything) */
}

static uint32_t atomic_add(job_t* j, uint32_t ea, uint32_t v) { return draw_add(j->nj, ea, v); }
static void written(job_t* j, uint32_t ea, uint32_t size) { if (j->live) draw_written(ea, size); }
static void halt(job_t* j) { (void)j; }

/* ------------------------------------------------------------------------------------------------------------------ */
/* Commands, records and programs on their way out                                                                     */
/* ------------------------------------------------------------------------------------------------------------------ */
#if LIST_OPS
enum { WORDS_FIRST = 64 << 10, RUNS_MAX = 16 };
COLD ops_t* ops_new(void)
{
    ops_t* const o = calloc(1, sizeof *o);
    if (!o) return NULL;
    o->words = malloc(o->bytes = WORDS_FIRST);
    o->draws = malloc((size_t)(o->draws_room = DRAWS_FIRST) * sizeof *o->draws);
    if (o->words && o->draws) return o;
    free(o->words);
    free(o->draws);
    free(o);
    return NULL;
}
/* An empty list. 0 = no memory. */
static int ops_begin(job_t* j)
{
    static SPU_THREAD_LOCAL ops_t* t_ops;
    if (unlikely(!t_ops) && !(t_ops = ops_new())) return 0;
    ops_t* const o = j->ops = t_ops;
    j->give_up = 0;
    j->mem = o->words;
    j->cur = 0;
    j->end = o->bytes;
    o->draws_n = o->moved_n = o->place = 0;
    memset(o->row_set, 0, sizeof o->row_set);
    memset(o->reg_set, 0, sizeof o->reg_set);
    return 1;
}

/* What the list leaves behind, as words of a list; how many, or -1: too many. */
static int ops_left(ops_t* o)
{
    uint32_t* const w = o->left;
    uint32_t n = 2;
    for (uint32_t k = 0; k < REGISTERS / 64; k++)
        for (uint64_t set = o->reg_set[k]; set; set &= set - 1) {
            const uint32_t reg = k * 64 + (uint32_t)__builtin_ctzll(set);
            if (n + 6 > PCR_FIN_MAX) return -1;
            w[n++] = reg * 4;
            memcpy(&w[n++], o->words + o->reg_at[reg], 4);
        }
    if (o->draws_n) {                                   /* the index array of the last draw */
        w[n++] = 0x181C; w[n++] = o->draws[o->draws_n - 1][0];
        w[n++] = 0x1820; w[n++] = o->draws[o->draws_n - 1][1];
    }
    w[0] = (uint32_t)PCR_OP_REGS << 24 | (n - 1);
    w[1] = (n - 2) / 2;
    uint32_t head = 0, next = ROWS + 1;                 /* the run of rows that is open, and the row that would go on with it */
    for (uint32_t k = 0; k < ROWS / 64; k++)
        for (uint64_t set = o->row_set[k]; set; set &= set - 1) {
            const uint32_t row = k * 64 + (uint32_t)__builtin_ctzll(set);
            if (n + 7 > PCR_FIN_MAX) return -1;
            if (row != next) {
                head = n;
                w[n] = (uint32_t)PCR_OP_CONST << 24 | 2;
                w[n + 1] = row;
                w[n + 2] = 0;
                n += 3;
            }
            memcpy(&w[n], o->words + o->row_at[row], 16);
            n += 4;
            w[head] += 4;
            w[head + 2]++;
            next = row + 1;
        }
    return (int)n;
}

/* The list goes to the draw engine, its number into a block of command memory. 0 = that did not work. */
static int hand_over(job_t* j)
{
    ops_t* const o = j->ops;
    if (j->give_up) return 0;
    if (!j->cur) { j->end = 0; return 1; }              /* nothing at all: no list */
    for (uint32_t i = 0; i < o->moved_n; i++) {
        uint8_t* const p = reserve(j, 1 + PCR_MOVED_WORDS);
        put(p, 0, (uint32_t)PCR_OP_MOVED << 24 | PCR_MOVED_WORDS);
        memcpy(p + 4, o->moved[i], PCR_MOVED_WORDS * 4);
        j->cur += 4 * (1 + PCR_MOVED_WORDS);
    }
    const int left = ops_left(o);
    if (left < 0 || j->give_up) return 0;
    const uint32_t ea = atomic_add(j, j->counter, BLOCK);
    const uint8_t* const place = ea && ea + BLOCK <= j->limit && !(ea & 15) ? there(j, ea, 16) : NULL;
    if (!place) return 0;                               /* no memory left: what happens then is up to the other way */
    const uint32_t id = rsx_pcr_list_submit_fin((const uint32_t*)(const void*)o->words, j->cur / 4, o->draws_n,
                                                o->draws_n ? (const uint32_t (*)[3])o->draws : NULL, o->left, (uint32_t)left);
    if (!id) return 0;
    put_vec_be((uint8_t*)(uintptr_t)place, 0, _mm_setr_epi32(2 << 18 | PCR_TOKEN_METHOD, PCR_TOKEN_MAGIC, (int)id, 0x20000));    /* the number, RETURN */
    written(j, ea, 16);
    j->first = ea;
    j->used = BLOCK;                                    /* (the header counts the bytes before the RETURN) */
    j->end = BLOCK - 4;
    j->cur = 12;
    return 1;
}
#else
/* The marks of a full block: vertex program constants and a lamp's depth bounds are floats, but for what is marked already. */
COLD void mark_floats(job_t* j)
{
    enum { CONSTANTS = 0x1EFC, DEPTH_BOUNDS = 0x384 };
    for (uint32_t at = 0; at < BLOCK;) {
        const uint32_t v = be32(j->mem + at), n = v >> 18 & 0x7FF, method = v & 0x1FFC;
        if (v == 0x20000 || v >> 29 == 1) return;               /* the list's end, or the jump to the next block */
        const uint32_t first = at + (method == CONSTANTS ? 8 : 4), end = at + 4 + n * 4;
        if (method == CONSTANTS || method == DEPTH_BOUNDS)
            for (uint32_t i = first; i < end && i < BLOCK; i += 4) if (!j->marks[i]) memset(j->marks + i, WWS_DC_FLOAT, 4);
        at = end;
    }
}
static void block_out(job_t* j)
{
    if (unlikely(j->marks != NULL)) mark_floats(j);
    if (likely(j->mem != j->own_block)) written(j, j->block_ea, BLOCK);
    else j->nj->put(j->nj, j->block_ea, j->own_block, BLOCK, j->marks);
}
static void block_open(job_t* j, uint32_t ea, int full)
{
    const uint8_t* const place = likely(j->live && !full && !(ea & 15)) ? there(j, ea, BLOCK) : NULL;
    j->cur = 0;
    j->end = BLOCK - 4;
    if (likely(place != NULL)) { j->mem = (uint8_t*)(uintptr_t)place; j->own_block = NULL; return; }
    j->mem = j->own_block = room(ROOM_BLOCK);
    if (j->marks) memset(j->marks, 0, BLOCK);
}
#endif

#if LIST_OPS
INLINE void put_words(job_t* j, uint8_t* p, uint32_t i, at_t a, uint32_t n) { for (uint32_t k = 0; k < n; k++) put(p, i + k, rd32(j, a + k * 4)); }
#else
INLINE void put_words(job_t* j, uint8_t* p, uint32_t i, at_t a, uint32_t n)
{
    memcpy(p + i * 4, a, n * 4);
    if (likely(!j->marks)) return;
    for (uint32_t k = 0; k < n; k++)                    /* behind the material: what the PS3's copy of another one left there */
        if (a + k * 4 >= j->material_end && a + k * 4 < j->material_end + 16) unknown_words(j, p, i + k, 1);
}
#endif
static void leftover(job_t* j, uint8_t* p, uint32_t i, uint32_t n)
{
    memset(p + i * 4, 0, n * 4);
    unknown_words(j, p, i, n);
}

#if !LIST_OPS
static uint8_t* record_room(job_t* j) { return j->rec; }
static void send_record(job_t* j, uint32_t ea)
{
    uint8_t marks[112] = { 0 };
    memset(marks, j->rec_mark ? j->rec_mark : WWS_DC_FLOAT, 64);        /* the matrix */
    memset(marks + 104, 1, 8);                          /* nobody writes them */
    memset(j->rec + 104, 0, 8);
    j->nj->put(j->nj, ea, j->rec, sizeof j->rec, likely(j->live) ? NULL : marks);
}
#endif

#if LIST_OPS
static int block_written(job_t* j, uint32_t ea);
#endif
static uint8_t* program_table(job_t* j)
{
    if (unlikely(!j->own_table)) {
        j->own_table = room(ROOM_PROGRAM);
        memcpy(j->own_table, j->table, in32(j, IN_FP_USES));
        if (j->table_marks) memset(j->table_marks, 0, PROGRAM_ROOM);
    }
    return j->own_table;
}
static int program_out(job_t* j, uint32_t ea, uint32_t bytes)
{
#if LIST_OPS
    if (likely(block_written(j, ea))) return 1;
#endif
    const uint8_t* const from = j->own_table ? j->own_table : j->table;
    const uint8_t* const place = j->live && ea ? there(j, ea, bytes) : NULL;
    if (likely(place != NULL)) { memcpy((uint8_t*)(uintptr_t)place, from, bytes); return 1; }
    if (likely(j->live)) { j->nj->put(j->nj, ea, from, bytes, NULL); return 0; }
    /* The older way tells the GPU side of several programs at once, with the room behind each (programs_written). A check goes by what
     * it tells, so there the room is put with the program, as nobody's. */
    uint8_t *const own = room(ROOM_PROGRAM), *const marks = j->table_marks;
    const uint32_t with_room = j->nj->job ? (bytes + 127) & ~127u : bytes;
    if (!j->own_table) { memcpy(own, from, bytes); memset(marks, 0, bytes); }
    memset(own + bytes, 0, with_room - bytes);
    memset(marks + bytes, 1, with_room - bytes);
    j->nj->put(j->nj, ea, own, with_room, marks);
    return 0;
}
static void program_sent(job_t* j) { (void)j; }

#if LIST_OPS
/* ------------------------------------------------------------------------------------------------------------------ */
/* A lamp's program                                                                                                    */
/* ------------------------------------------------------------------------------------------------------------------ */
/* Every lamp writes its colour, its place and its cone into its material's fragment program: on the PS3 a copy of the whole program
 * for each. The draw engine then had to find out from the bytes which program that is and what is new in it: compared with those it
 * keeps, copied, hashed, looked up, some 280 times a picture. It understands a shorter way, which the materials of the main thread
 * go already (ps3emu/pc_material.h): a block with a number, the rows of constants and a pointer to the program, made ready once.
 *
 * A program is known by its instructions. Its constants are taken from the copy the game gives this job (the main thread writes some
 * of a material's into it), then the lamps' own go on top, as they went into the copy.
 *
 * PS3_PC_LAMP_BLOCKS=0: patched copies. They also stay while the engine takes no blocks (PS3_PC_MATERIALS=0), for a program with a branch,
 * and for a constant that is to go where the program has none. PS3_PC_MATERIALS=2: behind each block stands the patched copy, and
 * the engine compares the two at every draw. */
enum { PROGRAMS_MAX = 256 };
static const pc_fragment_program* s_programs[PROGRAMS_MAX];
static uint32_t s_programs_n, s_block_serial;

INLINE __m128i swap_halves(__m128i v) { return _mm_shuffle_epi8(v, _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14)); }

/* Has the code at `code` these instructions? (its constants are not looked at) */
static int same_instructions(const pc_fragment_program* p, const uint8_t* code, uint32_t bytes)
{
    if (p->bytes > bytes) return 0;
    for (uint32_t i = 0; i < p->bytes / 16; i++) {
        if (p->row_of[i] != PC_NO_ROW) continue;
        if (_mm_movemask_epi8(_mm_cmpeq_epi8(_mm_loadu_si128((const __m128i*)(p->code + 16 * i)), _mm_loadu_si128((const __m128i*)(code + 16 * i)))) != 0xFFFF) return 0;
    }
    return 1;
}
static const pc_fragment_program* program_among(const uint8_t* code, uint32_t bytes)
{
    const uint32_t n = __atomic_load_n(&s_programs_n, __ATOMIC_ACQUIRE);
    for (uint32_t i = 0; i < n; i++) if (same_instructions(s_programs[i], code, bytes)) return s_programs[i];
    return NULL;
}
/* A new one. NULL: it has a branch or no end, or there are too many. */
COLD const pc_fragment_program* program_new(const uint8_t* code, uint32_t bytes)
{
    static volatile int lock;
    uint32_t count, again;
    const int32_t size = pc_program_walk(code, bytes, NULL, 0, &count);
    if (size <= 0 || !count) return NULL;
    while (__atomic_exchange_n(&lock, 1, __ATOMIC_ACQUIRE)) _mm_pause();
    const pc_fragment_program* found = program_among(code, bytes);          /* (another worker may have been first) */
    uint8_t* const memory = !found && s_programs_n < PROGRAMS_MAX ? malloc(sizeof(pc_fragment_program) + 18 * (size_t)count + (size_t)size) : NULL;
    if (memory) {
        pc_fragment_program* const p = (pc_fragment_program*)(void*)memory;
        uint32_t (*const rows)[4] = (uint32_t (*)[4])(void*)(memory + sizeof *p);
        uint8_t* const kept = memory + sizeof *p + 16 * (size_t)count;
        uint16_t* const place = (uint16_t*)(void*)(kept + size);
        memcpy(kept, code, (size_t)size);
        memset(p->row_of, 0xFF, sizeof p->row_of);
        if (pc_program_walk(kept, (uint32_t)size, place, count, &again) == size && again == count) {
            for (uint32_t r = 0; r < count; r++) {
                _mm_storeu_si128((__m128i*)rows[r], swap_halves(_mm_loadu_si128((const __m128i*)(kept + 16u * place[r]))));
                p->row_of[place[r]] = (uint16_t)r;
            }
            p->magic = PC_PROGRAM_MAGIC; p->id = PC_PROGRAM_JOBS + s_programs_n; p->bytes = (uint32_t)size; p->count = count;
            p->code = kept; p->place = place; p->rows = (const uint32_t (*)[4])rows;
            s_programs[s_programs_n] = found = p;
            __atomic_store_n(&s_programs_n, s_programs_n + 1, __ATOMIC_RELEASE);
        } else free(memory);
    }
    __atomic_store_n(&lock, 0, __ATOMIC_RELEASE);
    return found;
}

/* At the job's start: its constants as they are in the game's copy, if this job's programs can go as blocks. */
static void rows_begin(job_t* j)
{
    static draw_switch on = { "PS3_PC_LAMP_BLOCKS", "lamps' programs as their constants alone, no patched copies", 0 };
    static uint64_t* s_ready;                           /* the engine takes blocks */
    static int s_both = -1;
    j->program = NULL;
    j->block_room = 0;
    if (!j->patches || !draw_job_on(&on)) return;
    if (unlikely(s_both < 0)) {
        const char* const e = getenv("PS3_PC_MATERIALS");
        __atomic_store_n(&s_ready, pc_stat_slot(PC_MATERIAL_GROUP, PC_MATERIAL_READY, "the renderer takes blocks for programs", PC_STAT_LEVEL), __ATOMIC_RELEASE);
        __atomic_store_n(&s_both, e && e[0] == '2' && !e[1], __ATOMIC_RELEASE);
    }
    if (__atomic_load_n(__atomic_load_n(&s_ready, __ATOMIC_ACQUIRE), __ATOMIC_RELAXED) != 1) return;
    const uint32_t bytes = in32(j, IN_FP_USES);
    static SPU_THREAD_LOCAL struct { const uint8_t* at; const pc_fragment_program* program; } t_last[32];   /* mostly the one that stood there before */
    const uint32_t slot = (uint32_t)((uintptr_t)j->table >> 7) & 31;
    const pc_fragment_program* p = t_last[slot].at == j->table ? t_last[slot].program : NULL;
    if (!p || !same_instructions(p, j->table, bytes)) {
        p = program_among(j->table, bytes);
        if (unlikely(!p) && !(p = program_new(j->table, bytes))) return;
        t_last[slot].at = j->table; t_last[slot].program = p;
    }
    const uint32_t block = (PC_BLOCK_HEAD + 16 * p->count + 127) & ~127u;
    if (block > ((bytes + 127) & ~127u)) return;        /* it stands where the copy would */
    j->rows = (uint32_t (*)[4])(void*)room(ROOM_PROGRAM_MARKS);     /* (that is a replay's) */
    for (uint32_t r = 0; r < p->count; r++)
        _mm_storeu_si128((__m128i*)j->rows[r], swap_halves(_mm_loadu_si128((const __m128i*)(j->table + 16u * p->place[r]))));
    j->program = p;
    if (unlikely(s_both)) j->block_room = block;
}
static void rows_into(const job_t* j, uint8_t* to)
{
    const pc_fragment_program* const p = j->program;
    for (uint32_t r = 0; r < p->count; r++) _mm_storeu_si128((__m128i*)(to + 16u * p->place[r]), swap_halves(_mm_loadu_si128((const __m128i*)j->rows[r])));
}
/* From here on patched copies: what the rows say goes into the job's own. */
COLD void rows_given_up(job_t* j)
{
    rows_into(j, program_table(j));
    j->program = NULL;
}
static int patch_rows(job_t* j, at_t list, uint32_t n, __m128i v)
{
    const pc_fragment_program* const p = j->program;
    if (unlikely(!p)) return 0;
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t row = p->row_of[rd8(j, list + 3 + i * 2)];
        if (unlikely(row == PC_NO_ROW)) { rows_given_up(j); return 0; }
        _mm_storeu_si128((__m128i*)j->rows[row], v);
    }
    return 1;
}
/* The block to its place; 0 = a copy has to go there */
static int block_written(job_t* j, uint32_t ea)
{
    const pc_fragment_program* const p = j->program;
    if (unlikely(!p)) return 0;
    const uint32_t bytes = in32(j, IN_FP_USES);
    pc_constant_block* const b = ea && !(ea & 15) ? (pc_constant_block*)(void*)(uintptr_t)there(j, ea, j->block_room + ((bytes + 127) & ~127u)) : NULL;
    if (unlikely(!b)) { rows_given_up(j); return 0; }
    const uint32_t serial = __atomic_add_fetch(&s_block_serial, 1, __ATOMIC_RELAXED);
    b->magic = PC_BLOCK_MAGIC; b->serial = serial; b->program = p; b->check = pc_block_check(serial, p);
    b->full = j->block_room; b->told = 1; b->count = p->count;
    memcpy(b->rows, j->rows, 16 * (size_t)p->count);
    if (unlikely(b->full != 0)) {
        memcpy((uint8_t*)b + b->full, j->table, bytes);
        rows_into(j, (uint8_t*)b + b->full);
    }
    return 1;
}
#endif
static void keep_geometry(job_t* j, lamp_t* l) { (void)j; (void)l; }

/* An object some of whose parts are hidden, drawn without them. 0 = the way of all others: nothing is hidden, a test against the
 * view is asked for too, or it is in too many pieces for one draw. */
static int draw_visible(job_t* j)
{
    if (!j->runs || (!LIST_OPS && (j->object[0] & 8))) return 0;
    const uint8_t* const g = j->geom;
    const uint32_t g0 = be32(g + 0x60), g1 = be32(g + 0x64), triangles = be16(g + 4);
    const uint32_t m0 = g0 & be32(j->instance + 0x18), m1 = g1 & be32(j->instance + 0x1C);
    if ((m0 == g0 && m1 == g1) || !triangles || triangles > HIDDEN_TRIANGLES_MAX) return 0;
    const uint8_t* const parts = there(j, be32(g + 0x58), (triangles + 15) & ~15u);
    if (!parts) return 0;
    uint64_t keep[HIDDEN_KEEP_WORDS];
    hidden_visible(keep, parts, triangles, (uint64_t)m0 << 32 | m1);
#if LIST_OPS
    uint32_t n = 0;
    for (uint32_t first, end = 0; hidden_run(keep, triangles, &first, &end); n++) {
        if (n == RUNS_MAX) { j->give_up = 1; break; }
        if (!n) put_streams(j);
        draw_op(j, first * 3, (end - first) * 3);
    }
#else
    uint32_t batch[HIDDEN_BATCHES_MAX];
    const int n = hidden_batches(keep, triangles, batch, HIDDEN_BATCHES_MAX);
    if (n < 0) return 0;
    if (n) {
        put_streams(j);
        uint8_t* const p = begin_draw(j, (uint32_t)n);
        for (int i = 0; i < n; i++) put(p, (uint32_t)i, batch[i]);
    }
#endif
    j->draws++;
    j->triangles += triangles;                          /* the count of the PS3's first round, which drew it whole */
    return 1;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The list                                                                                                            */
/* ------------------------------------------------------------------------------------------------------------------ */
/* The directory's entries of this pass -> item ranges, in drawing order; their number. */
static uint32_t read_directory(job_t* j, uint32_t dir, uint32_t dir_end, range_t* out)
{
    const uint32_t n = directory_length(dir, dir_end, j->live ? there(j, in32(j, IN_DIR_END), 12) : NULL);
    const uint8_t* const entries = n ? there(j, dir, n * 256) : NULL;
    range_t late[MAX_ENTRIES];
    uint32_t early_n = 0, late_n = 0;
    if (!entries) return 0;
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t* const entry = entries + i * 256;
        if (likely(j->live)) _mm_prefetch((const char*)entry + 1024, _MM_HINT_T0);
        range_t r;
        if (memcmp(entry, j->view + IN_PASS, 8) || !entry_range(j, entry, &r)) continue;
        if (entry[8]) late[late_n++] = r; else out[early_n++] = r;
    }
    while (late_n) out[early_n++] = late[--late_n];     /* the PS3 fills them in from the end */
    return early_n;
}

typedef struct { uint32_t material_ea, object_ea; const uint8_t *object, *instance; } item_t;
typedef struct { const range_t* ranges; uint32_t n, k; const uint8_t *at, *end; } cursor_t;

static const uint8_t s_gone[48] __attribute__((aligned(16))) = { 64 };      /* an object (or instance) that is switched off */

/* The next item of all the ranges, asked for. */
INLINE int next_item(const job_t* j, cursor_t* c, int needs_material, item_t* to)
{
    while (c->at == c->end) {
        if (c->k == c->n) return 0;
        const range_t r = c->ranges[c->k++];
        const int32_t size = (int32_t)(r.to - r.from) / 12 * 12;
        const uint8_t* const p = size > 0 ? there(j, r.from, (uint32_t)size) : NULL;
        if (p) { c->at = p; c->end = p + size; }
        if (j->live && c->k < c->n) ask_ea(c->ranges[c->k].from, 12);
    }
    to->material_ea = be32(c->at);
    to->object_ea = be32(c->at + 4);
    to->object = there(j, to->object_ea, 32);
    to->instance = there(j, be32(c->at + 8), INSTANCE);
    c->at += 12;
    if (unlikely(!to->object)) to->object = s_gone;
    if (unlikely(!to->instance)) to->instance = s_gone;
    ask(to->object, 32);
    ask(to->instance, INSTANCE);
    if (needs_material && j->live) ask_ea(to->material_ea, 128);
    return 1;
}

/* What a draw reads: geometry, the object's 3x4, its local 4x4. */
INLINE void object_ahead(const job_t* j, const item_t* it)
{
    if (unlikely(!j->live) || (it->object[0] & 64)) return;
    ask_ea(be32(it->object + 4) & ~15u, 112);
    ask_ea(be32(it->object + 8), 48);
    ask_ea(be32(it->object + 12), 64);
}

typedef struct {
    int plain, split, animated, needs_material;
    uint32_t part, material_size;
    uint32_t last_ea, set_ea;                           /* the last material looked at; the one the GPU has, */
    const uint8_t *last, *set;                          /* and where they are */
} state_t;

/* The object's three places, if all of them can be read. */
INLINE int open_object(job_t* j, const uint8_t* object)
{
    j->geom = there(j, be32(object + 4) & ~15u, 112);
    j->placed = there(j, be32(object + 8), 48);
    j->local = there(j, be32(object + 12), 64);
    return j->geom && j->placed && j->local;
}

/* The item's material, as far as the GPU does not have it. Is the fragment program another one now? */
static int set_material(job_t* j, state_t* s, const item_t* it)
{
    int patched = 0;
    if (!s->needs_material) return 0;
    if (it->material_ea != s->last_ea) {
        const uint8_t* const p = there(j, it->material_ea, s->material_size);
        if (!p) return 0;
        s->last = p;
        s->last_ea = it->material_ea;
        j->material_end = p + s->material_size;
    }
    if (it->material_ea != s->set_ea) {
        set_textures(j, s->last);
        if (unlikely(j->waves)) j->waves = has_waves(j, s->last);
        patched = set_constants(j, s->last, s->set);
        /* (the PS3 forgot it again in a pass whose jobs share the objects out, and sent it with each) */
        if (!s->split || j->live) { s->set = s->last; s->set_ea = it->material_ea; }
    }
    if (s->animated) set_animations(j, s->last);
    return patched;
}

static void draw_item(job_t* j, state_t* s, const item_t* it, lamp_t* lamp)
{
    if (s->split && it->object[3] >> 5 != s->part) return;
#if LIST_OPS
    if (unlikely(j->give_up)) return;
#endif
    const int visible = !(it->object[0] & 64) && !it->instance[0] && open_object(j, it->object);
    if (!visible && likely(j->live)) return;
    j->object = it->object;
    j->instance = it->instance;
    const int patched = set_material(j, s, it);
    if (!visible) return;
    if (unlikely(j->city != NULL)) name_material(j, it->object_ea);
    if (s->plain) draw_plain(j);
    else if (!j->lamps) draw_full(j);
    else {                                              /* (a replay: draw_lamps() in the game) */
        memcpy(lamp->object, it->object, 32);
        memcpy(lamp->instance, it->instance, INSTANCE);
        place_lamp(j, lamp);
        fade(j->lamps, lamp);
        if (lamp_shines(lamp)) draw_lamp(j, lamp, patched);
    }
    if (unlikely(j->movers)) tell_moved(j, it->object_ea);
}

static void draw_items(job_t* j, state_t* s, cursor_t* c)
{
    enum { RING = 16, FAR = 12, NEAR = 6 };
    item_t ring[RING];
    lamp_t lamp[4];                                     /* one, and three that are nothing: fade() takes four */
    if (j->lamps) memset(lamp, 0, sizeof lamp);
    for (uint32_t got = 0, looked = 0, done = 0;; done++) {
        while (got < done + FAR && next_item(j, c, s->needs_material, &ring[got % RING])) got++;
        while (looked < got && looked < done + NEAR) object_ahead(j, &ring[looked++ % RING]);
        if (done == got) return;
        draw_item(j, s, &ring[done % RING], lamp);
    }
}

/* A pass of lamps: LAMPS_AHEAD of them are asked for, looked at, and written. The memory for their programs is one atomic. */
static void draw_lamps(job_t* j, state_t* s, cursor_t* c)
{
    item_t it[LAMPS_AHEAD];
    lamp_t lamps[LAMPS_AHEAD];
    const uint32_t program = j->table ? ((in32(j, IN_FP_USES) + 127) & ~127u) + program_extra(j) : 0;
    for (;;) {
        uint32_t m = 0, seen = 0;
        while (m < LAMPS_AHEAD && next_item(j, c, s->needs_material, &it[m])) m++;
        if (!m) break;
        for (uint32_t i = 0; i < m; i++) object_ahead(j, &it[i]);
        for (uint32_t i = 0; i < m; i++) {
            lamp_t* const l = &lamps[i];
            memcpy(l->object, it[i].object, 32);
            memcpy(l->instance, it[i].instance, INSTANCE);
            memset(l->instance + INSTANCE, 0, sizeof l->instance - INSTANCE);
            l->mine = !s->split || l->object[3] >> 5 == s->part;
            l->visible = l->mine && !(l->object[0] & 64) && !l->instance[0] && open_object(j, l->object);
            if (l->visible) place_lamp(j, l); else l->world[3] = _mm_setzero_si128();
        }
        for (uint32_t i = m; i & 3; i++) memset(&lamps[i], 0, sizeof lamps[i]);
        for (uint32_t i = 0; i < m; i++) {
            if (!(i & 3)) fade(j->lamps, &lamps[i]);
            lamps[i].visible &= lamp_shines(&lamps[i]);
            seen += (uint32_t)lamps[i].visible;
        }
        if (j->lamps->always && seen) {
            j->program_ea = atomic_add(j, in32(j, IN_FP_COUNTER), seen * program);
            j->programs_got = seen;
        }
        for (uint32_t i = 0; i < m; i++) {
            if (!lamps[i].visible) continue;
            j->object = lamps[i].object;
            j->instance = lamps[i].instance;
            draw_lamp(j, &lamps[i], set_material(j, s, &it[i]));
        }
    }
    programs_written(j);
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The job                                                                                                             */
/* ------------------------------------------------------------------------------------------------------------------ */
/* The pieces the game describes: view, class, share, sheet, and for lamps the program with its constants' places. */
static int open_inputs(job_t* j, wws_njob* nj)
{
    draw_piece p[6];
    const int n = draw_pieces(nj, 0, p, 6);
    if ((n != 4 && n != 6) || p[0].size != VIEW || p[1].size != CLASS || p[2].size != SHARE || p[3].size != SHEET) return 0;
    if (n == 6 && p[4].size != USES) return 0;
    j->view = p[0].p;
    j->cls = p[1].p;
    j->share = p[2].p;
    j->sheet = p[3].p;
    j->uses = j->table = NULL;

    int patches;
    const uint32_t size = in32(j, IN_MAT_SIZE);
    if (!known_class(j, &patches) || in32(j, IN_TEX_N) > (IN_TEX_N - IN_TEX) / 8 || in32(j, IN_CONST_N) > (IN_CONST_N - IN_CONST) / 12 ||
        in_reg(j, IN_ANIM_N) > (IN_DECL - IN_ANIM) / 4 || !size || size > MATERIAL_MAX)
        return 0;
#if LIST_OPS
    j->patches = patches;
#endif
    if (!is_lamps(j)) return 1;
    if (n == 6) { j->uses = p[4].p; j->table = p[5].p; }
    if (!patches) return 1;
    if (!j->table) return 0;
    const uint32_t bytes = in32(j, IN_FP_USES);
    return bytes && !(bytes & 15) && bytes <= p[5].size && bytes <= PROGRAM_ROOM;
}

/* Does the class name places in a material that a material has? (Up to 16 KB behind one can be read without harm, wherever it lies.) Asked
 * only when there is something to draw. */
static int material_fits(const job_t* j)
{
    const uint32_t tex = in32(j, IN_TEX_N), con = in32(j, IN_CONST_N);
    uint32_t most_tex = in32(j, IN_MAT_TEX_N), most_word = in32(j, IN_MAT_WORDS);
    for (uint32_t i = 0; i < tex; i++) { const uint32_t v = cl32(j, IN_TEX + i * 8 + 4); if (v > most_tex) most_tex = v; }
    for (uint32_t i = 0; i < con; i++) { const uint32_t v = cl32(j, IN_CONST + i * 12 + 8); if (v > most_word) most_word = v; }
    return most_tex <= 128 && most_word <= 1024;
}

#if LIST_OPS
/* PS3_DRAW_LIST_STATS=1: how many jobs' lists went to the draw engine, and why others did not. Returns whether it was one. */
enum { HANDED_OVER, READS_ITSELF, MANY_RUNS, REFUSED };
static int tally(int how)
{
    static uint64_t* slot[4];
    if (unlikely(s_count > 0)) {
        if (!slot[3]) {
            slot[0] = pc_stat_slot("Draw lists", "lists to the draw engine", "jobs whose draws went there without PS3 commands", PC_STAT_COUNT);
            slot[1] = pc_stat_slot("Draw lists", "commands: reads what it draws", "jobs of such a pass", PC_STAT_COUNT);
            slot[2] = pc_stat_slot("Draw lists", "commands: many hidden parts", "jobs with an object in too many pieces", PC_STAT_COUNT);
            slot[3] = pc_stat_slot("Draw lists", "commands: list refused", "no memory, or the engine took no list", PC_STAT_COUNT);
        }
        pc_stat_add(slot[how], 1);
    }
    return how == HANDED_OVER;
}
int draw_lists_direct(wws_njob* nj)
#else
static int run_lists(wws_njob* nj)
#endif
{
    const uint32_t result = draw_result(nj);
    if (!result || (result & 15)) return 0;
#if !LIST_OPS
    static draw_switch on = { "PS3_PC_DRAW_JOB", "lists of objects to GPU commands as PC code on the game's memory", 0 };
    static draw_switch runs = { "PS3_PC_HIDDEN_RUNS", "hidden parts: runs of the object's own index list, no shorter copies", 0 };
    if (!draw_job_on(&on)) return 0;
    static draw_switch direct = { "PS3_PC_DRAW_DIRECT", "lists of objects straight to the draw engine, no PS3 commands", 0 };
    if (!draw_as_ps3(nj) && draw_job_on(&direct) && draw_job_on(&runs) && rsx_pcr_lists_on() && draw_lists_direct(nj)) return 1;
#endif
    if (unlikely(s_count < 0)) count_start();
    const uint64_t began = unlikely(s_count > 0) ? __rdtsc() : 0;

    if (unlikely(!room(ROOM_BLOCK))) return 0;              /* no memory: the translated job needs none */
    job_t job, *const j = &job;
    j->nj = nj;
    j->live = !draw_as_ps3(nj);
    if (!open_inputs(j, nj)) return 0;
#if LIST_OPS
    if (!j->live) return 0;
    if (in8(j, IN_BARRIERS)) return tally(READS_ITSELF);
#endif
    const uint8_t* const dir_end = there(j, in32(j, IN_DIR_END), 4);
    if (!dir_end) return 0;
#if LIST_OPS
    j->runs = 1;
#else
    j->runs = j->live && draw_job_on(&runs);
#endif
    j->mem = j->own_block = j->own_table = NULL;
    j->marks = j->live ? NULL : room(ROOM_BLOCK_MARKS);
    j->table_marks = j->live ? NULL : room(ROOM_PROGRAM_MARKS);
    j->material_end = NULL;
    j->city = NULL;
    j->city_depth = 0;
    j->movers = j->slides = j->waves = 0;

    range_t ranges[MAX_ENTRIES];
    const uint32_t n = read_directory(j, in32(j, IN_DIR), be32(dir_end), ranges);
    if (n && unlikely(!material_fits(j))) return 0;
    __m128i h[2] = { _mm_setr_epi32(0, -4, 0, 0), _mm_setzero_si128() };      /* no list */
    if (n) {
        const unsigned was = draw_float_nearest();
        cursor_t c = { .ranges = ranges, .n = n };
        state_t s = { .plain = in8(j, IN_KIND_A) != 0, .split = in8(j, IN_SPLIT) != 0, .animated = in_reg(j, IN_ANIM_N) > 0,
                      .part = in32(j, IN_PART), .material_size = (in32(j, IN_MAT_SIZE) + 15) & ~15u };
        s.needs_material = s.animated || in32(j, IN_TEX_N) || in32(j, IN_CONST_N);
        lamps_t lamps;
        list_begin(j);
#if LIST_OPS
        if (!ops_begin(j)) { draw_float_end(was); return 0; }
#endif
#if LIST_OPS
        rows_begin(j);
#endif
        if (is_lamps(j)) lamps_begin(j, &lamps);
        else if (nj->job) { ask_city(j); if (j->live) ask_movers(j); }
        if (j->lamps && j->live) draw_lamps(j, &s, &c);
        else draw_items(j, &s, &c);
#if LIST_OPS
        if (!hand_over(j)) { draw_float_end(was); return tally(j->give_up ? MANY_RUNS : REFUSED); }
        if (j->first) tally(HANDED_OVER);
        list_header(j, h);
#else
        list_header(j, h);
        if (j->first) {
            put(j->mem + j->cur, 0, 0x20000);           /* RETURN */
            unknown_words(j, j->mem + j->cur, 1, (j->end - j->cur) / 4);
            block_out(j);
        }
#endif
        draw_float_end(was);
    }
    uint8_t out[HEADER] __attribute__((aligned(16)));
    put_vec_be(out, 0, h[0]);
    put_vec_be(out, 1, h[1]);
    nj->put(nj, result, out, sizeof out, NULL);
    if (unlikely(began)) count(j, (uint32_t)_mm_extract_epi32(h[0], 2), (uint32_t)_mm_cvtsi128_si32(h[1]), 0, began);
    return 1;
}

#if !LIST_OPS
#include "draw_check.h"
/* (the check in the running game) do two lists with other commands draw the same? */
COLD int settle_lists(wws_njob* nj, wws_sides* sides)
{
    draw_piece p[6];
    if (draw_pieces(nj, 0, p, 6) < 1 || p[0].size != VIEW) return 0;
    return check_lists(sides, draw_result(nj), be32(p[0].p + IN_IO_DELTA));
}
DRAW_NJOB(jobmod_e8de8458194f_edf40, "draw lists", run_lists, 1u, WWS_NMOD_ANY_ORDER | WWS_NMOD_FPCODE | WWS_NMOD_MARKED, .rel = 1e-4f, .abs = 4e-3f,
          .settle = settle_lists, .counted = { "draws", "rows of constants", "waits" })
#endif
