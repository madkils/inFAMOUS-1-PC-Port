/* ps3_problems.h -- what went wrong in this run, gathered by kind, so that a log says it in one place.
 *
 *     ps3_problem("shader", "%s: %s", which, first_line);          any thread
 *
 * The first three of a kind go to the log at once as "[problem] kind: text"; all the others are only counted (one atomic add, no
 * lock, no allocation). ps3_problems_print writes the sum: "[problems] none", or a line a kind with how often, when first, when
 * last and the first text. It comes at the end of the run (ps3_problems_start), in the report of a crash, and once a minute when
 * something new was added (ps3_play_line.c).
 *
 * `kind`: a short name in plain words, the same string for the same trouble (at most 31 letters; 40 kinds, the rest are "other").
 * What belongs here is what a player may notice or what will be asked for: not a way round that the port takes on purpose.
 * The text goes into logs that people send in: no folders (ps3_problem_file), no names of people or devices. */
#ifndef PS3EMU_PS3_PROBLEMS_H
#define PS3EMU_PS3_PROBLEMS_H

#ifdef __cplusplus
extern "C" {
#endif

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 2, 3)))
#endif
void ps3_problem(const char* kind, const char* fmt, ...);

void ps3_problems_start(void);                  /* first thing in main: the times count from here, the sum comes at the end of the run */
void ps3_problems_print(void);                  /* the sum, now */
void ps3_problems_minute(void);                 /* the sum, if there is something new since the last one */
int  ps3_problems_text(char* to, int size);     /* the sum as text; takes no lock and waits for nobody (a crash). Returns its length */
unsigned long long ps3_problems_count(void);    /* all kinds together */
double ps3_problems_seconds(void);              /* since ps3_problems_start */

/* a file's name without its folders */
static inline const char* ps3_problem_file(const char* path)
{
    const char* name = path ? path : "";
    for (const char* p = name; *p; p++) if (*p == '/' || *p == '\\') name = p + 1;
    return name;
}

#ifdef __cplusplus
}
#endif
#endif
