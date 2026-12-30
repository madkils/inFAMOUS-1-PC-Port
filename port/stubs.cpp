/* What this game needs at start that no other does. Its numbers come from title_values.h, which tools/rebuild.py writes
 * from titles/<id>.json; where the module lies in the program, from the edition (ps3_edition.h). */
#include <cstdint>
#include "ps3emu/ps3_edition.h"
#include "title_values.h"

#define PM_EA EA(0x0069CD80)            /* TITLE_PM_EA, which every edition has somewhere else (tools/rebuild.py: is it the same number?) */

#include "../engine/libs/spurs/wws_native.h"

extern "C" void spu_overlay_register_region_at(uint32_t content_ea, uint32_t lsa, uint32_t span, int image_id);

/* The SPURS job policy module: a raw SPU blob that the SPURS kernel copies to local store 0xA00. It is translated from a
 * wrapped copy, which nothing finds by content, so its region is registered here. */
extern "C" void ps3_load_prx_modules(void)
{
    spu_overlay_register_region_at(PM_EA, TITLE_PM_LS, TITLE_PM_SIZE, TITLE_PM_IMAGE);
}

/* Where this game's build of that module keeps what the native job runner and the job replay need. Set before main: the
 * replay runs without the call above. */
__attribute__((constructor)) static void set_job_manager_layout(void)
{
    static const wws_pm_layout layout = {
        PM_EA, TITLE_PM_SIZE, TITLE_PM_IMAGE, TITLE_PM_JOB_RETURN, TITLE_PM_EXECUTOR, TITLE_PM_API,
        TITLE_PM_DEP_KICK_ZERO, TITLE_PM_FNV
    };
    wws_pm_layout_set(&layout);
}
