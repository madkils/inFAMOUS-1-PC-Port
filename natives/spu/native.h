/* native.h -- PC code in place of a translated SPU function.
 *
 * One .c file per job module in this folder; the build finds it by itself. At the end of the file, one line per function
 * it takes over:
 *
 *     SPU_NATIVE(jobmod_50f371dc382d_e3d90, 0x7D90, draw_list_job)
 *
 * module = the translated module's name (its content's hash, never a number), 0x7D90 = the function's address in local
 * store, draw_list_job = int (*)(spu_context*). tools/rebuild.py reads these lines (the translation gets a hook at each
 * address) and writes native_images.h (module name -> image number of this build).
 *
 * The function returns 1 when it has done the whole work of the SPU function: local store, main memory and every
 * register a caller can see (r0, r1, r3 where it is a result, r80..r127) as the translated code leaves them. It returns 0
 * when it meets something it does not know, before it has changed anything: the translated code runs then.
 * PS3_SPU_NATIVE=0 turns all of them off.
 *
 * Checked by replaying recorded jobs bit for bit (engine/runtime/spu/spu_jobrec.c): every PUT, channel write and atomic
 * is compared, and the local store and the visible registers at the end. Local store nobody reads afterwards may be left
 * alone if the native says so with spu_native_dead_ls(lo, hi).
 */
#ifndef NATIVES_SPU_NATIVE_H
#define NATIVES_SPU_NATIVE_H

#include <immintrin.h>
#include <stdint.h>
#include <string.h>

#include "spu_context.h"
#include "spu_helpers.h"
#include "spu_jobrec.h"
#include "native_images.h"

int spu_native_register(int image_id, uint32_t addr, int (*fn)(spu_context*));
int spu_native_get(spu_context* ctx, uint32_t lsa, uint32_t ea, uint32_t size);   /* a DMA GET, as the SPU's: 0 = done */

#define NATIVE_CAT_(a, b) a##b
#define NATIVE_CAT(a, b) NATIVE_CAT_(a, b)
#define SPU_NATIVE(module, addr, fn)                                                                     \
    __attribute__((constructor)) static void NATIVE_CAT(native_register_, __COUNTER__)(void)             \
    { spu_native_register(NATIVE_IMAGE_##module, (addr), (fn)); }

/* A call of the SPU function at fn (translated, of the job manager, or not translated at all) that comes back to link: the
 * link register is set, r1 and the arguments are the caller's. drain_ret_pc tells the interpreter where the call ends: a
 * function that has no translation would run on into the original job's code behind the call. */
void spu_indirect_branch(spu_context* ctx);
static inline void spu_native_call(spu_context* c, uint32_t fn, uint32_t link)
{
    const int32_t image = (int32_t)c->image_id;
    c->gpr[0] = spu_link(link);
    c->pc = fn;
    c->drain_ret_pc = link & 0x3FFFCu;
    c->host_depth++;
    spu_indirect_branch(c);
    spu_drain_call(c, link);
    c->host_depth--;
    spu_img_restore(c, image);
}

/* Local store and registers are big-endian words; a register's word 0 is the preferred one. */
static inline uint32_t ls_u32(const spu_context* c, uint32_t a) { uint32_t v; memcpy(&v, c->ls + (a & 0x3FFFCu), 4); return __builtin_bswap32(v); }
static inline uint16_t ls_u16(const spu_context* c, uint32_t a) { uint16_t v; memcpy(&v, c->ls + (a & 0x3FFFEu), 2); return __builtin_bswap16(v); }
static inline uint8_t  ls_u8(const spu_context* c, uint32_t a) { return c->ls[a & 0x3FFFFu]; }
static inline void ls_put32(spu_context* c, uint32_t a, uint32_t v) { v = __builtin_bswap32(v); memcpy(c->ls + (a & 0x3FFFCu), &v, 4); }
static inline void ls_put16(spu_context* c, uint32_t a, uint16_t v) { v = __builtin_bswap16(v); memcpy(c->ls + (a & 0x3FFFEu), &v, 2); }

/* A quadword as four host words / floats: lane 0 = the preferred word. */
#define NATIVE_BSWAP _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12)
static inline __m128i ls_quad(const spu_context* c, uint32_t a)
{
    return _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(c->ls + (a & 0x3FFF0u))), NATIVE_BSWAP);
}
static inline void ls_put_quad(spu_context* c, uint32_t a, __m128i v)
{
    _mm_storeu_si128((__m128i*)(c->ls + (a & 0x3FFF0u)), _mm_shuffle_epi8(v, NATIVE_BSWAP));
}

#endif
