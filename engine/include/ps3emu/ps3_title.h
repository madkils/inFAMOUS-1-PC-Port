/* Which game the engine is built for.
 *
 * The engine carries systems that know one game: hook addresses, job modules by number, guest addresses. All of them
 * are inFAMOUS 2's. A build for another game defines PS3_TITLE_INF2=0: none of those systems is installed and none of
 * those addresses is read. What the other game gets instead is attached by content (a module's hash), never by number.
 * The default is inFAMOUS 2, so its port builds as before. */
#ifndef PS3EMU_PS3_TITLE_H
#define PS3EMU_PS3_TITLE_H

#ifndef PS3_TITLE_INF2
#define PS3_TITLE_INF2 1
#endif

/* the player's own files: settings, mods */
#if PS3_TITLE_INF2
#define PS3_TITLE_NAME "inFAMOUS 2"               /* the game's own name */
#define PS3_TITLE_DIR_WIN "inFAMOUS2-port"
#define PS3_TITLE_DIR_XDG "infamous2-port"
#define PS3_TITLE_PORT "inFAMOUS 2 port"          /* its name in windows and messages */
#else
#define PS3_TITLE_NAME "inFAMOUS"
#define PS3_TITLE_DIR_WIN "inFAMOUS-port"
#define PS3_TITLE_DIR_XDG "infamous-port"
#define PS3_TITLE_PORT "inFAMOUS port"
#endif

#endif
