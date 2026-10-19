#include <minibinder.h>
#include <stdlib.h>
#include <stdio.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <errno.h>
#include <string.h>

#include "../include/uapi/minibinder.h"

static bool on_transact(struct minib_driver *d, struct minib_transaction *t,
                        struct minib_data *reply) {
    printf("service_manager: transaction with code %u from %u:%u, size=%lu, "
           "offsets=%lu\n",
           t->code, t->sender_euid, t->sender_pid, t->data.size,
           t->data.nr_offsets);

    struct minib_data data;

    const char *test = "test";

    data.buf = (void *)test;
    data.size = strlen(test);
    data.offsets = NULL;
    data.nr_offsets = 0;
    data.release = NULL;

    struct minib_transaction t2 = {
        .code = 0,
        .data = data,
        .flags = 0,
    };

    struct minib_data reply2;

    if (t->data.nr_offsets) {
        struct minib_object_ref target_ref;
        memcpy(&target_ref, t->data.buf + t->data.offsets[0], sizeof(target_ref));
        struct minib_ref target = { .handle = target_ref.ptr };

        int err = minib_transact(d, target, &t2, &reply2);
        if (err) {
            fprintf(stderr, "minib_transact: %s\n", minib_strerror(err));
            return false;
        }
    }

    size_t reply_size = t->data.size;
    void *reply_buf = malloc(reply_size);
    if (!reply_buf)
        return false;

    memcpy(reply_buf, t->data.buf, reply_size);
    reply->buf = reply_buf;
    reply->size = t->data.size;
    reply->offsets = t->data.offsets;
    reply->nr_offsets = t->data.nr_offsets;
    reply->release = minib_data_release;
    return true;
}

int main(int argc, const char **argv) {
    (void)argc;
    (void)argv;

    struct minib_driver d;
    struct minib_object o = { .on_transact = &on_transact };
    int err;

    if ((err = minib_open(&d))) {
        fprintf(stderr, "minib_open: %s\n", minib_strerror(err));
        return 1;
    }

    if ((err = minib_set_ctx_manager(&d, &o))) {
        fprintf(stderr, "minib_set_ctx_manager: %s\n", minib_strerror(err));
        return 1;
    }

    minib_create_thread_pool(&d);

    minib_join_thread_pool(&d);

    minib_close(&d);

    puts("service_service: I'm out!");

    return 0;
}
