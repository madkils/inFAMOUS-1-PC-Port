/* inFamous 1: job 220 (jobmod_e8de8458194f_edf40, image 220), the RSX command writer's item loop, natively.
 *
 * Written from the game's own SPU code (disassembly 0xFBA8..0x101D8, 0xB2C8, 0x5DE8), 2026-12-27. The job walks lists of
 * 12-byte items {material EA, mesh record EA, matrix flags EA} and writes the draw of each into the RSX command buffer it
 * holds in local store. The item loop fetches, per item, 32 + 32 bytes ahead, then 112 (geometry), 48 (3x4 matrix) and 64
 * (camera) bytes, waits, multiplies the matrices and calls three writers. Here the whole common path of an item is one
 * straight piece of C which reads those records where they are, in guest memory: no transfer, no wait, no copy.
 *
 * Called by the region code at the head of 0xFBA8 (spu_regions.py loop=...): works through the items it knows and returns
 * at an item's start, with the registers and the local store as the game's code has them there, for everything else (the
 * command buffer is full, a material with settings of its own, a pending interrupt): the translated code does that item and
 * comes back. r80 == r81 on return = the list is done (goes on at 0x101DC).
 *
 * PS3_NATIVE_J220: 0 = off, 1 = on (default), 2 = on, with the game's transfers in their order (job recordings; the replay
 * always does that and reads from guest memory it filled from the recording), 3 = test: 2, then the fetched copies spoiled. PS3_NATIVE_J220_EVERY=<n>: test, leave every
 * n-th item to the translated code. */
#include <immintrin.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "spu_context.h"
#include "spu_helpers.h"
#include "spu_dma.h"

extern void spu_native_dead_ls(uint32_t lo, uint32_t hi);
extern int spu_native_replay_begin(spu_context* ctx);

#define V2I(v) _mm_loadu_si128((const __m128i*)(v)._u8)
static inline u128 I2V(__m128i a) { u128 r; _mm_storeu_si128((__m128i*)r._u8, a); return r; }
#define SPLv(v, l) I2V(_mm_shuffle_epi32((v), (l) * 0x55))
static inline uint32_t B32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
static inline uint32_t B16(const uint8_t* p) { uint16_t v; memcpy(&v, p, 2); return __builtin_bswap16(v); }
static inline void P32(uint8_t* p, uint32_t v) { v = __builtin_bswap32(v); memcpy(p, &v, 4); }
static inline u128 SPL(uint32_t a) { return I2V(_mm_set1_epi32((int)a)); }
#define BSW _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12)
static inline __m128i LD(const uint8_t* p) { return _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)p), BSW); }
static inline void ST(uint8_t* p, __m128i v) { _mm_storeu_si128((__m128i*)p, _mm_shuffle_epi8(v, BSW)); }

static int s_on = -1, s_every, s_st, s_decline, s_nodone, s_bufchk;
static __attribute__((noinline, cold)) int j220_init(void)
{
    const char* e = getenv("PS3_NATIVE_J220"); int m = e && *e ? atoi(e) : 1;
    e = getenv("PS3_SPU_NATIVE"); if (e && e[0] == '0') m = 0;
    e = getenv("PS3_NATIVE_J220_EVERY"); s_every = e ? atoi(e) : 0;
    e = getenv("PS3_NATIVE_J220_BUFCHK"); s_bufchk = e ? atoi(e) : 0;     /* test: count the lists that begin with the last one's material, and those whose buffer is not that material */
    e = getenv("PS3_NATIVE_J220_DECLINE"); s_decline = e ? atoi(e) : 0;   /* test: every n-th list is left to the translated code from its first item (what an SPU event there does) */
    e = getenv("PS3_NATIVE_J220_NODONE"); s_nodone = e ? atoi(e) : 0;     /* test: 1 = without the hand-back at a finished list (the defect of 2026-12-27) */
    e = getenv("PS3_NATIVE_J220_STATS"); s_st = e && *e == '1';
    __atomic_store_n(&s_on, m, __ATOMIC_RELEASE);
    return m;
}
/* stats: which branches ran */
static volatile long s_cv[24];
static void j220_cov(void) { static const char* const n[24] = {"tex","con","consame","op5","skip","98","9C","A0","AC","B4","CC","C0","sten","newv","simple","full","r307","rA8","rB0","rB8","rBC","filt","op5off","con4"};
    fprintf(stderr, "[j220c]"); for (int i = 0; i < 24; i++) fprintf(stderr, " %s:%ld", n[i], s_cv[i]); fprintf(stderr, "\n"); }
#define CV(k) do { if (__builtin_expect(s_st, 0)) __atomic_fetch_add(&s_cv[k], 1, __ATOMIC_RELAXED); } while (0)
/* PS3_NATIVE_J220_STATS=1: per 2^18 calls, items done here and why the loop was left */
static unsigned long long s_c[24], s_cyc;
static __attribute__((noinline, cold)) void j220_stat(int why, unsigned items, unsigned long long cyc)
{
    __atomic_add_fetch(&s_c[why], 1, __ATOMIC_RELAXED); __atomic_add_fetch(&s_c[21], items, __ATOMIC_RELAXED); __atomic_add_fetch(&s_cyc, cyc, __ATOMIC_RELAXED);
    const unsigned long long n = __atomic_add_fetch(&s_c[20], 1, __ATOMIC_RELAXED);
    if ((n & 0x3FFFFu) == 0 || (n < 4096u && (n & 31u) == 0)) {
        fprintf(stderr, "[j220] calls %llu, items here %llu, Mcycles %llu | left:", s_c[20], s_c[21], s_cyc / 1000000ull);
        for (int i = 0; i < 20; i++) if (s_c[i]) fprintf(stderr, " %d:%llu", i, s_c[i]);
        fputc('\n', stderr); j220_cov();
    }
}
#define WHY(k) (why = (k))
static inline int j220_irq(spu_context* ctx) { return ctx->int_enable != 0 && !ctx->irq_saved && (spu_ev_get(ctx) & ctx->event_mask) != 0; }

