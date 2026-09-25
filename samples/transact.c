#include <minibinder.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <errno.h>

int main(int argc, const char **argv) {
    if (argc > 3) {
        fprintf(stderr, "usage: %s [code] [message]\n", argv[0]);
        return 1;
    }

    uint32_t code = 0;
    const char *message = NULL;

    if (argc > 1) {
        char *end;
        errno = 0;
        code = strtoul(argv[1], &end, 10);
        if (end == argv[1] || *end != '\0') {
            fputs("code not a number\n", stderr);
            return 1;
        }
        if (errno == ERANGE) {
            fputs("code out of range\n", stderr);
            return 1;
        }
    }
    if (argc > 2) {
        message = argv[2];
    }

    struct minib_driver d;
    int err;

    if ((err = minib_open(&d))) {
        fprintf(stderr, "minib_open: %s\n", minib_strerror(err));
        return 1;
    }

    struct minib_transaction t = {
        .code = code,
        .data =
            (struct minib_data){
                .buf = (void *)message,
                .size = strlen(message),
                .offsets = NULL,
                .nr_offsets = 0,
                .release = NULL,
            },
        .flags = 0,
    };

    struct minib_data reply;

    if ((err = minib_transact(&d, minib_ctx_manager_ref, &t, &reply))) {
        fprintf(stderr, "minib_transact: %s\n", minib_strerror(err));
        return 1;
    }

    if (reply.buf) {
        printf("got ");
        for (size_t i = 0; i < reply.size; i++) {
            printf("%02X ", ((uint8_t *)reply.buf)[i]);
        }
        putchar('\n');
    }

    if (reply.release)
        reply.release(&d, &reply);

    minib_close(&d);

    return 0;
}
