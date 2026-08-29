#ifndef MINIBINDER_H_
#define MINIBINDER_H_

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define MINIB_API __attribute__((visibility("default")))

struct minib_driver {
    int      fd;
    uint32_t abi_version;
    uint32_t caps;
};

struct minib_data {
    void *buf;
    size_t size;
};

struct minib_object {
    bool (*on_transact)(uint32_t code, struct minib_data *data,
                        struct minib_data *reply, uint32_t flags);
};

static inline int minib_get_fd(struct minib_driver *d) {
    return  d->fd;
}

static inline bool minib_alive(struct minib_driver *d) {
    return  d->fd >= 0;
}

MINIB_API int minib_open_at(struct minib_driver *d, const char *dev);

static inline int minib_open(struct minib_driver *d) {
    return minib_open_at(d, "/dev/minibinder");
}

MINIB_API void minib_close(struct minib_driver *d);

MINIB_API int minib_ping(struct minib_driver *d, uint32_t in, uint32_t *out);

MINIB_API int minib_set_ctx_manager(struct minib_driver *d,
                                    struct minib_object *obj);

#define MINIB_ERR_BASE 6000
enum {
    MINIB_ERR_ABI_MISMATCH = MINIB_ERR_BASE,
};

MINIB_API const char *minib_strerror(int err);

#ifdef __cplusplus
}
#endif

#endif
