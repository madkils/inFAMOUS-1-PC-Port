/* The water's waves: 30 times a second with textures in between, and only where somebody sees water. PS3_PC_WATER=1, on; 0 = the game's way;
 * 2 = on, and each texture in between is compared with the one the game would have made for that picture (costs more than it saves).
 *
 * The game keeps a set of waves for each kind of water (0xA9998 is its step, once a picture): it starts job 200, which moves 2,048 waves on and makes
 * the normal map (64 x 64 and its smaller sizes, 22 KB). The water's pass waits for it (0xA9C70), and 0xAA108 gives it to each piece of water that is
 * drawn. That went on in every picture, 144 or 300 times a second as well, and where no water is in sight.
 *
 * Here
 *   - a step only adds up the time. The job is started when the newest texture is used up, 30 times a second (water_between.h), and writes to memory of
 *     its own, not into the texture: the draw thread may still be busy with the picture before;
 *   - the first piece of water drawn in a picture gets its texture made, between the last two. That is a pass over 22 KB, 1 to 3 us, in place of
 *     waking a job thread;
 *   - water that no piece asked for in the last quarter of a second (and two pictures) costs nothing. When it comes into sight, the job runs at that moment
 *     and is waited for: the first picture shows the right waves, too.
 *
 * What the game reads of a set besides the texture: nothing (heights, currents and what floats do not come from here). How water is drawn stays as it is.
 *
 * LIMITS: 4 sets at a time (more go the game's way); without 1 MB more of memory everything goes the game's way. */
#include <stdio.h>
#include <stdlib.h>
#include "game_functions.h"
#include "memory_areas.h"
#include "ps3emu/ppu_hooks.h"
#include "water_between.h"

