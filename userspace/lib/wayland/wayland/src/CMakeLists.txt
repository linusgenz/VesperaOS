# =============================================================================
# wayland-version.h  (Analog zu Zeile 5-16 in src/meson.build)
# =============================================================================

if(NOT DEFINED ENV{VESPERA_SYSROOT})
    message(FATAL_ERROR "The environment variable VESPERA_SYSROOT is not defined! Please set it before proceeding with the configuration.")
endif()

configure_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/wayland-version.h.in
        ${CMAKE_CURRENT_BINARY_DIR}/wayland-version.h
        @ONLY
)

# =============================================================================
# wayland-util  (eigene statische Lib, von scanner UND server UND client genutzt)
# =============================================================================
add_library(wayland-util STATIC
        wayland-util.c
)
target_include_directories(wayland-util PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
)

target_compile_options(wayland-util PRIVATE -nostdlib -nostdinc -O2 -fPIC -isystem ${VESPERA_SYSROOT}/usr/include)

find_program(WAYLAND_SCANNER_SYSTEM_EXEC wayland-scanner)

if(WAYLAND_SCANNER_SYSTEM_EXEC AND NOT DEFINED WAYLAND_SCANNER_EXECUTABLE)
    set(WAYLAND_SCANNER_EXECUTABLE "${WAYLAND_SCANNER_SYSTEM_EXEC}" CACHE FILEPATH "Pfad zum wayland-scanner Host-Tool" FORCE)
    set(WAYLAND_SCANNER_TARGET "" CACHE STRING "" FORCE)
    message(STATUS "wayland: Nutze bereits existierenden Host-Scanner: ${WAYLAND_SCANNER_EXECUTABLE}")
endif()

