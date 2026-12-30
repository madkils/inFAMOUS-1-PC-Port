/* The sound jobs as PC code (../jobmod_*.c with ../sound_job.h) on jobs recorded in the game, against what the game's own code wrote
 * then. No engine, no window, one thread; the recordings hold the game's data and are not in the repository.
 *
 *   F="-std=gnu17 -O2 -DPS3_GAME_MODULE=1 -DSPU_FLOAT_RZ_ONLY=1 -DSPU_LS_FASTPATH=1 -D_CRT_SECURE_NO_WARNINGS -fno-strict-aliasing -fwrapv
 *      -ffp-contract=off -w -Iengine/include -Iengine/runtime/spu -Iengine/libs/spurs -Inatives/spu -I<the port's folder with native_images.h>"
 *   clang $F -march=x86-64-v3 -DJOB='"jobmod_42f77b31ebf2.c"' natives/spu/tests/test_sound_recorded.c -o t.exe
 *   t.exe [-v] [-game] work/jobrec6/29/ovl203_*.jrec         and once more with -march=x86-64-v2
 *
 * A recording (engine/runtime/spu/spu_jobrec.c) has the job's local store at its start, with the inputs that the job manager had
 * loaded, and every transfer after that with its data. Inputs and GETs are put where they were in the game's memory; the job may read only
 * those bytes. With -game it may read anything (what the recording does not have is 0), as in the game. What it writes is laid over what the
 * recorded job wrote, byte by byte: whole numbers must be the same, floats within the limits of the module.
 * Two things are put right that the replay tool (PS3_JOBREPLAY) does not know, so there these jobs are handed back: where a list of
 * addresses lies in its buffer, or that its own data lies over it; and the sums of busses that an SPU keeps from job to job.
 * -damage=<n>: before that, n times the same job with bad words in what the game told it, its states, its busses' table and its stream; it
 * has to end and to stay inside the game's memory (build it for this with -fsanitize=bounds -fsanitize-trap=all, too).
 * -v: what every recording did, and every value that is off by more than allowed (twelve for each job). */
#include <stdint.h>
#include "damaged.h"
#include <stdlib.h>
#include JOB

/* ---- the engine's part that the job file names ---- */
static const wws_nmod* g_module;
void wws_njob_register(int image, const wws_nmod* m) { (void)image; g_module = m; }
int spu_native_register(int image, uint32_t at, int (*fn)(spu_context*)) { (void)image; (void)at; (void)fn; return 0; }

/* ---- a recording ---- */
enum { T_DMA = 4, SETS = 0xDF0, BUFFERS = 0xEB0, MAP = 0x11B0, SLOT = 0x12E0, PARAMS = 0x1350, STORE = 0x40000 };
typedef struct { char magic[8]; uint32_t version, header, state, event; int32_t module; uint32_t entry, ret, number, spu, events, data, lines; } rec_head;
typedef struct { uint8_t type, stream; uint16_t command; uint32_t a, ea, size, d, length, at; } rec_event;
static uint8_t* g_file;
static const rec_head* g_head;
static const uint8_t* g_store, * g_data;
static const rec_event* g_event;
static int rec_open(const char* name)
{
    free(g_file); g_file = NULL;
    FILE* f = fopen(name, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END); const long size = ftell(f); fseek(f, 0, SEEK_SET);
    g_file = malloc((size_t)size + 1);
    const int all = g_file && fread(g_file, 1, (size_t)size, f) == (size_t)size;
    fclose(f);
    g_head = (const rec_head*)g_file;
    if (!all || size < 4096 || g_head->event != sizeof(rec_event)) return 0;
    const uint64_t store = (uint64_t)g_head->header + g_head->state + 128 * 16, events = store + STORE, data = events + (uint64_t)g_head->events * sizeof(rec_event);
    if (data + g_head->data > (uint64_t)size) return 0;
    g_store = g_file + store; g_event = (const rec_event*)(g_file + events); g_data = g_file + data;
    return 1;
}
static int is_get(const rec_event* e) { return e->type == T_DMA && e->length && (e->command & 0x40); }
static int is_put(const rec_event* e) { return e->type == T_DMA && e->length && !(e->command & 0x40) && (e->command & 0x20); }

