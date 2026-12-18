/**
 * @file dmesg.c
 * @brief dmesg: print the kernel log.
 *
 * the kernel keeps the last 64 KiB of its log; /dev/kmsg gives it as text.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(void)
{
    int fd = open("/dev/kmsg", O_RDONLY);
    if (fd < 0)
    {
        fprintf(stderr, "dmesg: /dev/kmsg: %s\n", strerror(errno));
        return 1;
    }
    char buffer[4096];
    ssize_t n;
    while ((n = read(fd, buffer, sizeof(buffer))) > 0)
    {
        if (write(STDOUT_FILENO, buffer, (size_t)n) != n)
        {
            return 1;
        }
    }
    close(fd);
    return n < 0 ? 1 : 0;
}
