"""Check provider selection and dependency failures in isolated CMake trees."""

from pathlib import Path
import subprocess
import sys
import tempfile

leaf = Path(__file__).resolve().parents[1]
core = leaf.parent
repo = core.parents[1]
exe, group, kokkos, jsoncons = sys.argv[1:]
subprocess.run([exe, group], check=True)


def configure(name, preamble, reason=None, options=()):
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as directory:
        source = Path(directory)
        (source / "CMakeLists.txt").write_text(f"""
cmake_minimum_required(VERSION 3.28)
project(binding LANGUAGES CXX)
enable_testing()
{preamble}
add_subdirectory("{leaf}" compare)
get_property(tests DIRECTORY "{leaf}" PROPERTY TESTS)
foreach(test screen_ls_operators screen_ls_operators_core_binding
             screen_ls_operators_core_ax screen_ls_operators_core_reject)
    if(NOT test IN_LIST tests)
        message(FATAL_ERROR "Missing registration ${{test}}")
    endif()
endforeach()
""", encoding="utf-8")
        result = subprocess.run(["cmake", "-S", source, "-B", source / "build",
                                 "-DCMAKE_BUILD_TYPE=Release", "-DCHIPCAE_WARNINGS_AS_ERRORS=ON", "-DCHIPCAE_BUILD_TESTS=ON",
                                 f"-DKokkos_DIR={kokkos}", f"-Djsoncons_DIR={jsoncons}", *options],
                                text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        print(name, result.returncode, result.stdout)
        if reason is None:
            result.check_returncode()
            subprocess.run(["cmake", "--build", source / "build",
                            "--target", "screen_compare", "-j2"], check=True)
        elif result.returncode == 0 or reason not in result.stdout:
            raise AssertionError(f"{name} did not reject {reason}")


parent = f"""
find_package(Kokkos 4.3 CONFIG REQUIRED)
include("{repo}/cmake/ChipcaeWarnings.cmake")
set(CHIPCAE_BUILD_TESTS OFF)
add_subdirectory("{core}" thermal)
set(CHIPCAE_BUILD_TESTS ON)
"""
if group == "binding":
    configure("in-tree target", parent)
    sys.exit(0)
configure("foreign target", "add_library(chipcae::struct_thermal STATIC IMPORTED)",
          "Unverifiable structured thermal provider")
configure("wrong translation units", parent + """
set_property(TARGET chipcae_struct_thermal PROPERTY SOURCES src/audit.cpp)
""", "Unexpected structured thermal sources")
for package in ("Kokkos", "jsoncons"):
    configure(f"missing {package}", "", f"CMAKE_DISABLE_FIND_PACKAGE_{package}",
              [f"-DCMAKE_DISABLE_FIND_PACKAGE_{package}=ON"])
