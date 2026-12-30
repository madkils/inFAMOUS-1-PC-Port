"""The engine's build on Linux: what tools/rebuild.py does with clang-cl and Visual Studio's headers on Windows, with clang, lld and the
system's own headers. rebuild.py comes here when it runs on Linux and never on Windows; the translation and the game library
(tools/build_module.py) are the same program on both.

What has to be there (docs/LINUX.md says where it comes from):
  clang, clang++, ld.lld   "llvm" in config.local.json or PORT_LLVM (a folder with bin/clang), else on PATH; 19 or newer
  cmake, ninja             the same way
  SDL3                     deps/SDL3-linux (a folder it was installed to), PORT_SDL3_DIR (the folder of its SDL3Config.cmake), else the system's
  glslang                  deps/glslang-install-linux (tools/build_deps.py makes it), PORT_GLSLANG_DIR, else the system's
  the Vulkan headers       deps/Vulkan-Headers
"""
import os
import shutil

import port_paths

ENGINE_EXE = "InfamousRecomp"
SDL3_FILE = "libSDL3.so.0"


class Missing(Exception):
    pass


def tools():
    """{cc, cxx, lld, cmake, ninja}: absolute paths"""
    llvm, out = port_paths.get("llvm", required=False), {}
    for key, name in (("cc", "clang"), ("cxx", "clang++"), ("lld", "ld.lld")):
        p = os.path.join(llvm, "bin", name) if llvm else shutil.which(name)
        if not p or not os.path.isfile(p):
            raise Missing(f"no {name} {'in ' + os.path.join(llvm, 'bin') if llvm else 'on PATH'}: name the LLVM folder (bin/clang, bin/ld.lld) "
                          'with PORT_LLVM or "llvm" in config.local.json')
        out[key] = p
    out["cmake"], out["ninja"] = port_paths.get("cmake"), port_paths.get("ninja")
    return out


def package(env, deps, folder, name):
    """The folder with a library's CMake files: the one named in the environment, the port's own in deps, or None (CMake looks through the
    system). lib64: what some systems call lib."""
    if os.environ.get(env):
        return os.environ[env]
    for lib in ("lib", "lib64"):
        p = os.path.join(deps, folder, lib, "cmake", name)
        if os.path.isdir(p):
            return p
    return None


def configure_cmd(t, root, engine, title_dir, build, deps, python, cc_flags="", link_flags=""):
    """CMake's command. The flags are rebuild.py's for Windows in clang's own spelling: /O2 /Ob2 /DNDEBUG /Z7 = -O2 -DNDEBUG -g.
    -g stays for C only, as there: with it a crash report names the functions."""
    sdl = package("PORT_SDL3_DIR", deps, "SDL3-linux", "SDL3")
    gl = package("PORT_GLSLANG_DIR", deps, "glslang-install-linux", "glslang")
    # $ORIGIN: the program looks for its libraries beside itself first, so the folder can be moved.
    # allow-shlib-undefined: a system's libSDL3 may want a newer C library than the headers used here; it runs on the system's own
    link = "-fuse-ld=lld -Wl,--allow-shlib-undefined -Wl,--gc-sections" + link_flags
    return ([t["cmake"], "-S", os.path.join(root, "port"), "-B", build, "-G", "Ninja", "-DCMAKE_MAKE_PROGRAM=" + t["ninja"],
             "-DCMAKE_C_COMPILER=" + t["cc"], "-DCMAKE_CXX_COMPILER=" + t["cxx"], "-DCMAKE_BUILD_TYPE=Release",
             "-DPS3RECOMP_DIR=" + engine, "-DTITLE_DIR=" + title_dir, "-DPython3_EXECUTABLE=" + python, "-DPS3RECOMP_RSX_VULKAN=ON",
             "-DPS3RECOMP_REQUIRE_GUEST_PROGRAMS=ON",       # without glslang: stop here, not a game with sound and one colour
             "-DPS3RECOMP_VULKAN_INCLUDE_DIR=" + os.path.join(deps, "Vulkan-Headers", "include")]
            + (["-DSDL3_DIR=" + sdl] if sdl else []) + (["-Dglslang_DIR=" + gl] if gl else [])
            + ["-DCMAKE_BUILD_RPATH=$ORIGIN", "-DCMAKE_EXE_LINKER_FLAGS_RELEASE=" + link,
               "-DCMAKE_C_FLAGS_RELEASE=-O2 -DNDEBUG -g -ffunction-sections" + cc_flags,
               "-DCMAKE_CXX_FLAGS_RELEASE=-O2 -DNDEBUG -ffunction-sections" + cc_flags])


def environment():
    """What is set for another project must not change this build (tools/vsenv.py says which names)"""
    from vsenv import FOREIGN
    return {k: v for k, v in os.environ.items() if k.upper() not in FOREIGN}


def sdl3_library(deps):
    """libSDL3.so.0 to put beside the program: PORT_SDL3_RUNTIME or the one in deps; None = the system's is used where it is"""
    for p in (os.environ.get("PORT_SDL3_RUNTIME"), os.path.join(deps, "SDL3-linux", "lib", SDL3_FILE), os.path.join(deps, "SDL3-linux", "lib64", SDL3_FILE)):
        if p and os.path.isfile(p):
            return os.path.realpath(p)
    return None
