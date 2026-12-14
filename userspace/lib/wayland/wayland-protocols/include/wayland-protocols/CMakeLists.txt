# =============================================================================
# Generiert pro Protokoll-XML:
#   *-client-protocol.h   (-s client-header)
#   *-server-protocol.h   (-s server-header)
#   *-protocol.c          (-s public-code, wird von Client UND Server gelinkt)
#
# Analog zum subdir('include/wayland-protocols') + wayland_scanner-Custom-
# Targets im offiziellen wayland-protocols-meson.build, und im selben Stil
# wie wayland_generate_protocol() in eurem wayland/src/CMakeLists.txt.
#
# Ausgabepfad: ${CMAKE_BINARY_DIR}/include/wayland-protocols/<name>-*.h
# (bzw. der jeweilige CMAKE_CURRENT_BINARY_DIR dieses Unterverzeichnisses)
# — damit include_directories(.../include) exakt wie im Meson-Original
# funktioniert.
# =============================================================================

function(wp_protocol_output_name XML OUT_VAR)
    get_filename_component(_name_we ${XML} NAME_WE)
    set(${OUT_VAR} "${_name_we}" PARENT_SCOPE)
endfunction()

function(wp_generate_protocol XML)
    wp_protocol_output_name(${XML} _base)

    if(IS_ABSOLUTE "${XML}")
        set(_xml_abs ${XML})
    else()
        set(_xml_abs ${PROJECT_SOURCE_DIR}/${XML})
    endif()
    set(_client_h ${CMAKE_CURRENT_BINARY_DIR}/${_base}-client-protocol.h)
    set(_server_h ${CMAKE_CURRENT_BINARY_DIR}/${_base}-server-protocol.h)
    set(_code_c   ${CMAKE_CURRENT_BINARY_DIR}/${_base}-protocol.c)

    add_custom_command(
            OUTPUT ${_client_h}
            COMMAND ${WAYLAND_SCANNER_EXECUTABLE} client-header ${_xml_abs} ${_client_h}
            DEPENDS ${_xml_abs} ${WAYLAND_SCANNER_TARGET}
            COMMENT "wayland-scanner client-header: ${_base}"
            VERBATIM
    )

    add_custom_command(
            OUTPUT ${_server_h}
            COMMAND ${WAYLAND_SCANNER_EXECUTABLE} server-header ${_xml_abs} ${_server_h}
            DEPENDS ${_xml_abs} ${WAYLAND_SCANNER_TARGET}
            COMMENT "wayland-scanner server-header: ${_base}"
            VERBATIM
    )

    add_custom_command(
            OUTPUT ${_code_c}
            COMMAND ${WAYLAND_SCANNER_EXECUTABLE} public-code ${_xml_abs} ${_code_c}
            DEPENDS ${_xml_abs} ${WAYLAND_SCANNER_TARGET}
            COMMENT "wayland-scanner public-code: ${_base}"
            VERBATIM
    )

    set(WP_CLIENT_HEADERS ${WP_CLIENT_HEADERS} ${_client_h} PARENT_SCOPE)
    set(WP_SERVER_HEADERS ${WP_SERVER_HEADERS} ${_server_h} PARENT_SCOPE)
    set(WP_PROTOCOL_SOURCES ${WP_PROTOCOL_SOURCES} ${_code_c} PARENT_SCOPE)
endfunction()

set(WP_CLIENT_HEADERS "")
set(WP_SERVER_HEADERS "")
set(WP_PROTOCOL_SOURCES "")

foreach(_xml ${WP_ALL_PROTOCOLS} ${WP_EXTRA_PROTOCOL_XMLS})
    wp_generate_protocol(${_xml})
endforeach()

add_custom_target(wayland-protocols-headers ALL
        DEPENDS ${WP_CLIENT_HEADERS} ${WP_SERVER_HEADERS} ${WP_PROTOCOL_SOURCES}
)

# =============================================================================
# Interface-Target (Analog zu declare_dependency() im Meson-Original):
# jeder, der gegen wayland-protocols "linkt", bekommt automatisch den
# generierten Include-Pfad + Abhängigkeit auf die Codegenerierung.
#
# Die *-protocol.c-Dateien werden bewusst NICHT hier reingelinkt, da sie
# (wie im Original) von Client/Server-Bibliotheken selbst kompiliert
# werden müssen; über WP_PROTOCOL_SOURCES stehen sie dem Parent-Scope
# zur Verfügung, falls eine konsumierende Lib sie braucht.
# =============================================================================
add_library(wayland-protocols INTERFACE)
add_dependencies(wayland-protocols wayland-protocols-headers)
target_include_directories(wayland-protocols INTERFACE
        ${CMAKE_CURRENT_BINARY_DIR}
)

set(WP_CLIENT_HEADERS ${WP_CLIENT_HEADERS} PARENT_SCOPE)
set(WP_SERVER_HEADERS ${WP_SERVER_HEADERS} PARENT_SCOPE)
set(WP_PROTOCOL_SOURCES ${WP_PROTOCOL_SOURCES} PARENT_SCOPE)
set(WP_INCLUDE_DIR ${CMAKE_CURRENT_BINARY_DIR} PARENT_SCOPE)

add_library(wayland-protocols-code STATIC
        ${WP_PROTOCOL_SOURCES}
)

target_compile_options(wayland-protocols-code PRIVATE
        -target x86_64-vespera-elf
        -nostdlib -nostdinc
        -fno-stack-protector -fPIE -g -O2 -Wall
        --sysroot=${VESPERA_SYSROOT}
        "-isystem${VESPERA_SYSROOT}/usr/include"
        "-idirafter ${COMPILER_BUILTIN_INCLUDE}"
)

target_include_directories(wayland-protocols-code PRIVATE
        ${VESPERA_SYSROOT}/usr/include
)

target_link_libraries(wayland-protocols-code PUBLIC wayland-protocols)

install(TARGETS wayland-protocols-code
        ARCHIVE DESTINATION ${VESPERA_SYSROOT}/usr/lib
        COMPONENT runtime
)