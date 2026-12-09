/**
 * @file framebuffer_device.cpp
 * VesperaOS - operating system for the x86_64 architecture
 *
 * Copyright (c) 2025 Linus Genz <mail@linusgenz.dev>
 *
 * Created by Linus Genz on 30.12.25.
 *
 * This file is part of VesperaOS.
 *
 * VesperaOS is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * VesperaOS is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with VesperaOS. If not, see <https://www.gnu.org/licenses/>.
 */

#include "framebuffer_device.h"

#include <uapi/vespera/dev/ioctl_framebuffer.h>
#include <vespera/graphics/display_manager.h>
#include <vespera/input/input_manager.h>
#include <vespera/system/system_manager.h>
#include <vespera/terminal.h>
#include <vespera_errno.h>

int FramebufferDevice::open(CharFile**) {
    return 0;
}

int FramebufferDevice::release(CharFile* cf) {
    release_master(cf, false);
    return 0;
}

int FramebufferDevice::acquire_master(CharFile* cf) {
    if (!cf) {
        return -EINVAL;
    }

    bool newly_acquired = false;
    {
        SpinlockGuard g(master_lock_);
        if (master_cf_ != nullptr && master_cf_ != cf) {
            return -EBUSY;
        }
        newly_acquired = (master_cf_ == nullptr);
        master_cf_ = cf;
    }

    if (newly_acquired) {
        if (Terminal* term = kernel::SystemManager::get_system_terminal()) {
            term->set_display_active(false);
        }
        kernel::input::InputManager::clear_tty_events();
    }
    return 0;
}

int FramebufferDevice::release_master(CharFile* cf, const bool strict) {
    bool released = false;
    {
        SpinlockGuard g(master_lock_);
        if (master_cf_ != cf || cf == nullptr) {
            return strict ? -EPERM : 0;
        }
        master_cf_ = nullptr;
        released = true;
    }

    if (released) {
        auto [drv, kd] = DisplayManager::primary();
        if (drv && drv->has_hw_cursor()) {
            drv->set_cursor_visible(false);
        }
        if (Terminal* term = kernel::SystemManager::get_system_terminal()) {
            kernel::input::InputManager::clear_tty_events();
            term->set_display_active(true);
        }
    }
    return 0;
}

bool FramebufferDevice::is_draw_allowed(const CharFile* cf) {
    SpinlockGuard g(master_lock_);
    return master_cf_ == nullptr || master_cf_ == cf;
}

isize FramebufferDevice::read(CharFile* /*cf*/, void* /*buffer*/, usize /*count*/, usize /*offset*/) {
    return -EUNSUPPORTED;
}

isize FramebufferDevice::write(CharFile* /*cf*/, const void* /*buffer*/, usize /*count*/) {
    return -EUNSUPPORTED;
}

int FramebufferDevice::poll(CharFile*, PollTable* pt) {
    auto [drv, kd] = DisplayManager::primary();
    if (!drv) return POLLHUP;
    return drv->poll(pt);
}

int FramebufferDevice::ioctl(CharFile* cf, const u32 cmd, void* arg) {
    auto [drv, kd] = DisplayManager::primary();
    if (!drv) return -ENODEV;

    switch (cmd) {
        case FB_IOCTL_GET_INFO: {
            if (!arg) return -EINVAL;
            auto* info = static_cast<FbInfo*>(arg);
            info->width = drv->screen_width_px();
            info->height = drv->screen_height_px();
            info->bpp = 4;
            info->pitch = drv->bytes_per_scanline();
            info->is_primary = 1;
            return 0;
        }

        case FB_IOCTL_GET_BACKING_DEVID: {
            if (!arg) return -EINVAL;
            *static_cast<u32*>(arg) = kd ? kd->id : 0;
            return 0;
        }

        case FB_IOCTL_ACQUIRE:
            return acquire_master(cf);

        case FB_IOCTL_RELEASE:
            return release_master(cf, true);

        case FB_IOCTL_FILL_RECT:
            if (!is_draw_allowed(cf)) return -EBUSY;
            if (!arg) return -EINVAL;
            return fill_rect(static_cast<const FbRect*>(arg));
        case FB_IOCTL_DRAW_RECT:
            if (!is_draw_allowed(cf)) return -EBUSY;
            if (!arg) return -EINVAL;
            return draw_rect_outline(static_cast<const FbRectOutline*>(arg));
        case FB_IOCTL_CLEAR:
            if (!is_draw_allowed(cf)) return -EBUSY;
            if (!arg) return -EINVAL;
            return clear_screen(static_cast<const FbClear*>(arg));
        case FB_IOCTL_CURSOR_SET_IMAGE: {
            if (!is_draw_allowed(cf)) return -EBUSY;
            if (!arg) return -EINVAL;
            if (!drv->has_hw_cursor()) return -EUNSUPPORTED;
            return set_cursor_image(static_cast<const FbCursorImage*>(arg));
        }
        case FB_IOCTL_CURSOR_MOVE: {
            if (!is_draw_allowed(cf)) return -EBUSY;
            if (!arg) return -EINVAL;
            if (!drv->has_hw_cursor()) return -EUNSUPPORTED;
            const auto* pos = static_cast<const FbCursorPos*>(arg);
            drv->move_cursor(pos->x, pos->y);
            return 0;
        }
        case FB_IOCTL_CURSOR_VISIBLE: {
            if (!is_draw_allowed(cf)) return -EBUSY;
            if (!arg) return -EINVAL;
            if (!drv->has_hw_cursor()) return -EUNSUPPORTED;
            const u32 visible = *static_cast<const u32*>(arg);
            drv->set_cursor_visible(visible != 0);
            return 0;
        }
        case FB_IOCTL_BLIT:
            if (!is_draw_allowed(cf)) return -EBUSY;
            if (!arg) return -EINVAL;
            return blit_pixels(static_cast<const FbBlit*>(arg));
        case FB_IOCTL_BLIT_DIRECT:
            if (!is_draw_allowed(cf)) return -EBUSY;
            if (!arg) return -EINVAL;
            return blit_pixels_direct(static_cast<const FbBlit*>(arg));
        case FB_IOCTL_PRESENT:
            if (!is_draw_allowed(cf)) return -EBUSY;
            drv->present();
            return 0;
        case FB_IOCTL_PRESENT_ASYNC:
            if (!is_draw_allowed(cf)) return -EBUSY;
            return drv->present_async();

        default:
            return -ENOTTY;
    }
}

