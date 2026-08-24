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

    struct minib_handle h;
    int err;
    if ((err = minib_open(&h))) {
        fprintf(stderr, "minib_open: %s\n", minib_strerror(err));
        return 1;
    }

    uint32_t out;
    if ((err = minib_ping(&h, arg, &out))) {
        fprintf(stderr, "minib_ping: %s\n", minib_strerror(err));
        return 1;
    }

    printf("%u\n", out);

    minib_close(&h);

    return 0;
}
