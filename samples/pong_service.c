#include <minibinder.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <errno.h>

static bool on_transact(struct minib_driver *d, struct minib_transaction *t,
                        struct minib_data *reply) {
    printf("pong_service: transaction with code %u from (%u,%u)\n", t->code,
           t->sender_pid, t->sender_euid);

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

int main(void) {
    struct minib_driver d;
    struct minib_data data;
    struct minib_object obj = { .on_transact = on_transact };
    uint32_t offsets[1];
    void *buf = NULL;
    int err;

    if ((err = minib_open(&d))) {
        fprintf(stderr, "minib_open: %s\n", minib_strerror(err));
        return 1;
    }

    minib_create_thread_pool(&d);

    buf = malloc(24);
    if (!buf) {
        fprintf(stderr, "malloc: %s\n", minib_strerror(errno));
        return 1;
    }

    data.buf = buf;
    data.size = 24;
    data.offsets = offsets;
    data.nr_offsets = 1;
    data.release = minib_data_release;

    // service name
    err = minib_write_string(&data, "pong", 4, 0);
    if (err) {
        fprintf(stderr, "minib_write_string: %s\n", minib_strerror(err));
        return 1;
    }

    // service object
    offsets[0] = 8;
    err = minib_write_object(&data, &obj, 8);
    if (err) {
        fprintf(stderr, "minib_write_object: %s\n", minib_strerror(err));
        return 1;
    }

    struct minib_transaction t = {
        .code = 0,
        .data = data,
        .flags = 0,
    };

    struct minib_data reply;

    // sign service in service manager
    if ((err = minib_transact(&d, minib_ctx_manager_ref, &t, &reply))) {
        fprintf(stderr, "minib_transact: %s\n", minib_strerror(err));
        return 1;
    }

    if (reply.buf) {
        printf("pong_service: got ");
        for (size_t i = 0; i < reply.size; i++) {
            printf("%02X ", ((uint8_t *)reply.buf)[i]);
        }
        putchar('\n');
    }

    if (reply.release)
        reply.release(&d, &reply);

    if ((err = minib_transact(&d, (struct minib_ref){ .handle = (uintptr_t)&obj },
                              &t, &reply))) {
        fprintf(stderr, "minib_transact: %s\n", minib_strerror(err));
        return 1;
    }

    if (reply.buf) {
        printf("pong_service: got ");
        for (size_t i = 0; i < reply.size; i++) {
            printf("%02X ", ((uint8_t *)reply.buf)[i]);
        }
        putchar('\n');
    }

    if (reply.release)
        reply.release(&d, &reply);

    // wait for a key press
    getchar();

    data.release(&d, &data);
    minib_close(&d);

    return 0;
}
