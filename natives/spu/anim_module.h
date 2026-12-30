/* anim_module.h -- a module of the animation job (springs, look-at, inverse kinematics, ...) as an ordinary C function.
 *
 * The animation job (jobmod_6cbbde2f1bfc.c) is an interpreter of byte-coded commands. What it cannot do itself the game brings
 * along as a piece of SPU code: command 5 starts such a module, command 6 calls it, command 7 ends it. Here a module is one C
 * function, called by command 6:
 *
 *     static int look_at(const anim_call* c) { ... return 1; }
 *     ANIM_MODULE(0x00671880, "look at", look_at)
 *
 * The number is the address of the module in the game's program (the number in relocmod_00671880). Commands 5 and 7 are not
 * passed on: a module keeps nothing between two calls.
 *
 * Addresses. The commands and the data they use are full of addresses of the job's own memory. They stay what they are, 32-bit
 * numbers one can add to; anim_read and anim_write turn them into a pointer to where the bytes really lie: in the game's memory
 * for the inputs of a batch and for results, in the job's work memory for poses and matrices. In the older way, inside the
 * translated job, they are local store addresses, and the same two functions give pointers into that. So a module is written once.
 *
 * Byte order. What lies in a batch (parameters, lists of joints) and in results (a state for the next frame) is big-endian. The
 * job's work memory (poses, joint matrices, loose floats, and the addresses that lead to them) is made of 32-bit words in the
 * PC's order if mem->host_order is 1, which is the direct job, and big-endian if it is 0, in local store.
 *
 * Pointers are good until the function returns. Pose and matrix lists lie in one piece each: ask for the
 * range that is needed (or anim_room for how much there is) once, not for every joint.
 *
 * Return 1 = done. 0 = something unknown, nothing written: the translated code does the job then. */
#ifndef NATIVES_SPU_ANIM_MODULE_H
#define NATIVES_SPU_ANIM_MODULE_H

#include <stdint.h>
#include <string.h>

typedef struct anim_mem anim_mem;
struct anim_mem {
    uint8_t* work;                  /* the piece that nearly everything lies in: tested first */
    uint32_t work_at, work_size;
    uint32_t mask;                  /* which bits of an address count */
    int      host_order;            /* 1: the words of the work memory are in the PC's byte order */
    /* everything else; *room = how many bytes there are from `at` on. write: the bytes are going to be changed. NULL = not there */
    uint8_t* (*find)(anim_mem* m, uint32_t at, uint32_t size, int write, uint32_t* room);
};

typedef struct {
    anim_mem*      mem;
    uint32_t       base[4];         /* what the arguments' addresses are counted from */
    const uint8_t* args;            /* 16 bytes: up to eight halfwords, big-endian */
} anim_call;

typedef int (*anim_module_fn)(const anim_call* c);
void           anim_module_register(uint32_t at, const char* name, anim_module_fn fn);
anim_module_fn anim_module_find(uint32_t at);        /* NULL = no PC code for it */

#define ANIM_CAT_(a, b) a##b
#define ANIM_CAT(a, b) ANIM_CAT_(a, b)
#define ANIM_MODULE(at_, name_, fn_)                                                                    \
    __attribute__((constructor)) static void ANIM_CAT(anim_module_register_, __COUNTER__)(void)          \
    { anim_module_register((at_), (name_), (fn_)); }

static inline uint8_t* anim_at(const anim_call* c, uint32_t at, uint32_t size, int write)
{
    anim_mem* const m = c->mem;
    const uint32_t into = (at & m->mask) - m->work_at;
    uint32_t room;
    if (__builtin_expect(into < m->work_size && size <= m->work_size - into, 1)) return m->work + into;
    return m->find(m, at & m->mask, size, write, &room);
}
static inline const uint8_t* anim_read(const anim_call* c, uint32_t at, uint32_t size) { return anim_at(c, at, size, 0); }
/* the bytes as they are now, to be changed */
static inline uint8_t* anim_write(const anim_call* c, uint32_t at, uint32_t size) { return anim_at(c, at, size, 1); }
/* how many bytes can be read from `at` on, in one piece */
static inline uint32_t anim_room(const anim_call* c, uint32_t at)
{
    anim_mem* const m = c->mem;
    const uint32_t into = (at & m->mask) - m->work_at;
    uint32_t room = 0;
    if (into < m->work_size) return m->work_size - into;
    return m->find(m, at & m->mask, 1, 0, &room) ? room : 0;
}

/* a word of the work memory */
static inline uint32_t anim_work_u32(const anim_call* c, const uint8_t* p)
{
    uint32_t v;
    memcpy(&v, p, 4);
    return c->mem->host_order ? v : __builtin_bswap32(v);
}

/* argument i as a number, and as an address: bits 2 and 3 choose the base, the upper twelve are the offset */
static inline uint32_t anim_arg(const anim_call* c, uint32_t i) { return (uint32_t)c->args[2 * i] << 8 | c->args[2 * i + 1]; }
static inline uint32_t anim_arg_address(const anim_call* c, uint32_t i)
{
    const uint32_t h = anim_arg(c, i);
    return c->base[(h >> 2) & 3] + (h & 0xFFF0u);
}

/* The older way: the module's function in local store calls the same C code.
 *     static int look_at_ls(spu_context* ctx) { return anim_module_in_ls(ctx, look_at); }
 *     SPU_NATIVE(relocmod_00671880, <entry>, look_at_ls)
 * r3 = the arguments, r4 = the bases. Needs native.h before this header. */
#ifdef NATIVES_SPU_NATIVE_H
static uint8_t* anim_ls_find(anim_mem* m, uint32_t at, uint32_t size, int write, uint32_t* room)
{
    (void)m; (void)at; (void)size; (void)write;             /* local store is one piece: what is outside of it is not there */
    *room = 0;
    return 0;
}
static inline int anim_module_in_ls(spu_context* ctx, anim_module_fn fn)
{
    anim_mem m = { ctx->ls, 0, 0x40000u, 0x3FFFFu, 0, anim_ls_find };
    uint8_t args[16];
    for (uint32_t i = 0; i < 4; i++) {
        const uint32_t w = __builtin_bswap32(ctx->gpr[3]._u32[i]);
        memcpy(args + 4 * i, &w, 4);
    }
    const anim_call c = { &m, { ctx->gpr[4]._u32[0], ctx->gpr[4]._u32[1], ctx->gpr[4]._u32[2], ctx->gpr[4]._u32[3] }, args };
    return fn(&c);
}
#endif

#endif
