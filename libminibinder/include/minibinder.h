#ifndef MINIBINDER_H_
#define MINIBINDER_H_

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

#define MINIB_API __attribute__((visibility("default")))

struct minib_handle {
    int      fd;
    uint32_t abi_version;
    uint32_t caps;
};

static inline int minib_get_fd(struct minib_handle *h) {
    return  h->fd;
}

MINIB_API int minib_open_at(struct minib_handle *h, const char *dev);

static inline int minib_open(struct minib_handle *handle) {
    return minib_open_at(handle, "/dev/minibinder");
}

MINIB_API void minib_close(struct minib_handle *h);

MINIB_API int minib_ping(struct minib_handle *h, uint32_t in, uint32_t *out);

#define MINIB_ERR_BASE 6000
enum {
    MINIB_ERR_ABI_MISMATCH = MINIB_ERR_BASE,
};

MINIB_API const char *minib_strerror(int err);

#ifdef __cplusplus
}
#endif

#endif
