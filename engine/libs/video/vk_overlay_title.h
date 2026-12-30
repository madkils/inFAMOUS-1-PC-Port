/* vk_overlay_title.h -- what the F2 menu is in this game: which of its pages and rows there are, and the few names, lists and
 * texts that differ. The menu's code (vk_overlay.cpp kGroups, vk_overlay_menu.inc) is the same for every game and has all rows; a
 * game's file says which of them do nothing there:
 *
 *   inf2_menu.h   inFAMOUS 2: the menu was made for it, every row is there
 *   inf1_menu.h   inFAMOUS
 *
 * A row that is off is in no group, its keys do nothing, the Quality presets and the automatic choice leave its setting alone,
 * and menu_census does not miss it. A heading or a group with nothing left goes too. A new row is there in both games until a
 * file says otherwise. */
#ifndef VK_OVERLAY_TITLE_H
#define VK_OVERLAY_TITLE_H
#include "../../include/ps3emu/ps3_title.h"
#include <string.h>

/* Pages by number, as in kGroups: 0 Display, 1 Graphics, 2 Audio, 3 Controls, 4 HUD, 5 Lighting, 6 Effects, 7 Mods, 8 Update,
 * 9 Trophies, 10 Cheats, 11 About; 12 is the debug tool (F4). A row is "<page>:<id>", a whole page "<page>:*". */
struct MenuOff { int page; const char* id; const char* why; };
struct MenuGroupName { const char* key; const char* name; };
struct MenuLang { const char* name; const char* brief; };     /* kLang's name; what the rows call it here */
struct MenuEdition { const char* id; const MenuLang* text; };  /* a title ID, and the languages of that edition */

struct MenuTitle {
    const MenuOff* off;                 /* ends with a NULL id */
    const MenuGroupName* names;         /* groups that are called something else here, by key; ends with a NULL key; NULL = none */
    const MenuLang* text;               /* the languages the game can show, the first is what it shows for any other; ends with a NULL name;
                                         * NULL = the disc's files say it */
    const MenuEdition* editions;        /* the editions with other ones; ends with a NULL id; NULL = none */
    const MenuLang* voice;              /* the ones it speaks */
    const char* menu_lang;              /* what the Menu language row says of Automatic */
    const char* url;                    /* the project's page */
    const char* start;                  /* what the player starts the game with */
    const char* preset;                 /* the Quality preset row's line, and what the card says of each level: */
    const char* level[6];               /* Low, Medium, High, Ultra, Custom, Auto */
};

#ifdef PS3_EDITION_TABLE
extern "C" const MenuLang* ps3_edition_languages(void);
#endif
#if PS3_TITLE_INF2
#include "inf2_menu.h"
#else
#include "inf1_menu.h"
#endif

/* Is this edition one whose languages are written down here? */
static inline bool menu_listed(const char* title_id)
{
    for (const MenuEdition* e = kMenuTitle.editions; e && e->id; e++) if (!strcmp(e->id, title_id)) return true;
    return false;
}
/* The languages of the player's edition */
static inline const MenuLang* menu_text(const char* title_id)
{
    for (const MenuEdition* e = kMenuTitle.editions; e && e->id; e++) if (!strcmp(e->id, title_id)) return e->text;
#ifdef PS3_EDITION_TABLE                /* an edition that is not in that list: what Setup found in its program (port/edition.cpp) */
    if (const MenuLang* its = ps3_edition_languages()) return its;
#endif
    return kMenuTitle.text;
}
/* Is this row (or, with "*", this whole page) not there? */
static inline bool menu_off(int page, const char* id)
{
    for (const MenuOff* o = kMenuTitle.off; o->id; o++)
        if (o->page == page && (!strcmp(o->id, "*") || !strcmp(o->id, id))) return true;
    return false;
}
/* The same for who knows a row only by its id (kAuto) */
static inline bool menu_off(const char* id)
{
    for (const MenuOff* o = kMenuTitle.off; o->id; o++) if (!strcmp(o->id, id)) return true;
    return false;
}
static inline const char* menu_group_name(const char* key, const char* name)
{
    for (const MenuGroupName* n = kMenuTitle.names; n && n->key; n++) if (!strcmp(n->key, key)) return n->name;
    return name;
}
#endif
