#include "ktest.h"

#include "common/memory.h"
#include "common/string.h"
#include "kernel/device/device.h"
#include "kernel/klog/klog.h"
#include "kernel/memory/heap.h"

#define LOG_BYTES (64u * 1024u)

/**
 * read the whole log through /dev/kmsg into a heap buffer of
 * LOG_BYTES + 1 bytes, and end it with a zero.
 * @return the length, or 0 if it cannot be read.
 */
static uint32_t read_log(char *buffer)
{
    device_t *kmsg = device_find("kmsg");
    if (!kmsg || !kmsg->ops || !kmsg->ops->read)
    {
        return 0;
    }
    uint32_t length = 0;
    uint32_t n;
    // small reads, as a program does: each continues at its offset
    while (length < LOG_BYTES &&
           (n = kmsg->ops->read(kmsg, length, buffer + length, 1000)) > 0)
    {
        length += n;
    }
    buffer[length] = '\0';
    return length;
}

/** true if text has part. */
static bool contains(const char *text, const char *part)
{
    size_t length = strlen(part);
    for (; *text; text++)
    {
        if (strncmp(text, part, length) == 0)
        {
            return true;
        }
    }
    return false;
}

KTEST(klog_lines_can_be_read_from_kmsg)
{
    char *buffer = kmalloc(LOG_BYTES + 1);
    KEXPECT(buffer != NULL);
    if (!buffer)
    {
        return;
    }

    klog(KLOG_LEVEL_WARN, "ktest: a line for %s", "kmsg");
    KEXPECT(read_log(buffer) > 0);
    KEXPECT(contains(buffer, "[WARN ] ktest: a line for kmsg\n"));

    // more than the ring holds: the oldest lines go, the newest stay. long
    // lines, because each line also scrolls the console, which is slow
    char fill[181];
    memset(fill, 'x', sizeof(fill) - 1);
    fill[sizeof(fill) - 1] = '\0';
    for (uint32_t i = 0; i < 400; i++)
    {
        klog(KLOG_LEVEL_DEBUG, "ktest: %u %s", i, fill);
    }
    klog(KLOG_LEVEL_INFO, "ktest: the last line");
    KEXPECT_EQ(read_log(buffer), LOG_BYTES);
    KEXPECT(!contains(buffer, "ktest: a line for kmsg"));
    KEXPECT(contains(buffer, "[INFO ] ktest: the last line\n"));
    kfree(buffer);
}
