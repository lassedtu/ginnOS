#include "fb.h"
#include "kernel/console/console.h"
#include "kernel/errno.h"
#include "kernel/usermode/uaccess.h"

#include "arch/x86/cpu/paging.h"
#include "arch/arch.h"
#include "kernel/device/device.h"
#include "kernel/memory/heap.h"
#include "kernel/memory/mman.h"
#include "kernel/memory/mmio.h"
#include "kernel/process/process.h"
#include "drivers/video/display.h"
#include "kernel/memory/pmm.h"
#include "common/fb/fb_ioctl.h"
#include "common/boot/video_modes.h"
#include "common/memory.h"
#include "common/string.h"

/**
 * @file fb.c
 * @brief linear framebuffer driver implementation.
 *
 * drawing is double-buffered: ops render into a RAM back buffer and mark the
 * touched scanlines dirty; fb_flush() copies just those rows out to the slow,
 * uncached linear framebuffer. if the back buffer can't be allocated the
 * driver falls back to writing the LFB directly (draw_target == fb.addr) and
 * fb_flush becomes a no-op.
 *
 * a display driver (drivers/video/display.h) can change the mode: the
 * framebuffer then moves, and the back buffer is made again at the new
 * size with the old picture in its top left corner.
 */

static fb_info_t fb;
static bool fb_ready;

// the process that has the screen (FBIO_GRAPHICS), 0 for none. while one
// has it, fb_flush leaves the screen alone; the console still draws into
// the back buffer, so its text is there when the screen comes back.
static uint32_t graphics_owner;
static bool cursor_shown; // the card shows a pointer for the owner

/**
 * hide the card's pointer when the owner of the screen is gone.
 */
static void cursor_off(void)
{
    const display_driver_t *driver = display_driver();
    if (cursor_shown && driver && driver->cursor_set)
    {
        driver->cursor_set(NULL, 0, 0);
    }
    cursor_shown = false;
}

// where drawing lands: the back buffer when double-buffered, else the LFB.
static uint8_t *draw_target;
static uint8_t *back_buffer;

// dirty scanline range [dirty_top, dirty_bottom) pending flush; empty when
// dirty_top >= dirty_bottom.
static uint32_t dirty_top;
static uint32_t dirty_bottom;

/**
 * mark scanlines [y, y+h) as needing a flush to the visible framebuffer.
 */
static void mark_dirty(uint32_t y, uint32_t h)
{
    if (!back_buffer)
    {
        return;
    }
    uint32_t bottom = y + h;
    if (bottom > fb.height)
    {
        bottom = fb.height;
    }
    if (dirty_top >= dirty_bottom)
    {
        dirty_top = y;
        dirty_bottom = bottom;
    }
    else
    {
        if (y < dirty_top)
        {
            dirty_top = y;
        }
        if (bottom > dirty_bottom)
        {
            dirty_bottom = bottom;
        }
    }
}

/**
 * device mmap op: map the linear framebuffer into a process at the address the
 * mmap syscall reserved. this is the FB6 path that replaces the interim
 * SYS_fbmap: the LFB's physical frames are shared with the kernel mapping, so
 * this just adds a user alias in the process page directory. eager, no demand
 * paging; the frames are device memory (outside PMM) so teardown skips them.
 */
static int32_t fb_dev_mmap(device_t *dev, addr_space_t as, uintptr_t virt,
                           size_t length, int prot, uint64_t offset)
{
    (void)dev;

    if (!fb_ready)
    {
        return -ENODEV;
    }

    uint32_t fb_bytes = fb.height * fb.pitch;

    // clamp the request to the framebuffer; reject an offset past the end.
    if (offset >= fb_bytes)
    {
        return -EINVAL;
    }
    if (length > fb_bytes - offset)
    {
        length = (size_t)(fb_bytes - offset);
    }

    // writable unless the caller asked for a read-only mapping. shared, so
    // a fork does not copy it
    uint32_t flags = (prot & PROT_WRITE) ? MMU_USER_RW : MMU_FLAG_PRESENT | MMU_FLAG_USER;
    flags |= MMU_FLAG_SHARED;

    phys_addr_t phys = fb.phys + offset;
    phys_addr_t phys_start = PAGE_ALIGN_DOWN(phys);
    phys_addr_t phys_end = PAGE_ALIGN_UP(phys + length);

    uintptr_t v = virt;
    for (phys_addr_t p = phys_start; p < phys_end; p += PAGE_SIZE)
    {
        if (arch_map_page(as, v, p, flags) != 0)
        {
            return -ENOMEM;
        }
        // a framebuffer in RAM (virtio-gpu): the mapping holds a reference,
        // which the unmap drops, so the frames outlive a mode change while
        // they are still mapped
        if (pmm_owns(p))
        {
            pmm_page_ref(phys_to_virt(p));
        }
        v += PAGE_SIZE;
    }

    return 0;
}

