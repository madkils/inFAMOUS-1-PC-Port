/* The geometry job's command stream: the commands that only set things up, the loop that takes one command after the other,
 * and the job's start. Included by jobmod_2e6aac472eee.c.
 *
 * THE CONTEXT (0x500 bytes, a multiple of 16)
 *   +0x90 input data, +0xA0 top of the stack of unpacked data (it begins behind the context), +0xF0 the command being done,
 *   +0x100 vertices, +0x104 those that are drawn, +0x108 bytes of an unpacked attribute, +0x110 / +0x120 triangles,
 *   +0x150 streams for the skinning (kinds, bones per group, bones per vertex, weights), +0x160 bone palette, +0x1C0 the
 *   stream, +0x1D0 / +0x1E0 / +0x2D0 / +0x2D4 tables copied from the input, +0x260.. unpacked attributes.
 *
 * A COMMAND is a byte that says which, and up to 31 more. 0x10530 holds the handlers, 0x10500 the lengths (in halfwords). A
 * handler gets the context in r3 and 32 bytes from the command on in r4 and r5. The ones known here run as they are, with
 * nothing but these registers set; one that declines, or that is not known, runs translated.
 */
#define CODE_OPCODES 0x10530u
#define CODE_LENGTHS 0x10500u
#define JOB_MANAGER  0x112A0u    /* holds the address of the job manager's functions */

#include "j2e6aac_gpu.h"

/* ---- set-up commands ---------------------------------------------------------------------------------------------- */
/* 0x71E8: copies a part of the input to the stack and keeps its address at slot. */
typedef struct { uint32_t from, to, size, slot; } piece;

FORCE_INLINE piece piece_of(const spu_context* ctx, uint32_t geo, uint32_t offset, uint32_t size, uint32_t slot)
{
    return (piece){ (ls_u32(ctx, geo + 0x90) + offset) & ~15u, ls_u32(ctx, geo + 0xA0), (size + 15u) & 0x1FFF0u, slot };
}
FORCE_INLINE int piece_fits(uint32_t geo, const piece* p)
{
    return !(p->to & 15u) && fits(p->from, p->size) && fits(p->to, p->size) && apart(p->from, p->size, p->to, p->size) &&
           apart(geo, 0x500, p->to, p->size) && apart(geo, 0x500, p->from, p->size);
}
FORCE_INLINE void take_piece(spu_context* ctx, uint32_t geo, const piece* p)
{
    ls_put32(ctx, geo + 0xA0, p->to + p->size);
    ls_put32(ctx, p->slot, p->to);
    memcpy(ctx->ls + p->to, ctx->ls + p->from, p->size);
}

/* 0x7548: the mesh's description. Two of its words ask for more work (a DMA, a call): never seen. */
static int command_mesh(spu_context* ctx)
{
    const uint32_t geo = ctx->gpr[3]._u32[0] & 0x3FFFFu;
    if (geo & 15u) return 0;
    const piece p = piece_of(ctx, geo, ctx->gpr[4]._u32[0] & 0xFFFFu, 144, geo + 0x1D0);
    if (!piece_fits(geo, &p) || ls_u32(ctx, p.from + 0x18) || ls_u32(ctx, p.from + 0x28)) return 0;
    take_piece(ctx, geo, &p);
    ls_put32(ctx, geo + 0x488, 1);
    return 1;
}

/* 0x6EF8: how many vertices */
static int command_counts(spu_context* ctx)
{
    const uint32_t geo = ctx->gpr[3]._u32[0] & 0x3FFFFu;
    if (geo & 15u) return 0;
    const uint32_t all = ctx->gpr[4]._u32[0] & 0xFFFFu, second = ctx->gpr[4]._u32[1], room = second & 0xFFFFu;
    ls_put32(ctx, geo + 0x100, all);
    ls_put32(ctx, geo + 0x104, all - (second >> 16));
    ls_put32(ctx, geo + 0x108, (((room > all ? room : all) + 7u) & ~3u) << 4);
    return 1;
}

