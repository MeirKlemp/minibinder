#include <uapi/minibinder.h>
#include <minibinder.h>

#include <sys/mman.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <string.h>
#include <unistd.h>

static int minib_return_from_looper(struct minib_driver *d);

// Returns the errno of the last failed transaction or reply of the calling
// thread, falling back to fallback if the driver has none.
static int minib_extended_error(struct minib_driver *d, int fallback) {
    __s32 err = 0;

    if (ioctl(d->fd, MINIB_GET_EXTENDED_ERROR, &err) < 0)
        return -errno;
    return err ? err : fallback;
}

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
                                             .ref = (__aligned_u64)(uintptr_t)obj,
                                         } };

    if (ioctl(d->fd, MINIB_SET_CTX_MANAGER, &ctx) < 0) {
        return -errno;
    }

    return 0;
}

static int minib_reply(struct minib_driver *d, struct minib_data *data) {
    struct minib_transaction_data td;
    uint32_t cmd = MBC_REPLY;
    size_t write_size = sizeof(cmd) + sizeof(td);
    char write_buffer[write_size];

    memset(&td, 0, sizeof(td));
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

static int minib_write_cmd(struct minib_driver *d, uint32_t cmd,
                           const void *payload, size_t payload_size) {
    size_t write_size = sizeof(cmd) + payload_size;
    char write_buffer[write_size];

    memcpy(write_buffer, &cmd, sizeof(cmd));
    if (payload_size)
        memcpy(write_buffer + sizeof(cmd), payload, payload_size);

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

// No refcounting: every MBR_ACQUIRE is simply acknowledged.
static int minib_handle_acquire(struct minib_driver *d, void *buffer) {
    struct minib_object_ref r;
    memcpy(&r, buffer, sizeof(r));

    r.type = MINIB_PTR;
    r.__pad = 0;
    return minib_write_cmd(d, MBC_ACQUIRE_DONE, &r, sizeof(r));
}

// No refcounting: nothing to do, the driver expects no answer.
static int minib_handle_release(struct minib_driver *d, void *buffer) {
    (void)d;
    (void)buffer;
    return 0;
}

int minib_acquire(struct minib_driver *d, struct minib_ref ref) {
    struct minib_object_ref r = {
        .ref = ref.handle,
        .type = MINIB_HANDLE,
        .__pad = 0,
    };
    return minib_write_cmd(d, MBC_ACQUIRE, &r, sizeof(r));
}

int minib_release(struct minib_driver *d, struct minib_ref ref) {
    struct minib_object_ref r = {
        .ref = ref.handle,
        .type = MINIB_HANDLE,
        .__pad = 0,
    };
    return minib_write_cmd(d, MBC_RELEASE, &r, sizeof(r));
}

static int minib_handle_transaction(struct minib_driver *d, void *buffer) {
    struct minib_transaction_data td;
    int result;

    memcpy(&td, buffer, sizeof(td));

    struct minib_object *target = (struct minib_object *)(uintptr_t)td.target.ref;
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

    if (target->on_transact(d, &t, &reply)) {
        result = minib_reply(d, &reply);
    } else {
        result = minib_reply_error(d);
    }

    if (reply.release)
        reply.release(d, &reply);
    if (td.size)
        minib_free_buffer(d, td.buffer);
    return result;
}

static inline void minib_data_release_buffer(struct minib_driver *d,
                                             struct minib_data *data) {
    if (data->buf) {
        minib_free_buffer(d, (uint64_t)(uintptr_t)(data->buf - d->base));
    }
}

static void minib_handle_reply(struct minib_driver *d, struct minib_data *reply,
                               void *buffer) {
    struct minib_transaction_data td;
    memcpy(&td, buffer, sizeof(td));

    if (!reply) {
        if (td.size)
            minib_free_buffer(d, td.buffer);
        return;
    }

    reply->buf = td.size ? (d->base + td.buffer) : NULL;
    reply->size = td.size;
    reply->offsets = td.nr_offsets ? (d->base + td.offsets) : NULL;
    reply->nr_offsets = td.nr_offsets;
    reply->release = minib_data_release_buffer;
}

int minib_transact(struct minib_driver *d, struct minib_ref ref,
                   struct minib_transaction *t, struct minib_data *reply) {
    struct minib_transaction_data td;
    uint32_t cmd = MBC_TRANSACTION, cmd_size, read = 0;
    size_t write_size = sizeof(cmd) + sizeof(td);
    char write_buffer[write_size], read_buffer[MINIB_DEFAULT_WRITE_READ_SIZE];
    bool complete = false;

    memset(&td, 0, sizeof(td));
    td.target.ref = (__aligned_u64)ref.handle;
    td.target.type = ref.local ? MINIB_PTR : MINIB_HANDLE;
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

    if (reply)
        memset(reply, 0, sizeof(*reply));

    for (;;) {
        read = 0;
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
            case MBR_TRANSACTION_COMPLETE: complete = true; break;
            case MBR_TRANSACTION:          {
                minib_handle_transaction(d, read_buffer + read + sizeof(cmd));
                break;
            }
            case MBR_REPLY: {
                minib_handle_reply(d, reply, read_buffer + read + sizeof(cmd));
                return 0;
            }
            case MBR_FAILED_REPLY:
                return minib_extended_error(d, -MINIB_ERR_FAILED_REPLY);
            case MBR_DEAD_REPLY:
                return minib_extended_error(d, -MINIB_ERR_DEAD_REPLY);
            case MBR_ACQUIRE: {
                minib_handle_acquire(d, read_buffer + read + sizeof(cmd));
                break;
            }
            case MBR_RELEASE: {
                minib_handle_release(d, read_buffer + read + sizeof(cmd));
                break;
            }
            default:
                // break the loop
                read = wr.read_consumed;
                break;
            }
            read += sizeof(cmd) + cmd_size;
        }

        // No reply yet, block for more work.
        wr = (struct minib_write_read){
            .write_size = 0,
            .write_consumed = 0,
            .write_buffer = 0,
            .read_size = MINIB_DEFAULT_WRITE_READ_SIZE,
            .read_consumed = 0,
            .read_buffer = (__aligned_u64)(uintptr_t)read_buffer,
        };
        if (ioctl(d->fd, MINIB_WRITE_READ, &wr) < 0) {
            return -errno;
        }
    }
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

int minib_join_thread_pool(struct minib_driver *d) {
    volatile bool *is_active = &d->active;
    uint32_t cmd = MBC_ENTER_LOOPER, cmd_size, read = 0;
    char read_buffer[MINIB_DEFAULT_WRITE_READ_SIZE];
    int result = 0;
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
                result =
                    minib_handle_transaction(d, read_buffer + read + sizeof(cmd));
                if (result)
                    return result;
                break;
            }
            case MBR_REPLY: {
                minib_handle_reply(d, NULL, read_buffer + read + sizeof(cmd));
                break;
            }
            case MBR_ACQUIRE: {
                minib_handle_acquire(d, read_buffer + read + sizeof(cmd));
                break;
            }
            case MBR_RELEASE: {
                minib_handle_release(d, read_buffer + read + sizeof(cmd));
                break;
            }
            case MBR_TRANSACTION_COMPLETE: break;
            // Result of a failed MBC_REPLY written by this thread.
            case MBR_FAILED_REPLY:
                return minib_extended_error(d, -MINIB_ERR_FAILED_REPLY);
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
        .ref = (__aligned_u64)(uintptr_t)obj,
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
        .ref = ref.handle,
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
    case MINIB_ERR_FAILED_REPLY: return "transaction or reply failed";
    case MINIB_ERR_DEAD_REPLY:   return "target object is dead";
    default:                     return "unknown libminibinder error";
    }
}