/* the game's GET (0x11A80) and tag wait (0xFBD0 / 0xFFA8), for the recorder */
static __attribute__((noinline, cold)) void j220_get(spu_context* ctx, uint32_t tag, uint32_t ea, uint32_t n, uint32_t lsa)
{
    ctx->pc = 0x11A88; ctx->int_enable = 0;
    spu_wrch(ctx, MFC_LSA, SPL(lsa)); spu_wrch(ctx, MFC_EAL, SPL(ea)); spu_wrch(ctx, MFC_Size, SPL(n));
    spu_wrch(ctx, MFC_TagID, SPL(tag)); spu_wrch(ctx, MFC_Cmd, SPL(64));
    ctx->int_enable = 1;
}
static __attribute__((noinline, cold)) void j220_wait(spu_context* ctx, uint32_t mask)
{
    ctx->pc = 0xFBD8;
    for (;;) {
        ctx->int_enable = 0;
        spu_wrch(ctx, MFC_WrTagMask, SPL(mask)); spu_wrch(ctx, MFC_WrTagUpdate, SPL(1));
        const u128 st = spu_rdch(ctx, MFC_RdTagStat);
        ctx->int_enable = 1;
        if (st._u32[0] == mask) return;
    }
}

/* the SPU's float ==: equal bits, or two zeros (denormals are zeros) */
static inline int j220_feq(uint32_t a, uint32_t b) { return a == b || (!(a & 0x7F800000u) && !(b & 0x7F800000u)); }
/* 1/x as the game computes it: estimate, one step (frest, fi, fnms, fma) */
static inline u128 j220_rcp(u128 x) { const u128 e = spu_fi(x, spu_frest(x)); return spu_fma_lean(spu_fnms_lean(e, x, SPL(0x3F800000u)), e, e); }
/* 0x5CD8 (and the same steps inside 0x9838): inverse of a matrix with rows r0..r2 and offset r3 */
static void j220_inverse(__m128i r0, __m128i r1, __m128i r2, __m128i r3, __m128i C3, u128 q[4])
{
#define YZX(v) _mm_shuffle_epi32((v), _MM_SHUFFLE(0, 0, 2, 1))
    const __m128i z = _mm_setzero_si128(), xyz = _mm_setr_epi32(-1, -1, -1, 0);
    const u128 A0 = I2V(r0), A1 = I2V(r1), A2 = I2V(r2), y0 = I2V(YZX(r0)), y1 = I2V(YZX(r1)), y2 = I2V(YZX(r2));
    const u128 a = spu_fnms_lean(A1, y0, spu_fm_lean(A0, y1)), b = spu_fnms_lean(A0, y2, spu_fm_lean(A2, y0)), c = spu_fnms_lean(A2, y1, spu_fm_lean(A1, y2));
    const __m128i c01 = YZX(V2I(a)), c20 = YZX(V2I(b)), c12 = YZX(V2I(c));
    const u128 d = spu_fm_lean(I2V(c01), A2);
    const u128 s = spu_fa_lean(spu_fa_lean(d, I2V(_mm_shuffle_epi32(V2I(d), _MM_SHUFFLE(0, 3, 2, 1)))), I2V(_mm_shuffle_epi32(V2I(d), _MM_SHUFFLE(1, 0, 3, 2))));
    const __m128i h0 = _mm_unpacklo_epi32(c12, c01), h1 = _mm_unpacklo_epi32(c20, z), l0 = _mm_unpackhi_epi32(c12, c01), l1 = _mm_unpackhi_epi32(c20, z);
    const u128 k0 = I2V(_mm_unpacklo_epi32(h0, h1)), k1 = I2V(_mm_unpackhi_epi32(h0, h1)), k2 = I2V(_mm_unpacklo_epi32(l0, l1));
    const __m128i n = _mm_xor_si128(r3, _mm_set1_epi32((int)0x80000000u));
    const u128 t = spu_fma_lean(k2, SPLv(n, 2), spu_fma_lean(k1, SPLv(n, 1), spu_fm_lean(k0, SPLv(n, 0))));
    const u128 r = I2V(_mm_and_si128(V2I(j220_rcp(I2V(_mm_shuffle_epi32(V2I(s), 0)))), xyz));
    q[0] = spu_fm_lean(k0, r); q[1] = spu_fm_lean(k1, r); q[2] = spu_fm_lean(k2, r); q[3] = spu_fma_lean(t, r, I2V(C3));
}
/* a word of a material: past the bytes the game reads of it, what its buffer in local store held before (a constant of one
 * number is copied as four) */
static inline uint32_t j220_mw(const uint8_t* mt, const uint8_t* lsbuf, uint32_t size, uint32_t o) { return B32((o + 4u <= size ? mt : lsbuf) + o); }
static inline uint8_t* j220_head(uint8_t* o, uint32_t cmd, uint32_t slot) { P32(o, cmd); P32(o + 4, slot); return o + 8; }

static inline void j220_matback(uint8_t* to, uint32_t ea, uint32_t size)
{
    if (size && size <= 512u && ea && !(ea & 15u) && mfc_ea_range_committed(ea, size)) memcpy(to, vm_base + ea, size);
}

/* the translated code gets the current item: is a command 5 (a sheet of a x b pictures) of its material one it will stop at (a * b = 0,
 * the assert at 0x7098)? Says what the material's buffer holds and what the game's memory holds. where: 0 before our loop, else WHY + 1 */
static __attribute__((noinline, cold)) void j220_badmat_say(spu_context* ctx, const uint8_t* S, uint32_t Ta, uint32_t mat, uint32_t it, uint32_t idx, uint32_t cnt,
                                                            uint32_t matLS, uint32_t matEA, uint32_t matsize, uint32_t cmdp, int where)
{
    static volatile long n; if (__atomic_add_fetch(&n, 1, __ATOMIC_RELAXED) > 12) return;
    const uint8_t* const ls = SPU_LS_BASE(ctx); const uint32_t ea = B32(ls + it), buf = Ta + 21888u + 512u * mat;
    const int ok = !(ea & 15u) && mfc_ea_range_committed(ea, 512); const uint8_t* const g = ok ? vm_base + ea : ls + buf;
    uint32_t diff = 0, first = 0; for (uint32_t i = 0; i < matsize && i < 512u; i += 4) if (memcmp(g + i, ls + buf + i, 4)) { if (!diff) first = i; diff++; }
    const uint32_t mesh = B32(ls + it + 4);
    fprintf(stderr, "[j220] BAD SHEET where %d item %u/%u mat %08X (slot %u) mesh %08X flags %02X | size %u at 0x%X: buffer %08X %08X, memory %08X %08X; %u words differ from 0x%X | last %08X at 0x%X "
            "filter %d ncmd %u ntex %u ncon %u sect %u S %08X %08X\n", where, idx, cnt, ea, mat, mesh, mfc_ea_range_committed(mesh, 32) ? vm_base[mesh] : 0, matsize, cmdp,
            B32(ls + buf + cmdp), B32(ls + buf + cmdp + 4), B32(g + cmdp), B32(g + cmdp + 4), diff, first, matEA, matLS, S[0x308], B32(S + 0x468), B32(S + 0x35C), B32(S + 0x444), B32(S + 0x45C), B32(S), B32(S + 4));
}
static inline void j220_badmat(spu_context* ctx, const uint8_t* S, uint32_t Ta, uint32_t mat, uint32_t it, uint32_t idx, uint32_t cnt, uint32_t matLS, uint32_t matEA, int where)
{
    const uint32_t n = B32(S + 0x468), msz = (B32(S + 0x464) + 15u) & ~15u; uint32_t p = B32(S + 0x45C) * 44u + 4u + 4u * B32(S + 0x460);
    if ((int32_t)n <= 0 || n > 4u || (int32_t)B32(S + 0x450) < 0 || mat > 2u || it >= SPU_LS_SIZE - 64u) return;
    for (uint32_t i = 0; i < n; i++, p += 8u) {
        if (B32(S + 0x46C + 4 * i) != 5u || p + 8u > 512u) return;
        const uint8_t* const m = SPU_LS_BASE(ctx) + Ta + 21888u + 512u * mat + p;
        if ((uint32_t)(B32(m) * B32(m + 4)) == 0) { j220_badmat_say(ctx, S, Ta, mat, it, idx, cnt, matLS, matEA, msz, p, where); return; }
    }
}

