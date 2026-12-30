# Shader and pipeline recipes

`pipelines.rcp` and `shaders.xrc` list every graphics pipeline that test runs of this port have drawn with: render state,
and the game's vertex and fragment programs by hash. They hold no shader and nothing of the game.

At the title the port reads the programs from the player's own copy (`all_shaders.xpp`), makes the shaders the recipes name and
builds their pipelines, so the first look at a place does not wait for them. `PS3RECOMP_VK_PIPE_SHIPPED=0` leaves these lists out.

To add what new runs have seen (other places, other settings, another make of graphics card):

    set PS3_VK_RECIPES_OUT=<folder>        on a run that starts with the cache of those runs; one folder per setting
    python -I tools/recipes_merge.py --out assets/pipelines --ship --ship-add <folder> [<folder> ...]
    python -I tools/recipes_check.py
