OUTPUT_FORMAT(elf64-x86-64)
ENTRY(limine_entry)

KERNEL_BASE = 0xFFFFFFFF80000000;
PHYS_BASE   = 0x100000;

PHDRS
{
    text    PT_LOAD FLAGS(5);   /* R+X */
    rodata  PT_LOAD FLAGS(4);   /* R   */
    data    PT_LOAD FLAGS(6);   /* R+W */
}

SECTIONS
{
    . = KERNEL_BASE + PHYS_BASE;
    kernel_start = .;
    __requests_start = .;

    .requests_start_marker : AT(PHYS_BASE) {
        KEEP(*(.requests_start_marker))
    } :text

    .requests : AT(PHYS_BASE + SIZEOF(.requests_start_marker)) {
        KEEP(*(.requests))
    } :text

    .requests_end_marker : AT(PHYS_BASE
                               + SIZEOF(.requests_start_marker)
                               + SIZEOF(.requests)) {
        KEEP(*(.requests_end_marker))
    } :text

    . = ALIGN(0x1000);
    __requests_end = .;

    .text : ALIGN(0x1000) {
        __text_start = .;
        *(.text._start)
        *(.text*)
    } :text
    . = ALIGN(0x1000);
    __text_end = .;

    .rodata : ALIGN(0x1000) {
        __rodata_start = .;
        *(.rodata*)
    } :rodata

    .pci_drivers : ALIGN(8) {
        __start_pci_drivers = .;
        KEEP(*(.pci_drivers))
        __stop_pci_drivers = .;
    } :rodata

    .ex_table : ALIGN(8) {
        __start_ex_table = .;
        KEEP(*(.ex_table))
        __stop_ex_table = .;
    } :rodata

    .data.font : ALIGN(0x1000) {
        *(.data.font)
    } :rodata
    . = ALIGN(0x1000);
    __rodata_end = .;

    .data : ALIGN(0x1000) {
        __data_start = .;
        *(.data*)
    } :data

    .bss : ALIGN(0x1000) {
        _bss_start = .;
        *(.bss*)
        *(COMMON)
        _bss_end = .;
    } :data
    . = ALIGN(0x1000);
    __data_end = .;
    kernel_end = .;

    /DISCARD/ : {
        *(.eh_frame)
        *(.note*)
    }
}