/* ---- the game's memory: 4 GB of addresses, pages as they are needed; three bytes beside each: is it known, who wrote it, its mark ---- */
static uint8_t* g_memory, * g_note[4];          /* 0 known, 1 written by (1 the job here, 2 the recorded one), 2 marks, 3 what the recorded one wrote */
static uint32_t g_page[4096], g_pages;
static uint8_t g_there[1 << 20];
static void need(uint32_t ea, uint32_t size)
{
    for (uint64_t p = ea >> 12; p <= ((uint64_t)ea + size - 1) >> 12; p++) {
        if (g_there[p]) continue;
        if (g_pages == 4096) { printf("too many pages\n"); exit(2); }
        VirtualAlloc(g_memory + (p << 12), 4096, MEM_COMMIT, PAGE_READWRITE);
        for (int k = 0; k < 4; k++) VirtualAlloc(g_note[k] + (p << 12), 4096, MEM_COMMIT, PAGE_READWRITE);
        g_there[p] = 1; g_page[g_pages++] = (uint32_t)p;
    }
}
static void forget(void)
{
    for (uint32_t i = 0; i < g_pages; i++) {
        const uint64_t at = (uint64_t)g_page[i] << 12;
        memset(g_memory + at, 0, 4096);
        for (int k = 0; k < 4; k++) memset(g_note[k] + at, 0, 4096);
    }
}
static void known(uint32_t ea, const uint8_t* from, uint32_t size)
{
    if (!size || ea < 0x10000u) return;
    need(ea, size);
    memcpy(g_memory + ea, from, size);
    memset(g_note[0] + ea, 1, size);
}

static int g_loud, g_all, g_strange, g_made, g_damaged;
static const uint8_t* job_read(wws_njob* nj, uint32_t ea, uint32_t size)
{
    (void)nj;
    if (!size || ea < 0x10000u) return NULL;
    if (g_damaged) {                                            /* as in the game: the first and the last page are looked at */
        const uint64_t end = (uint64_t)ea + size;
        return end <= 1ull << 32 && g_there[ea >> 12] && g_there[(end - 1) >> 12] ? g_memory + ea : NULL;
    }
    need(ea, size);
    for (uint32_t i = 0; i < size; i++)
        if (!g_note[0][ea + i]) {
            if (g_loud) printf("    reads %08X size 0x%X: from +0x%X on the recording does not have it\n", ea, size, i);
            if (g_all) break;
            return NULL;
        }
    return g_memory + ea;
}
static void job_put(wws_njob* nj, uint32_t ea, const uint8_t* src, uint32_t size, const uint8_t* dontcare)
{
    (void)nj;
    if (!size) return;
    if (g_damaged) { static volatile uint8_t all; for (uint32_t i = 0; i < size; i++) all ^= src[i] ^ (dontcare ? dontcare[i] : 0); return; }
    need(ea, size);
    memcpy(g_memory + ea, src, size);
    for (uint32_t i = 0; i < size; i++) { g_note[1][ea + i] |= 1; g_note[2][ea + i] = dontcare ? dontcare[i] : 0; }
}

