/*
 * The volume of the music, the voices and the effects (F2 > Audio and language). The game has none of its own.
 *
 *   PS3_MUSIC_VOLUME, PS3_VOICE_VOLUME, PS3_EFFECTS_VOLUME    percent of the game's own, 0 .. 100; 100 when not set
 *   PS3_PC_SOUND_VOLUMES=0                                    leaves all of this out: no hook, no rows in the menu
 *
 * Its sound driver mixes 32 groups and a master. func_00287F90 keeps the volume the game wants for a group in a table of its own
 * (fades and pauses read it back there) and hands it to the driver with func_00501C80 (r3 the group, f1 0 .. 1). The player's part
 * is multiplied in at that last step only, so the game never sees it. When the player changes one, the groups' last volumes are
 * handed over again: a call each, once.
 *
 * The groups: 0 effects, 1 music, 2 dialogue, 3 .. 21 more effects and vehicles, 22 the voices in the hero's head, 23 and 24 the
 * duckers (what sounds there turns others down: left alone), 25 .. 30 free ones, 31 not the driver's, 32 the master (left alone:
 * the menu's Master volume is the PC's side of the sound).
 */
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "ps3emu/ps3_edition.h"
#include "ppu_recomp.h"
#include "ps3emu/ppu_hooks.h"
#include "ps3emu/ps3_settings.h"
#include "player_options.h"

namespace {

const uint32_t kGroupVolume = EA(0x00501C80);
enum { GROUPS = 31 };
enum { MUSIC, VOICE, EFFECTS, PARTS };

struct { const char* variable; std::atomic<int> percent; } s_part[PARTS] =
    { { "PS3_MUSIC_VOLUME", { 100 } }, { "PS3_VOICE_VOLUME", { 100 } }, { "PS3_EFFECTS_VOLUME", { 100 } } };
std::atomic<bool> s_changed;
std::atomic<uint64_t> s_wanted[GROUPS];                  /* what the game gave a group last: bit 32 and a float; 0 = nothing yet */

int part_of(uint32_t group)
{
    if (group == 1) return MUSIC;
    if (group == 2 || group == 22) return VOICE;
    return group >= GROUPS || group == 23 || group == 24 ? -1 : EFFECTS;
}

/* any thread of the game's */
void group_volume(ppu_context* ctx, ppu_hook_body body)
{
    const uint32_t group = (uint32_t)ctx->gpr[3];
    const int part = part_of(group);
    if (part >= 0) {
        const float v = (float)ctx->fpr[1];
        uint32_t bits;
        memcpy(&bits, &v, 4);
        s_wanted[group].store(1ull << 32 | bits, std::memory_order_relaxed);
        const int percent = s_part[part].percent.load(std::memory_order_relaxed);
        if (percent != 100) ctx->fpr[1] = (double)(v * (float)percent * 0.01f);
    }
    ppu_hook_call(ctx, body);
}

/* the menu's thread, and init */
int take(int part, const char* value)
{
    char* end;
    const long n = strtol(value, &end, 10);
    const int percent = end == value ? 100 : n < 0 ? 0 : n > 100 ? 100 : (int)n;       /* "": not set */
    if (s_part[part].percent.exchange(percent) != percent) s_changed.store(true, std::memory_order_release);
    return 1;
}
template <int PART> int take_part(const char* value) { return take(PART, value); }

}   /* namespace */

extern "C" void ps3_indirect_call_to(ppu_context* ctx, uint32_t target);

void sound_volumes_frame(ppu_context* ctx)
{
    if (!s_changed.load(std::memory_order_relaxed) || !s_changed.exchange(false, std::memory_order_acquire)) return;
    const ppu_context keep = *ctx;
    for (uint32_t g = 0; g < GROUPS; g++) {
        const uint64_t w = s_wanted[g].load(std::memory_order_relaxed);
        if (!w) continue;                                /* the driver has not started, or a group we leave alone */
        const uint32_t bits = (uint32_t)w;
        float v;
        memcpy(&v, &bits, 4);
        ctx->gpr[2] = GAME_TOC;
        ctx->gpr[3] = g;
        ctx->fpr[1] = v;
        ps3_indirect_call_to(ctx, kGroupVolume);         /* through the hook above */
        *ctx = keep;
    }
}

void sound_volumes_init(void)
{
    const char* on = getenv("PS3_PC_SOUND_VOLUMES");
    if (on && on[0] == '0' && !on[1]) { fprintf(stderr, "[volumes] off (PS3_PC_SOUND_VOLUMES=0)\n"); return; }
    if (!ppu_hook_exists(kGroupVolume)) {
        fprintf(stderr, "[volumes] off: this game module has no hook at %08X (titles/BCUS98119.hooks.txt); no rows in the menu\n", kGroupVolume);
        return;
    }
    static const ps3_setting_fn takes[PARTS] = { take_part<MUSIC>, take_part<VOICE>, take_part<EFFECTS> };
    for (int i = 0; i < PARTS; i++) {
        const char* e = getenv(s_part[i].variable);
        if (e && *e) take(i, e);
        ps3_setting_register(s_part[i].variable, takes[i]);
    }
    ppu_hook_set(kGroupVolume, group_volume);
    fprintf(stderr, "[volumes] music %d%%, voices %d%%, effects %d%% of the game's own\n", s_part[MUSIC].percent.load(),
            s_part[VOICE].percent.load(), s_part[EFFECTS].percent.load());
}
