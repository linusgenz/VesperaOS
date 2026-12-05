# wayland/egl/CMakeLists.txt
#
# Konvertiert aus wayland/egl/meson.build. wayland_egl ist eine EIGENE
# Library (nicht Teil von libwayland-client/-server), mit einer
# Abhängigkeit auf wayland-client (siehe requires: 'wayland-client' in
# der meson-pkgconfig.generate). Baut wayland-egl.c, das dieselben
# generierten wl_interface-Structs braucht wie der Client
# (wayland_client_protocol_h -> bei euch die per wayland-scanner
# generierte wayland-client-protocol.c aus src/CMakeLists.txt, an den
# echten Target-/Variablennamen unten anpassen falls abweichend).
#
# Tests (wayland-egl-abi-check, symbols-check) sind weggelassen, wie
# bei den anderen Konvertierungen auch (kein with_tests-Äquivalent
# bislang eingehängt).
#
# pkgconfig.generate()-Aufrufe sind reine Metadaten für andere
# Build-Systeme, die euch bei einem reinen CMake-Cross-Build nichts
# bringen -- weggelassen, wie schon bei den anderen Konvertierungen.

set(WAYLAND_EGL_DIR ${CMAKE_CURRENT_SOURCE_DIR})

add_library(wayland-egl
        wayland-egl.c
)

set_target_properties(wayland-egl PROPERTIES
        OUTPUT_NAME "wayland-egl"
        VERSION ${WAYLAND_VERSION}
        C_VISIBILITY_PRESET hidden
        POSITION_INDEPENDENT_CODE ON
)

# root_inc + include_directories('.') aus meson -> Wurzel + eigenes Verzeichnis.
# src_inc (wayland/src) für den generierten wayland-client-protocol.h/.c-Header,
# den wayland-egl.c laut meson-Zeile `wayland_client_protocol_h` als Source
# mitbekommt -- bei CMake reicht der Include, das .c-Gegenstück bindet ihr
# stattdessen per target_link_libraries an die Lib, die es bereits kompiliert
# (siehe unten), statt es hier nochmal separat zu kompilieren.
target_include_directories(wayland-egl PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/..
        ${CMAKE_CURRENT_SOURCE_DIR}/../src
        ${VESPERA_SYSROOT}/usr/include
)

# wayland_client_protocol_h: falls bei euch wayland-client-protocol.c/.h
# über ein eigenes Target generiert werden (z.B. wayland-scanner-Aufruf in
# src/CMakeLists.txt), hier gegen dieses Target linken statt die generierte
# .c-Datei hier nochmal separat zu bauen -- Namen ggf. anpassen, ich kenne
# den exakten Zielnamen aus eurem src/CMakeLists.txt nicht.
if(TARGET wayland-client)
    target_link_libraries(wayland-egl PUBLIC wayland-client)
endif()

install(TARGETS wayland-egl
        LIBRARY DESTINATION ${VESPERA_SYSROOT}/usr/lib
        ARCHIVE DESTINATION ${VESPERA_SYSROOT}/usr/lib
        COMPONENT runtime
)

# ---------------------------------------------------------------------------
# install_headers(['wayland-egl.h', 'wayland-egl-core.h', 'wayland-egl-backend.h'])
#
# Alle drei ins Sysroot unter usr/include, wie besprochen -- nicht in ein
# eigenes Unterverzeichnis (anders als bei wayland-protocols, wo die
# generierten Header unter usr/include/wayland-protocols/ landen). Das
# entspricht dem #include <wayland-egl-backend.h> (flach, kein Unterordner
# im Include-Pfad) aus deinem Client-Code weiter oben.
# ---------------------------------------------------------------------------
install(FILES
        wayland-egl.h
        wayland-egl-core.h
        wayland-egl-backend.h
        DESTINATION ${VESPERA_SYSROOT}/usr/include
        COMPONENT runtime
)

# Für den Fall, dass ihr im selben CMake-Konfigurationslauf baut UND
# testet (z.B. euer client_egl.c-Target in derselben Konfiguration), ohne
# erst einen "install"-Schritt abzuwarten: Include-Directory direkt am
# Target exportieren, damit andere Targets im selben Baum #include
# <wayland-egl.h> per target_link_libraries(... wayland-egl) sofort finden,
# ohne auf den Sysroot-Copy zu warten.
target_include_directories(wayland-egl INTERFACE
        ${CMAKE_CURRENT_SOURCE_DIR}
)