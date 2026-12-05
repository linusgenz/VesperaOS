cmake_minimum_required(VERSION 3.16)
project(wayland VERSION 1.26.90 LANGUAGES C)

# ---------------------------------------------------------------------------
# Optionen (Analog zu meson_options.txt)
# ---------------------------------------------------------------------------
option(WAYLAND_BUILD_LIBRARIES "Compile Wayland libraries" ON)
option(WAYLAND_BUILD_SCANNER   "Compile wayland-scanner binary" ON)
# Client/EGL/Cursor/Tests/Doku sind für einen Compositor-Port irrelevant und
# standardmäßig aus.
option(WAYLAND_BUILD_CLIENT    "Compile libwayland-client" ON)
# Analog zu meson: subdir('egl') läuft nur, wenn get_option('libraries')
# aktiv ist -- bei euch also nur sinnvoll, wenn WAYLAND_BUILD_LIBRARIES an ist.
option(WAYLAND_BUILD_EGL       "Compile libwayland-egl (frontend für Mesa EGL)" ON)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

# Für ein Cross-Build gegen VesperaOS: Toolchain-File separat übergeben
# (-DCMAKE_TOOLCHAIN_FILE=...). Dieses CMakeLists geht davon aus, dass
# CC/AS bereits auf den Vespera-Cross-Compiler zeigen.

# Der Scanner ist ein HOST-Tool (läuft auf dem Build-Rechner, nicht auf
# VesperaOS) — er wird daher separat mit dem Host-Compiler gebaut, siehe
# scanner/CMakeLists.txt weiter unten. Falls du bereits nativ (Host==Target)
# baust, ist das ohnehin identisch.

# ---------------------------------------------------------------------------
# config.h  (Analog zu den cc.has_function()/cc.has_header() Checks in meson)
# ---------------------------------------------------------------------------
include(CheckSymbolExists)
include(CheckFunctionExists)
include(CheckStructHasMember)

set(CMAKE_REQUIRED_DEFINITIONS -D_GNU_SOURCE)

check_function_exists(accept4 HAVE_ACCEPT4)
check_function_exists(mkostemp HAVE_MKOSTEMP)
check_function_exists(posix_fallocate HAVE_POSIX_FALLOCATE)
check_function_exists(ppoll HAVE_PPOLL)
check_function_exists(prctl HAVE_PRCTL)
check_function_exists(memfd_create HAVE_MEMFD_CREATE)
check_function_exists(mremap HAVE_MREMAP)
check_function_exists(strndup HAVE_STRNDUP)
check_function_exists(gettid HAVE_GETTID)

check_symbol_exists(clock_gettime "time.h" HAVE_CLOCK_GETTIME_DIRECT)
if(NOT HAVE_CLOCK_GETTIME_DIRECT)
    find_library(RT_LIB rt)
endif()

# Für einen frischen OS-Port sind die meisten HAVE_* oben zunächst 0 — das
# ist ok, libwayland fällt dann auf portable Implementierungen zurück bzw.
# du musst die entsprechenden Syscalls/libc-Funktionen nachreichen (siehe
# Hinweise unten zu accept4/mkostemp/memfd_create/ppoll).

configure_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/cmake/config.h.in
        ${CMAKE_CURRENT_BINARY_DIR}/config.h
)

# wayland-version.h wird in src/CMakeLists.txt generiert (dort liegt auch
# wayland-version.h.in) — hier NICHT nochmal, sonst zwei configure_file()
# auf denselben Output-Pfad -> Build-Fehler. WAYLAND_VERSION_MAJOR/MINOR/MICRO
# müssen aber hier stehen, weil src/CMakeLists.txt sie per @ONLY einsetzt.
set(WAYLAND_VERSION 1.26.90)
set(WAYLAND_VERSION_MAJOR 1)
set(WAYLAND_VERSION_MINOR 26)
set(WAYLAND_VERSION_MICRO 90)

add_subdirectory(src)

# Analog zu `if get_option('libraries') ... subdir('egl') ... endif` in
# der Wurzel-meson.build. WAYLAND_VERSION ist oben bereits gesetzt (für
# egl/CMakeLists.txt's VERSION-Property); VESPERA_SYSROOT muss von
# außen (Toolchain-File o.ä.) kommen, wie überall sonst in eurem Build.
if(WAYLAND_BUILD_LIBRARIES AND WAYLAND_BUILD_EGL)
    if(NOT DEFINED VESPERA_SYSROOT)
        message(FATAL_ERROR "wayland/egl: VESPERA_SYSROOT ist nicht gesetzt (wird für install() gebraucht)")
    endif()
    add_subdirectory(egl)
endif()