/* ---- the job's descriptor, out of the job manager's tables ---- */
static wws_njob g_job;
/* (the size is a multiple of 16: the last element may be nothing) */
static int is_list(const uint8_t* l, uint32_t bytes, uint32_t room)
{
    uint32_t all = 0;
    if (bytes & 7u) return 0;
    for (uint32_t o = 0; o < bytes; o += 8) {
        const uint32_t a = g32(l + o), n = a & 0x7FFFu, ea = g32(l + o + 4);
        if ((a & 0x7FFF8000u) || n > 0x4000u || (n && ea < 0x10000u) || (!n && o + 8 < bytes)) return 0;
        all += (n + 15u) & ~15u;
    }
    return all && all <= room;
}
static int job_build(void)
{
    const uint8_t* const ls = g_store;
    const uint32_t slot = g32(ls + SLOT);
    if (slot > 2) return 0;
    const uint32_t params = g32(ls + PARAMS) & 0x3FFFFu;
    if (params < 0xC00 || params >= 0x1000) return 0;
    const uint32_t voices = g32(ls + params + 4);
    memset(&g_job, 0, sizeof g_job);
    for (uint32_t i = g_head->events; i-- > 0;) if (is_get(&g_event[i])) known(g_event[i].ea, g_data + g_event[i].at, g_event[i].length);
    for (uint32_t set = 0; set < WWS_NJOB_SETS; set++) {
        const uint32_t s = g32(ls + SETS + slot * 64 + set * 4), pages = s >> 16 & 255u, first = s & 255u;
        if (!s) continue;
        uint32_t p = ls[MAP + first];
        for (uint32_t k = 0; k < (s >> 8 & 0x7Fu) && k < 32; k++) {
            const uint32_t q = ls[MAP + first + k];
            if (q == 255) continue;
            const uint8_t* const b = ls + BUFFERS + (first + q) * 8;
            if (p == 255) p = q;
            if ((g32(b) & 0x08000000u) && (g32(b) >> 8 & 0x3FFFu) && (g32(b + 4) & ~15u)) { p = q; break; }
        }
        if (p == 255) continue;
        const uint32_t what = g32(ls + BUFFERS + (first + p) * 8), ea = g32(ls + BUFFERS + (first + p) * 8 + 4) & ~15u, page = ((s >> 24) + pages * p) & 255u;
        if (!(what & 0x08000000u)) continue;
        wws_nbuf* const b = &g_job.buf[set];
        b->used = 1; b->ea = ea; b->size = (what >> 8 & 0x3FFFu) << 4; b->load = b->ea && b->size;
        b->pages = (uint8_t)pages; b->nbufs = (uint8_t)(s >> 8 & 0x7Fu); b->ls = page << 10;
        if (!b->load) continue;
        const uint32_t end = (page + pages) << 10, at = page << 10;
        /* one voice comes as it is, more by a list; set 5 is always a list */
        b->list = (g_module->list_sets >> set & 1u) && (set == 5 || voices > 1);
        if (end > STORE) return 0;
        if (!b->list) { if (at + b->size > STORE) return 0; known(ea, ls + at, b->size); continue; }
        /* the list was read into the end of the buffer, up to seven quads before it */
        const uint8_t* list = NULL;
        for (uint32_t k = 0; k < 8 && !list && b->size + 16 * k <= pages << 10; k++)
            if (is_list(ls + end - b->size - 16 * k, b->size, pages << 10)) list = ls + end - b->size - 16 * k;
        uint8_t made[8 * 64];
        if (!list) {                            /* what it brought in lies over it: made again from that */
            const uint8_t* const g = ls + (g32(ls + params) & 0x3FFFFu);
            const uint32_t ports = 8 * (g32(g + 0x244) | 1u), one = set == 1 ? (ports + g32(g + 0xA4) + 151) & ~127u : (ports + g32(g + 0x124) + 167) & ~127u;
            if (set == 5 || b->size > sizeof made || b->size / 8 < voices || voices * one > pages << 10) return 0;
            memset(made, 0, sizeof made);
            for (uint32_t i = 0; i < voices; i++) {
                const uint32_t to = set == 1 ? 0xF0000000u + i * one : g32(ls + at + i * one + 4);
                memcpy(made + 8 * i, (uint32_t[2]){ __builtin_bswap32(one), __builtin_bswap32(to) }, 8);
            }
            list = made;
            g_made++;
        }
        known(ea, list, b->size);
        uint32_t to = at;
        for (uint32_t o = 0; o < b->size; o += 8) {
            const uint32_t n = g32(list + o) & 0x7FFFu, from = g32(list + o + 4);
            if (!n) continue;
            known(from, ls + ((to & ~15u) | (from & 15u)), n);
            to = (to & ~15u) + ((n + 15u) & ~15u);
        }
    }
    g_job.params = ls + params;
    g_job.params_len = 0x1000 - params > 256 ? 256 : 0x1000 - params;
    g_job.read = job_read; g_job.put = job_put;
    return 1;
}