u128 j220_items(spu_context* ctx);
u128 j220_items(spu_context* ctx)
{
    int on = __atomic_load_n(&s_on, __ATOMIC_ACQUIRE);
    if (__builtin_expect(on < 0, 0)) on = j220_init();
#define R(n) ctx->gpr[n]._u32[0]
    ctx->gpr[80] = SPL(1); ctx->gpr[81] = SPL(0);
    uint8_t* const ls = SPU_LS_BASE(ctx);
    const uint32_t sp = R(1), Sa = R(84), Ta = R(87), Wa = R(102), Oa = R(101), cnt = R(95);
    const uint32_t LIM = SPU_LS_SIZE - 0x8000u;
    if (!on || ((sp | Sa | Ta | Wa | Oa) & 15u) || sp < 0x800u || sp >= SPU_LS_SIZE - 0x400u || Sa >= LIM || Ta >= LIM || Wa >= SPU_LS_SIZE - 64u || Oa >= SPU_LS_SIZE - 64u) {
        if (s_st) j220_stat(on ? 7 : 0, 0, 0);
        return ctx->gpr[83];
    }
    const uint8_t* const S = ls + Sa; uint8_t* const T = ls + Ta; uint8_t* const W = ls + Wa; uint8_t* const O = ls + Oa;
    j220_badmat(ctx, S, Ta, R(89), R(83), R(96), cnt, R(99), R(100), 0);
    if (__builtin_expect(s_bufchk != 0, 0) && R(96) == 1u && R(99) && B32(ls + R(83)) == R(100) && R(89) <= 2u) {
        static volatile long n, bad; const uint32_t ea = R(100), sz = (B32(S + 0x464) + 15u) & ~15u;
        if (sz && sz <= 512u && !(ea & 15u) && mfc_ea_range_committed(ea, sz)) {
            const int b = memcmp(T + 21888u + 512u * R(89), vm_base + ea, sz) != 0;
            const long nb = b ? __atomic_add_fetch(&bad, 1, __ATOMIC_RELAXED) : bad, k = __atomic_add_fetch(&n, 1, __ATOMIC_RELAXED);
            if ((b && nb == 1) || k == 1 || k % 20000 == 0) fprintf(stderr, "[j220] BUFCHK %ld lists begin with the last material, %ld with another one in its buffer\n", k, nb);
        }
    }
    /* what the job's state asks for besides the plain draw (0x5348, 0x8140, 0x63D8, 0xC2F8, the end of 0xB2C8): not here */
    if (__builtin_expect(s_st, 0) && !(S[0x304] && !S[0x308] && !B32(S + 0x35C) && !B32(S + 0x444) && !B32(S + 0x468))) {
        static struct { unsigned long long key, n; } h[1024]; static unsigned long long n;
        const uint8_t* const it0 = ls + R(83); const uint8_t mf0 = B32(it0 + 4) < 0xD0000000u ? vm_base[B32(it0 + 4)] : 0;
        uint32_t w = 0; for (int i = 0; i < 12; i++) if ((int32_t)B32(S + 0x490 + 4 * i) >= 0) w |= 1u << i;
        const uint32_t cc = B32(S + 0x468); uint32_t o = 0; for (uint32_t i = 0; i < cc && i < 4; i++) o = o << 4 | (B32(S + 0x46C + 4 * i) & 15u);
        const unsigned long long key = (S[0x308] ? 1 : 0) | (S[0x304] ? 2 : 0) | (S[0x305] ? 4 : 0) | (unsigned long long)(B32(S + 0x35C) & 15) << 4 | (unsigned long long)(B32(S + 0x444) & 15) << 8 |
                                       (unsigned long long)w << 12 | (unsigned long long)(mf0 & 0x78) << 24 | (unsigned long long)(cc & 15) << 32 | (unsigned long long)o << 36 | 1ull << 60;
        for (uint32_t i = (uint32_t)((key * 0x9E3779B97F4A7C15ull) >> 54), g = 0; g < 1024; g++, i = (i + 1) & 1023) {
            if (h[i].key == 0) h[i].key = key;
            if (h[i].key == key) { __atomic_add_fetch(&h[i].n, 1, __ATOMIC_RELAXED); break; }
        }
        if ((__atomic_add_fetch(&n, 1, __ATOMIC_RELAXED) & 0xFFFFF) == 0) {
            fprintf(stderr, "[j220k] ops/ncmd/mesh flags/S490 mask/const/tex/kind:");
            for (int i = 0; i < 1024; i++) if (h[i].n > n / 300) fprintf(stderr, " %llX:%llu", h[i].key & ~(1ull << 60), h[i].n);
            fputc('\n', stderr);
        }
    }
    int why = 0; const unsigned long long t0 = s_st ? __rdtsc() : 0;
    const int simple = S[0x304] != 0;                                     /* 1 = the writer 0xB2C8, 0 = 0x9838 (0xC2F8 is not here) */
    const uint32_t ntex = B32(S + 0x35C), ncon = B32(S + 0x444), ncmd = (int32_t)B32(S + 0x468) > 0 ? B32(S + 0x468) : 0, sect = B32(S + 0x45C), cmdoff = B32(S + 0x460);
    {
        int no = 0;
        if (!simple && S[0x305]) no = 2;
        else if (ntex > 16u) no = 3;
        else if (ncon > 16u || sect > 1000u) no = 4;
        else if (ncmd > 4u || cmdoff > 1000u) no = 5;
        else if (simple ? (int32_t)B32(S + 0x4B0) >= 0
                        : (int32_t)B32(S + 0x4B0) >= 0 || (int32_t)B32(S + 0x4BC) >= 0) no = 6;
        else {
            for (uint32_t i = 0; i < ncon; i++) { const uint32_t ty = B32(S + 0x360 + 12 * i), of = B32(S + 0x368 + 12 * i); if ((ty > 4u && ty != 10u) || of > 1000u) { no = 17; break; } }
            for (uint32_t i = 0; i < ncmd; i++) if (B32(S + 0x46C + 4 * i) != 5u) no = 18;
        }
        if (no == 6 && s_st) { if ((int32_t)B32(S + 0x4B0) >= 0) CV(18);
            if (!simple && (int32_t)B32(S + 0x4BC) >= 0) CV(20); }
        if (no) { if (s_st) j220_stat(no, 0, 0); return ctx->gpr[83]; }
    }
    const int boxes = !simple && S[0x307] != 0;                           /* 0xA5C0 */
    uint8_t* const cq = ls + ((R(1) - 848u + 0x90u) & 0x3FFF0u);          /* 0x9838's own quad: only its first word is ever set */
    const int filt = S[0x308] != 0; const uint32_t part = B32(S + 0x584);
    const uint32_t cmdslot = B32(S + 0x450);
    const uint8_t* const D = S + 0x480;                                   /* the vertex layout: 0x5DE8's constants */
    uint32_t vc[6], va[6], vo[6];
    for (int i = 0; i < 6; i++) {
        vc[i] = __builtin_bswap32((5760u + 4u * D[1 + i]) | 0x40000u);
        vo[i] = 56u + 8u * D[7 + i]; va[i] = D[13 + i];
        if (vo[i] > 108u) { if (s_st) j220_stat(16, 0, 0); return ctx->gpr[83]; }
    }
    const uint32_t vstep = 8u * D[0], cslot = B32(D + 0x1C); const uint8_t mflag = D[0x17] & 32u;
    const int rec = spu_native_replay_begin(ctx) || on >= 2;
    const __m128i C3 = LD(ls + 0x12200), xyz = _mm_setr_epi32(-1, -1, -1, 0), one = _mm_setr_epi32(0, 0, 0, 0x3F800000);
    const u128 S7 = I2V(LD(S + 0x70)), S8 = I2V(LD(S + 0x80)), S9 = I2V(LD(S + 0x90)), SA = I2V(LD(S + 0xA0)), SB = I2V(LD(S + 0xB0));
    const uint32_t matsize = (B32(S + 0x464) + 15u) & ~15u;
    uint32_t cur = R(83), slot = R(86) >> 5, mat = R(89), nmat = R(94), mx = R(93), nmx = R(92), idx = R(96);
    uint32_t matEA = R(100), matLS = R(99), cv3 = B32(ls + Ta + 21692);
    const uint32_t s98 = B32(D + 0x18), sA0 = B32(D + 0x20), sAC = B32(D + 0x2C), sB4 = B32(D + 0x34), sA8 = B32(D + 0x28), sB8 = B32(D + 0x38), sCC = B32(D + 0x4C), s94 = B32(D + 0x14);
    const uint8_t* const vm = vm_base;
    uint32_t c = B32(W + 8); const uint32_t end = B32(W + 4);
    uint32_t draws = 0, verts = 0, bars = 0; int done = 0, moved = 0; unsigned items = 0;
    /* what each of the three material buffers holds (0 = not known here, left alone). In a filtered list the last material written
     * keeps its buffer's address (matLS) while the turn goes on, so that buffer may by now hold this item's material or the next's:
     * the game compares with what is there, and handing matEA back into it put a wrong material under the translated code
     * (its assert at 0x7098, 2026-12-27) */
    const uint32_t mb0 = Ta + 21888u, matk = matLS >= mb0 && matLS < mb0 + 1536u && !((matLS - mb0) & 511u) ? (matLS - mb0) >> 9 : 3u;
    uint32_t sea[3] = {0, 0, 0}, lk = matk;
    if (mat > 2u || nmat > 2u) { if (s_st) j220_stat(15, 0, 0); return ctx->gpr[83]; }
    if (lk < 3u) sea[lk] = matEA;
    if (idx < cnt) sea[nmat] = B32(ls + cur + 12u);
    sea[mat] = B32(ls + cur);
    if (slot > 1u || c >= SPU_LS_SIZE || end > SPU_LS_SIZE) { if (s_st) j220_stat(15, 0, 0); return ctx->gpr[83]; }
    if (__builtin_expect(s_decline != 0, 0) && !rec) {
        static volatile long n; if (__atomic_add_fetch(&n, 1, __ATOMIC_RELAXED) % s_decline == 0) return ctx->gpr[83];
    }
    __m128i cm0 = LD(T + 21616), cm1 = LD(T + 21632), cm2 = LD(T + 21648), cm3 = LD(T + 21664);   /* the matrix last written */
    uint32_t cv0 = B32(T + 21680), cv1 = B32(T + 21684), cv2 = B32(T + 21688);                    /* the vertex buffers last written */
    for (;;) {
        if (__builtin_expect(j220_irq(ctx), 0)) { WHY(8); break; }
        if (__builtin_expect(s_every != 0, 0) && idx % (uint32_t)s_every == 0) break;
        const uint8_t* const it = ls + cur;
        const uint32_t curmat = B32(it), meshEA = B32(it + 4), mxEA = B32(it + 8);
        if (((meshEA | mxEA) & 15u) || !mfc_ea_range_committed(meshEA, 32) || !mfc_ea_range_committed(mxEA, 32)) { WHY(9); break; }
        const uint8_t* const M = vm + meshEA; const uint8_t* const X = vm + mxEA;
        const uint32_t gEA = B32(M + 4) & ~15u, aEA = B32(M + 8), vEA = B32(M + 12); const uint8_t mf = M[0];
        if (((aEA | vEA) & 15u) || !mfc_ea_range_committed(gEA, 112) || !mfc_ea_range_committed(aEA, 48) || !mfc_ea_range_committed(vEA, 64)) { WHY(10); break; }
        const uint8_t* const G = vm + gEA; const uint8_t* const A = vm + aEA; const uint8_t* const V = vm + vEA;
        if (idx < cnt) {                                                  /* the next item's records */
            const uint32_t e = B32(it + 16);
            _mm_prefetch((const char*)(vm + e), _MM_HINT_T0);
            if (idx + 1u < cnt) _mm_prefetch((const char*)(vm + B32(it + 28)), _MM_HINT_T0);
            if (!(e & 15u) && moved && mfc_ea_range_committed(e, 32)) {
                const uint8_t* const m = vm + e;
                _mm_prefetch((const char*)(vm + (B32(m + 4) & ~15u)), _MM_HINT_T0); _mm_prefetch((const char*)(vm + (B32(m + 4) & ~15u) + 64), _MM_HINT_T0);
                _mm_prefetch((const char*)(vm + B32(m + 8)), _MM_HINT_T0);
            }
        }
        const int skip = filt && (uint32_t)(M[3] >> 5) != part;           /* 0xFC28: not in this list's part */
        if (skip) CV(4);
        if (!skip) {
            const int draw = !(mf & 64u) && !X[0], newmat = curmat != matEA;
            if (draw && ((mf & 24u) || (simple && (mflag & mf)))) { WHY((mf & 24u) ? 11 : 12); break; }
            const uint32_t lastEA = lk < 3u ? sea[lk] : matEA; const uint8_t* const mt = vm + curmat; const uint8_t* const mp = vm + lastEA;
            if ((ntex | ncon | ncmd) && ((curmat & 15u) || matsize > 0x200u || !mfc_ea_range_committed(curmat, matsize ? matsize : 16u))) { WHY(9); break; }
            if (newmat && ncon && matLS && ((lastEA & 15u) || !mfc_ea_range_committed(lastEA, matsize ? matsize : 16u))) { WHY(9); break; }
            const uint8_t* const mbuf = ls + Ta + 21888u + 512u * mat;
            uint32_t q = c, conmask = 0; int bad = 0;
            /* 0x5348: textures; 0x8140: the material's constants that differ from the last one's */
            if (newmat) {
                for (uint32_t i = 0; i < ntex; i++) if (B32(S + 0x310 + 8 * i) * 44u + 40u > matsize || B32(S + 0x310 + 8 * i) > 32u) bad = 1;
                if (q + 40u * ntex > end) { WHY(13); break; }
                q += 40u * ntex;
                for (uint32_t i = 0; i < ncon && !bad; i++) {
                    const uint32_t ty = B32(S + 0x360 + 12 * i), o = sect * 44u + 4u + 4u * B32(S + 0x368 + 12 * i);
                    if (ty == 10u) continue;
                    if (o + 16u > 512u) { bad = 1; break; }
                    if (matLS) {
                        const uint32_t nw = ty < 3u ? ty : 3u; uint32_t k = 0;
                        while (k <= nw && j220_feq(j220_mw(mt, mbuf, matsize, o + 4 * k), j220_mw(mp, ls + matLS, matsize, o + 4 * k))) k++;
                        if (k > nw) { CV(2); continue; }
                    }
                    conmask |= 1u << i; q += ty == 4u ? 40u : 24u;
                }
            }
            /* 0x63D8, command 5: the frame of a sheet of a x b pictures, by the mesh record's byte 1 */
            u128 fr[4]; uint32_t cmdp = sect * 44u + 4u + 4u * cmdoff;
            for (uint32_t i = 0; i < ncmd && !bad; i++, cmdp += 8u) {
                if (cmdp + 8u > matsize) { bad = 1; break; }
                if ((int32_t)cmdslot < 0) continue;
                const uint32_t a = B32(mt + cmdp), b = B32(mt + cmdp + 4u);
                if (a - 1u > 0x3FFFu || b - 1u > 0x3FFFu) { bad = 1; break; }
                const uint32_t f = M[1] % (a * b), rem = f % a, quo = f / a;
                const u128 fa = I2V(_mm_castps_si128(_mm_set1_ps((float)a))), fb = I2V(_mm_castps_si128(_mm_set1_ps((float)b)));
                const u128 frm = I2V(_mm_castps_si128(_mm_set1_ps((float)rem))), fq = I2V(_mm_castps_si128(_mm_set1_ps((float)quo)));
                const u128 ea = spu_fi(fa, spu_frest(fa)), eb = spu_fi(fb, spu_frest(fb));
                const u128 qa = spu_fm_lean(frm, ea), qb = spu_fm_lean(fq, eb);
                const u128 u = spu_fma_lean(spu_fnms_lean(qa, fa, frm), ea, qa), v = spu_fma_lean(spu_fnms_lean(qb, fb, fq), eb, qb);
                fr[i] = I2V(_mm_blend_epi16(V2I(v), V2I(u), 3));
                q += 24u;
            }
            if (bad) { WHY(19); break; }
            if (q > end) { WHY(13); break; }
            __m128i m0 = cm0, m1 = cm1, m2 = cm2, m3 = cm3, g3 = cm0; int newm = 0, newv = 0; uint32_t h = 0, n = 0, nb = 0, w38 = 0, w40 = 0, w48 = 0, w50 = 0;
            const uint32_t st7 = mf & 7u; __m128i bmin = cm0, bmax = cm0; int touch = 0;
            if (draw) {
                const __m128i g2 = LD(G + 0x20); g3 = LD(G + 0x30);
                h = B16(G + 4); n = h * 3u; nb = (n + 255u) >> 8; w40 = B32(G + 0x40); w48 = B32(G + 0x48); w50 = B32(G + 0x50);
                w38 = (uint32_t)_mm_extract_epi32(g3, 2);
                /* 0xFFD8: the mesh's 3x4 matrix (rows -> columns) by the camera's, and its offset */
                const __m128i a0 = LD(A), a1 = LD(A + 16), a2 = LD(A + 32);
                const __m128i p0 = _mm_unpacklo_epi32(a0, a2), p1 = _mm_unpacklo_epi32(a1, C3), p2 = _mm_unpackhi_epi32(a0, a2), p3 = _mm_unpackhi_epi32(a1, C3);
                const __m128i k0 = _mm_unpacklo_epi32(p0, p1), k1 = _mm_unpackhi_epi32(p0, p1), k2 = _mm_unpacklo_epi32(p2, p3), k3 = _mm_unpackhi_epi32(p2, p3);
                const u128 V0 = I2V(LD(V)), V1 = I2V(LD(V + 16)), V2 = I2V(LD(V + 32)), V3 = I2V(LD(V + 48));
#define MUL3(k) spu_fma_lean(V2, SPLv(k, 2), spu_fma_lean(V1, SPLv(k, 1), spu_fm_lean(V0, SPLv(k, 0))))
                const u128 R0 = MUL3(k0), R1 = MUL3(k1), R2 = MUL3(k2), RT = spu_fa_lean(MUL3(k3), V3);
                const __m128i of = _mm_alignr_epi8(g3, g2, 8);
                const u128 off = spu_fma_lean(R2, SPLv(of, 2), spu_fma_lean(R1, SPLv(of, 1), spu_fm_lean(R0, SPLv(of, 0))));
                const u128 pos = spu_fs_lean(spu_fa_lean(RT, off), SB);
                m0 = V2I(R0); m1 = V2I(R1); m2 = V2I(R2); m3 = _mm_or_si128(_mm_and_si128(V2I(pos), xyz), one);
                const __m128i df = _mm_or_si128(_mm_or_si128(_mm_xor_si128(m0, cm0), _mm_xor_si128(m1, cm1)), _mm_or_si128(_mm_xor_si128(m2, cm2), _mm_xor_si128(m3, cm3)));
                newm = !_mm_testz_si128(df, xyz);
                if (newm) {                                               /* the SPU's compare: a zero is a zero */
                    const __m128i e = _mm_and_si128(_mm_and_si128(V2I(spu_fceq_lean(I2V(m0), I2V(cm0))), V2I(spu_fceq_lean(I2V(m1), I2V(cm1)))),
                                                    _mm_and_si128(V2I(spu_fceq_lean(I2V(m2), I2V(cm2))), V2I(spu_fceq_lean(I2V(m3), I2V(cm3)))));
                    newm = !_mm_testc_si128(e, xyz);
                }
                newv = w38 != cv0 || w40 != cv1 || w48 != cv2;
                /* room for all of it, asked as the game asks; else its code flushes the buffer */
                if (newm) {
                    if (simple) q += 72u;
                    else q += ((int32_t)s98 >= 0 ? 72u : 0u) + ((int32_t)cslot >= 0 ? 72u : 0u) + ((int32_t)sA0 >= 0 ? 56u : 0u) + ((int32_t)sAC >= 0 ? 24u : 0u);
                }
                if (boxes) {                                              /* 0xB070, 0x10D90, 0x10FC8: the box in the matrix's space against the last one's */
                    const __m128i hi = _mm_loadu_si128((const __m128i*)(G + 0x1C)), hb = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, -1, -1, -1, -1);
                    const u128 a = I2V(_mm_or_si128(_mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(G + 0x10)), hb), one)), b = I2V(_mm_or_si128(_mm_shuffle_epi8(hi, hb), one));
                    const u128 mid = spu_fm_lean(spu_fa_lean(a, b), SPL(0x3F000000u)), hf = spu_fs_lean(b, mid);
                    const __m128i ab = _mm_set1_epi32(0x7FFFFFFF);
                    const u128 at = spu_fa_lean(spu_fma_lean(I2V(m2), SPLv(V2I(mid), 2), spu_fma_lean(I2V(m1), SPLv(V2I(mid), 1), spu_fm_lean(I2V(m0), SPLv(V2I(mid), 0)))), I2V(m3));
                    const u128 ex = spu_fma_lean(SPLv(V2I(hf), 2), I2V(_mm_and_si128(m2, ab)), spu_fma_lean(SPLv(V2I(hf), 0), I2V(_mm_and_si128(m0, ab)), spu_fm_lean(SPLv(V2I(hf), 1), I2V(_mm_and_si128(m1, ab)))));
                    bmax = V2I(spu_fa_lean(at, ex)); bmin = V2I(spu_fs_lean(at, ex));
                    const __m128i o1 = V2I(spu_fcgt(I2V(LD(T + 21728)), I2V(bmin))), o2 = V2I(spu_fcgt(I2V(bmax), I2V(LD(T + 21712))));
                    touch = _mm_testc_si128(_mm_and_si128(o1, o2), xyz);
                    if (touch) q += 16u;
                }
                if (!simple) q += ((int32_t)sB4 >= 0 ? 56u : 0u) + ((int32_t)sCC >= 0 ? 24u : 0u) + ((int32_t)sA8 >= 0 ? 24u : 0u) + ((int32_t)sB8 >= 0 ? 24u : 0u) + ((s94 & 7u) && cv3 != st7 ? 32u : 0u);
                if (q > end) { WHY(13); break; }
                if (newv) { if (q + 48u > end) { WHY(13); break; } q += vstep; }
                if (n && q + 4u * (nb + 8u) > end) { WHY(13); break; }
            }
            /* all of it fits: write */
            if (filt) CV(21);
            if (newmat && ntex) CV(0);
            if (conmask) CV(1);
            if (ncmd) CV((int32_t)cmdslot >= 0 ? 3 : 22);
            if (newmat) {
                for (uint32_t i = 0; i < ntex; i++) {
                    uint8_t* const o = ls + c; const uint32_t unit = B32(S + 0x30C + 8 * i); const uint8_t* const r = mt + 44u * B32(S + 0x310 + 8 * i);
                    P32(o, (unit * 32u + 6656u) | 0x1C0000u); memcpy(o + 4, r + 4, 28); P32(o + 32, (unit * 4u + 6208u) | 0x40000u); memcpy(o + 36, r + 36, 4);
                    c += 40u;
                }
                for (uint32_t i = 0; conmask >> i; i++) if (conmask >> i & 1u) {
                    const uint32_t o = sect * 44u + 4u + 4u * B32(S + 0x368 + 12 * i), sl = B32(S + 0x364 + 12 * i); uint32_t w[4];
                    for (uint32_t k = 0; k < 4; k++) w[k] = j220_mw(mt, mbuf, matsize, o + 4 * k);
                    if (B32(S + 0x360 + 12 * i) == 4u) {                  /* 0x91D0: two rows, the last two of each from the program's data */
                        uint8_t* const d = ls + 0x12500;
                        P32(d, w[0]); P32(d + 4, w[1]); P32(d + 16, w[2]); P32(d + 20, w[3]);
                        memcpy(j220_head(ls + c, 0x00241EFCu, sl), d, 32); c += 40u; CV(23);
                        continue;
                    }
                    uint8_t* const p = j220_head(ls + c, 0x00141EFCu, sl);
                    for (uint32_t k = 0; k < 4; k++) P32(p + 4 * k, w[k]);
                    c += 24u;
                }
                if (!filt) { matEA = curmat; matLS = Ta + 21888u + 512u * mat; lk = mat; }
            }
            if (ncmd && (int32_t)cmdslot >= 0) for (uint32_t i = 0; i < ncmd; i++) { ST(j220_head(ls + c, 0x00141EFCu, cmdslot), V2I(fr[i])); c += 24u; }
