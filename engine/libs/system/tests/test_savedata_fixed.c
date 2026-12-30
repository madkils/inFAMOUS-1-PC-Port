/* gcc -std=gnu17 -I include libs/system/tests/test_savedata_fixed.c -o t.exe && t.exe */
#define T_QUICK
#include "savedata_test.h"
#include "../cellSaveData.c"
#undef NDEBUG
#include <assert.h>
#define SAVEDATA_TEST_STUBS
#include "savedata_test.h"


static unsigned fixed_calls, stat_calls;
static int mode;
static void guest_callback(u32 opd, u64 cb, u64 get, u64 set,
                           u64 a, u64 b, u64 c, u64 d, u64 e)
{
    assert(!a && !b && !c && !d && !e);
    assert(cb >= 0x100000 && cb < 0x120000);
    assert(vm_read32(cb) == 0); /* SDK OK_NEXT is zero */
    assert(vm_read32(cb + 16) == 0xCAFE);
    if (opd == 0x800) {
        fixed_calls++;
        assert(vm_read32(get) == 2 && vm_read32(get + 4) == 1);
        u32 list = vm_read32(get + 8);
        assert(list >= 0x100000 && list < 0x120000);
        assert(strncmp((char*)vm_base + list, "TEST", 4) == 0);
        assert(vm_base[get + 3] == 2); /* big-endian field, not host struct */
        for (u32 i = 12; i < 0x4C; i++) assert(vm_base[get + i] == 0);
        if (mode == 4) { vm_write32(cb, 2); return; } /* OK_LAST_NOCONFIRM */
        if (mode == 1) { vm_write32(cb, 1); return; } /* OK_LAST */
        if (mode == 2) { vm_write32(cb, (u32)-4); return; }
        if (mode == 3) return; /* No selected directory is invalid. */
        vm_write32(set, list); /* Name lives in scratch that funcStat reuses. */
        vm_write32(set + 8, 1);
    } else {
        assert(opd == 0x900); stat_calls++;
        assert(vm_read32(get + 4) == 0); /* existing directory */
        assert(strncmp((char*)vm_base + get + 32, "TEST", 4) == 0);
        for (u32 i = 1640; i < 1704; i++) assert(vm_base[get + i] == 0);
        vm_write32(cb, 1); /* Finish without a file operation. */
    }
}
int main(void)
{
    const char* root = t_folder("savedata-fixed"); strcpy(s_save_root, root);
    char path[1024];
    snprintf(path, sizeof(path), "%s/TEST00001", root); assert(HOST_MKDIR(path) == 0);
    snprintf(path, sizeof(path), "%s/TEST00002", root); assert(HOST_MKDIR(path) == 0);

    /* A savedata directory is only a SAVE once it has a PARAM.SFO -- firmware
     * writes one into every save, and cellSaveData now uses its presence to
     * decide isNewData (an empty directory is a half-made one, not a save).
     * Give the fixtures theirs, or the "existing directory" assertion in
     * guest_callback is checking a directory that now reports isNewData=1. */
    static const unsigned char psf_magic[4] = { 0, 'P', 'S', 'F' };
    for (int n = 1; n <= 2; n++) {
        snprintf(path, sizeof(path), "%s/TEST0000%d/PARAM.SFO", root, n);
        FILE* f = fopen(path, "wb"); assert(f);
        assert(fwrite(psf_magic, 1, sizeof psf_magic, f) == sizeof psf_magic);
        fclose(f);
    }
    vm_base = calloc(1, 0x200000); assert(vm_base);
    assert(cellSaveData_set_scratch_region(0x100000, 0x20000) == CELL_OK);
    assert(cellSaveData_set_scratch_region(0x100001, 0x20000) == CELL_SAVEDATA_ERROR_PARAM);
    assert(cellSaveData_set_scratch_region(0xFFFF0000, 0x20000) == CELL_SAVEDATA_ERROR_PARAM);
    strcpy((char*)vm_base + 0x300, "TEST");
    vm_write32(0x108, 0x300); vm_write32(0x200, 1);
    g_ps3_guest_caller = guest_callback;
    assert(cellSaveDataFixedLoad2(0, (void*)0x100, (void*)0x200, (void*)0x800,
                                (void*)0x900, NULL, 0, (void*)0xCAFE) == CELL_OK);
    assert(fixed_calls == 1 && stat_calls == 1);
    mode = 1;
    assert(cellSaveDataFixedSave2(0, (void*)0x100, (void*)0x200, (void*)0x800,
                                (void*)0x900, NULL, 0, (void*)0xCAFE) == CELL_OK);
    assert(fixed_calls == 2 && stat_calls == 1);
    mode = 2;
    assert(cellSaveDataFixedLoad2(0, (void*)0x100, (void*)0x200, (void*)0x800,
                                (void*)0x900, NULL, 0, (void*)0xCAFE) == CELL_SAVEDATA_ERROR_CBRESULT);
    assert(fixed_calls == 3 && stat_calls == 1);
    mode = 3;
    assert(cellSaveDataFixedLoad2(0, (void*)0x100, (void*)0x200, (void*)0x800,
                                (void*)0x900, NULL, 0, (void*)0xCAFE) == CELL_SAVEDATA_ERROR_PARAM);
    g_ps3_guest_caller = NULL;
    assert(cellSaveDataFixedLoad2(0, (void*)0x100, (void*)0x200, (void*)0x800,
                                (void*)0x900, NULL, 0, (void*)0xCAFE) == CELL_SAVEDATA_ERROR_INTERNAL);
    assert(fixed_calls == 4 && stat_calls == 1);
    g_ps3_guest_caller = guest_callback;
    ppu_context ctx = {0};
    ctx.gpr[1] = 0x400;
    ctx.gpr[3] = 0; ctx.gpr[4] = 0;
    ctx.gpr[5] = 0x100; ctx.gpr[6] = 0x200;
    ctx.gpr[7] = 0x800; ctx.gpr[8] = 0x900;
    vm_write64(0x400 + 112, 0xCAFE);
    ctx.gpr[8] = 0;
    mode = 1; /* Enumeration-only: fixed callback can finish without stat/file. */
    ps3_savedata_list_auto_load(&ctx);
    assert(ctx.gpr[3] == CELL_OK && fixed_calls == 5 && stat_calls == 1);
    mode = 4;
    ps3_savedata_list_auto_load(&ctx);
    assert(ctx.gpr[3] == CELL_OK && fixed_calls == 6 && stat_calls == 1);
    ctx.gpr[8] = 0x900;
    mode = 0;
    ps3_savedata_list_auto_load(&ctx);
    assert(ctx.gpr[3] == CELL_OK && fixed_calls == 7 && stat_calls == 2);
    assert(cellSaveDataListAutoLoad(0, 3, (void*)0x100, (void*)0x200,
           (void*)0x800, (void*)0x900, NULL, 0, (void*)0xCAFE) == CELL_SAVEDATA_ERROR_PARAM);
    t_folder_gone(); free(vm_base);
    puts("Fixed save/load guest callback ABI and completion checks passed");
}
