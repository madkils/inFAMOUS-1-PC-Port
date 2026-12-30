/*
 * Where the scene ends and the HUD begins.
 *
 * The game draws the 3D picture into its own targets and puts it together in one full-screen pass (0xBCAB8, called from 0xBE968):
 * the scene, the particles from their 512x288 target, the glow, the grain, into the target under all the ones it pushed (see
 * docs/RESOLUTION.md). Everything drawn there afterwards is the HUD, the text and the menus. The engine finds that pass by its pixel
 * program and
 *
 *   - smooths and sharpens the picture there, so the HUD and the text stay as the game drew them;
 *   - with an upscaler or the dynamic resolution: enlarges the picture there, and the HUD is drawn at the window's size.
 *
 * There is one such program: both lists of pipelines have no other one with the vertex program 2e593242163deab5.
 * A frame without the pass (movies, menus, loading) is only fitted to the window.
 *
 *   PS3_PC_COMPOSITE=0   the engine is not told: smoothing over the finished frame, HUD included; no upscaler, no dynamic resolution
 *
 * The engine's other fact, the camera for motion vectors, comes from camera_view.cpp.
 */
#include <cstdio>
#include <cstdlib>

#include "ps3emu/ps3_settings.h"

namespace {
constexpr char COMPOSITE[] = "56b69a2acc7664b4";      /* the structural hash of its pixel program */
}

/* before the backend starts, with and without --prepare-shaders */
void picture_init(void)
{
    const char* off = getenv("PS3_PC_COMPOSITE");
    const char* set = getenv("PS3_ASPECT_HUD_AFTER");
    const bool told = !(off && *off == '0');
    if (told && !(set && *set)) ps3_setting_setenv("PS3_ASPECT_HUD_AFTER", COMPOSITE);
    fprintf(stderr, "[picture] the end of the scene (PS3_PC_COMPOSITE): %s\n",
            told ? "known, the HUD is drawn after the smoothing and any upscaling" : "off, the whole frame is smoothed");
}
