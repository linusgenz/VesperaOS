    set(ZLIB_SOURCES
            adler32.c
            compress.c
            crc32.c
            deflate.c
            infback.c
            inffast.c
            inflate.c
            inftrees.c
            trees.c
            uncompr.c
            zutil.c
            gzclose.c
            gzlib.c
            gzread.c
            gzwrite.c
    )

    add_library(zlib STATIC ${ZLIB_SOURCES})
    add_library(ZLIB::ZLIB ALIAS zlib)

    set_target_properties(zlib PROPERTIES
            POSITION_INDEPENDENT_CODE ON
            OUTPUT_NAME "z"
    )

    target_include_directories(zlib PUBLIC
            ${CMAKE_CURRENT_SOURCE_DIR}
    )

    target_compile_definitions(zlib PRIVATE
            HAVE_VSNPRINTF
            Z_HAVE_UNISTD_H
    )

    target_compile_options(zlib PRIVATE
            -nostdinc
            -fno-stack-protector
            -ftls-model=initial-exec
            -fPIC
            -O2
            -g
            -Wall
            --sysroot=${VESPERA_SYSROOT}
            -isystem${VESPERA_SYSROOT}/usr/include
    )
    if(COMPILER_BUILTIN_INCLUDE)
        target_compile_options(zlib PRIVATE -idirafter ${COMPILER_BUILTIN_INCLUDE})
    endif()

    add_dependencies(zlib sysroot_headers)

    install(FILES
            ${CMAKE_CURRENT_SOURCE_DIR}/zlib.h
            ${CMAKE_CURRENT_SOURCE_DIR}/zconf.h
		DESTINATION "${VESPERA_SYSROOT}/usr/include"
  	    COMPONENT headers
    )

  	install(FILES $<TARGET_FILE:zlib>
		DESTINATION "${VESPERA_SYSROOT}/usr/lib"
            COMPONENT runtime
    )