/**
 * device size op: total addressable framebuffer bytes.
 */
static uint64_t fb_dev_size(device_t *dev)
{
    (void)dev;
    return fb_ready ? fb.height * fb.pitch : 0;
}

/**
 * device read op: copy framebuffer bytes out at an offset (so `cat /dev/fb0`
 * dumps the screen). reads from the visible LFB, clamped to the fb size.
 */
static uint32_t fb_dev_read(device_t *dev, uint64_t offset, void *buf, uint32_t len)
{
    (void)dev;

    if (!fb_ready)
    {
        return 0;
    }

    uint32_t total = fb.height * fb.pitch;
    if (offset >= total)
    {
        return 0; // at or past end
    }
    if (len > total - offset)
    {
        len = (uint32_t)(total - offset);
    }

    memcpy(buf, fb.addr + (uint32_t)offset, len);
    return len;
}

/**
 * device write op: copy bytes into the framebuffer at an offset. writes go to
 * the visible LFB (this is the raw fbdev path; the console back buffer is a
 * separate concern). clamped to the fb size.
 */
static uint32_t fb_dev_write(device_t *dev, uint64_t offset, const void *buf, uint32_t len)
{
    (void)dev;

    if (!fb_ready)
    {
        return 0;
    }

    uint32_t total = fb.height * fb.pitch;
    if (offset >= total)
    {
        return 0;
    }
    if (len > total - offset)
    {
        len = (uint32_t)(total - offset);
    }

    memcpy(fb.addr + (uint32_t)offset, buf, len);
    return len;
}

/**
 * fill an fb_bitfield_t from a channel size/shift pair.
 */
static void fb_fill_bitfield(fb_bitfield_t *bf, uint8_t size, uint8_t shift)
{
    bf->offset = shift;
    bf->length = size;
    bf->msb_right = 0;
}

/**
 * device ioctl op: the Linux-style fbdev screeninfo requests.
 * GET_FSCREENINFO / GET_VSCREENINFO fill the caller's struct from fb_info;
 * PUT_VSCREENINFO validates against the single fixed mode (no mode-setting yet).
 */