/* ---- the busses the SPU still had from the jobs before ----
 * The original keeps up to 64 channels in local store and writes one to main memory when it needs the room, or when no other
 * sound job follows on this SPU. So a recording may read a channel that main memory never got, and may leave its own sum where
 * nobody sees it. The first is put into the memory here, the second is counted and cannot be compared. */
static uint32_t g_buss[256], g_busses, g_unseen;
static int in_buss(uint32_t ea) { for (uint32_t i = 0; i < g_busses; i++) if (ea - g_buss[i] < 0x400) return 1; return 0; }
static void busses(void)
{
    const uint8_t* const ls = g_store, * const l = g_job.buf[5].ls ? ls + g_job.buf[5].ls : NULL;
    g_busses = 0;
    if (!l) return;
    const uint8_t* const b = l + 0xA80;
    const uint32_t bytes = g32(b), top = g32(b + 0x3C), log2 = g32(b + 0x20), n = g32(b + 0x10);
    for (uint32_t i = 0; i < g_head->events; i++)
        if (is_get(&g_event[i]) && !g_event[i].stream && g_event[i].length == bytes && !(g_event[i].a & 1023u) && g_busses < 128) g_buss[g_busses++] = g_event[i].ea;
    if (!g32(l + 0x14) || n > 128 || bytes > 1u << log2 || top > STORE) return;
    for (uint32_t k = 0; k < n; k++) {
        const uint32_t ea = g32(b + 0x40 + 4 * k);
        if (!ea || !g32(b + 0x240 + 4 * k)) continue;
        known(ea, ls + top - ((k + 1) << log2), bytes);
        g_buss[g_busses++] = ea;
    }
}

/* ---- the comparison ---- */
typedef struct { const char* name; uint64_t values, over; double rel, abs; } kind_of;
enum { K_STATE, K_SOUND, K_HALF, K_WHOLE, KINDS };
static kind_of g_kind[KINDS] = { { "floats in the voices' states" }, { "samples in busses and lines" }, { "16-bit samples" }, { "whole numbers" } };
/* which voice's states ea lies in, and where in them */
static int voice_at(uint32_t ea, uint32_t* at)
{
    const wws_nbuf* const b = &g_job.buf[2];
    if (!b->list) { *at = ea - b->ea; return *at < b->size ? 0 : -1; }
    for (uint32_t i = 0; 8 * i + 8 <= b->size; i++) {
        const uint8_t* const e = g_memory + b->ea + 8 * i;
        *at = ea - g32(e + 4);
        if (*at < (g32(e) & 0x7FFFu)) return (int)i;
    }
    return -1;
}
static void show(const char* what, uint32_t ea, uint32_t mine, uint32_t theirs, uint32_t* shown)
{
    float a, b;
    uint32_t at = 0;
    memcpy(&a, &mine, 4); memcpy(&b, &theirs, 4);
    const int voice = voice_at(ea, &at);
    if ((*shown)++ >= 12 || !g_loud) return;
    if (voice >= 0) printf("    voice %d +0x%X", voice, at); else printf("    %08X", ea);
    printf(" (%s): %08X %g, recorded %08X %g\n", what, mine, a, theirs, b);
}
static uint32_t g_open, g_heard;
static uint32_t compare(void)
{
    uint32_t bad = 0, shown = 0;
    for (uint32_t i = 0; i < g_head->events; i++) {
        const rec_event* const e = &g_event[i];
        if (!is_put(e) || e->stream) continue;
        need(e->ea, e->length);
        memcpy(g_note[3] + e->ea, g_data + e->at, e->length);
        for (uint32_t k = 0; k < e->length; k++) g_note[1][e->ea + k] |= 2;
    }
    for (uint32_t p = 0; p < g_pages; p++)
        for (uint32_t o = 0; o < 4096; o += 4) {
            const uint32_t ea = (g_page[p] << 12) + o;
            const uint8_t* const who = g_note[1] + ea, * const mark = g_note[2] + ea, * const mine = g_memory + ea, * const theirs = g_note[3] + ea;
            if (!g32(who)) continue;
            int cares = 0, both = 1;
            for (int k = 0; k < 4; k++) { cares |= who[k] && mark[k] != 1; both &= who[k] == 3 || !who[k]; }
            if (!cares) { g_open += both; continue; }
            if (!both && in_buss(ea)) {
                if (who[0] & 1) { g_unseen++; continue; }
                if (!memcmp(mine, theirs, 4)) continue;             /* written back as it was */
            }
            if (!both) { bad++; g_kind[K_WHOLE].over++; show(who[0] & 1 ? "only written here" : "not written here", ea, g32(mine), g32(theirs), &shown); continue; }
            uint32_t at;
            if (mark[0] == WWS_DC_FLOAT) {
                kind_of* const kind = &g_kind[voice_at(ea, &at) >= 0 ? K_STATE : K_SOUND];
                const float x = gf(mine), y = gf(theirs);
                const double off = fabs((double)x - (double)y), size = fmax(fabs(x), fabs(y));
                kind->values++;
                g_heard += kind == &g_kind[K_SOUND] && size > 0;
                if (off <= g_module->abs || off <= g_module->rel * size) { if (off > kind->abs && off <= g_module->abs) kind->abs = off; if (off > g_module->abs && off / size > kind->rel) kind->rel = off / size; }
                else { bad++; kind->over++; show("a float", ea, g32(mine), g32(theirs), &shown); }
            } else if (mark[0] == WWS_DC_HALF || mark[2] == WWS_DC_HALF) {
                for (int k = 0; k < 4; k += 2) {
                    if (mark[k] != WWS_DC_HALF) continue;
                    const int off = abs((int16_t)(mine[k] << 8 | mine[k + 1]) - (int16_t)(theirs[k] << 8 | theirs[k + 1]));
                    g_kind[K_HALF].values++;
                    if (off > g_kind[K_HALF].abs) g_kind[K_HALF].abs = off;
                    if (off > 1) { bad++; g_kind[K_HALF].over++; show("16 bits", ea, g32(mine), g32(theirs), &shown); }
                }
            } else {
                g_kind[K_WHOLE].values++;
                for (int k = 0; k < 4; k++) if (who[k] && mark[k] != 1 && mine[k] != theirs[k]) { bad++; g_kind[K_WHOLE].over++; show("whole", ea, g32(mine), g32(theirs), &shown); break; }
            }
        }
    return bad;
}