int FramebufferDevice::set_cursor_image(const FbCursorImage* img) {
    if (!img || !img->pixels) return -EINVAL;
    if (img->width == 0 || img->height == 0 || img->width > 256 || img->height > 256) {
        return -EINVAL;
    }

    auto backend = DisplayManager::primary();
    if (!backend.drv) return -ENODEV;
    if (!backend.drv->has_hw_cursor()) return -EUNSUPPORTED;

    if (!backend.drv->set_cursor_image(
        img->pixels, img->width, img->height, img->hotspot_x, img->hotspot_y
    )) {
        return -EIO;
    }
    return 0;
}

bool FramebufferDevice::validate_rect(const u32 x, const u32 y, const u32 w, const u32 h) {
    auto backend = DisplayManager::primary();
    if (!backend.drv) return false;

    const u32 screen_w = backend.drv->screen_width_px();
    const u32 screen_h = backend.drv->screen_height_px();

    // Check for overflow and bounds
    if (w == 0 || h == 0) return false;
    if (x >= screen_w || y >= screen_h) return false;
    if (x + w > screen_w || y + h > screen_h) return false;

    return true;
}

bool FramebufferDevice::validate_blit(const FbBlit* blit) {
    if (!blit) return false;
    if (!blit->pixels) return false;

    if (blit->src_stride == 0) return false;
    if (blit->src_height == 0) return false;

    if (blit->w == 0 || blit->h == 0) return false;

    if (blit->src_x >= blit->src_stride) return false;
    if (blit->src_y >= blit->src_height) return false;

    if (blit->src_x + blit->w > blit->src_stride) return false;
    if (blit->src_y + blit->h > blit->src_height) return false;

    return validate_rect(blit->dst_x, blit->dst_y, blit->w, blit->h);
}

int FramebufferDevice::fill_rect(const FbRect* rect) {
    if (!validate_rect(rect->x, rect->y, rect->width, rect->height)) {
        return -EINVAL;
    }

    auto backend = DisplayManager::primary();
    if (!backend.drv->fill_rect(rect->x, rect->y, rect->width, rect->height, rect->color)) {
        return -EIO;
    }

    return 0;
}

int FramebufferDevice::draw_rect_outline(const FbRectOutline* rect) {
    if (rect->thickness == 0) return -EINVAL;
    if (!validate_rect(rect->x, rect->y, rect->width, rect->height)) {
        return -EINVAL;
    }

    auto backend = DisplayManager::primary();
    auto* drv = backend.drv;

    if (!drv->fill_rect(rect->x, rect->y, rect->width, rect->thickness, rect->color)) return -EIO;

    // Bottom edge
    if (!drv->fill_rect(rect->x, rect->y + rect->height - rect->thickness, rect->width, rect->thickness, rect->color))
        return -EIO;

    if (rect->height > 2 * rect->thickness) {
        if (!drv->fill_rect(
            rect->x, rect->y + rect->thickness, rect->thickness, rect->height - 2 * rect->thickness, rect->color
        ))
            return -EIO;
    }

    if (rect->height > 2 * rect->thickness) {
        if (!drv->fill_rect(
            rect->x + rect->width - rect->thickness,
            rect->y + rect->thickness,
            rect->thickness,
            rect->height - 2 * rect->thickness,
            rect->color
        ))
            return -EIO;
    }

    return 0;
}

int FramebufferDevice::clear_screen(const FbClear* clear) {
    auto backend = DisplayManager::primary();
    if (!backend.drv->fill_rect(0, 0, backend.drv->screen_width_px(), backend.drv->screen_height_px(), clear->color)) {
        return -EIO;
    }

    return 0;
}

int FramebufferDevice::blit_pixels(const FbBlit* blit) {
    if (!validate_blit(blit)) return -EINVAL;

    auto backend = DisplayManager::primary();

    if (!backend.drv->blit_region(
        blit->pixels, blit->src_stride, blit->src_x, blit->src_y, blit->w, blit->h, blit->dst_x, blit->dst_y
    )) {
        return -EIO;
    }

    return 0;
}

int FramebufferDevice::blit_pixels_direct(const FbBlit* blit) {
    if (!validate_blit(blit)) return -EINVAL;

    auto backend = DisplayManager::primary();
    return backend.drv->blit_direct(
        blit->pixels, blit->src_stride, blit->src_x, blit->src_y, blit->w, blit->h, blit->dst_x, blit->dst_y
    );
}
