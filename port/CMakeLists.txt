# The engine program. No translated code is in it: that is the game module (InfamousGame.dll), built on the player's PC
# from their own disc by tools/build_module.py. tools/rebuild.py calls both.
cmake_minimum_required(VERSION 3.20)
# The port's version: here and nowhere else. The program says it in its log and on F2 > About; the zips of a release are named by it.
project(InfamousRecomp VERSION 0.2.0 LANGUAGES C CXX DESCRIPTION "inFAMOUS for PC")

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(PS3RECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../engine" CACHE PATH "the engine")
set(TITLE_DIR "" CACHE PATH "where title_values.h is (work/port)")
get_filename_component(PS3RECOMP_DIR "${PS3RECOMP_DIR}" ABSOLUTE)
if(NOT EXISTS "${TITLE_DIR}/title_values.h")
    message(FATAL_ERROR "TITLE_DIR has no title_values.h: build with tools/rebuild.py")
endif()

# Not inFAMOUS 2: none of its hooks, native jobs or addresses (engine/include/ps3emu/ps3_title.h). For every file.
add_compile_definitions(PS3_TITLE_INF2=0)

# One program for every edition of the game: its addresses are in a table, filled from edition.txt at start
# (engine/include/ps3emu/ps3_edition.h). title_addresses.h is beside title_values.h.
add_compile_definitions(PS3_EDITION_TABLE=1)
include_directories("${TITLE_DIR}")

find_package(Python3 COMPONENTS Interpreter REQUIRED)

# The engine's own ppu_recomp.h: the processor state and the memory access, without any translated prototype.
set(ENGINE_PPU_HEADER_DIR "${CMAKE_CURRENT_BINARY_DIR}/engine_include")
set(ENGINE_PPU_HEADER "${ENGINE_PPU_HEADER_DIR}/ppu_recomp.h")
add_custom_command(
    OUTPUT "${ENGINE_PPU_HEADER}"
    COMMAND "${Python3_EXECUTABLE}" -I "${PS3RECOMP_DIR}/tools/ppu_engine_header.py" "${ENGINE_PPU_HEADER}"
    DEPENDS "${PS3RECOMP_DIR}/tools/ppu_engine_header.py" "${PS3RECOMP_DIR}/tools/ppu_lifter.py"
            "${PS3RECOMP_DIR}/tools/ppu_fastpath.py"
    COMMENT "Writing the engine's ppu_recomp.h" VERBATIM)
if(NOT EXISTS "${ENGINE_PPU_HEADER}")   # at configure time too: the first build's scan needs it
    execute_process(COMMAND "${Python3_EXECUTABLE}" -I "${PS3RECOMP_DIR}/tools/ppu_engine_header.py" "${ENGINE_PPU_HEADER}")
endif()

add_subdirectory("${PS3RECOMP_DIR}" "${CMAKE_BINARY_DIR}/ps3recomp_sdk" EXCLUDE_FROM_ALL)

# Firmware import -> the engine's function for it, read from the library sources.
set(HLE_NID_TABLE "${CMAKE_CURRENT_BINARY_DIR}/ppu_hle_nids.cpp")
file(GLOB HLE_LIB_SOURCES CONFIGURE_DEPENDS "${PS3RECOMP_DIR}/libs/*/*.c")
add_custom_command(
    OUTPUT "${HLE_NID_TABLE}"
    COMMAND "${Python3_EXECUTABLE}" "${PS3RECOMP_DIR}/tools/gen_hle_nids.py" --out "${HLE_NID_TABLE}" --all
    DEPENDS "${PS3RECOMP_DIR}/tools/gen_hle_nids.py" "${PS3RECOMP_DIR}/tools/nid_database.py" ${HLE_LIB_SOURCES}
    COMMENT "Generating the firmware import table" VERBATIM)

add_executable(${PROJECT_NAME}
    main.cpp
    stubs.cpp
    edition.cpp
    title_hooks.cpp
    frame_time.cpp
    mouse_camera.cpp
    spoons_probe.cpp
    texture_ahead.cpp
    picture.cpp
    camera_view.cpp
    wide_view.cpp
    sound_volumes.cpp
    game_options.cpp
    saves.cpp
    streets.cpp
    test_play.cpp
    test_story.cpp
    film_player.cpp
    census.cpp
    cheats.cpp
    "${PS3RECOMP_DIR}/runtime/ppu/ppu_loader.cpp"
    "${PS3RECOMP_DIR}/runtime/ppu/ppu_hle.cpp"
    "${PS3RECOMP_DIR}/runtime/ppu/ppu_fs.cpp"
    "${PS3RECOMP_DIR}/runtime/ppu/ppu_sysprx.cpp"
    "${HLE_NID_TABLE}"
    "${ENGINE_PPU_HEADER}")

if(MSVC)
    set_target_properties(${PROJECT_NAME} PROPERTIES WIN32_EXECUTABLE TRUE)   # no console window
    target_link_options(${PROJECT_NAME} PRIVATE /ENTRY:mainCRTStartup)
    target_compile_options(${PROJECT_NAME} PRIVATE "/FI${PS3RECOMP_DIR}/runtime/module/ps3_module_vars.h")
else()
    target_compile_options(${PROJECT_NAME} PRIVATE -include "${PS3RECOMP_DIR}/runtime/module/ps3_module_vars.h")
    target_link_options(${PROJECT_NAME} PRIVATE -rdynamic)   # the game module binds the engine's functions
    target_link_libraries(${PROJECT_NAME} PRIVATE ${CMAKE_DL_LIBS})
endif()

target_include_directories(${PROJECT_NAME} PRIVATE
    "${ENGINE_PPU_HEADER_DIR}"
    "${TITLE_DIR}"
    "${PS3RECOMP_DIR}/runtime/module"
    "${PS3RECOMP_DIR}/include"
    "${PS3RECOMP_DIR}/runtime/ppu"
    "${PS3RECOMP_DIR}/runtime/spu"
    "${PS3RECOMP_DIR}/runtime/memory"
    "${PS3RECOMP_DIR}/runtime/syscalls"
    "${PS3RECOMP_DIR}/runtime/prx"
    "${PS3RECOMP_DIR}/runtime/platform"
    "${PS3RECOMP_DIR}/libs/video"
    "${CMAKE_CURRENT_SOURCE_DIR}")

set_source_files_properties(main.cpp PROPERTIES COMPILE_DEFINITIONS "PORT_VERSION=\"${PROJECT_VERSION}\"")

target_link_libraries(${PROJECT_NAME} PRIVATE ps3recomp_runtime)
set_target_properties(${PROJECT_NAME} PROPERTIES LINKER_LANGUAGE CXX)
if(WIN32)
    target_link_libraries(${PROJECT_NAME} PRIVATE dbghelp user32 gdi32 winmm)
endif()

# PPC arithmetic wraps; without -fwrapv the compiler may assume it does not.
target_compile_options(${PROJECT_NAME} PRIVATE -Wall -Wextra -Wno-unused-parameter -fno-strict-aliasing -fwrapv)