/* 0x7460: the layouts of the vertices going out (+0x2D0) and coming in (+0x2D4); each begins with its size. */
static int command_layouts(spu_context* ctx)
{
    const uint32_t geo = ctx->gpr[3]._u32[0] & 0x3FFFFu, input = ls_u32(ctx, geo + 0x90);
    const uint32_t out = ctx->gpr[4]._u32[0] & 0xFFFFu, in = ctx->gpr[4]._u32[1] >> 16;
    if ((geo & 15u) || ((input | out | in) & 1u) || !out || !in) return 0;
    const piece a = piece_of(ctx, geo, out, ls_u16(ctx, input + out), geo + 0x2D0);
    piece b = piece_of(ctx, geo, in, ls_u16(ctx, input + in), geo + 0x2D4);
    b.to = a.to + a.size;
    if (!piece_fits(geo, &a) || !piece_fits(geo, &b) || !apart(b.from, b.size, a.to, a.size)) return 0;
    take_piece(ctx, geo, &a);
    take_piece(ctx, geo, &b);
    return 1;
}

/* 0x7300: the view */
static int command_view(spu_context* ctx)
{
    const uint32_t geo = ctx->gpr[3]._u32[0] & 0x3FFFFu;
    if (geo & 15u) return 0;
    const piece p = piece_of(ctx, geo, ctx->gpr[4]._u32[0] & 0xFFFFu, 112, geo + 0x1E0);
    if (!piece_fits(geo, &p)) return 0;
    take_piece(ctx, geo, &p);
    return 1;
}

/* 0x9500: the four streams of the skinning. r4: four times (size, offset in the input), 16 bits each; the size at 1 is that
 * of the first stream, 2 of the second, 3 of the third. r5: the number of weights in the low half. The kinds get an end mark
 * (8), the weights come as bytes and become floats, b * 0x3B808081 (about 1/255). */
static int command_skin_streams(spu_context* ctx)
{
    const uint32_t geo = ctx->gpr[3]._u32[0] & 0x3FFFFu;
    if ((geo & 15u) || !SPU__RZ_ON) return 0;
    uint32_t size[4], src[4], top[4], next[4], part[3][4];
    const uint32_t input = ls_u32(ctx, geo + 0x90);
    for (unsigned k = 0; k < 4; k++) {
        size[k] = ctx->gpr[4]._u32[k] >> 16;
        src[k] = input + (ctx->gpr[4]._u32[k] & 0xFFFFu);
        top[k] = ls_u32(ctx, geo + 0xA0 + 4u * k);
        if ((src[k] & 15u) || (top[0] & 15u)) return 0;
    }
    if ((size[0] & 15u) || ctx->gpr[5]._u32[0] >> 16) return 0;   /* weights as floats; a second set of weights: never seen */
    for (unsigned k = 0; k < 4; k++) {   /* only the first of each four means something */
        part[0][k] = top[k] + ((size[(k + 1) & 3] + 16u) & ~15u);
        part[1][k] = part[0][k] + ((size[(k + 2) & 3] + 15u) & 0xFFF0u);
        part[2][k] = part[1][k] + ((size[(k + 3) & 3] + 15u) & 0xFFF0u);
        const uint32_t n = ((ctx->gpr[5]._u32[k] & 0xFFFFu) >> (size[k] & 15u ? 2 : 0)) + 15u;
        next[k] = part[2][k] + ((n & ~15u) << 2);
    }
    const uint32_t kinds = top[0], rigid = part[0][0], each = part[1][0], weights = part[2][0], end = next[0];
    const uint32_t whole = size[1] & ~15u, rigid_size = each - rigid, each_size = weights - each, count = (end - weights) >> 2;
    if (end < kinds || !fits(kinds, end - kinds) || !apart(geo, 0x500, kinds, end - kinds) || !fits(src[0], whole + 16u) ||
        !fits(src[1], rigid_size) || !fits(src[2], each_size) || !fits(src[3], count) || !apart(src[0], whole + 16u, kinds, end - kinds) ||
        !apart(src[1], rigid_size, kinds, end - kinds) || !apart(src[2], each_size, kinds, end - kinds) ||
        !apart(src[3], count, kinds, end - kinds))
        return 0;

    uint8_t* const ls = ctx->ls;
    for (unsigned k = 0; k < 4; k++) ls_put32(ctx, geo + 0xA0 + 4u * k, next[k]);
    ls_put_quad(ctx, geo + 0x150, _mm_setr_epi32((int)kinds, (int)rigid, (int)each, (int)weights));
    memcpy(ls + kinds, ls + src[0], whole + 16u);
    ls[kinds + size[1]] = SKIN_END;
    memcpy(ls + rigid, ls + src[1], rigid_size);
    memcpy(ls + each, ls + src[2], each_size);
    const uint8_t* from = ls + src[3];
    uint8_t* to = ls + weights;
#if defined(__AVX2__)
    const __m256 scale = _mm256_castsi256_ps(_mm256_set1_epi32(0x3B808081));
    const __m256i swap = _mm256_broadcastsi128_si256(NATIVE_BSWAP);
    for (uint32_t n = 0; n < count; n += 8, from += 8, to += 32) {
        const __m256 v = _mm256_mul_ps(_mm256_cvtepi32_ps(_mm256_cvtepu8_epi32(_mm_loadl_epi64((const __m128i*)(const void*)from))), scale);
        _mm256_storeu_si256((__m256i*)(void*)to, _mm256_shuffle_epi8(_mm256_castps_si256(v), swap));
    }
#else
    const __m128 scale = _mm_castsi128_ps(_mm_set1_epi32(0x3B808081));
    for (uint32_t n = 0; n < count; n += 4, from += 4, to += 16) {
        int32_t four;
        memcpy(&four, from, 4);
        const __m128 v = _mm_mul_ps(_mm_cvtepi32_ps(_mm_cvtepu8_epi32(_mm_cvtsi32_si128(four))), scale);
        store_i(to, _mm_castps_si128(bswap_ps(v)));
    }
#endif
    return 1;
}

