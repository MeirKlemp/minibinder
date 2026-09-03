#include <uapi/minibinder.h>
#include <minibinder.h>

#include <errno.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <string.h>
#include <unistd.h>

int minib_open_at(struct minib_driver *d, const char *dev) {
    int fd;
    struct minib_get_version v;

    d->fd = -1;

    fd = open(dev, O_RDWR);
    if (fd < 0) {
        return -errno;
    }

    if (ioctl(fd, MINIB_GET_VERSION, &v) < 0) {
        close(fd);
        return -errno;
    }

    if (MINIB_VER_MAJOR(MINIB_ABI_VERSION) != MINIB_VER_MAJOR(v.abi_version)) {
        close(fd);
        return -MINIB_ERR_ABI_MISMATCH;
    }

    d->fd = fd;
    d->abi_version = v.abi_version;
    d->caps = v.caps;

    return 0;
}

void minib_close(struct minib_driver *d) {
    if (d->fd >= 0) {
        close(d->fd);
        d->fd = -1;
    }
}

int minib_ping(struct minib_driver *d, uint32_t in, uint32_t *out) {
    struct minib_ping p = {
        .in = (__u32)in,
    };

    if (ioctl(d->fd, MINIB_PING, &p) < 0) {
        return -errno;
    }

    *out = (uint32_t)p.out;

    return 0;
}

int minib_set_ctx_manager(struct minib_driver *d, struct minib_object *object) {
    struct minib_set_ctx_manager ctx = { .object = {
                                             .ptr =
                                                 (__aligned_u64)(uintptr_t)object,
                                         } };

    if (ioctl(d->fd, MINIB_SET_CTX_MANAGER, &ctx) < 0) {
        return -errno;
    }

    return 0;
}

int minib_transact(struct minib_driver *d, struct minib_ref ref,
                   struct minib_transaction *t, struct minib_data *reply) {
    struct minib_transaction_data td;
    size_t write_size = sizeof(td) + 4;
    char write_buffer[write_size], read_buffer[MINIB_DEFAULT_WRITE_READ_SIZE];

    memset(&td, 0, sizeof(td));
    td.target = (__aligned_u64)ref.handle;
    td.code = (__u32)t->code, td.flags = (__u32)t->flags;
    td.buffer = (__aligned_u64)(uintptr_t)t->data.buf;
    td.size = (__aligned_u64)t->data.size;
    td.offsets = (__aligned_u64)(uintptr_t)t->data.offsets;
    td.nr_offsets = (__aligned_u64)t->data.nr_offsets;

    *(uint32_t *)write_buffer = MBC_TRANSACTION;
    memcpy(write_buffer + 4, &td, sizeof(td));

    struct minib_write_read wr = {
        .write_size = write_size,
        .write_consumed = 0,
        .write_buffer = (__aligned_u64)(uintptr_t)write_buffer,
        .read_size = MINIB_DEFAULT_WRITE_READ_SIZE,
        .read_consumed = 0,
        .read_buffer = (__aligned_u64)(uintptr_t)read_buffer,
    };
    if (ioctl(d->fd, MINIB_WRITE_READ, &wr) < 0) {
        return -errno;
    }
    // TODO implement read and fill reply
    (void)reply;
    return 0;
}

const char *minib_strerror(int err) {
    int e = err < 0 ? -err : err;

    if (e < MINIB_ERR_BASE) {
        return strerror(e);
    }

    switch (e) {
    case MINIB_ERR_ABI_MISMATCH: return "driver ABI version mismatch";
    default:                     return "unknown libminibinder error";
    }
}
