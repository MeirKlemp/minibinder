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
    unsigned long arg = strtoul(argv[1], &end, 10), out;
    if (end == argv[1] || *end != '\0') {
        fputs("argument not a number\n", stderr);
        return 1;
    }
    if (errno == ERANGE || arg > 0xFFFFFFFFUL) {
        fputs("argument out of range\n", stderr);
        return 1;
    }

    if (minib_ping(arg, &out)) {
        perror("minib_ping");
        return 1;
    }

    printf("%lu\n", out);

    return 0;
}