static int32_t fb_dev_ioctl(device_t *dev, uint32_t request, void *arg)
{
    (void)dev;

    if (!fb_ready)
    {
        return -ENODEV;
    }

    switch (request)
    {
    case FBIOGET_FSCREENINFO:
    {
        // filled in kernel memory, then copied out: arg is a user pointer
        fb_fix_screeninfo_t fix;
        memset(&fix, 0, sizeof(fix));
        strncpy(fix.id, "ginnfb", sizeof(fix.id) - 1);
        fix.smem_start = (uint32_t)fb.phys;
        fix.smem_len = fb.height * fb.pitch;
        fix.type = FB_TYPE_PACKED_PIXELS;
        fix.visual = FB_VISUAL_TRUECOLOR;
        fix.line_length = fb.pitch;
        return kerr_failed(copy_to_user(arg, &fix, sizeof(fix))) ? -EFAULT : 0;
    }

    case FBIOGET_VSCREENINFO:
    {
        fb_var_screeninfo_t var;
        memset(&var, 0, sizeof(var));
        var.xres = fb.width;
        var.yres = fb.height;
        var.xres_virtual = fb.width;
        var.yres_virtual = fb.height;
        var.bits_per_pixel = fb.bpp;
        fb_fill_bitfield(&var.red, fb.red_size, fb.red_shift);
        fb_fill_bitfield(&var.green, fb.green_size, fb.green_shift);
        fb_fill_bitfield(&var.blue, fb.blue_size, fb.blue_shift);
        fb_fill_bitfield(&var.transp, 0, 0); // no alpha
        return kerr_failed(copy_to_user(arg, &var, sizeof(var))) ? -EFAULT : 0;
    }

    case FBIOPUT_VSCREENINFO:
    {
        fb_var_screeninfo_t var;
        if (kerr_failed(copy_from_user(&var, arg, sizeof(var))))
        {
            return -EFAULT;
        }
        if (var.xres == fb.width && var.yres == fb.height &&
            (var.bits_per_pixel == fb.bpp || var.bits_per_pixel == 0))
        {
            return 0;
        }
        if (var.bits_per_pixel != 32 && var.bits_per_pixel != 0)
        {
            return -EINVAL;
        }
        return fb_set_mode(var.xres, var.yres) ? 0 : -EINVAL;
    }

    case FBIO_FLUSH:
    {
        fb_rect_t r;
        if (kerr_failed(copy_from_user(&r, arg, sizeof(r))))
        {
            return -EFAULT;
        }
        const display_driver_t *driver = display_driver();
        if (driver && driver->flush && r.x < fb.width && r.y < fb.height)
        {
            uint32_t w = r.width < fb.width - r.x ? r.width : fb.width - r.x;
            uint32_t h = r.height < fb.height - r.y ? r.height : fb.height - r.y;
            if (w && h)
            {
                driver->flush(r.x, r.y, w, h);
            }
        }
        return 0;
    }

    case FBIO_GRAPHICS:
    {
        int32_t on;
        if (kerr_failed(copy_from_user(&on, arg, sizeof(on))))
        {
            return -EFAULT;
        }
        process_t *self = process_current();
        if (!self)
        {
            return -EINVAL;
        }
        fb_flush(); // gives the screen back if its owner has ended
        if (on)
        {
            if (graphics_owner && graphics_owner != self->pid)
            {
                return -EBUSY;
            }
            graphics_owner = self->pid;
        }
        else if (graphics_owner == self->pid)
        {
            cursor_off();
            fb_release_graphics();
        }
        return 0;
    }

    case FBIO_CURSOR:
    case FBIO_CURSOR_MOVE:
    {
        const display_driver_t *driver = display_driver();
        process_t *self = process_current();
        if (!driver || !driver->cursor_set || !driver->cursor_move)
        {
            return -ENOTTY;
        }
        if (!self || graphics_owner != self->pid)
        {
            return -EBUSY;
        }
        if (request == FBIO_CURSOR_MOVE)
        {
            fb_point_t at;
            if (kerr_failed(copy_from_user(&at, arg, sizeof(at))))
            {
                return -EFAULT;
            }
            if (cursor_shown)
            {
                driver->cursor_move(at.x, at.y);
            }
            return 0;
        }
        // too large for the kernel stack, and kept off the kernel image;
        // only the owner uses it
        static fb_cursor_t *cursor;
        if (!cursor && !(cursor = kmalloc(sizeof(*cursor))))
        {
            return -ENOMEM;
        }
        if (kerr_failed(copy_from_user(cursor, arg, sizeof(*cursor))))
        {
            return -EFAULT;
        }
        if (!driver->cursor_set(cursor->shown ? cursor->pixels : NULL, cursor->x, cursor->y))
        {
            return -EIO;
        }
        cursor_shown = cursor->shown != 0;
        return 0;
    }

    case FBIOGET_MODE:
    {
        fb_mode_t mode;
        if (kerr_failed(copy_from_user(&mode, arg, sizeof(mode))))
        {
            return -EFAULT;
        }
        const boot_video_mode_t *modes;
        uint32_t count = boot_video_modes(&modes);
        mode.preferred = 0;
        if (display_driver())
        {
            bool preferred;
            if (!display_mode_at(mode.index, &mode.width, &mode.height, &preferred))
            {
                return -EINVAL;
            }
            mode.bpp = 32;
            mode.preferred = preferred;
        }
        else if (count == 0)
        {
            // no list from the bootloader: the current mode is the only one
            if (mode.index != 0)
            {
                return -EINVAL;
            }
            mode.width = fb.width;
            mode.height = fb.height;
            mode.bpp = fb.bpp;
        }
        else
        {
            if (mode.index >= count)
            {
                return -EINVAL;
            }
            mode.width = modes[mode.index].width;
            mode.height = modes[mode.index].height;
            mode.bpp = modes[mode.index].bpp;
        }
        mode.current = mode.width == fb.width && mode.height == fb.height && mode.bpp == fb.bpp;
        return kerr_failed(copy_to_user(arg, &mode, sizeof(mode))) ? -EFAULT : 0;
    }

    default:
        return -ENOTTY; // unknown request
    }
}

// device ops for fb0: the Linux-style fbdev surface. mmap for zero-copy
// drawing; read/write so `cat /dev/fb0` works; ioctl for fix/var screeninfo.
static const device_ops_t fb_device_ops = {
    .mmap = fb_dev_mmap,
    .read = fb_dev_read,
    .write = fb_dev_write,
    .size = fb_dev_size,
    .ioctl = fb_dev_ioctl,
};