/* 0x90C0: the bone palette. Matrices of four rows come in and go to the stack as three rows of the transposed one. Two at a
 * time, so an odd number brings one more. */
static int command_bones(spu_context* ctx)
{
    const uint32_t geo = ctx->gpr[3]._u32[0] & 0x3FFFFu;
    if (geo & 15u) return 0;
    const uint32_t first = ctx->gpr[4]._u32[0], count = ctx->gpr[4]._u32[1] >> 16, twos = (count + 1u) & ~1u;
    const uint32_t src = ls_u32(ctx, geo + 0x90) + (first & 0xFFFFu), dst = ls_u32(ctx, geo + 0xA0);
    if ((first >> 16 & 15u) || (src & 15u) || (dst & 15u) || count > 0x1000u || !fits(src, 64u * twos) || !fits(dst, 48u * twos) ||
        !apart(src, 64u * twos, dst, 48u * twos) || !apart(geo, 0x500, dst, 48u * twos))
        return 0;
    for (unsigned k = 0; k < 4; k++) {   /* only the first word means something */
        const uint32_t at = ls_u32(ctx, geo + 0xA0 + 4u * k);
        const int32_t n = (int16_t)(uint16_t)(((ctx->gpr[4]._u32[(k + 1) & 3] >> 16) + 1u) & 0xFFFEu);
        ls_put32(ctx, geo + 0x160 + 4u * k, at);
        ls_put32(ctx, geo + 0xA0 + 4u * k, at + (uint32_t)(n * 48));
    }
    const uint8_t* from = ctx->ls + src;
    uint8_t* to = ctx->ls + dst;
    for (uint32_t n = 0; n < twos; n++, from += 64, to += 48) {
        const __m128i a = load_i(from), b = load_i(from + 16), c = load_i(from + 32), d = load_i(from + 48);
        const __m128i ab0 = _mm_unpacklo_epi32(a, b), cd0 = _mm_unpacklo_epi32(c, d);
        const __m128i ab1 = _mm_unpackhi_epi32(a, b), cd1 = _mm_unpackhi_epi32(c, d);
        store_i(to, _mm_unpacklo_epi64(ab0, cd0));
        store_i(to + 16, _mm_unpackhi_epi64(ab0, cd0));
        store_i(to + 32, _mm_unpacklo_epi64(ab1, cd1));
    }
    return 1;
}

/* ---- the loop ----------------------------------------------------------------------------------------------------- */
/* Calls translated code as translated code does. It may let the job manager run other jobs in between: nothing of the local
 * store may be kept over it. */
static __attribute__((noinline)) void call_spu(spu_context* ctx, uint32_t target, uint32_t back)
{
    const int32_t image = (int32_t)ctx->image_id;
    ctx->gpr[0] = spu_link(back);
    ctx->pc = target;
    ctx->host_depth++;
    spu_indirect_branch(ctx);
    spu_drain_call(ctx, back);
    ctx->host_depth--;
    spu_img_restore(ctx, image);
}

