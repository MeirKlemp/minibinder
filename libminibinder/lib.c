#include <uapi/minibinder.h>
#include <minibinder.h>

#include <sys/mman.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <string.h>
#include <unistd.h>

static int minib_return_from_looper(struct minib_driver *d);

int minib_open_at(struct minib_driver *d, const char *dev) {
    int fd;
    struct minib_get_version v;
    void *base;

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

    base = mmap(NULL, 1024 * 1024, PROT_READ, MAP_PRIVATE, fd, 0);
    if (base == MAP_FAILED) {
        close(fd);
        return -errno;
    }

    d->fd = fd;
    d->abi_version = v.abi_version;
    d->caps = v.caps;
    d->base = base;
    d->active = true;

    for (int i = 0; i < MINIB_THREAD_POOL_SIZE; i++) {
        d->threads[i].driver = d;
        d->threads[i].running = false;
    }

    return 0;
}

void minib_close(struct minib_driver *d) {
    if (d->active) {
        d->active = false;
        minib_return_from_looper(d);
        for (int i = 0; i < MINIB_THREAD_POOL_SIZE; i++) {
            if (d->threads[i].running)
                pthread_join(d->threads[i].tid, NULL);
        }
        munmap(d->base, 1024 * 1024);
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

int minib_set_ctx_manager(struct minib_driver *d, struct minib_object *obj) {
    struct minib_set_ctx_manager ctx = { .object = {
                                             .ptr = (__aligned_u64)(uintptr_t)obj,
                                         } };

    if (ioctl(d->fd, MINIB_SET_CTX_MANAGER, &ctx) < 0) {
        return -errno;
    }

    return 0;
}

int minib_transact(struct minib_driver *d, struct minib_ref ref,
                   struct minib_transaction *t, struct minib_data *reply) {
    struct minib_transaction_data td;
    uint32_t cmd = MBC_TRANSACTION;
    size_t write_size = sizeof(cmd) + sizeof(td);
    char write_buffer[write_size], read_buffer[MINIB_DEFAULT_WRITE_READ_SIZE];

    memset(&td, 0, sizeof(td));
    td.target = (__aligned_u64)ref.handle;
    td.code = (__u32)t->code, td.flags = (__u32)t->flags;
    td.buffer = (__aligned_u64)(uintptr_t)t->data.buf;
    td.size = (__aligned_u64)t->data.size;
    td.offsets = (__aligned_u64)(uintptr_t)t->data.offsets;
    td.nr_offsets = (__aligned_u64)t->data.nr_offsets;

    memcpy(write_buffer, &cmd, sizeof(cmd));
    memcpy(write_buffer + sizeof(cmd), &td, sizeof(td));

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

static void *thread_worker(void *arg) {
    struct minib_thread *t = arg;
    t->running = true;
    minib_join_thread_pool(t->driver);
    t->running = false;
    return NULL;
}

int minib_create_thread_pool(struct minib_driver *d) {
    int err = 0;
    for (int i = 0; i < MINIB_THREAD_POOL_SIZE; i++) {
        if (d->threads[i].running)
            continue;
        err =
            pthread_create(&d->threads[i].tid, NULL, thread_worker, &d->threads[i]);
        if (err)
            return -err;
    }
    return 0;
}

static int minib_reply(struct minib_driver *d, struct minib_data *data) {
    struct minib_transaction_data td;
    uint32_t cmd = MBC_REPLY;
    size_t write_size = sizeof(cmd) + sizeof(td);
    char write_buffer[write_size];

    memset(&td, 0, sizeof(td));
    td.target = 0;
    td.code = 0, td.flags = 0;
    td.buffer = (__aligned_u64)(uintptr_t)data->buf;
    td.size = (__aligned_u64)data->size;
    td.offsets = (__aligned_u64)(uintptr_t)data->offsets;
    td.nr_offsets = (__aligned_u64)data->nr_offsets;

    memcpy(write_buffer, &cmd, sizeof(cmd));
    memcpy(write_buffer + sizeof(cmd), &td, sizeof(td));

    struct minib_write_read wr = {
        .write_size = write_size,
        .write_consumed = 0,
        .write_buffer = (__aligned_u64)(uintptr_t)write_buffer,
        .read_size = 0,
        .read_consumed = 0,
        .read_buffer = 0,
    };
    if (ioctl(d->fd, MINIB_WRITE_READ, &wr) < 0) {
        return -errno;
    }
    return 0;
}

static int minib_reply_error(struct minib_driver *d) {
    struct minib_transaction_data td;
    uint32_t cmd = MBC_REPLY;
    size_t write_size = sizeof(cmd) + sizeof(td);
    char write_buffer[write_size];

    memset(&td, 0, sizeof(td));
    td.target = 0;
    td.code = 0, td.flags = 0;
    td.buffer = 0;
    td.size = 0;
    td.offsets = 0;
    td.nr_offsets = 0;

    memcpy(write_buffer, &cmd, sizeof(cmd));
    memcpy(write_buffer + sizeof(cmd), &td, sizeof(td));

    struct minib_write_read wr = {
        .write_size = write_size,
        .write_consumed = 0,
        .write_buffer = (__aligned_u64)(uintptr_t)write_buffer,
        .read_size = 0,
        .read_consumed = 0,
        .read_buffer = 0,
    };
    if (ioctl(d->fd, MINIB_WRITE_READ, &wr) < 0) {
        return -errno;
    }
    return 0;
}

static int minib_free_buffer(struct minib_driver *d, uint64_t buffer) {
    struct minib_free_buffer fb = { .buffer = buffer };
    uint32_t cmd = MBC_FREE_BUFFER;
    size_t write_size = sizeof(cmd) + sizeof(fb);
    char write_buffer[write_size];

    memcpy(write_buffer, &cmd, sizeof(cmd));
    memcpy(write_buffer + sizeof(cmd), &fb, sizeof(fb));

    struct minib_write_read wr = {
        .write_size = write_size,
        .write_consumed = 0,
        .write_buffer = (__aligned_u64)(uintptr_t)write_buffer,
        .read_size = 0,
        .read_consumed = 0,
        .read_buffer = 0,
    };
    if (ioctl(d->fd, MINIB_WRITE_READ, &wr) < 0) {
        return -errno;
    }
    return 0;
}

static void minib_handle_transaction(struct minib_driver *d, void *buffer) {
    struct minib_transaction_data td;
    memcpy(&td, buffer, sizeof(td));

    struct minib_object *target = (struct minib_object *)(uintptr_t)td.target;
    struct minib_data data = {
        .buf = td.size ? (d->base + td.buffer) : NULL,
        .size = td.size,
        .offsets = td.nr_offsets ? (d->base + td.offsets) : NULL,
        .nr_offsets = td.nr_offsets,
        .release = NULL,
    };
    struct minib_data reply = {
        .buf = NULL,
        .size = 0,
        .offsets = NULL,
        .nr_offsets = 0,
        .release = NULL,
    };
    struct minib_transaction t = {
        .code = td.code,
        .data = data,
        .flags = td.flags,
        .sender_pid = td.sender_pid,
        .sender_euid = td.sender_euid,
    };

    if (target->on_transact(&t, &reply)) {
        minib_reply(d, &reply);
    } else {
        minib_reply_error(d);
    }

    if (reply.release)
        reply.release(&reply);
    minib_free_buffer(d, td.buffer);
}

int minib_join_thread_pool(struct minib_driver *d) {
    volatile bool *is_active = &d->active;
    uint32_t cmd = MBC_ENTER_LOOPER, cmd_size, read = 0;
    char read_buffer[MINIB_DEFAULT_WRITE_READ_SIZE];
    struct minib_write_read wr = {
        .write_size = sizeof(cmd),
        .write_consumed = 0,
        .write_buffer = (__aligned_u64)(uintptr_t)&cmd,
        .read_size = MINIB_DEFAULT_WRITE_READ_SIZE,
        .read_consumed = 0,
        .read_buffer = (__aligned_u64)(uintptr_t)read_buffer,
    };
    while (*is_active) {
        if (ioctl(d->fd, MINIB_WRITE_READ, &wr) < 0) {
            // TODO handle different errors.
            return -errno;
        }

        while (read < wr.read_consumed) {
            if (read + sizeof(cmd) > wr.read_consumed)
                break;
            memcpy(&cmd, read_buffer + read, sizeof(cmd));
            if (_IOC_TYPE(cmd) != MINIB_READ_MAGIC)
                break;
            cmd_size = _IOC_SIZE(cmd);
            if (read + sizeof(cmd) + cmd_size > wr.read_consumed)
                break;
            switch (cmd) {
            case MBR_TRANSACTION: {
                minib_handle_transaction(d, read_buffer + sizeof(cmd));
                break;
            }
            default:
                // break the loop
                read = wr.read_consumed;
                break;
            }
            read += sizeof(cmd) + cmd_size;
        }

        wr.write_size = 0;
        wr.write_consumed = 0;
        wr.write_buffer = 0;
        wr.read_consumed = 0;
        read = 0;
    }
    return 0;
}

int minib_exit_thread_pool(struct minib_driver *d) {
    uint32_t cmd = MBC_EXIT_LOOPER;
    struct minib_write_read wr = {
        .write_size = sizeof(cmd),
        .write_consumed = 0,
        .write_buffer = (__aligned_u64)(uintptr_t)&cmd,
        .read_size = 0,
        .read_consumed = 0,
        .read_buffer = 0,
    };
    if (ioctl(d->fd, MINIB_WRITE_READ, &wr) < 0) {
        return -errno;
    }
    return 0;
}

static int minib_return_from_looper(struct minib_driver *d) {
    uint32_t cmd = MBC_RETURN_FROM_LOOPER;
    struct minib_write_read wr = {
        .write_size = sizeof(cmd),
        .write_consumed = 0,
        .write_buffer = (__aligned_u64)(uintptr_t)&cmd,
        .read_size = 0,
        .read_consumed = 0,
        .read_buffer = 0,
    };
    if (ioctl(d->fd, MINIB_WRITE_READ, &wr) < 0) {
        return -errno;
    }
    return 0;
}

int minib_write_object(struct minib_data *data, struct minib_object *obj,
                       uint32_t offset) {
    // TODO validate buf size.
    struct minib_object_ref r = {
        .ptr = (__aligned_u64)(uintptr_t)obj,
        .type = MINIB_PTR,
        .__pad = 0,
    };

    memcpy(data->buf + offset, &r, sizeof(r));
    return 0;
}

int minib_write_ref(struct minib_data *data, struct minib_ref ref,
                    uint32_t offset) {
    // TODO validate buf size.
    struct minib_object_ref r = {
        .handle = ref.handle,
        .type = MINIB_HANDLE,
        .__pad = 0,
    };

    memcpy(data->buf + offset, &r, sizeof(r));
    return 0;
}

int minib_write_string(struct minib_data *data, const char *str, uint32_t size,
                       uint32_t offset) {
    // TODO validate buf size.
    memcpy(data->buf + offset, &size, sizeof(size));
    memcpy(data->buf + offset + sizeof(size), str, size);
    return 0;
}

const char *minib_strerror(int err) {
    int e = err < 0 ? -err : err;

    if (e < MINIB_ERR_BASE) {
        return strerror(e);
    }

    switch (e) {
    case MINIB_ERR_ABI_MISMATCH: return "driver ABI version mismatch";
    case MINIB_ERR_NO_WORK:      return "no work";
    default:                     return "unknown libminibinder error";
    }
}
