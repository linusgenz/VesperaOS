#ifndef BASIC_RENDERER_H
#define BASIC_RENDERER_H
#include <klib/string.h>
#include <vespera/devices/device_info.h>
#include <vespera/devices/device_manager.h>
#include <vespera/terminal.h>

#include "vespera/cpu/simd.h"

class FramebufferDriver final : public IRenderDriver, public IDeviceInfo {
   public:
    FramebufferDriver(Framebuffer* fb, PsfFont* font);
    void init_simd() noexcept;

    // IRenderDriver Interface
    bool fill_rect(u32 px, u32 py, u32 w, u32 h, u32 colour) override;
    bool blit_region(
        const u32* pixels, u32 src_stride, u32 src_x, u32 src_y, u32 w, u32 h, u32 dst_x, u32 dst_y
    ) override;
    int blit_direct(
        const u32* pixels, u32 src_stride, u32 src_x, u32 src_y, u32 w, u32 h, u32 dst_x, u32 dst_y
    ) override;

    void present() override;

    bool enable_double_buffering();

    [[nodiscard]] u32 screen_width_px() const override;
    [[nodiscard]] u32 screen_height_px() const override;
    [[nodiscard]] u32 bytes_per_scanline() const override;

    [[nodiscard]] KernelDevice* get_kd() const {
        return kd_;
    }

    void clear();

    bool using_avx;
    bool using_sse;

    bool get_vendor(char* out, usize len) override {
        strcpy(out, "UEFI");
        return true;
    }

    bool get_model(char* out, usize len) override {
        strcpy(out, "Software Rendering");
        return true;
    }

    bool get_firmware(char* out, usize len) override {
        strcpy(out, "UEFI GOP");
        return true;
    }

   private:
    Framebuffer* fb_;
    PsfFont* font_;

    void* (*fn_memcpy_)(void*, const void*, usize) = nullptr;
    void (*fn_fill_rect_)(void*, u32, u32, u32, u32, u32, u32) = nullptr;
    void* (*fn_memmove_)(void*, const void*, usize) = nullptr;

    u32* back_ = nullptr;
    bool dirty_ = false;
    u32 dirty_x0_ = 0, dirty_y0_ = 0, dirty_x1_ = 0, dirty_y1_ = 0;  // [x0,x1) [y0,y1)

    void* draw_base() const { return back_ ? back_ : fb_->base_address; }
    void mark_dirty(u32 x, u32 y, u32 w, u32 h);

    KernelDevice* kd_;
};

#endif  // BASIC_RENDERER_H
