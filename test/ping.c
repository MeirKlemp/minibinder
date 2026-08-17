#include <minibinder.h>
#include <stdlib.h>
#include <stdio.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <errno.h>

int main(int argc, const char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s <number>\n", argv[0]);
        return 1;
    }

    char *end;
    errno = 0;
    unsigned long arg = strtoul(argv[1], &end, 10);
    if (end == argv[1] || *end != '\0') {
        fputs("argument not a number\n", stderr);
        return 1;
    }
    if (errno == ERANGE || arg > 0xFFFFFFFFUL) {
        fputs("argument out of range\n", stderr);
        return 1;
    }

    struct minib_ping p = {
        .in = (__u32)arg,
    };

    int fd = open("/dev/minibinder", O_RDWR);
    if (fd < 0) {
        perror("open");
        return 1;
    }

    if (ioctl(fd, MINIB_PING, &p) < 0) {
        perror("ioctl");
        close (fd);
        return 1;
    }

    printf("%d\n", p.out);

    close(fd);
    return 0;
}
