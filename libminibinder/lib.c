#include <uapi/minibinder.h>
#include <minibinder.h>

#include <errno.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>

int minib_ping(unsigned long in, unsigned long *out) {
    struct minib_ping p = {
        .in = (__u32)in,
    };

    int fd = open("/dev/minibinder", O_RDWR);
    if (fd < 0) {
        return -errno;
    }

    if (ioctl(fd, MINIB_PING, &p) < 0) {
        close (fd);
        return -errno;
    }

    *out = (unsigned long)p.out;

    close(fd);
    return 0;
}
