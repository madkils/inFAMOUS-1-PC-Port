/* Asking whether an SPU job is done.
 *
 * The game's jobs run in a ring with four parts, used in turn. A job's handle holds the generation (which use of a part,
 * 16 bits) and its place in it. The SPUs note in each part how far they are, seven counters of 16 bits, and the ring holds
 * how far the main thread knows it. An object that waits for its job asks this again and again from the once-a-frame pass
 * (00287058 -> the object's update -> 000285A0), so what the four functions below it do is one function here. */
#include "game_functions.h"
#include "ps3emu/pc_wait_host.h"

namespace game {
namespace {

struct Ring {
    Addr at;                                                     /* its first word: the memory of the ring */
    uint32_t size() const { return load32(at + 0xB8); }          /* jobs in one part */
    uint32_t started() const { return load32(at + 0xBC); }       /* jobs so far, over all generations */
    uint32_t done() const { return load32(at + 0xC0); }          /* of these known to be done */
    uint32_t newest() const { return load32(at + 0xC4); }        /* generation */
    uint32_t oldest() const { return load32(at + 0xC8); }        /* generation the next one to be done is in */
    bool running() const { return load32(at + 0xCC) != 0; }
};

/* a counter the SPUs write: read exactly once */
PC_INLINE uint32_t counter(Addr a) { return __builtin_bswap16(__atomic_load_n((const uint16_t*)(vm_base + a), __ATOMIC_ACQUIRE)); }

/* 0041CF98 how many jobs of a part are done: the least of its counters */
PC_INLINE uint32_t partDone(Ring r, uint32_t part)
{
    const Addr p = load32(r.at) + part * 16 + 64;
    uint32_t least = counter(p + 2);
    for (uint32_t k = 4; k < 16; k += 2) {
        const uint32_t v = counter(p + k);
        if (v < least) least = v;
    }
    return least;
}

/* 003F38F0 learn how far the SPUs are */
PC_INLINE void look(Ring r)
{
    const uint32_t size = r.size(), started = r.started(), was = r.done();
    uint32_t done = was;
    if (started == done) return;
    uint32_t part = r.oldest(), known = done - part * size;      /* of this part */
    for (;;) {
        const uint32_t now = partDone(r, part & 3);
        if (size + 1 > now) { done += now - known; break; }
        done += size - known;                                    /* (a full part counts to more than its size: closed) */
        known = 0;
        store32(r.at + 0xC0, done);
        store32(r.at + 0xC8, ++part);
        if (done >= started) return;
    }
    if (done != was) store32(r.at + 0xC0, done);
}

PC_INLINE Ring theRing(const ppu_context* c) { return Ring{load32(load32(load32((Addr)c->gpr[2] - (kToc - 0x00784670)) - (0x007781C8 - 0x007701D0)))}; }

}   /* namespace */

__thread JobAnswer g_jobAnswer = {0, 0, false};

static const pc_wait_host* s_waits;
__attribute__((constructor)) static void takeTable() { s_waits = pc_wait_host_table(); }

/* 004015D8 is a job done? (its handle's owner: the handle at +0xC) -> 0 / 1 */
bool job_is_done(ppu_context* c)
{
    const uint32_t handle = load32(argInt(c, 3) + 0xC);
    const Ring r = theRing(c);
    const uint32_t generation = handle >> 16, place = handle & 0xFFFF;
    int32_t done;
    if (!r.running()) done = 1;
    else if (r.newest() < generation) done = 0;
    else if (r.oldest() > generation) done = 1;
    else {
        look(r);
        const uint32_t size = r.size();
        const uint64_t number = (uint64_t)(uint32_t)(generation * size) + place;
        done = r.oldest() >= generation && size > place && r.started() > number && number < r.done();
    }
    g_jobAnswer.questions++;
    g_jobAnswer.handle = handle;
    g_jobAnswer.done = done != 0;
    returnInt(c, done);
    return true;
}

/* Which counters have to reach which number before job_is_done can say yes for a job that is not done? false: that is not up
 * to the SPUs (the job was not started, or its ring is not running), or it is done. */
bool job_counters(const ppu_context* c, uint32_t handle, Addr* row, uint32_t* target)
{
    const Ring r = theRing(c);
    const uint32_t generation = handle >> 16, place = handle & 0xFFFF;
    if (!r.running() || r.newest() < generation || r.oldest() > generation) return false;
    const uint32_t size = r.size();
    if (size <= place || r.started() <= (uint64_t)(uint32_t)(generation * size) + place) return false;
    const bool before = r.oldest() < generation;                 /* an older part has to be closed first (see look) */
    *row = load32(r.at) + ((before ? r.oldest() : generation) & 3) * 16 + 64;
    *target = (before ? size : place) + 1;
    return true;
}

/* 003F3B28 a ring that closes (+0xCC = 2): until all its jobs are done and the SPUs have left its workload. The game's version
 * asks for both without a pause: on a processor with four cores it held one for a whole time slice while a job thread waited for
 * just that core. Here the jobs are waited for like all others (waits.cpp); "have they left" sleeps by itself when it is asked
 * again and again (engine/libs/spurs/wws_dispatch.c, still_busy). */
bool jobs_wait_for_ring(ppu_context* c)
{
    if (UNLIKELY(!s_waits || !s_waits->on)) return false;
    const Ring r = {argInt(c, 3)};
    if (load32(r.at + 0xCC) != 2 || !r.started()) return true;
    for (;;) {
        look(r);
        const uint32_t left = r.started() - r.oldest() * r.size(), part = r.size() + 1;      /* (a full part counts one more: closed) */
        if (r.done() != r.started()) {
            s_waits->counters(load32(r.at) + (r.oldest() & 3) * 16 + 64, left < part ? left : part, PC_WAIT_FROM(0x003F3B28));
            continue;
        }
        c->gpr[3] = r.at;                                        /* the ring starts like a manager: +4 SPURS, +8 the workload */
        callFunction(c, func_0041D3E0, 0x003F38CC);
        if (argInt(c, 3) & 0xFF) break;
    }
    store32(r.at + 0xCC, 0);
    c->gpr[3] = r.at;
    return true;
}

}   /* namespace game */
