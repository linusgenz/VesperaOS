/**
 * @file framebuffer_ioctl.h
 * VesperaOS - operating system for the x86_64 architecture
 *
 * Copyright (c) 2025 Linus Genz <mail@linusgenz.dev>
 *
 * Created by Linus Genz on 01.01.26.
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
#ifndef VESPERAOS_IOCTL_FRAMEBUFFER_H
#define VESPERAOS_IOCTL_FRAMEBUFFER_H

#include <vespera/types.h>
#include <vespera/ioctl.h>

/**
 * @brief Describes the framebuffer's display properties and capabilities.
 */
typedef struct fb_info
{
    uint32_t width; ///< Screen width in pixels
    uint32_t height; ///< Screen height in pixels
    uint32_t bpp; ///< Bytes per pixel
    uint32_t pitch;
    ///< Bytes per scanline. There is no guarantee that bytes per scanline will correspond to “(width * bytes_per_pixel)”.
    uint32_t is_primary; ///< 1 if this is the primary display, 0 otherwise
} fb_info_t;

/**
 * @brief Defines a filled rectangle to be drawn on the framebuffer.
 *
 * The rectangle is filled with a solid color specified in ARGB format.
 */
typedef struct fb_rect
{
    uint32_t x; ///< X coordinate of top-left corner
    uint32_t y; ///< Y coordinate of top-left corner
    uint32_t width; ///< Width of the rectangle in pixels
    uint32_t height; ///< Height of the rectangle in pixels
    uint32_t color; ///< Fill color in ARGB format (0xAARRGGBB)
} fb_rect_t;

/**
 * @brief Defines a rectangle outline (border) to be drawn on the framebuffer.
 *
 * Only the border of the rectangle is drawn, with configurable thickness.
 */
typedef struct fb_rect_outline
{
    uint32_t x; ///< X coordinate of top-left corner
    uint32_t y; ///< Y coordinate of top-left corner
    uint32_t width; ///< Width of the rectangle in pixels
    uint32_t height; ///< Height of the rectangle in pixels
    uint32_t color; ///< Border color in ARGB format (0xAARRGGBB)
    uint32_t thickness; ///< Border thickness in pixels
} fb_rect_outline_t;

/**
 * @brief Specifies a color to clear the entire screen with.
 */
typedef struct fb_clear
{
    uint32_t color; ///< Clear color in ARGB format (0xAARRGGBB)
} fb_clear_t;

/**
 * @brief Describes a rectangular pixel buffer transfer (blit) operation.
 *
 * Copies a rectangular region from a source pixel buffer in userspace
 * to the framebuffer.
 *
 * All pixels are expected to use ARGB format (0xAARRGGBB).
 */
typedef struct fb_blit {
    /**
     * @brief Pointer to the top-left pixel of the full source buffer.
     */
    const void* pixels;

    /**
     * @brief Width of the full source buffer in pixels.
     *
     * Also acts as the source stride.
     */
    uint32_t src_stride;

    /**
     * @brief Height of the full source buffer in pixels.
     */
    uint32_t src_height;

    /**
     * @brief X coordinate of the source rectangle inside the source buffer.
     */
    uint32_t src_x;

    /**
     * @brief Y coordinate of the source rectangle inside the source buffer.
     */
    uint32_t src_y;

    /**
     * @brief Width of the region to copy in pixels.
     */
    uint32_t width;

    /**
     * @brief Height of the region to copy in pixels.
     */
    uint32_t height;

    /**
     * @brief X coordinate on the framebuffer where the region is rendered.
     */
    uint32_t dst_x;

    /**
     * @brief Y coordinate on the framebuffer where the region is rendered.
     */
    uint32_t dst_y;

} fb_blit_t;

typedef struct fb_cursor_image {
    const uint32_t* pixels;  // ARGB8888 (0xAARRGGBB, pre-multiplied alpha)
    uint32_t width;          // 1..256
    uint32_t height;         // 1..256
    int32_t hotspot_x;       // Hotspot relative to the upper-left corner
    int32_t hotspot_y;
} fb_cursor_image_t;

