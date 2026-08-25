#include <minibinder.h>
#include <stdlib.h>
#include <stdio.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <errno.h>

static bool on_transact(uint32_t code, struct minib_data *data,
                        struct minib_data *reply, uint32_t flags) {
    (void)data;
    (void)reply;
    (void)flags;

    printf("transaction with code %u\n", code);
    return true;
}

int main(int argc, const char **argv) {
    (void)argc;
    (void)argv;

    struct minib_handle h;
    struct minib_object o = { .on_transact = &on_transact };
    int err;

    if ((err = minib_open(&h))) {
        fprintf(stderr, "minib_open: %s\n", minib_strerror(err));
        return 1;
    }

    if ((err = minib_set_ctx_manager(&h, &o))) {
        fprintf(stderr, "minib_set_ctx_manager: %s\n", minib_strerror(err));
        return 1;
    }

    minib_close(&h);

    return 0;
}
