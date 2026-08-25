#include <uapi/minibinder.h>
#include <minibinder.h>

#include <errno.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <string.h>
#include <unistd.h>

int minib_open_at(struct minib_handle *h, const char *dev) {
    int fd;
    struct minib_get_version v;

    h->fd = -1;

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

    h->fd = fd;
    h->abi_version = v.abi_version;
    h->caps = v.caps;

    return 0;
}

void minib_close(struct minib_handle *h) {
    if (h->fd >= 0) {
        close(h->fd);
        h->fd = -1;
    }
}

int minib_ping(struct minib_handle *h, uint32_t in, uint32_t *out) {
    struct minib_ping p = {
        .in = (__u32)in,
    };

    if (ioctl(h->fd, MINIB_PING, &p) < 0) {
        return -errno;
    }

    *out = (uint32_t)p.out;

    return 0;
}

int minib_set_ctx_manager(struct minib_handle *h, struct minib_object *object) {
    struct minib_set_ctx_manager ctx = {
        .object = {
            .ptr = (__aligned_u64)(uintptr_t)object,
        }
    };


    if (ioctl(h->fd, MINIB_SET_CTX_MANAGER, &ctx) < 0) {
        return -errno;
    }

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