/* 1 = done; 0 = the translated handler has to do it */
FORCE_INLINE int run_here(spu_context* ctx, uint32_t handler)
{
    switch (handler) {
    case 0x7A38: return unpack_vertices(ctx);
    case 0x6628: return pack_vertices(ctx);
    case 0x7E08: return unpack_triangles_a(ctx);
    case 0x7E00: return unpack_triangles_b(ctx);
    case 0x9740: {
        const uint32_t geo = ctx->gpr[3]._u32[0];
        const int done = skin_command(ctx);
        if (UNLIKELY(done && t_check && t_check->mesh)) gpu_compare(ctx, geo);
        return done;
    }
    case 0x8788:
    case 0x8780:
        if (UNLIKELY(t_check && t_check->mesh)) gpu_compare(ctx, ctx->gpr[3]._u32[0]);       /* (a piece without bones: nothing was skinned) */
        return handler == 0x8788 ? cull_command_plain(ctx) : cull_command_listed(ctx);
    case 0x7548: return command_mesh(ctx);
    case 0x6EF8: return command_counts(ctx);
    case 0x7460: return command_layouts(ctx);
    case 0x7300: return command_view(ctx);
    case 0x9500: return command_skin_streams(ctx);
    case 0x90C0: return command_bones(ctx);
    default: return 0;
    }
}

/* r3 = the context, r4 and r5 = the command and what follows it: what a handler is given */
FORCE_INLINE void hand_over(spu_context* ctx, const u128 geo, const uint8_t* command)
{
    ctx->gpr[3] = geo;
    _mm_storeu_si128((__m128i*)ctx->gpr[4]._u8, _mm_shuffle_epi8(load_i(command), NATIVE_BSWAP));
    _mm_storeu_si128((__m128i*)ctx->gpr[5]._u8, _mm_shuffle_epi8(load_i(command + 16), NATIVE_BSWAP));
}

#define LOOP_FRAME 272u
#define STACK_USED 0x1000u   /* more than the deepest call below the loop's frame, the job manager's included, was seen to take */

/* 0x5E90(context) */
static int run_stream(spu_context* ctx)
{
    const u128 geo_reg = ctx->gpr[3], r0 = ctx->gpr[0], r1 = ctx->gpr[1];
    const uint32_t geo = geo_reg._u32[0], sp = r1._u32[0] & 0x3FFF0u;
    uint32_t at = ls_u32(ctx, geo + 0x1C0) + 2u;
    if ((geo & 15u) || (at & 1u) || sp < 2u * STACK_USED) return 0;

    ls_put_quad(ctx, sp + 0x10u, _mm_loadu_si128((const __m128i*)r0._u8));
    ls_put_quad(ctx, sp - LOOP_FRAME, _mm_loadu_si128((const __m128i*)r1._u8));
    ctx->gpr[1] = spu_ai(r1, -(int32_t)LOOP_FRAME);
    ls_put32(ctx, geo + 0xF0, at);
    for (;;) {
        uint8_t raw[32];
        const uint8_t* command = ctx->ls + (at & 0x3FFFFu);
        if (UNLIKELY((at & 0x3FFFFu) > LS_SIZE - 32u)) {
            for (uint32_t k = 0; k < 32; k++) raw[k] = ls_u8(ctx, at + k);
            command = raw;
        }
        const uint32_t opcode = command[0], handler = ls_u32(ctx, CODE_OPCODES + 4u * opcode);
        hand_over(ctx, geo_reg, command);
        if (!run_here(ctx, handler)) call_spu(ctx, handler, 0x6098);
        at = ls_u32(ctx, geo + 0xF0) + 2u * ls_u8(ctx, CODE_LENGTHS + opcode);
        ls_put32(ctx, geo + 0xF0, at);
        if (!opcode) break;
    }
    ctx->gpr[0] = r0;
    ctx->gpr[1] = r1;
    spu_native_dead_ls(sp - STACK_USED, sp);
    return 1;
}

/* One command of the stream, at at, and no other: r1 and the frame as the loop would have them. */
static void run_one(spu_context* ctx, uint32_t at)
{
    const u128 geo_reg = ctx->gpr[3], r0 = ctx->gpr[0], r1 = ctx->gpr[1];
    const uint32_t geo = geo_reg._u32[0], sp = r1._u32[0] & 0x3FFF0u;
    ls_put_quad(ctx, sp + 0x10u, _mm_loadu_si128((const __m128i*)r0._u8));
    ls_put_quad(ctx, sp - LOOP_FRAME, _mm_loadu_si128((const __m128i*)r1._u8));
    ctx->gpr[1] = spu_ai(r1, -(int32_t)LOOP_FRAME);
    ls_put32(ctx, geo + 0xF0, at);
    hand_over(ctx, geo_reg, ctx->ls + at);
    call_spu(ctx, ls_u32(ctx, CODE_OPCODES + 4u * ls_u8(ctx, at)), 0x6098);
    ctx->gpr[0] = r0;
    ctx->gpr[1] = r1;
}

