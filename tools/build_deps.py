"""Build glslang (deps/glslang-src -> deps/glslang-install-mt), which turns the game's shaders into Vulkan's form. The other
libraries of tools/fetch_tools.py are used as they arrive. It gets the static C runtime (/MT), as the engine does
(tools/rebuild.py): the finished game then needs no Visual C++ runtime on the PC.

Every program gets its arguments as a list, never through cmd.exe: a folder name with "&" or ")" stays a name.

    python -I tools/build_deps.py
"""
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import port_paths  # noqa: E402
from vsenv import vs_env, cmake_cache_fits, toolset_fits  # noqa: E402

D = os.path.join(os.path.dirname(HERE), "deps")


def linux():
    """The same library for Linux (tools/linux_build.py): clang, a folder of its own, nothing about Microsoft's C library."""
    import linux_build
    src, build, inst = (os.path.join(D, n) for n in ("glslang-src", "glslang-build-linux", "glslang-install-linux"))
    if linux_build.package("PORT_GLSLANG_DIR", D, "glslang-install-linux", "glslang"):
        return 0
    try:
        t = linux_build.tools()
    except linux_build.Missing as e:
        print(f"build_deps: {e}", flush=True)
        return 1
    for cmd in ([t["cmake"], "-S", src, "-B", build, "-G", "Ninja", "-DCMAKE_MAKE_PROGRAM=" + t["ninja"],
                 "-DCMAKE_C_COMPILER=" + t["cc"], "-DCMAKE_CXX_COMPILER=" + t["cxx"], "-DCMAKE_BUILD_TYPE=Release",
                 "-DPython3_EXECUTABLE=" + sys.executable, "-DCMAKE_INSTALL_PREFIX=" + inst, "-DCMAKE_INSTALL_LIBDIR=lib",
                 "-DBUILD_SHARED_LIBS=OFF", "-DBUILD_EXTERNAL=OFF", "-DCMAKE_POSITION_INDEPENDENT_CODE=ON",
                 "-DENABLE_OPT=OFF", "-DENABLE_GLSLANG_BINARIES=OFF", "-DGLSLANG_TESTS=OFF", "-DENABLE_HLSL=ON",
                 "-DENABLE_SPIRV=ON", "-DGLSLANG_ENABLE_INSTALL=ON"],
                [t["cmake"], "--build", build, "-j", os.environ.get("PORT_JOBS") or str(os.cpu_count() or 4)],
                [t["cmake"], "--install", build]):
        r = subprocess.run(cmd, env=linux_build.environment())
        if r.returncode:
            print(f"build_deps: {' '.join(cmd[:3])} ... ended with {r.returncode}", flush=True)
            return r.returncode
    return 0


def main():
    src, build, inst = (os.path.join(D, n) for n in ("glslang-src", "glslang-build-mt", "glslang-install-mt"))
    there, env = os.path.isdir(os.path.join(inst, "lib", "cmake", "glslang")), vs_env()     # (that folder is installed last)
    if there and not os.path.isfile(os.path.join(build, "CMakeCache.txt")):     # nothing says what it was made with
        return 0
    if toolset_fits(build, env) and there:
        return 0
    shutil.rmtree(inst, ignore_errors=True)
    cmake = port_paths.get("cmake")
    cmake_cache_fits(build)
    for cmd in ([cmake, "-S", src, "-B", build, "-G", "Ninja", "-DCMAKE_MAKE_PROGRAM=" + port_paths.get("ninja"),
                 "-DCMAKE_C_COMPILER=clang-cl", "-DCMAKE_CXX_COMPILER=clang-cl", "-DCMAKE_BUILD_TYPE=Release",
                 "-DPython3_EXECUTABLE=" + sys.executable, "-DPYTHON_EXECUTABLE=" + sys.executable,
                 "-DCMAKE_INSTALL_PREFIX=" + inst, "-DBUILD_SHARED_LIBS=OFF", "-DBUILD_EXTERNAL=OFF",
                 "-DCMAKE_POLICY_DEFAULT_CMP0091=NEW", "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded",
                 "-DENABLE_OPT=OFF", "-DENABLE_GLSLANG_BINARIES=OFF", "-DGLSLANG_TESTS=OFF", "-DENABLE_HLSL=ON",
                 "-DENABLE_SPIRV=ON", "-DGLSLANG_ENABLE_INSTALL=ON"],
                [cmake, "--build", build, "-j", os.environ.get("PORT_JOBS") or str(os.cpu_count() or 4)],
                [cmake, "--install", build]):
        sys.stdout.flush()
        r = subprocess.run(cmd, env=env)
        if r.returncode:
            print(f"build_deps: {' '.join(cmd[:3])} ... ended with {r.returncode}", flush=True)
            return r.returncode
    return 0


if __name__ == "__main__":
    sys.exit(main() if os.name == "nt" else linux())
