/* fficonfig.h — handgeschrieben für VesperaOS (x86_64-vespera-elf).
 * Ersetzt den von Autoconf generierten fficonfig.h, da libffi hier ohne
 * configure/autogen.sh gebaut wird (Cross-Compile für ein eigenes,
 * POSIX-ähnliches, aber unbekanntes Autoconf-Target).
 *
 * Werte sind so gewählt, wie sie ein `./configure --host=x86_64-*-linux-gnu`
 * für ein generisches x86_64/SysV-ABI-System mit mmap-fähiger libc auch
 * gesetzt hätte. Passe die HAVE_*-Defines an, falls eure vesplib diese
 * Funktionen (noch) nicht bereitstellt.
 */

#ifndef FFICONFIG_H
#define FFICONFIG_H

/* --- Grundlegende Plattform-Eigenschaften --- */

/* Byte-Reihenfolge: x86_64 ist little-endian */
#define WORDS_BIGENDIAN 0

/* Größe verschiedener Typen (x86_64 LP64, wie eure vesplib/ELF-ABI) */
#define SIZEOF_DOUBLE 8
#define SIZEOF_LONG_DOUBLE 16   /* x86_64 SysV: long double = 80-bit im 16-Byte-Slot */
#define SIZEOF_SIZE_T 8
#define SIZEOF_VOID_P 8

/* long double wird von x86_64/unix64 unterstützt (ffi_type_longdouble != double) */
#define HAVE_LONG_DOUBLE 1
#define HAVE_LONG_DOUBLE_VARIANT 0

/* --- Speicherverwaltung für Closures/Trampolines --- */
/* src/closures.c braucht mmap+mprotect(PROT_EXEC) für ausführbaren
 * Trampolinspeicher. vesplib hat sys/mman.c -> mmap/mprotect vorhanden. */
#define HAVE_MMAP_ANON 1
#define HAVE_MMAP_DEV_ZERO 0
#define HAVE_MMAP_FILE 0
#undef FFI_MMAP_EXEC_WRIT        /* kein W^X-Workaround nötig, wenn ihr getrennte mmap+mprotect(EXEC) Calls erlaubt */
#undef FFI_EXEC_STATIC_TRAMP     /* kein Static-Trampoline-Table-Mapping (nur nötig für SELinux-artige W^X-Härtung) */

/* Falls eure Kernel-Policy W^X strikt erzwingt (mmap mit PROT_EXEC+PROT_WRITE
 * gleichzeitig verboten) und ihr keinen zweistufigen mmap/mprotect-Ansatz
 * fahren wollt, dann stattdessen:
 *   #define FFI_MMAP_EXEC_WRIT 1
 * setzen — siehe Hinweis unten im Text. */

/* --- Sonstige Autoconf-Symbole, die libffi-Quellen abfragen --- */
#define HAVE_ALLOCA 1
#define HAVE_MEMCPY 1
#define HAVE_AS_X86_PCREL 1     /* GNU-as-artiger PC-relative Syntax (%rip) — gilt für GCC/Clang-Cross-Toolchains */
#define HAVE_AS_ASCII_PSEUDO_OP 1
#define HAVE_AS_STRING_PSEUDO_OP 1
#define HAVE_AS_X86_64_UNWIND_SECTION_TYPE 1
#define HAVE_HIDDEN_VISIBILITY_ATTRIBUTE 1
#define HAVE_RO_EH_FRAME 0

/* Kein libffi-internes Debugging */
#undef FFI_DEBUG
#undef FFI_NO_STRUCTS
#undef FFI_NO_RAW_API

#define PACKAGE "libffi"
#define PACKAGE_VERSION "3.5.2"
#define VERSION PACKAGE_VERSION

#ifdef HAVE_HIDDEN_VISIBILITY_ATTRIBUTE
#ifdef LIBFFI_ASM
#ifdef __APPLE__
#define FFI_HIDDEN(name) .private_extern name
#else
#define FFI_HIDDEN(name) .hidden name
#endif
#else
#define FFI_HIDDEN __attribute__ ((visibility ("hidden")))
#endif
#else
#ifdef LIBFFI_ASM
#define FFI_HIDDEN(name)
#else
#define FFI_HIDDEN
#endif
#endif

#define FFI_TARGET_HAS_COMPLEX_TYPE 1

#endif /* FFICONFIG_H */