#define PROJ(m, w) V2I(spu_fma_lean(SA, w, spu_fma_lean(S9, SPLv(m, 2), spu_fma_lean(S8, SPLv(m, 1), spu_fm_lean(S7, SPLv(m, 0))))))
            if (newm) {
                const __m128i z = _mm_setzero_si128();
                cm0 = m0; cm1 = m1; cm2 = m2; cm3 = m3;
                if (!simple && (int32_t)s98 >= 0) {                       /* 0x9B50: the matrix itself */
                    CV(5);
                    uint8_t* const o = j220_head(ls + c, 0x00441EFCu, s98); ST(o, m0); ST(o + 16, m1); ST(o + 32, m2); ST(o + 48, m3); c += 72u;
                }
                if (simple || (int32_t)cslot >= 0) {                      /* 0xB530, 0x9D28: camera projection by the matrix */
                    if (!simple) CV(6);
                    uint8_t* const o = j220_head(ls + c, 0x00441EFCu, cslot);
                    ST(o, PROJ(m0, I2V(z))); ST(o + 16, PROJ(m1, I2V(z))); ST(o + 32, PROJ(m2, I2V(z))); ST(o + 48, PROJ(m3, SPL(0x3F800000u))); c += 72u;
                }
                if (!simple && (int32_t)sA0 >= 0) {                       /* 0x9F58: the inverse of its rotation, transposed */
                    CV(7);
                    u128 q4[4]; j220_inverse(_mm_and_si128(m0, xyz), _mm_and_si128(m1, xyz), _mm_and_si128(m2, xyz), one, C3, q4);
                    const __m128i a = _mm_and_si128(V2I(q4[0]), xyz), b = _mm_and_si128(V2I(q4[1]), xyz), d = _mm_and_si128(V2I(q4[2]), xyz), e = _mm_or_si128(_mm_and_si128(V2I(q4[3]), xyz), one);
                    const __m128i h0 = _mm_unpacklo_epi32(a, d), h1 = _mm_unpacklo_epi32(b, e), l0 = _mm_unpackhi_epi32(a, d), l1 = _mm_unpackhi_epi32(b, e);
                    uint8_t* const o = j220_head(ls + c, 0x00341EFCu, sA0);
                    ST(o, _mm_unpacklo_epi32(h0, h1)); ST(o + 16, _mm_unpackhi_epi32(h0, h1)); ST(o + 32, _mm_unpacklo_epi32(l0, l1)); c += 56u;
                }
                if (!simple && (int32_t)sAC >= 0) {                       /* 0xA178: the eye in the mesh's space */
                    CV(8);
                    u128 q4[4]; j220_inverse(m0, m1, m2, m3, C3, q4);
                    const __m128i e = LD(S + 0x100);
                    ST(j220_head(ls + c, 0x00141EFCu, sAC), V2I(spu_fa_lean(spu_fma_lean(q4[2], SPLv(e, 2), spu_fma_lean(q4[1], SPLv(e, 1), spu_fm_lean(q4[0], SPLv(e, 0)))), q4[3]))); c += 24u;
                }
            }
            if (draw && !simple) {
                if (boxes) {
                    ST(T + 21712, bmin); ST(T + 21728, bmax); CV(16);
                    if (touch) { uint8_t* const o = ls + c; P32(o, 0x00040110u); P32(o + 4, 0u); P32(o + 8, 0x00041FD8u); P32(o + 12, 1u); c += 16u; bars++; CV(11); }   /* 0x5860 */
                }
#define FIRSTW(v, k) { const u128 f1 = spu_fm_lean(I2V(_mm_castps_si128(_mm_set1_ps((float)(v)))), SPL(k)); P32(cq, (uint32_t)_mm_cvtsi128_si32(V2I(f1))); }
                if ((int32_t)sA8 >= 0) { FIRSTW(M[3] & 31, 0x3D042108u); memcpy(j220_head(ls + c, 0x00141EFCu, sA8), cq, 16); c += 24u; CV(17); }   /* 0xA5E4 */
                if ((int32_t)sB4 >= 0) {                                  /* 0xA6F0: three colours of the mesh record, 0..255 -> -2..2 */
                    CV(9);
                    uint8_t* const o = j220_head(ls + c, 0x00341EFCu, sB4);
                    for (int i = 0; i < 3; i++) {
                        const uint8_t* const b = M + 0x14 + 4 * i;
                        const u128 f = I2V(_mm_castps_si128(_mm_cvtepi32_ps(_mm_setr_epi32(b[0], b[1], b[2], b[2]))));
                        ST(o + 16 * i, _mm_and_si128(V2I(spu_fms_lean(spu_fm_lean(f, SPL(0x3B808080u)), SPL(0x40800000u), SPL(0x40000000u))), xyz));
                    }
                    c += 56u;
                }
                if ((int32_t)sB8 >= 0) { FIRSTW(M[2], 0x3C800000u); memcpy(j220_head(ls + c, 0x00141EFCu, sB8), cq, 16); c += 24u; CV(19); }   /* 0xA9D0 */
                if ((int32_t)sCC >= 0) { CV(10); ST(j220_head(ls + c, 0x00141EFCu, sCC), V2I(spu_fm_lean(I2V(_mm_castps_si128(_mm_set1_ps((float)M[1]))), SPL(0x3B800000u)))); c += 24u; }
                if ((s94 & 7u) && cv3 != st7) {                           /* 0xAE50: stencil */
                    CV(12);
                    uint8_t* const o = ls + c;
                    P32(o, 0x000C0330u); P32(o + 4, 519u); P32(o + 8, st7); P32(o + 12, 255u); P32(o + 16, 0x000C0350u); P32(o + 20, 519u); P32(o + 24, st7); P32(o + 28, 255u);
                    cv3 = st7; c += 32u;
                }
            }
            if (newv) {                                                   /* 0x5EA0: the vertex buffer offsets */
                uint8_t* const o = ls + c;
                for (int i = 0; i < 6; i++) { memcpy(o + 8 * i, &vc[i], 4); P32(o + 8 * i + 4, va[i] + B32(G + vo[i])); }
                cv0 = w38; cv1 = w40; cv2 = w48;
                c += vstep;
            }
            if (n) {                                                      /* 0x6198: index buffer and draws of up to 256 */
                uint8_t* const o = ls + c;
                P32(o, 0x0008181Cu); P32(o + 4, w50 & 0x7FFFFFFFu); P32(o + 8, 16u | (w50 >> 31)); P32(o + 12, 0x00041808u);
                P32(o + 16, 5u); P32(o + 20, (nb << 18) | 0x40001824u);
                uint32_t k = 0; const uint32_t full = n >> 8;
                for (; k < full; k++) P32(o + 24 + 4 * k, 0xFF000000u + (k << 8));
                if (n & 255u) P32(o + 24 + 4 * k, (((n & 255u) - 1u) << 24) | ((k << 8) & 0x00FFFF00u));
                P32(o + 24 + 4 * nb, 0x00041808u); P32(o + 28 + 4 * nb, 0u);
                c += 4u * (nb + 8u);
            }
            if (draw) { draws++; verts += h; CV(simple ? 14 : 15); if (newv) CV(13); }
        }
        /* the item is ours: its transfers, for the recorder */
        const uint32_t tag = B32(ls + sp + 0x1B0u + 4u * slot), otag = B32(ls + sp + 0x1B0u + 4u * (1u - slot));
        if (__builtin_expect(rec, 0)) {
            const uint32_t mask = 1u << (tag & 31u);
            j220_wait(ctx, mask);
            if (!skip) {
                j220_get(ctx, tag, gEA, 112, 0x12840); j220_get(ctx, tag, aEA, 48, 0x12810); j220_get(ctx, tag, vEA, 64, 0x127D0);
                j220_wait(ctx, mask);
            }
        }
        moved = 1;
        mat = nmat; mx = nmx; slot = 1u - slot;                           /* on to the next (0xFC50) */
        items++; if (idx == cnt) { done = 1; WHY(14); break; }
        idx++; cur += 12u;
        if (idx < cnt) {                                                  /* what the game fetches ahead now */
            const uint8_t* const ni = ls + cur + 12u;
            const int dm = B32(ni) != B32(ls + cur), dx = B32(ni + 8) != B32(ls + cur + 8);
            if (dm) { nmat = (mat + 1u) % 3u; sea[nmat] = B32(ni); }
            if (dx) nmx = 1u - mx;
            if (__builtin_expect(rec, 0)) {
                const uint32_t t2 = tag; (void)otag;
                j220_get(ctx, t2, B32(ni + 4), 32, Ta + 21760u + 32u * (1u - slot));
                if (dm) j220_get(ctx, t2, B32(ni), matsize, Ta + 21888u + 512u * nmat);
                if (dx) j220_get(ctx, t2, B32(ni + 8), 32, Ta + 23424u + 32u * nmx);
            }
        }
    }
    if (__builtin_expect(s_st, 0)) j220_stat(why, items, __rdtsc() - t0);
    if (!moved) return ctx->gpr[83];
    P32(W + 8, c);
    ST(T + 21616, cm0); ST(T + 21632, cm1); ST(T + 21648, cm2); ST(T + 21664, cm3);
    P32(T + 21680, cv0); P32(T + 21684, cv1); P32(T + 21688, cv2); P32(T + 21692, cv3);
    P32(O + 8, B32(O + 8) + draws); P32(O + 0x14, B32(O + 0x14) + verts);
    if (bars) P32(O + 0x18, B32(O + 0x18) + bars);
    if (on == 3 && !done) {                                               /* test: as if none of the game's fetches had been made */
        memset(T + 21760u, 0xEE, 64); memset(T + 23424u, 0xEE, 64);
        for (uint32_t k = 0; k < 3; k++) memset(T + 21888u + 512u * k, 0xEE, matsize <= 512u ? matsize : 512u);
    }
    if (!done && (!rec || on == 3)) {                                                  /* the translated code finds this item and the next fetched */
        for (uint32_t k = 0; k < (idx < cnt ? 2u : 1u); k++) {
            const uint8_t* const it = ls + cur + 12u * k; const uint32_t a = B32(it + 4), b = B32(it + 8);
            if (!(a & 15u) && mfc_ea_range_committed(a, 32)) memcpy(T + 21760u + 32u * (k ? 1u - slot : slot), vm + a, 32);
            if (!(b & 15u) && mfc_ea_range_committed(b, 32)) memcpy(T + 23424u + 32u * (k ? nmx : mx), vm + b, 32);
        }
        for (uint32_t k = 0; k < 3u; k++) if (sea[k]) j220_matback(T + 21888u + 512u * k, sea[k], matsize);   /* 0x8140 compares with the last one written */
        if (matLS && lk == 3u) j220_matback(ls + matLS, matEA, matsize);
        if (__builtin_expect(lk < 3u && sea[lk] != matEA, 0)) {
            static volatile long n; const long k = __atomic_add_fetch(&n, 1, __ATOMIC_RELAXED);
            if (k == 1 || k == 1000) fprintf(stderr, "[j220] %ld hand-overs whose last material's buffer had been taken again (%08X, now %08X)\n", k, matEA, sea[lk]);
        }
    }
    /* a finished list: the next one of this job does not fetch its first material again when it is the last one written (0xFB40's
     * test of matEA) but takes it from this list's current buffer, and 0x8140 compares with matLS. Our loop reads the game's memory,
     * so the buffers it stands for have to be filled here: without it the translated code, given the next list from its
     * first item on by an SPU event, stopped at 0x7098 on an old material (about once in ten minutes of city) */
    if (done && !rec && !s_nodone) {
        if (sea[mat]) j220_matback(T + 21888u + 512u * mat, sea[mat], matsize);
        if (lk < 3u) { if (lk != mat && sea[lk]) j220_matback(T + 21888u + 512u * lk, sea[lk], matsize); }
        else if (matLS) j220_matback(ls + matLS, matEA, matsize);
    }
    if (!done && !rec) j220_badmat(ctx, S, Ta, mat, cur, idx, cnt, matLS, matEA, why + 1);
    ctx->gpr[99] = SPL(matLS); ctx->gpr[100] = SPL(matEA); ctx->gpr[89] = SPL(mat); ctx->gpr[93] = SPL(mx);
    if (done) { ctx->gpr[90] = SPL(slot); ctx->gpr[88] = SPL(1u - slot); ctx->gpr[80] = SPL(0); }
    else {
        ctx->gpr[83] = SPL(cur); ctx->gpr[85] = SPL(slot << 2); ctx->gpr[86] = SPL(slot << 5); ctx->gpr[88] = SPL(1u - slot);
        ctx->gpr[90] = ctx->gpr[91] = SPL(cur + 12u); ctx->gpr[92] = SPL(nmx); ctx->gpr[94] = SPL(nmat); ctx->gpr[96] = SPL(idx);
    }
    spu_native_dead_ls(sp - 0x800u, sp + 0x20u); spu_native_dead_ls(sp + 0x240u, sp + 0x280u);
    return ctx->gpr[83];
}
