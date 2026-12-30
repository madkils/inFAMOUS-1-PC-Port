/*
 * inf1_controls.h -- the first inFAMOUS' keys and mouse buttons as built in, and what each PS3 control does in it (the menu's list).
 * pad_input_map.h and pad_remap.h take them instead of the second game's when the engine is built for this one (PS3_TITLE_INF2=0).
 *
 * What a control does comes from the game's own help texts (the button pictures in them are letters of its font, U+F080..F094) and from
 * the picture each of those letters has:
 *
 *   control      on foot                                        while aiming (L1 held)     keys              mouse
 *   Left stick   move, steer the Lightning Storm (tilt)                                    W A S D
 *   Right stick  look; map: zoom                                                           I J K L           moving it
 *   Cross        jump; map: waypoint                            Shockwave                  Space, Enter
 *   Circle       roll, take cover, drop; R1 held: restrain      -                          Left Shift, Ctrl
 *   Square       melee, in the air Thunder Drop; R1 held: leech Shock Grenade              F, G
 *   Triangle     use, disable; R1 held: heal                    Megawatt Hammer            E
 *   L1           aim (hold)                                                                Z                 right
 *   R1           lock on to somebody near, glide in the air     Lightning Bolt             C                 left
 *   L2           drain (hold): energy and health                                           Q                 forward
 *   R2           Polarity Wall (hold)                           Arc Lightning, Overload    R                 back
 *   L3           Radar Pulse                                                               V
 *   R3                                                          the other shoulder         X                 middle
 *   D-pad        up: Precision (hold, R1 shoots), right: Gigawatt Blades, down: Lightning Storm (hold), left: Karmic Overload
 *                                                               1 2 3 4 = clockwise from the top, and the arrow keys
 *   START        pause and the powers                                                      Esc
 *   SELECT       map, telephone                                                            M, Tab
 *
 * Why so: aiming and shooting are where every shooter has them, E is "use" and G the grenade (aiming, as the game wants it), what is held
 * for long (drain, wall) lies beside the moving hand or on the thumb. The wheel has nothing: every D-pad power here is one that is held or
 * costs energy, so a notch turned by accident must not start one. Enter is Cross for the menus.
 */
#ifndef PS3RECOMP_INF1_CONTROLS_H
#define PS3RECOMP_INF1_CONTROLS_H

/* {control, macOS key code} */
#define INF1_KEYS \
    {PIM_LS_UP, 0x0D}, {PIM_LS_LEFT, 0x00}, {PIM_LS_DOWN, 0x01}, {PIM_LS_RIGHT, 0x02},   /* WASD */ \
    {PIM_RS_UP, 0x22}, {PIM_RS_LEFT, 0x26}, {PIM_RS_DOWN, 0x28}, {PIM_RS_RIGHT, 0x25},   /* IJKL */ \
    {PIM_CROSS, 0x31}, {PIM_CROSS, 0x24}, {PIM_CROSS, 0x4C},    /* Space; Enter (Return and the keypad's are one key) */ \
    {PIM_CIRCLE, 0x38}, {PIM_CIRCLE, 0x3B},                     /* Left Shift, Left Ctrl */ \
    {PIM_SQUARE, 0x03}, {PIM_SQUARE, 0x05},                     /* F, G */ \
    {PIM_TRIANGLE, 0x0E},                                       /* E */ \
    {PIM_L1, 0x06}, {PIM_R1, 0x08},                             /* Z, C */ \
    {PIM_L2, 0x0C}, {PIM_R2, 0x0F},                             /* Q, R */ \
    {PIM_L3, 0x09}, {PIM_R3, 0x07},                             /* V, X */ \
    {PIM_UP, 0x12}, {PIM_RIGHT, 0x13}, {PIM_DOWN, 0x14}, {PIM_LEFT, 0x15},   /* 1 2 3 4 */ \
    {PIM_UP, 0x7E}, {PIM_DOWN, 0x7D}, {PIM_LEFT, 0x7B}, {PIM_RIGHT, 0x7C},   /* arrows */ \
    {PIM_START, 0x35},                                          /* Escape */ \
    {PIM_SELECT, 0x2E}, {PIM_SELECT, 0x30},                     /* M, Tab */

/* {control, mouse bits}: left, right, middle, back (button 4), forward (button 5) */
#define INF1_MOUSE {PIM_R1, 1}, {PIM_L1, 2}, {PIM_R3, 4}, {PIM_R2, 8}, {PIM_L2, 16},

/* {control, its name, what it does}, in the menu's order; the port's own "first person" stays last: it is not in this game (PRM_N_ROWS) */
#define INF1_ROWS \
    { PIM_CROSS, "Cross", "Jump. Aiming: Shockwave" }, \
    { PIM_CIRCLE, "Circle", "Roll, take cover, drop" }, \
    { PIM_SQUARE, "Square", "Melee. Aiming: Shock Grenade" }, \
    { PIM_TRIANGLE, "Triangle", "Use, heal. Aiming: Megawatt Hammer" }, \
    { PIM_L1, "L1", "Aim" }, \
    { PIM_R1, "R1", "Shoot, lock on, glide" }, \
    { PIM_L2, "L2", "Drain energy" }, \
    { PIM_R2, "R2", "Polarity Wall. Aiming: Arc Lightning" }, \
    { PIM_L3, "L3", "Radar Pulse" }, \
    { PIM_R3, "R3", "Switch shoulder" }, \
    { PIM_START, "START", "Pause, powers" }, \
    { PIM_SELECT, "SELECT", "Map, phone" }, \
    { PIM_UP, "D-pad up", "Precision (hold)" }, \
    { PIM_RIGHT, "D-pad right", "Gigawatt Blades" }, \
    { PIM_DOWN, "D-pad down", "Lightning Storm (hold)" }, \
    { PIM_LEFT, "D-pad left", "Karmic Overload" }, \
    { PIM_LS_UP, "Left stick up", "Move forward" },     { PIM_LS_DOWN, "Left stick down", "Move back" }, \
    { PIM_LS_LEFT, "Left stick left", "Move left" },    { PIM_LS_RIGHT, "Left stick right", "Move right" }, \
    { PIM_RS_UP, "Right stick up", "Look up" },         { PIM_RS_DOWN, "Right stick down", "Look down" }, \
    { PIM_RS_LEFT, "Right stick left", "Look left" },   { PIM_RS_RIGHT, "Right stick right", "Look right" }, \
    { PIM_VIEW, "First person", "Not in this game" },

#endif