/* a word that a damaged job may find: element i of a buffer set, or the list itself */
static int damage_set(uint32_t set, uint32_t i, uint32_t from, uint32_t size)
{
    const wws_nbuf* const b = &g_job.buf[set];
    if (!b->load) return 0;
    uint32_t ea = b->ea, n = b->size;
    if (b->list) {
        if (8 * i + 8 > b->size) i = 0;
        const uint8_t* const e = g_memory + b->ea + 8 * i;
        n = g32(e) & 0x7FFFu; ea = g32(e + 4);
    }
    if (from >= n || !g_there[ea >> 12] || !g_there[(ea + n - 1) >> 12]) return 0;
    n -= from;
    d_damage(ea + from, (n < size ? n : size) & ~3u);
    return 1;
}
static uint32_t g_damaged_done;
static void damage(uint32_t rounds)
{
    static uint8_t params[256];
    static uint8_t* was;
    if (!was) was = malloc(4096 * 4096ull);
    const wws_njob good = g_job;
    for (uint32_t p = 0; p < g_pages; p++) memcpy(was + 4096 * p, g_memory + ((uint64_t)g_page[p] << 12), 4096);
    for (uint32_t k = 0; k < rounds; k++) {
        d_seed = ++d_round * 7919u + 13u;
        memcpy(params, good.params, good.params_len);
        g_job.params = params; g_job.job = NULL; g_job.capture = 0;
        const uint32_t voices = g32(params + 4), first = 8 * (1 + d_rnd(12));
        for (uint32_t n = 1 + d_rnd(5); n--;) {
            const uint32_t i = d_rnd(voices ? voices : 1);
            switch (d_rnd(10)) {
            case 0: case 1: case 2: damage_set(1, i, 0, 0x180); break;
            case 3: case 4: case 5: case 6: damage_set(2, i, d_rnd(3) ? 0x28 + first : 0, 0x1000); break;
            case 7: damage_set(5, d_rnd(2), 0, 0x80); break;
            case 8: {                                           /* what a voice plays: its address is the first word of its settings or states */
                const uint32_t page = d_rnd(g_pages);
                d_damage(g_page[page] << 12, 4096);
                break;
            }
            default: params[8 + d_rnd(40)] = (uint8_t)d_rnd(256); break;
            }
        }
        _mm_setcsr(0x9FC0);
        g_damaged = 1;
        g_damaged_done += g_module->run(&g_job) != 0;
        g_damaged = 0;
        _mm_setcsr(0x1F80);
        g_job = good;
        for (uint32_t p = 0; p < g_pages; p++) memcpy(g_memory + ((uint64_t)g_page[p] << 12), was + 4096 * p, 4096);
    }
}