if(WAYLAND_BUILD_SCANNER AND NOT WAYLAND_SCANNER_SYSTEM_EXEC)
    if(DEFINED WAYLAND_SCANNER_HOST_CC)
        set(_scanner_host_cc_default "${WAYLAND_SCANNER_HOST_CC}")
    elseif(DEFINED ENV{WAYLAND_SCANNER_HOST_CC})
        set(_scanner_host_cc_default "$ENV{WAYLAND_SCANNER_HOST_CC}")
    else()
        # Suche gezielt nach dem Host-Compiler des Build-Systems in /usr/bin
        find_program(_scanner_host_cc_found NAMES gcc clang cc PATHS /usr/bin NO_DEFAULT_PATH)
        if(NOT _scanner_host_cc_found)
            find_program(_scanner_host_cc_found NAMES gcc clang cc)
        endif()

        if(NOT _scanner_host_cc_found)
            message(FATAL_ERROR "Kein Host-C-Compiler im PATH gefunden!")
        endif()
        set(_scanner_host_cc_default "${_scanner_host_cc_found}")
    endif()

    set(SCANNER_HOST_CC "${_scanner_host_cc_default}" CACHE STRING
            "Host-C-Compiler für wayland-scanner (Build-Rechner, NICHT Cross-Target)")
    message(STATUS "wayland-scanner: Host-Compiler = ${SCANNER_HOST_CC}")

    if(DEFINED WAYLAND_SCANNER_HOST_PKG_CONFIG)
        set(_host_pkg_config "${WAYLAND_SCANNER_HOST_PKG_CONFIG}")
    else()
        find_program(_host_pkg_config_found NAMES pkg-config)
        if(NOT _host_pkg_config_found)
            message(FATAL_ERROR
                    "Kein Host-pkg-config gefunden, um expat/libxml2 für "
                    "wayland-scanner zu finden. Setze "
                    "-DWAYLAND_SCANNER_HOST_PKG_CONFIG=/pfad/zu/pkg-config.")
        endif()
        set(_host_pkg_config "${_host_pkg_config_found}")
    endif()

    set(_host_pkgconf_env
            ${CMAKE_COMMAND} -E env
            --unset=PKG_CONFIG_SYSROOT_DIR
            --unset=PKG_CONFIG_LIBDIR
            --unset=PKG_CONFIG_PATH
    )

    execute_process(
            COMMAND ${_host_pkgconf_env} ${_host_pkg_config} --exists expat
            RESULT_VARIABLE _expat_host_missing
    )
    if(_expat_host_missing)
        message(FATAL_ERROR
                "Host-expat (for wayland-scanner) not found. Install expat-dev "
                "on the build machine.")
    endif()

    execute_process(COMMAND ${_host_pkgconf_env} ${_host_pkg_config} --cflags expat
            OUTPUT_VARIABLE EXPAT_HOST_CFLAGS OUTPUT_STRIP_TRAILING_WHITESPACE)
    execute_process(COMMAND ${_host_pkgconf_env} ${_host_pkg_config} --libs expat
            OUTPUT_VARIABLE EXPAT_HOST_LIBS OUTPUT_STRIP_TRAILING_WHITESPACE)

    option(WAYLAND_DTD_VALIDATION "Scanner validates the protocol XML against wayland.dtd" ON)

    set(SCANNER_EXTRA_CFLAGS "")
    set(SCANNER_EXTRA_LIBS "")
    if(WAYLAND_DTD_VALIDATION)
        execute_process(
                COMMAND ${_host_pkgconf_env} ${_host_pkg_config} --exists libxml-2.0
                RESULT_VARIABLE _libxml2_host_missing
        )
        if(_libxml2_host_missing)
            message(WARNING
                    "Host-libxml-2.0 nicht gefunden — DTD-Validierung im "
                    "wayland-scanner wird deaktiviert (WAYLAND_DTD_VALIDATION).")
            set(WAYLAND_DTD_VALIDATION OFF)
        else()
            execute_process(COMMAND ${_host_pkgconf_env} ${_host_pkg_config} --cflags libxml-2.0
                    OUTPUT_VARIABLE LIBXML2_HOST_CFLAGS OUTPUT_STRIP_TRAILING_WHITESPACE)
            execute_process(COMMAND ${_host_pkgconf_env} ${_host_pkg_config} --libs libxml-2.0
                    OUTPUT_VARIABLE LIBXML2_HOST_LIBS OUTPUT_STRIP_TRAILING_WHITESPACE)
            set(SCANNER_EXTRA_CFLAGS "${LIBXML2_HOST_CFLAGS} -DHAVE_LIBXML=1")
            set(SCANNER_EXTRA_LIBS "${LIBXML2_HOST_LIBS}")
        endif()
    endif()

    separate_arguments(EXPAT_HOST_CFLAGS_LIST UNIX_COMMAND "${EXPAT_HOST_CFLAGS} ${SCANNER_EXTRA_CFLAGS}")
    separate_arguments(EXPAT_HOST_LIBS_LIST UNIX_COMMAND "${EXPAT_HOST_LIBS} ${SCANNER_EXTRA_LIBS}")

    # -------------------------------------------------------------------
    # config.h liegt im ROOT-Binary-Dir (dort per configure_file()
    # erzeugt, siehe CMakeLists.txt), NICHT im Binary-Dir von src/.
    # ${wayland_BINARY_DIR} referenziert das robust über den project()-
    # Namen, unabhängig davon ob als Top-Level oder via add_subdirectory
    # eingebunden.
    # -------------------------------------------------------------------
    find_program(PYTHON3_EXECUTABLE python3 REQUIRED)

    add_custom_command(
            OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/wayland.dtd.h
            COMMAND ${PYTHON3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/embed.py
            ${PROJECT_SOURCE_DIR}/protocol/wayland.dtd
            wayland_dtd
            > ${CMAKE_CURRENT_BINARY_DIR}/wayland.dtd.h
            DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/embed.py
            ${PROJECT_SOURCE_DIR}/protocol/wayland.dtd
            VERBATIM
            COMMENT "Bette wayland.dtd in wayland.dtd.h ein"
    )
    add_custom_target(wayland-dtd-header DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/wayland.dtd.h)

    # -------------------------------------------------------------------
    # Scanner-Binary: einziger, unconditional Pfad — kompiliert direkt mit
    # SCANNER_HOST_CC statt über add_executable()/CMAKE_C_COMPILER.
    # scanner.c + wayland-util.c werden dem Host-Compiler direkt
    # übergeben (kein Linken gegen das per add_library(wayland-util ...)
    # gebaute Cross-Target-Objekt — das wäre ja für VesperaOS kompiliert
    # und liefe auf dem Host nicht).
    # -------------------------------------------------------------------
    add_custom_command(
            OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/wayland-scanner
            COMMAND ${SCANNER_HOST_CC}
            -I${CMAKE_CURRENT_SOURCE_DIR}
            -I${CMAKE_CURRENT_BINARY_DIR}
            -include ${wayland_BINARY_DIR}/config.h
            ${EXPAT_HOST_CFLAGS_LIST}
            -o ${CMAKE_CURRENT_BINARY_DIR}/wayland-scanner
            ${CMAKE_CURRENT_SOURCE_DIR}/scanner.c
            ${CMAKE_CURRENT_SOURCE_DIR}/wayland-util.c
            ${EXPAT_HOST_LIBS_LIST}
            DEPENDS
            ${CMAKE_CURRENT_SOURCE_DIR}/scanner.c
            ${CMAKE_CURRENT_SOURCE_DIR}/wayland-util.c
            ${CMAKE_CURRENT_BINARY_DIR}/wayland.dtd.h
            ${wayland_BINARY_DIR}/config.h
            WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
            COMMENT "Baue wayland-scanner als HOST-Tool (${SCANNER_HOST_CC})"
            VERBATIM
    )
    add_custom_target(wayland-scanner-build ALL
            DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/wayland-scanner wayland-dtd-header
    )
    set(WAYLAND_SCANNER_EXECUTABLE ${CMAKE_CURRENT_BINARY_DIR}/wayland-scanner
            CACHE FILEPATH "Pfad zum gebauten wayland-scanner (Host-Tool)" FORCE)
    set(WAYLAND_SCANNER_TARGET wayland-scanner-build CACHE STRING "" FORCE)
endif()

function(wayland_generate_protocol OUT_VAR)
    set(options)
    set(oneValueArgs XML MODE OUTPUT_NAME)
    set(multiValueArgs EXTRA_ARGS)
    cmake_parse_arguments(ARG "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    set(OUTFILE ${CMAKE_CURRENT_BINARY_DIR}/${ARG_OUTPUT_NAME})

    set(_cmd_depends ${ARG_XML})
    if(WAYLAND_SCANNER_TARGET)
        list(APPEND _cmd_depends ${WAYLAND_SCANNER_TARGET})
    endif()

    add_custom_command(
            OUTPUT ${OUTFILE}
            COMMAND ${WAYLAND_SCANNER_EXECUTABLE} ${ARG_MODE} ${ARG_EXTRA_ARGS} ${ARG_XML} ${OUTFILE}
            DEPENDS ${_cmd_depends}
            COMMENT "wayland-scanner ${ARG_MODE} ${ARG_EXTRA_ARGS}: ${ARG_OUTPUT_NAME}"
            VERBATIM
    )
    set(${OUT_VAR} ${OUTFILE} PARENT_SCOPE)
endfunction()

if(WAYLAND_BUILD_LIBRARIES AND WAYLAND_BUILD_SCANNER)
    set(WAYLAND_CORE_XML ${PROJECT_SOURCE_DIR}/protocol/wayland.xml)

    wayland_generate_protocol(WAYLAND_SERVER_PROTOCOL_H
            XML ${WAYLAND_CORE_XML} MODE server-header
            OUTPUT_NAME wayland-server-protocol.h)

    wayland_generate_protocol(WAYLAND_SERVER_PROTOCOL_CORE_H
            XML ${WAYLAND_CORE_XML} MODE server-header EXTRA_ARGS -c
            OUTPUT_NAME wayland-server-protocol-core.h)

    # public-code: die eine Protocol-C-Datei, die Server UND Client linken.
    wayland_generate_protocol(WAYLAND_PROTOCOL_C
            XML ${WAYLAND_CORE_XML} MODE public-code
            OUTPUT_NAME wayland-protocol.c)

    # Client-Header nur generieren, wenn der Client-Build auch tatsächlich
    # aktiviert ist -- sonst unnötige Scanner-Läufe bei jedem Configure.
    if(WAYLAND_BUILD_CLIENT)
        wayland_generate_protocol(WAYLAND_CLIENT_PROTOCOL_H
                XML ${WAYLAND_CORE_XML} MODE client-header
                OUTPUT_NAME wayland-client-protocol.h)

        wayland_generate_protocol(WAYLAND_CLIENT_PROTOCOL_CORE_H
                XML ${WAYLAND_CORE_XML} MODE client-header EXTRA_ARGS -c
                OUTPUT_NAME wayland-client-protocol-core.h)
    endif()
endif()

# =============================================================================
# wayland_private  (intern, statisch: connection.c + wayland-os.c — genau
# wie im Original getrennt von wayland-util UND von wayland-server, weil
# auch libwayland-client das mitnutzt)
# =============================================================================
if(WAYLAND_BUILD_LIBRARIES)
    add_library(wayland-private STATIC
            connection.c
            wayland-os.c
    )
    target_include_directories(wayland-private PUBLIC
            ${CMAKE_CURRENT_SOURCE_DIR}
            ${CMAKE_CURRENT_BINARY_DIR}
    )
    target_compile_definitions(wayland-private PRIVATE _POSIX_C_SOURCE=200809L )
    target_compile_options(wayland-private PRIVATE -nostdlib -nostdinc -O2 -fPIC -isystem ${VESPERA_SYSROOT}/usr/include)

    if(TARGET PkgConfig::FFI)
        target_link_libraries(wayland-private PUBLIC PkgConfig::FFI)
    else()
        target_include_directories(wayland-private PUBLIC ${FFI_INCLUDE_DIR})
        target_link_libraries(wayland-private PUBLIC ${FFI_LIBRARY})
    endif()
    if(RT_LIB)
        target_link_libraries(wayland-private PUBLIC ${RT_LIB})
    endif()

    add_library(wayland-server SHARED
            wayland-server.c
            wayland-shm.c
            event-loop.c
            ${WAYLAND_PROTOCOL_C}
            ${WAYLAND_SERVER_PROTOCOL_H}
            ${WAYLAND_SERVER_PROTOCOL_CORE_H}
    )

    set_target_properties(wayland-server PROPERTIES
            OUTPUT_NAME "wayland-server"
            C_VISIBILITY_PRESET hidden
            POSITION_INDEPENDENT_CODE ON
    )

    target_include_directories(wayland-server PUBLIC
            ${CMAKE_CURRENT_SOURCE_DIR}       # wayland-server.h, wayland-server-core.h, wayland-util.h
            ${CMAKE_CURRENT_BINARY_DIR}       # wayland-version.h, *-server-protocol*.h
            ${CMAKE_CURRENT_BINARY_DIR}/../
    )

    target_compile_definitions(wayland-server PRIVATE
            _POSIX_C_SOURCE=200809L
    )
    target_compile_options(wayland-server PRIVATE
            -nostdlib
            -nostdinc
            -O2
            -fPIC
            -ftls-model=initial-exec
            -isystem ${VESPERA_SYSROOT}/usr/include
    )

    target_link_options(wayland-server PRIVATE
            -shared
            -nostdlib
            -nodefaultlibs
            -Wl,-z,noexecstack
            -Wl,-z,defs
            -Wl,-soname,libwayland-server.so
            -Wl,--exclude-libs,libwayland-private.a
            -Wl,-Bsymbolic
    )

    target_link_libraries(wayland-server PRIVATE
            wayland-util
            wayland-private
            ffi
            vesplib
    )

    if(WAYLAND_SCANNER_TARGET)
        add_dependencies(wayland-server ${WAYLAND_SCANNER_TARGET})
    endif()

    if(WAYLAND_BUILD_CLIENT)
        add_library(wayland-client SHARED
                wayland-client.c
                ${WAYLAND_PROTOCOL_C}
                ${WAYLAND_CLIENT_PROTOCOL_H}
                ${WAYLAND_CLIENT_PROTOCOL_CORE_H}
        )

        set_target_properties(wayland-client PROPERTIES
                OUTPUT_NAME "wayland-client"
                C_VISIBILITY_PRESET hidden
                POSITION_INDEPENDENT_CODE ON
        )

        target_include_directories(wayland-client PUBLIC
                ${CMAKE_CURRENT_SOURCE_DIR}   # wayland-client.h, wayland-client-core.h, wayland-util.h
                ${CMAKE_CURRENT_BINARY_DIR}   # wayland-version.h, *-client-protocol*.h
        )

        target_compile_definitions(wayland-client PRIVATE
                _POSIX_C_SOURCE=200809L
        )
        target_compile_options(wayland-client PRIVATE -nostdlib -nostdinc -O2 -fPIC -ftls-model=initial-exec -isystem ${VESPERA_SYSROOT}/usr/include)

        target_link_options(wayland-client PRIVATE
                -shared
                -nostdlib
                -nodefaultlibs
                -Wl,-z,noexecstack
                -Wl,-soname,libwayland-client.so
                -Wl,--exclude-libs,libwayland-private.a
                -Wl,-Bsymbolic
                -Wl,-z,defs
        )

        target_link_libraries(wayland-client PRIVATE
                wayland-util
                wayland-private
                ffi
                vesplib
        )

        if(WAYLAND_SCANNER_TARGET)
            add_dependencies(wayland-client ${WAYLAND_SCANNER_TARGET})
        endif()
    endif()
endif()

if(WAYLAND_BUILD_LIBRARIES)
    install(FILES       $<TARGET_FILE:wayland-util>
            $<TARGET_FILE:wayland-server> $<TARGET_FILE:wayland-private>

            DESTINATION ${VESPERA_SYSROOT}/usr/lib
            COMPONENT   runtime
    )

    if(WAYLAND_BUILD_CLIENT)
        install(FILES       $<TARGET_FILE:wayland-client>
                DESTINATION ${VESPERA_SYSROOT}/usr/lib
                COMPONENT   runtime
        )
    endif()

    install(FILES
            wayland-server.h
            wayland-server-core.h
            wayland-util.h
            DESTINATION ${VESPERA_SYSROOT}/usr/include
            COMPONENT runtime
    )

    install(FILES
            ${CMAKE_CURRENT_BINARY_DIR}/wayland-version.h
            ${WAYLAND_SERVER_PROTOCOL_H}
            ${WAYLAND_SERVER_PROTOCOL_CORE_H}
            DESTINATION ${VESPERA_SYSROOT}/usr/include
            COMPONENT runtime
    )

    if(WAYLAND_BUILD_CLIENT)
        install(FILES
                wayland-client.h
                wayland-client-core.h
                DESTINATION ${VESPERA_SYSROOT}/usr/include
                COMPONENT runtime
        )

        install(FILES
                ${WAYLAND_CLIENT_PROTOCOL_H}
                ${WAYLAND_CLIENT_PROTOCOL_CORE_H}
                DESTINATION ${VESPERA_SYSROOT}/usr/include
                COMPONENT runtime
        )
    endif()
endif()