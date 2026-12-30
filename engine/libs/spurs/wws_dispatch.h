/* wws_dispatch.h -- the job manager's SPU side on PC threads (wws_dispatch.c), as the import call sees it. */
#ifndef WWS_DISPATCH_H
#define WWS_DISPATCH_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct ppu_context;

/* 0 = off (PS3_NATIVE_JOBS is not 1, or the title has its own runner); -1 = not decided before the first SPURS call */
extern int g_wws_dispatch;

/* Called by every import call while g_wws_dispatch is not 0. 0 = not its business, 1 = answered, 2 = run the library's
 * function and then wws_dispatch_after with the arguments r3, r4, r5 the call came with. */
int  wws_dispatch_import(uint32_t nid, struct ppu_context* c);
void wws_dispatch_after(uint32_t nid, uint32_t spurs, uint32_t wid, uint32_t info);

#ifdef __cplusplus
}
#endif

#endif /* WWS_DISPATCH_H */
