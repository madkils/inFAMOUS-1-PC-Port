/* gcc -std=gnu17 -I include libs/system/tests/test_savedata_root.c -o t.exe && t.exe */
#define T_QUICK
#include "savedata_test.h"
#include "../cellSaveData.c"
#undef NDEBUG
#include <assert.h>
#define SAVEDATA_TEST_STUBS
#include "savedata_test.h"

static void set_root(const char* dir)
{
#ifdef _WIN32
    _putenv_s("PS3_GAMEDATA_ROOT", dir);
#else
    setenv("PS3_GAMEDATA_ROOT", dir, 1);
#endif
}
int main(void)
{
    const char* root = t_folder("gamedata-root");
    set_root(root);

    /* The env root replaces ./gamedata for the save path... */
    char path[1024], want[1100];
    build_save_path(path, sizeof(path), "TEST00000");
    snprintf(want, sizeof(want), "%s/dev_hdd0/home/00000001/savedata/TEST00000", root);
#ifdef _WIN32
    for (char* p = want; *p; p++) if (*p == '/') *p = '\\';
#endif
    assert(strcmp(path, want) == 0);

    /* ...and for the listing, which creates the tree and finds saves in it. */
    snprintf(want, sizeof(want), "%s/dev_hdd0/home/00000001/savedata", root);
    assert(enumerate_save_dirs("TEST", NULL, 0) == 0);
    assert(dir_exists(want));
    snprintf(path, sizeof(path), "%s/TEST00000", want);
    assert(HOST_MKDIR(path) == 0);
    CellSaveDataDirList list[2];
    assert(enumerate_save_dirs("TEST", list, 2) == 1);
    assert(strcmp(list[0].dirName, "TEST00000") == 0);

    /* Adopted once: a later change of the env does not move the saves. */
    set_root("/nonexistent");
    assert(enumerate_save_dirs("TEST", list, 2) == 1);

    t_folder_gone();
    puts("PS3_GAMEDATA_ROOT moves the save root and the listing follows it");
}
