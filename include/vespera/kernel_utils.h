//
// Created by linus on 04.10.24.
//

#ifndef KERNEL_UTILS_H
#define KERNEL_UTILS_H
#include <vespera/boot/boot.h>

extern u64 kernel_start;
extern u64 kernel_end;

extern "C" {
    extern u8 __requests_start[];
    extern u8 __requests_end[];
    extern u8 __text_start[];
    extern u8 __text_end[];
    extern u8 __rodata_start[];
    extern u8 __rodata_end[];
    extern u8 __data_start[];
    extern u8 __data_end[];
}

extern Framebuffer *target_framebuffer;

void initialize_kernel(BootInfo* boot_info);

#endif //KERNEL_UTILS_H