/* ---- the job's start ---------------------------------------------------------------------------------------------- */
/* 0x47F8, in the middle of 0x4658: r3 = the job manager's answer about the memory for the context (word 1, upper half: its
 * address / 4), r82 = the same about the input. Clears the context, copies the command stream behind it, runs it, tells the
 * job manager, and returns for 0x4658 (whose frame is 160 bytes). */
static int start_job(spu_context* ctx)
{
    const u128 memory = ctx->gpr[3], input = ctx->gpr[82];
    const uint32_t sp = ctx->gpr[1]._u32[0] & 0x3FFF0u;
    const uint32_t geo = (memory._u32[1] >> 16) << 2, in = (input._u32[1] >> 16) << 2;
    if (((geo | in) & 15u) || sp < 3u * STACK_USED || sp + 160u + 32u > LS_SIZE || !fits(in, 16)) return 0;
    const uint32_t size = (ls_u16(ctx, in) + 15u) & ~15u, stream = geo + 0x500u;
    if (size < 16u || !fits(geo, 0x500u + size) || geo + 0x500u + size > sp - 2u * STACK_USED || !fits(in, size) ||
        !apart(in, size, geo, 0x500u + size))
        return 0;

    memset(ctx->ls + geo, 0, 0x500);
    ls_put32(ctx, geo + 0x90, in);
    ls_put32(ctx, geo + 0x94, input._u32[0] & 0xFFFFu);
    ls_put32(ctx, geo + 0x98, memory._u32[0] & 0xFFFFu);
    ls_put32(ctx, geo + 0xA0, stream + size);
    ls_put32(ctx, geo + 0xB0, geo + 0x10000u);
    ls_put32(ctx, geo + 0x1C0, stream);
    memcpy(ctx->ls + stream, ctx->ls + in, size);

    for (unsigned k = 0; k < 3; k++) ctx->gpr[3]._u32[k] = (memory._u32[k + 1] >> 16) << 2;
    ctx->gpr[3]._u32[3] = 0;
    ctx->gpr[0] = spu_link(0x4918);
    /* On the card there is nothing left to do but to give the input back. The end command (0x80F0) waits for output and sends
     * the gap's commands; the memory for output is asked for by the first command that writes: neither is missed. */
    const uint32_t last = gpu_draw(ctx, geo, in);
    if (last) run_one(ctx, last);
    else if (!run_stream(ctx)) call_spu(ctx, 0x5E90, 0x4918);

    ctx->int_enable = 0;                      /* no interrupts while the job manager is at work */
    ctx->gpr[3] = ctx->gpr[5] = spu_il(0);
    ctx->gpr[4] = spu_il(2);
    call_spu(ctx, ls_u32(ctx, ls_u32(ctx, JOB_MANAGER) + 72u), 0x4948);
    ctx->int_enable = 1;

    spu_native_dead_ls(sp - STACK_USED, sp);
    const uint32_t old = sp + 160u;
    if (UNLIKELY(!SPU_CONST_BI_OK(ctx, 0x4950u))) {
        /* An interrupt is waiting (or the runtime wants to see this branch): it comes at 0x4950, as in the translated code,
         * which does the rest. */
        const int32_t image = (int32_t)ctx->image_id;
        ctx->gpr[2] = spu_ila(0x4950);
        ctx->pc = 0x4950;
        ctx->host_depth++;
        g_spu_trampoline_fn = spu_indirect_branch;
        spu_drain_call(ctx, ls_u32(ctx, old + 0x10u));
        ctx->host_depth--;
        spu_img_restore(ctx, image);
        return 1;
    }
    ctx->gpr[1] = spu_ai(ctx->gpr[1], 160);
    _mm_storeu_si128((__m128i*)ctx->gpr[0]._u8, ls_quad(ctx, old + 0x10u));
    for (unsigned k = 0; k < 5; k++) _mm_storeu_si128((__m128i*)ctx->gpr[80 + k]._u8, ls_quad(ctx, old - 0x10u * (k + 1u)));
    return 1;
}