int main(int argc, char** argv)
{
    uint32_t bad_rounds = 0;
    uint32_t files = 0, ran = 0, right = 0, declined = 0, why[33] = { 0 };
    g_memory = VirtualAlloc(NULL, 5ull << 32, MEM_RESERVE, PAGE_NOACCESS);
    if (!g_memory || !g_module) { printf("no memory, or no job in this file\n"); return 2; }
    for (int k = 0; k < 4; k++) g_note[k] = g_memory + ((uint64_t)(k + 1) << 32);
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-v")) { g_loud = 1; continue; }
        if (!strcmp(argv[i], "-game")) { g_all = 1; continue; }
        if (!strncmp(argv[i], "-damage=", 8)) {
            bad_rounds = (uint32_t)atoi(argv[i] + 8);
            d_base = g_memory;
            AddVectoredExceptionHandler(1, d_fault);
            CloseHandle(CreateThread(NULL, 0, d_watch, NULL, 0, NULL));
            continue;
        }
        files++;
        forget();
        if (!rec_open(argv[i]) || !job_build() || (busses(), 0)) { printf("%s: cannot be read\n", argv[i]); g_strange++; continue; }
        if (g_loud) printf("%s: plugin %05X, %u voices\n", argv[i], g32(g_job.params), g32(g_job.params + 4));
        if (bad_rounds) damage(bad_rounds);
        _mm_setcsr(0x9FC0);                     /* as the engine has it for a job */
        const int done = g_module->run(&g_job);
        _mm_setcsr(0x1F80);
        if (!done) {
            declined++;
            if (!g_job.fallback) why[32]++;
            for (uint32_t k = 0; k < 32; k++) why[k] += g_job.fallback >> k & 1u;
            if (g_loud) printf("    declined, 0x%X: %08X, 0x%X (line %u)\n", g_job.fallback, g_job.bad_ea, g_job.bad_size, g_job.bad_op);
            continue;
        }
        ran++;
        const uint32_t bad = compare();
        right += !bad;
        if (bad) printf("%s: %u values off by more than allowed\n", argv[i], bad);
    }
    printf("%s: %u recordings, %u ran, %u of them right, %u declined, %d not readable\n", g_module->name, files, ran, right, declined, g_strange);
    if (bad_rounds) printf("  %u times with damaged input: %u done, the others handed back\n", d_round, g_damaged_done);
    for (uint32_t k = 0, named = 1; k < 32; k++) {
        named = named && g_module->reasons && g_module->reasons[k];
        if (why[k]) printf("  declined %u times: %s\n", why[k], named ? g_module->reasons[k] : "a reason without a name");
    }
    if (why[32]) printf("  declined %u times without a reason\n", why[32]);
    for (int k = 0; k < KINDS; k++) if (g_kind[k].values || g_kind[k].over)
        printf("  %s: %llu, %llu over the limit, the rest at most %.2g off, large ones %.2g of their size\n", g_kind[k].name, (unsigned long long)g_kind[k].values, (unsigned long long)g_kind[k].over, g_kind[k].abs, g_kind[k].rel);
    if (g_kind[K_SOUND].values) printf("  samples other than 0: %u\n", g_heard);
    if (g_open) printf("  words that the job says nobody needs, not compared: %u\n", g_open);
    if (g_unseen) printf("  samples that stayed in the SPU's local store, not compared: %u\n", g_unseen);
    if (g_made) printf("  lists of addresses that had to be made again: %d\n", g_made);
    return right != ran || g_strange;
}