bool fb_init(const boot_info_t *boot)
{
    uint64_t phys = boot ? ((uint64_t)boot->framebuffer_addr_high << 32) | boot->framebuffer_addr : 0;
    if (!boot || boot->framebuffer_type == 0 || phys == 0 || (uint64_t)(phys_addr_t)phys != phys)
    {
        fb_ready = false;
        return false;
    }

    fb.phys = (phys_addr_t)phys;
    fb.width = boot->framebuffer_width;
    fb.height = boot->framebuffer_height;
    fb.pitch = boot->framebuffer_pitch;
    fb.bpp = boot->framebuffer_bpp;
    fb.bytes_pp = (uint8_t)(boot->framebuffer_bpp / 8);
    fb.red_size = boot->framebuffer_red_size;
    fb.red_shift = boot->framebuffer_red_shift;
    fb.green_size = boot->framebuffer_green_size;
    fb.green_shift = boot->framebuffer_green_shift;
    fb.blue_size = boot->framebuffer_blue_size;
    fb.blue_shift = boot->framebuffer_blue_shift;

    // only 24- and 32-bpp direct colour are supported (what FB0 selects).
    if (fb.bytes_pp != 3 && fb.bytes_pp != 4)
    {
        fb_ready = false;
        return false;
    }

    // the LFB lies outside RAM, so it is not in the direct map: map it into
    // the kernel's MMIO window
    fb.addr = (uint8_t *)ioremap_wc(fb.phys, fb.height * fb.pitch);
    if (!fb.addr)
    {
        fb_ready = false;
        return false;
    }

    // try to allocate a RAM back buffer for double buffering. on failure we
    // simply draw straight to the LFB (draw_target == fb.addr).
    uint32_t fb_bytes = fb.height * fb.pitch;
    back_buffer = (uint8_t *)kmalloc(fb_bytes);
    draw_target = back_buffer ? back_buffer : fb.addr;
    dirty_top = 0;
    dirty_bottom = 0;

    fb_ready = true;

    // register with the device model.
    static device_t fb_device;
    strncpy(fb_device.name, "fb0", DEVICE_NAME_MAX - 1);
    fb_device.name[DEVICE_NAME_MAX - 1] = '\0';
    fb_device.type = DEVICE_TYPE_CHAR;
    fb_device.ops = &fb_device_ops;
    fb_device.driver_data = &fb;
    device_register(&fb_device);

    return true;
}

bool fb_available(void)
{
    return fb_ready;
}

const fb_info_t *fb_get_info(void)
{
    return &fb;
}

/**
 * scale an 8-bit channel value down to a field of the given width, then shift
 * it into place. for 8-bit channels this is just a shift.
 */
static uint32_t pack_channel(uint8_t value, uint8_t size, uint8_t shift)
{
    if (size >= 8)
    {
        return (uint32_t)value << shift;
    }
    // narrow the 8-bit value to the field width (e.g. 5- or 6-bit channels).
    return (uint32_t)(value >> (8 - size)) << shift;
}

uint32_t fb_pack_rgb(uint8_t r, uint8_t g, uint8_t b)
{
    return pack_channel(r, fb.red_size, fb.red_shift) |
           pack_channel(g, fb.green_size, fb.green_shift) |
           pack_channel(b, fb.blue_size, fb.blue_shift);
}

/**
 * store a packed pixel at a byte offset, writing bytes_pp bytes.
 */
static inline void store_pixel(uint32_t offset, uint32_t pixel)
{
    if (fb.bytes_pp == 4)
    {
        *(uint32_t *)(draw_target + offset) = pixel;
    }
    else
    {
        // 24-bpp: write three bytes, low-to-high.
        draw_target[offset + 0] = (uint8_t)(pixel & 0xFF);
        draw_target[offset + 1] = (uint8_t)((pixel >> 8) & 0xFF);
        draw_target[offset + 2] = (uint8_t)((pixel >> 16) & 0xFF);
    }
}

void fb_put_pixel(uint32_t x, uint32_t y, uint32_t pixel)
{
    if (!fb_ready || x >= fb.width || y >= fb.height)
    {
        return;
    }

    store_pixel(y * fb.pitch + x * fb.bytes_pp, pixel);
    mark_dirty(y, 1);
}

void fb_fill_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t pixel)
{
    if (!fb_ready)
    {
        return;
    }

    // clip to the framebuffer.
    if (x >= fb.width || y >= fb.height)
    {
        return;
    }
    if (x + w > fb.width)
    {
        w = fb.width - x;
    }
    if (y + h > fb.height)
    {
        h = fb.height - y;
    }

    for (uint32_t row = 0; row < h; row++)
    {
        uint32_t offset = (y + row) * fb.pitch + x * fb.bytes_pp;
        for (uint32_t col = 0; col < w; col++)
        {
            store_pixel(offset, pixel);
            offset += fb.bytes_pp;
        }
    }

    mark_dirty(y, h);
}

