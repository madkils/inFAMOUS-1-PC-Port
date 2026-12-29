/* inFamous 1 port: the module-side definition of g_spu_get_wide (ps3emu/ps3_module.h PS3_MODULE_HVARS).
 * In the inFAMOUS 2 build a native SPU rewrite that includes spu_dma.h supplies it (selectany); a module
 * built without the natives (PORT_SPU_NATIVES=0) had no definition and failed to link. -1 = not decided
 * yet (spu_dma.h reads PS3_SPU_GET_WIDE on first use). Weak/selectany, so a native that defines it too
 * still links. */
#if defined(_MSC_VER)
__declspec(selectany) int g_spu_get_wide = -1;
#else
__attribute__((weak)) int g_spu_get_wide = -1;
#endif
