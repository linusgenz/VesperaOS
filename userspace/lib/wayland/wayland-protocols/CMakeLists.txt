cmake_minimum_required(VERSION 3.16)
project(wayland-protocols VERSION 1.49 LANGUAGES NONE)

option(WAYLAND_PROTOCOLS_BUILD_TESTS "Build the tests" ON)

set(WAYLAND_PROTOCOLS_VERSION ${PROJECT_VERSION})

if(DEFINED WAYLAND_SCANNER_EXECUTABLE AND EXISTS "${WAYLAND_SCANNER_EXECUTABLE}")
    message(STATUS "wayland-protocols: nutze bereits gebauten wayland-scanner: ${WAYLAND_SCANNER_EXECUTABLE}")
    if(NOT DEFINED WAYLAND_SCANNER_TARGET)
        set(WAYLAND_SCANNER_TARGET "")
    endif()
else()
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(WAYLAND_SCANNER_PC QUIET wayland-scanner)
        if(WAYLAND_SCANNER_PC_FOUND)
            pkg_get_variable(WAYLAND_SCANNER_EXECUTABLE wayland-scanner wayland_scanner)
        endif()
    endif()
    if(NOT WAYLAND_SCANNER_EXECUTABLE)
        find_program(WAYLAND_SCANNER_EXECUTABLE NAMES wayland-scanner)
    endif()
    if(NOT WAYLAND_SCANNER_EXECUTABLE)
        message(FATAL_ERROR
                "wayland-scanner nicht gefunden. Entweder vorher "
                "add_subdirectory(<pfad-zu-wayland>) einbinden (setzt "
                "WAYLAND_SCANNER_EXECUTABLE/WAYLAND_SCANNER_TARGET), oder "
                "-DWAYLAND_SCANNER_EXECUTABLE=/pfad/zu/wayland-scanner "
                "übergeben.")
    endif()
    set(WAYLAND_SCANNER_TARGET "")
    message(STATUS "wayland-protocols: nutze system-/pfad-weiten wayland-scanner: ${WAYLAND_SCANNER_EXECUTABLE}")
endif()

# =============================================================================
# Protokoll-Tabellen (Analog zu den Meson-Dicts stable_protocols /
# unstable_protocols / staging_protocols / experimental_protocols)
#
# Format je Eintrag: "<relativer-xml-pfad>"
# Die Unterverzeichnis-Struktur folgt exakt dem Meson-Namensschema:
#   stable:        stable/<name>/<name>[-<version>].xml
#   staging:       staging/<name>/<name>-<version>.xml
#   unstable:      unstable/<name>/<name>-unstable-<version>.xml
#   experimental:  experimental/<name>/<name>-<version>.xml
# =============================================================================
set(WP_STABLE_PROTOCOLS
        stable/linux-dmabuf/linux-dmabuf-v1.xml
        stable/presentation-time/presentation-time.xml
        stable/tablet/tablet-v2.xml
        stable/viewporter/viewporter.xml
        stable/xdg-shell/xdg-shell.xml
)

set(WP_UNSTABLE_PROTOCOLS
        unstable/fullscreen-shell/fullscreen-shell-unstable-v1.xml
        unstable/idle-inhibit/idle-inhibit-unstable-v1.xml
        unstable/input-method/input-method-unstable-v1.xml
        unstable/input-timestamps/input-timestamps-unstable-v1.xml
        unstable/keyboard-shortcuts-inhibit/keyboard-shortcuts-inhibit-unstable-v1.xml
        unstable/linux-dmabuf/linux-dmabuf-unstable-v1.xml
        unstable/linux-explicit-synchronization/linux-explicit-synchronization-unstable-v1.xml
        unstable/pointer-constraints/pointer-constraints-unstable-v1.xml
        unstable/pointer-gestures/pointer-gestures-unstable-v1.xml
        unstable/primary-selection/primary-selection-unstable-v1.xml
        unstable/relative-pointer/relative-pointer-unstable-v1.xml
        unstable/tablet/tablet-unstable-v1.xml
        unstable/tablet/tablet-unstable-v2.xml
        unstable/text-input/text-input-unstable-v1.xml
        unstable/text-input/text-input-unstable-v3.xml
        unstable/xdg-decoration/xdg-decoration-unstable-v1.xml
        unstable/xdg-foreign/xdg-foreign-unstable-v1.xml
        unstable/xdg-foreign/xdg-foreign-unstable-v2.xml
        unstable/xdg-output/xdg-output-unstable-v1.xml
        unstable/xdg-shell/xdg-shell-unstable-v5.xml
        unstable/xdg-shell/xdg-shell-unstable-v6.xml
        unstable/xwayland-keyboard-grab/xwayland-keyboard-grab-unstable-v1.xml
)

