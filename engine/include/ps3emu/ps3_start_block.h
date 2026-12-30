/* ps3_start_block.h -- the first lines of the log: which port, which game, which PC, which settings. One fact a line, all with "[port]":
 * a log that somebody sends in says by itself what it is about. The graphics card's lines follow once it is chosen (vk_start_lines.inc). */
#ifndef PS3EMU_PS3_START_BLOCK_H
#define PS3EMU_PS3_START_BLOCK_H
#ifdef __cplusplus
extern "C" {
#endif

typedef struct ps3_start_facts {
    const char* version;                /* the port's */
    const char* title_id;               /* the game this build was made for; "" = not known */
    const char* edition;                /* "US disc 1.00" */
    const char* program;                /* its program's hash */
    const char* what;                   /* NULL = the game; else what this start is for ("only the shaders are made") */
} ps3_start_facts;

/* All of it but the settings. Nothing the second time, also when the program has started itself again in the same process (Linux). */
void ps3_start_block(const ps3_start_facts* f);
/* The settings that are not the port's own, once the settings file is read: every PS3... variable that is set, but for what the
 * launcher sets at each start. Folders and names of devices are left out. */
void ps3_start_block_settings(void);

#ifdef __cplusplus
}
#endif
#endif