typedef struct fb_cursor_pos {
    int32_t x;               // Screen coordinate of the hotspot (may be negative)
    int32_t y;
} fb_cursor_pos_t;

/**
 * @brief IOCTL code to retrieve framebuffer information.
 *
 * Pass a pointer to fb_info struct to receive display properties.
 */
#define FB_IOCTL_GET_INFO           IOR('F', 0x00, fb_info_t)

/**
 * @brief IOCTL code to get the kernel device ID of the backing device.
 *
 * Pass a pointer to uint32_t to receive the device ID.
 */
#define FB_IOCTL_GET_BACKING_DEVID  IOR('F', 0x01, uint32_t)

/**
 * @brief IOCTL code to draw a filled rectangle.
 *
 * Pass a pointer to fb_rect struct with rectangle parameters.
 */
#define FB_IOCTL_FILL_RECT          IOW('F', 0x02, fb_rect_t)

/**
 * @brief IOCTL code to draw a rectangle outline (border only).
 *
 * Pass a pointer to fb_rect_outline struct with border parameters.
 */
#define FB_IOCTL_DRAW_RECT          IOW('F', 0x03, fb_rect_outline_t)

/**
 * @brief IOCTL code to clear the entire screen with a solid color.
 *
 * Pass a pointer to fb_clear struct with the clear color.
 */
#define FB_IOCTL_CLEAR              IOW('F', 0x04, fb_clear_t)

/**
 * @brief IOCTL code to copy a pixel buffer to the framebuffer.
 *
 * Pass a pointer to fb_blit struct containing the buffer and destination.
 * The buffer must contain ARGB pixels (0xAARRGGBB format).
 */
#define FB_IOCTL_BLIT               IOW('F', 0x05, fb_blit_t)

#define FB_IOCTL_PRESENT               IO('F', 0x06)

#define FB_IOCTL_PRESENT_ASYNC _IO('F', 0x7)

/**
 * @brief Uploads a hardware cursor image and sets its hotspot.
 * Returns -EUNSUPPORTED if the active render driver has no HW cursor.
 */
#define FB_IOCTL_CURSOR_SET_IMAGE   IOW('F', 0x08, fb_cursor_image_t)

/**
 * @brief Moves the hardware cursor hotspot to (x, y).
 * Takes effect on the next VBlank without requiring FB_IOCTL_PRESENT.
 */
#define FB_IOCTL_CURSOR_MOVE        IOW('F', 0x09, fb_cursor_pos_t)

/**
 * @brief Shows (1) or hides (0) the hardware cursor.
 * Pass a pointer to uint32_t.
 * By default the cursor is hidden and has to be enabled with this ioctl
 */
#define FB_IOCTL_CURSOR_VISIBLE     IOW('F', 0x10, uint32_t)

/**
 * @brief Acquires exclusive display master ownership of /dev/fb0.
 *
 * Detaches the kernel console terminal from presenting to the framebuffer
 * (console output continues to be recorded in scrollback and serial/DbC logs).
 * Returns -EBUSY if another open file handle currently owns the display.
 * Ownership is automatically released when the file descriptor is closed.
 */
#define FB_IOCTL_ACQUIRE            IO('F', 0x11)

/**
 * @brief Releases display master ownership and restores kernel console rendering.
 */
#define FB_IOCTL_RELEASE            IO('F', 0x12)

/**
 * @brief Blits a pixel buffer directly to the visible frontbuffer and presents
 *        immediately, bypassing any driver shadow backbuffer.
 *
 * Drivers that require double-buffered async page flips (e.g. Intel KMS)
 * return -EUNSUPPORTED so callers fall back to FB_IOCTL_BLIT +
 * FB_IOCTL_PRESENT_ASYNC.
 */
#define FB_IOCTL_BLIT_DIRECT        IOW('F', 0x13, fb_blit_t)

#endif //VESPERAOS_IOCTL_FRAMEBUFFER_H