set(WP_STAGING_PROTOCOLS
        staging/alpha-modifier/alpha-modifier-v1.xml
        staging/color-management/color-management-v1.xml
        staging/color-representation/color-representation-v1.xml
        staging/commit-timing/commit-timing-v1.xml
        staging/content-type/content-type-v1.xml
        staging/cursor-shape/cursor-shape-v1.xml
        staging/drm-lease/drm-lease-v1.xml
        staging/ext-background-effect/ext-background-effect-v1.xml
        staging/ext-data-control/ext-data-control-v1.xml
        staging/ext-foreign-toplevel-list/ext-foreign-toplevel-list-v1.xml
        staging/ext-idle-notify/ext-idle-notify-v1.xml
        staging/ext-image-capture-source/ext-image-capture-source-v1.xml
        staging/ext-image-copy-capture/ext-image-copy-capture-v1.xml
        staging/ext-session-lock/ext-session-lock-v1.xml
        staging/ext-transient-seat/ext-transient-seat-v1.xml
        staging/ext-workspace/ext-workspace-v1.xml
        staging/fifo/fifo-v1.xml
        staging/fractional-scale/fractional-scale-v1.xml
        staging/linux-drm-syncobj/linux-drm-syncobj-v1.xml
        staging/pointer-warp/pointer-warp-v1.xml
        staging/security-context/security-context-v1.xml
        staging/single-pixel-buffer/single-pixel-buffer-v1.xml
        staging/tearing-control/tearing-control-v1.xml
        staging/xdg-activation/xdg-activation-v1.xml
        staging/xdg-dialog/xdg-dialog-v1.xml
        staging/xdg-session-management/xdg-session-management-v1.xml
        staging/xdg-system-bell/xdg-system-bell-v1.xml
        staging/xdg-toplevel-drag/xdg-toplevel-drag-v1.xml
        staging/xdg-toplevel-icon/xdg-toplevel-icon-v1.xml
        staging/xdg-toplevel-tag/xdg-toplevel-tag-v1.xml
        staging/xwayland-shell/xwayland-shell-v1.xml
)

set(WP_EXPERIMENTAL_PROTOCOLS
        experimental/xx-cutouts/xx-cutouts-v1.xml
        experimental/xx-hotkey/xx-hotkey-v1.xml
        experimental/xx-input-method/xx-input-method-v2.xml
        experimental/xx-keyboard-filter/xx-keyboard-filter-v1.xml
        experimental/xx-session-management/xx-session-management-v1.xml
        experimental/xx-text-input/xx-text-input-v3.xml
        experimental/xx-zones/xx-zones-v1.xml
)

# installiert werden stable + staging + unstable, NICHT experimental
# (Analog zu installed_protocol_files in meson.build)
set(WP_INSTALLED_PROTOCOLS
        ${WP_STABLE_PROTOCOLS}
        ${WP_STAGING_PROTOCOLS}
        ${WP_UNSTABLE_PROTOCOLS}
)

set(WP_ALL_PROTOCOLS
        ${WP_INSTALLED_PROTOCOLS}
        ${WP_EXPERIMENTAL_PROTOCOLS}
)

set(WP_EXTRA_PROTOCOL_XMLS "")
if(DEFINED WLR_PROTOCOLS_DIR AND EXISTS "${WLR_PROTOCOLS_DIR}/unstable")
    set(WLR_UNSTABLE_PROTOCOLS
            unstable/wlr-data-control-unstable-v1.xml
            unstable/wlr-export-dmabuf-unstable-v1.xml
            unstable/wlr-foreign-toplevel-management-unstable-v1.xml
            unstable/wlr-gamma-control-unstable-v1.xml
            unstable/wlr-input-inhibitor-unstable-v1.xml
            unstable/wlr-layer-shell-unstable-v1.xml
            unstable/wlr-output-management-unstable-v1.xml
            unstable/wlr-output-power-management-unstable-v1.xml
            unstable/wlr-screencopy-unstable-v1.xml
            unstable/wlr-virtual-pointer-unstable-v1.xml
    )
    foreach(_wlr_proto ${WLR_UNSTABLE_PROTOCOLS})
        set(_wlr_xml "${WLR_PROTOCOLS_DIR}/${_wlr_proto}")
        if(EXISTS "${_wlr_xml}")
            list(APPEND WP_EXTRA_PROTOCOL_XMLS "${_wlr_xml}")
        else()
            message(WARNING "wlr-protocols: missing ${_wlr_xml}")
        endif()
    endforeach()
    message(STATUS "wayland-protocols: wlr-protocols enabled (${WLR_PROTOCOLS_DIR})")
endif()

# =============================================================================
# README-Check (Analog zum foreach/fs.is_file()-Check in meson.build)
# =============================================================================
foreach(_proto ${WP_ALL_PROTOCOLS})
    get_filename_component(_proto_dir ${_proto} DIRECTORY)
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_proto_dir}/README")
        message(FATAL_ERROR "Missing README in ${_proto_dir}")
    endif()
endforeach()

# =============================================================================
# Installation der rohen Protokoll-XML-Dateien (Analog zu install_data())
# =============================================================================
#include(GNUInstallDirs)

#foreach(_proto ${WP_INSTALLED_PROTOCOLS})
#    get_filename_component(_proto_dir ${_proto} DIRECTORY)
#    install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/${_proto}
#            DESTINATION ${VESPERA_SYSROOT}/usr/include/wayland-protocols/${_proto_dir}
#            COMPONENT runtime
#    )
#endforeach()

# =============================================================================
# Header-/Code-Generierung
# =============================================================================
add_subdirectory(include/wayland-protocols)

install(FILES ${WP_SERVER_HEADERS} ${WP_CLIENT_HEADERS}
        DESTINATION ${VESPERA_SYSROOT}/usr/include/wayland-protocols
        COMPONENT runtime
)

# =============================================================================
# pkg-config-Datei (Analog zu pkgconfig.generate())
# =============================================================================
set(WP_PKGCONFIG_PKGDATADIR "${CMAKE_INSTALL_FULL_DATADIR}/wayland-protocols")
configure_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/cmake/wayland-protocols.pc.in
        ${CMAKE_CURRENT_BINARY_DIR}/wayland-protocols.pc
        @ONLY
)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/wayland-protocols.pc
        DESTINATION ${VESPERA_SYSROOT}/usr/local/lib/pkgconfig
        COMPONENT runtime
)

message(STATUS "wayland-protocols: Headers = YES (${CMAKE_CURRENT_BINARY_DIR}/include)")