namespace game {
namespace {

enum : uint32_t {
    /* a set of waves: +0x40 its texture, +0x50 the job's state, +0x4050 where the job writes the texture, +0x4054 the seconds; +0x4060 the job's handle
     * {marker, manager's counters, generation: -1 before the first one} */
    kTextureOf = 0x40, kState = 0x50, kTarget = 0x4050, kSeconds = 0x4054, kHandle = 0x4060, kGeneration = 0x4068,
    kStateBytes = 0x4010,
    kTexels = 0x5554,                                            /* 64 x 64 x 4 bytes and the smaller sizes */
    /* from the module's table: */
    kData = 0x00784118u - kToc, kTable = 0x0076A154u, kIoMap = 0x00762158u - kTable, kClockAt = 0x0076215Cu - kTable, kJobs = 0x007621A4u - kTable,
    /* memory of our own for each set: two textures; for the comparison a state, its handle and a texture */
    kRoom = 0x20000, kSecond = 0x6000, kCheckState = 0xC000, kCheckHandle = 0x10800, kCheckTexture = 0x12000,
};
enum { kSets = 4 };

struct Set {
    Addr set;                                                    /* 0: free */
    water_clock clock;
    double unseen;                                               /* seconds since a piece of it was drawn */
    uint32_t steps;                                              /* and pictures */
    uint32_t stepped;                                            /* its last step, by the count of all steps */
    int newest;                                                  /* which of the two textures is the newest one */
    bool ready;                                                  /* a job has run */
    bool inPlace;                                                /* the newest is in the game's texture itself (and only there) */
    bool given;                                                  /* this picture's texture is made */
    double checked;                                              /* the comparison: how far its state is */
} s_sets[kSets];
Addr s_room;
int s_mode;
uint32_t s_steps;
bool s_elsewhere;                                                /* water was drawn by another thread: then every picture has its job, as in the game */
struct { uint64_t steps, jobs, mixed, unseen, atOnce, old, compared; uint64_t told; uint32_t worst; double sum; } s_count;

PC_INLINE Addr data(const ppu_context* c) { return load32((Addr)c->gpr[2] + kData); }
void runBody(ppu_context* c, ppu_hook_body body) { body(c); finishJumps(c); }

/* where the texture's pixels are: as 0xA98C8 works it out */
Addr pixels(Addr d, Addr set)
{
    const Addr texture = load32(set + kTextureOf);
    const Addr words = texture ? load32(texture + 0xC) : 0;
    if (!words) return 0;
    const uint32_t offset = load32(words), map = load32(d + kIoMap);
    if ((load32(words + 4) & 3) == 1) return offset + load32(map);
    const uint32_t page = load16((offset >> 19 & 0x1FFE) + load32(map + 0x38));
    return page <= 0xFFF ? page << 20 | (offset & 0xFFFFF) : 0;
}
void wait(ppu_context* c, Addr d, Addr handle)
{
    if (!load32(handle + 4)) return;
    c->gpr[3] = load32(d + kJobs);
    c->gpr[4] = handle;
    callFunction(c, func_002CFFE0, 0x000A9CC4);
}
void start(ppu_context* c, Addr state, Addr handle, Addr target, double seconds)
{
    store32(state + (kTarget - kState), target);
    storeFloat(state + (kSeconds - kState), (float)seconds);
    StackFrame f(c, 16);
    c->gpr[3] = f.room();
    c->gpr[4] = state;
    callFunction(c, func_000AC170, 0x000A9970);
    for (uint32_t i = 0; i < 12; i += 4) store32(handle + i, load32(f.room() + i));
}

Addr roomOf(const Set& s) { return s_room + kRoom * (uint32_t)(&s - s_sets); }
Addr textureOf(const Set& s, int which) { return roomOf(s) + (which ? kSecond : 0); }

Set* find(Addr set)
{
    for (Set& s : s_sets) if (s.set == set) return &s;
    return 0;
}
/* the record of a set that takes its step; a set made anew at the place of an old one begins anew */
Set* record(ppu_context* c, Addr set)
{
    Set* s = find(set);
    if (s && load32(set + kGeneration) != 0xFFFFFFFF) return s;
    if (!s)
        for (Set& e : s_sets) if (!e.set || s_steps - e.stepped > 600) { s = &e; break; }
    if (!s) return 0;
    if (!s_room) {
        const uint64_t r3 = c->gpr[3], r4 = c->gpr[4], r5 = c->gpr[5], r11 = c->gpr[11];
        s_room = systemMemory(c, 0x100000, false);
        c->gpr[3] = r3; c->gpr[4] = r4; c->gpr[5] = r5; c->gpr[11] = r11;
        if (!s_room) { s_mode = 0; fprintf(stderr, "[water] no memory: the game's way\n"); return 0; }
    }
    memset((void*)s, 0, sizeof *s);
    s->set = set;
    return s;
}

/* moves the waves on. `here`: into the game's texture, for this picture; else into our own memory, for up to 1/30 s ahead */
void move(ppu_context* c, Addr d, Set& s, Addr place, bool here)
{
    const Addr state = s.set + kState, handle = s.set + kHandle;
    wait(c, d, handle);                                          /* (nobody drew it, so nobody waited) */
    const double seconds = water_ask(&s.clock, !here);
    here = here || !(s.clock.ahead > 0.0);
    if (!here) {
        if (s.inPlace) {                                         /* what is shown now is where the next ones begin */
            memcpy(vm_base + textureOf(s, s.newest), vm_base + place, kTexels);
            storedPages(textureOf(s, s.newest), kTexels);
        }
        s.newest ^= 1;
        if (s_mode == 2) { memcpy(vm_base + roomOf(s) + kCheckState, vm_base + state, kStateBytes); s.checked = 0.0; }
    }
    start(c, state, handle, here ? place : textureOf(s, s.newest), seconds);
    s.inPlace = here;
    s.ready = true;
    s_count.jobs++;
}

void compare(ppu_context* c, Addr d, Set& s, Addr place)
{
    const Addr room = roomOf(s), texture = room + kCheckTexture;
    const double at = s.clock.span - s.clock.ahead;
    store32(room + kCheckHandle + 4, 0);
    start(c, room + kCheckState, room + kCheckHandle, texture, at - s.checked);
    s.checked = at;
    wait(c, d, room + kCheckHandle);
    uint32_t worst = 0;
    uint64_t sum = 0;
    for (uint32_t i = 0; i < 64 * 64 * 4; i += 2) {
        const int off = abs((int)load16(place + i) - (int)load16(texture + i));
        if ((uint32_t)off > worst) worst = (uint32_t)off;
        sum += (uint32_t)off;
    }
    if (worst > s_count.worst) s_count.worst = worst;
    s_count.sum += (double)sum / (64 * 64 * 2);
    s_count.compared++;
}

void tell()
{
    if (s_count.steps - s_count.told < 6000) return;
    s_count.told = s_count.steps;
    fprintf(stderr, "[water] %llu steps of sets of waves: %llu jobs (%llu of them at once, water came into sight), %llu textures in between, %llu steps for water in no view, %llu the game's way\n",
            (unsigned long long)s_count.steps, (unsigned long long)s_count.jobs, (unsigned long long)s_count.atOnce, (unsigned long long)s_count.mixed,
            (unsigned long long)s_count.unseen, (unsigned long long)s_count.old);
    if (s_count.compared)
        fprintf(stderr, "[water] CHECK: %llu textures in between against the game's: %.1f of 65536 off on average, %u at most\n",
                (unsigned long long)s_count.compared, s_count.sum / (double)s_count.compared, s_count.worst);
}

/* ---- 0xA98C8 (r3 a set of waves): its step, once a picture ---- */
void step(ppu_context* c, ppu_hook_body body)
{
    const Addr set = argInt(c, 3), d = data(c);
    const Addr place = s_mode && mainThread(c) ? pixels(d, set) : 0;
    Set* const s = place && !(place & 15) ? record(c, set) : 0;      /* (the job wants the texture on 16 bytes) */
    s_count.steps++;
    tell();
    if (!s) { s_count.old++; runBody(c, body); return; }
    const double seconds = loadFloat(load32(d + kClockAt) + 8);
    returnAddr(c, set);                                          /* (the game's version ends with a pointer in r3) */
    s->stepped = ++s_steps;
    s->given = false;
    s->unseen += seconds;
    s->steps++;
    water_goes_on(&s->clock, seconds);
    if (UNLIKELY(!s->ready)) s->clock.ahead = seconds > 0.0 ? -seconds : -1.0 / 1440.0;
    if (!water_is_due(&s->clock)) return;
    if (s->ready && !s_elsewhere && s->steps > 2 && s->unseen > 0.25) { s_count.unseen++; return; }
    move(c, d, *s, place, !s->ready || s_elsewhere);
    returnAddr(c, set);
}

/* ---- 0xAA108 (r3 a material, r4 a part): a piece of water is about to be drawn ---- */
void drawn(ppu_context* c, ppu_hook_body body)
{
    const uint64_t r3 = c->gpr[3], r4 = c->gpr[4], lr = c->lr;
    if ((int32_t)load32((Addr)r3 + 864) >= 0) {
        const Addr thing = load32(load32(load32((Addr)r4) + 4) + 4);
        Set* const s = find(load32(thing + 0x130));
        if (s && s->ready && !s->given) {
            if (UNLIKELY(!mainThread(c))) s_elsewhere = true;
            else {
                const Addr d = data(c), place = pixels(d, s->set), handle = s->set + kHandle;
                s->given = true;
                s->unseen = 0.0;
                s->steps = 0;
                if (UNLIKELY(water_is_due(&s->clock))) {
                    move(c, d, *s, place, true);
                    s_count.atOnce++;
                }
                wait(c, d, handle);
                if (!s->inPlace) {
                    water_mix(vm_base + place, vm_base + textureOf(*s, s->newest ^ 1), vm_base + textureOf(*s, s->newest), water_place(&s->clock), kTexels);
                    storedPages(place, kTexels);
                    s_count.mixed++;
                    if (UNLIKELY(s_mode == 2)) compare(c, d, *s, place);
                }
            }
            c->gpr[3] = r3;
            c->gpr[4] = r4;
            c->lr = lr;
        }
    }
    runBody(c, body);
}

__attribute__((constructor)) void install()
{
    const char *e = getenv("PS3_PC_WATER"), *check = getenv("PS3_PC_MAIN1_CHECK");
    s_mode = !e || !*e ? 1 : *e == '0' ? 0 : *e == '2' ? 2 : 1;
    if (!s_mode || (check && *check && *check != '0')) { s_mode = 0; return; }
    ppu_hook_set(0x000A98C8, step);
    ppu_hook_set(0x000AA108, drawn);
    fprintf(stderr, "[water] waves 30 times a second, textures in between, none for water that nobody sees%s\n", s_mode == 2 ? "; each one is compared" : "");
}

}   /* namespace */
}   /* namespace game */