void fb_clear(uint32_t pixel)
{
    if (!fb_ready)
    {
        return;
    }

    fb_fill_rect(0, 0, fb.width, fb.height, pixel);
}

void fb_copy_rect(uint32_t dst_x, uint32_t dst_y,
                  uint32_t src_x, uint32_t src_y,
                  uint32_t w, uint32_t h)
{
    if (!fb_ready)
    {
        return;
    }

    // the text grid can be larger than a smaller mode set after it
    uint32_t bottom = dst_y > src_y ? dst_y : src_y;
    uint32_t right = dst_x > src_x ? dst_x : src_x;
    if (bottom >= fb.height || right >= fb.width)
    {
        return;
    }
    h = h < fb.height - bottom ? h : fb.height - bottom;
    w = w < fb.width - right ? w : fb.width - right;

    // top-to-bottom row order is safe when moving up (dst_y < src_y), which is
    // how the terminal scrolls.
    for (uint32_t row = 0; row < h; row++)
    {
        uint8_t *dst = draw_target + (dst_y + row) * fb.pitch + dst_x * fb.bytes_pp;
        uint8_t *src = draw_target + (src_y + row) * fb.pitch + src_x * fb.bytes_pp;
        memcpy(dst, src, w * fb.bytes_pp);
    }

    mark_dirty(dst_y, h);
}

/**
 * true while a live process has the screen. an owner that has ended (or
 * is a zombie) gives the screen back here.
 */
static bool graphics_taken(void)
{
    if (!graphics_owner)
    {
        return false;
    }
    process_t *owner = process_get(graphics_owner);
    bool alive = owner && owner->state != PROC_STATE_ZOMBIE;
    if (!alive)
    {
        cursor_off();
        fb_release_graphics();
    }
    return alive;
}

void fb_release_graphics(void)
{
    graphics_owner = 0;
    if (back_buffer)
    {
        // the whole console comes back
        dirty_top = 0;
        dirty_bottom = fb.height;
    }
}

void fb_flush(void)
{
    if (!fb_ready || !back_buffer || dirty_top >= dirty_bottom || graphics_taken())
    {
        return;
    }

    // copy the dirty scanline span from the back buffer to the LFB in one go.
    uint32_t offset = dirty_top * fb.pitch;
    uint32_t bytes = (dirty_bottom - dirty_top) * fb.pitch;
    memcpy(fb.addr + offset, back_buffer + offset, bytes);
    const display_driver_t *driver = display_driver();
    if (driver && driver->flush)
    {
        driver->flush(0, dirty_top, fb.width, dirty_bottom - dirty_top);
    }

    dirty_top = 0;
    dirty_bottom = 0;
}

bool fb_set_mode(uint32_t width, uint32_t height)
{
    const display_driver_t *driver = display_driver();
    if (!fb_ready || !driver || width == 0 || height == 0 || width > driver->max_width ||
        height > driver->max_height)
    {
        return false;
    }
    display_surface_t s;
    if (!driver->set_mode(width, height, &s))
    {
        return false;
    }

    // a back buffer of the new size, with the old picture in its top left
    // corner. without memory for it, drawing goes to the screen itself.
    uint8_t *next = back_buffer ? kmalloc(s.height * s.pitch) : NULL;
    if (next)
    {
        memset(next, 0, s.height * s.pitch);
        uint32_t rows = fb.height < s.height ? fb.height : s.height;
        uint32_t bytes = (fb.width < s.width ? fb.width : s.width) * 4;
        for (uint32_t y = 0; fb.bytes_pp == 4 && y < rows; y++)
        {
            memcpy(next + y * s.pitch, back_buffer + y * fb.pitch, bytes);
        }
    }

    // the console draws into the back buffer: it waits while it changes
    uint32_t flags = console_lock_acquire();
    uint8_t *old = back_buffer;
    back_buffer = next;
    fb.phys = s.phys;
    fb.addr = s.addr;
    fb.width = s.width;
    fb.height = s.height;
    fb.pitch = s.pitch;
    fb.bpp = 32;
    fb.bytes_pp = 4;
    fb.red_size = fb.green_size = fb.blue_size = 8;
    fb.red_shift = 16;
    fb.green_shift = 8;
    fb.blue_shift = 0;
    draw_target = back_buffer ? back_buffer : fb.addr;
    dirty_top = 0;
    dirty_bottom = fb.height;
    console_lock_release(flags);
    kfree(old);

    fb_flush();
    display_event(FB_EVENT_MODE, fb.width, fb.height);
    return true;
}
