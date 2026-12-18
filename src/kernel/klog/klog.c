#include "klog.h"

#include "drivers/serial/serial.h"
#include "common/stdio.h"
#include "common/string.h"
#include "kernel/device/device.h"
#include "kernel/memory/heap.h"
#include "kernel/sync/spinlock.h"

#define EARLY_SIZE 4096         // the lines from before the heap
#define RING_SIZE  (64u * 1024u) // as Linux's log buffer, a power of two

// short tag printed at the start of each line, indexed by klog_level_t.
static const char *const level_tags[] = {
    "[DEBUG] ",
    "[INFO ] ",
    "[WARN ] ",
    "[ERROR] ",
};

static void (*echo)(char c);

// the log text for /dev/kmsg. "written" counts all the bytes since boot;
// the ring keeps the last size of them
static char early_ring[EARLY_SIZE];
static char *ring = early_ring;
static uint32_t ring_size = EARLY_SIZE;
static uint64_t written;
static spinlock_t ring_lock;

/** add one character to the ring (ring_lock held). */
static void ring_putchar(char c)
{
    ring[written & (ring_size - 1)] = c;
    written++;
}

static void ring_text(const char *text)
{
    while (*text)
    {
        ring_putchar(*text++);
    }
}

/** the oldest byte that the ring still has (ring_lock held). */
static uint64_t ring_start(void)
{
    return written > ring_size ? written - ring_size : 0;
}

void klog_set_echo(void (*putchar)(char c))
{
    echo = putchar;
}

static void echo_text(const char *text)
{
    while (*text)
        echo(*text++);
}

void klog_init(void)
{
    spinlock_init(&ring_lock);
    serial_initialize();
}

void klog_buffer_init(void)
{
    char *larger = kmalloc(RING_SIZE);
    if (!larger)
    {
        return;
    }
    uint32_t flags = spin_lock_irqsave(&ring_lock);
    uint64_t start = ring_start();
    for (uint64_t i = start; i < written; i++)
    {
        larger[i & (RING_SIZE - 1)] = ring[i & (ring_size - 1)];
    }
    ring = larger;
    ring_size = RING_SIZE;
    spin_unlock_irqrestore(&ring_lock, flags);
}

void klog(klog_level_t level, const char *fmt, ...)
{
    if (level < KLOG_LEVEL_DEBUG || level > KLOG_LEVEL_ERROR)
    {
        return;
    }

    serial_write(level_tags[level]);

    // reuse the stdio formatter, writing to serial
    va_list args;
    va_start(args, fmt);
    stdio_format_args(serial_putchar, fmt, args);
    va_end(args);
    serial_putchar('\n');

    // the formatter only calls ring_putchar, so the lock is not taken twice
    uint32_t flags = spin_lock_irqsave(&ring_lock);
    ring_text(level_tags[level]);
    va_start(args, fmt);
    stdio_format_args(ring_putchar, fmt, args);
    va_end(args);
    ring_putchar('\n');
    spin_unlock_irqrestore(&ring_lock, flags);

    if (echo)
    {
        echo_text(level_tags[level]);
        va_start(args, fmt);
        stdio_format_args(echo, fmt, args);
        va_end(args);
        echo_text("\r\n");
    }
}

#define KMSG_LINE 200 // longer lines are cut

static uint32_t kmsg_write(device_t *dev, uint64_t offset, const void *buf, uint32_t len)
{
    (void)dev;
    (void)offset;
    const char *in = buf;
    char line[KMSG_LINE + 1];
    uint32_t n = 0;
    for (uint32_t i = 0; i <= len; i++)
    {
        // a line ends at a newline or at the end of the write
        if (i == len || in[i] == '\n')
        {
            if (n > 0)
            {
                line[n] = '\0';
                klog(KLOG_LEVEL_INFO, "%s", line);
            }
            n = 0;
        }
        else if (n < KMSG_LINE && in[i] != '\r')
        {
            line[n++] = in[i];
        }
    }
    return len;
}

/**
 * read the log as one text: offset 0 is the oldest line that the ring
 * still has. a line can be cut at the start, after the ring went round.
 */
static uint32_t kmsg_read(device_t *dev, uint64_t offset, void *buf, uint32_t len)
{
    (void)dev;
    char *out = buf;
    uint32_t n = 0;
    uint32_t flags = spin_lock_irqsave(&ring_lock);
    for (uint64_t i = ring_start() + offset; i < written && n < len; i++)
    {
        out[n++] = ring[i & (ring_size - 1)];
    }
    spin_unlock_irqrestore(&ring_lock, flags);
    return n;
}

static const device_ops_t kmsg_ops = {
    .read = kmsg_read,
    .write = kmsg_write,
};

void klog_device_init(void)
{
    static device_t kmsg;
    strncpy(kmsg.name, "kmsg", DEVICE_NAME_MAX - 1);
    kmsg.type = DEVICE_TYPE_CHAR;
    kmsg.ops = &kmsg_ops;
    device_register(&kmsg);
}
