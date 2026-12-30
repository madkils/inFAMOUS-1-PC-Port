/* env_once.h -- is an environment variable set? Looked up at the first question of each place that asks, then only a number is read.
 *
 * getenv walks through the whole environment (some hundred names once the settings are in it) under a lock of the C library. In a
 * function that runs for every event, read or picture that is more work than the function's own. For switches that are read once: what a
 * menu changes while the game runs is not for this. */
#ifndef PS3EMU_ENV_ONCE_H
#define PS3EMU_ENV_ONCE_H
#include <stdlib.h>
#define PS3_ENV_SET(name) __extension__({                                                                      \
    static int s_env_known;                             /* 0: not asked yet, 1: not set, 2: set */             \
    int env_known_ = __atomic_load_n(&s_env_known, __ATOMIC_RELAXED);                                          \
    if (__builtin_expect(!env_known_, 0)) {                                                                    \
        env_known_ = getenv(name) ? 2 : 1;                                                                     \
        __atomic_store_n(&s_env_known, env_known_, __ATOMIC_RELAXED);                                          \
    }                                                                                                          \
    env_known_ == 2; })
#endif
