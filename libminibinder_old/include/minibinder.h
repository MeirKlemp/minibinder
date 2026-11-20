#ifndef MINIBINDER_H_
#define MINIBINDER_H_

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <stdbool.h>
#include <pthread.h>

#include <uapi/minibinder_flags.h>

#define MINIB_API __attribute__((visibility("default")))

#define MINIB_THREAD_POOL_SIZE 15

struct minib_thread {
    pthread_t tid;
    struct minib_driver *driver;
    bool running;
};

struct minib_driver {
    int fd;
    uint32_t abi_version;
    uint32_t caps;
    void *base;
    struct minib_thread threads[MINIB_THREAD_POOL_SIZE];
    bool active;
};

struct minib_data {
    void *buf;
    size_t size;
    uint32_t *offsets;
    size_t nr_offsets;
    void (*release)(struct minib_driver *d, struct minib_data *data);
};

static inline void minib_data_release(struct minib_driver *d,
                                      struct minib_data *data) {
    (void)d;
    free(data->buf);
}

struct minib_transaction {
    uint32_t code;
    struct minib_data data;
    uint32_t flags;
    uint32_t sender_pid;
    uint32_t sender_euid;
};

struct minib_object {
    bool (*on_transact)(struct minib_driver *d, struct minib_transaction *t,
                        struct minib_data *reply);
};

struct minib_ref {
    uint64_t handle;
    // The ref is an object of this process, handle holds its pointer.
    bool local;
};

#define minib_ctx_manager_ref ((struct minib_ref){ .handle = 0 })

static inline struct minib_ref minib_local_ref(struct minib_object *obj) {
    return (struct minib_ref){ .handle = (uint64_t)(uintptr_t)obj, .local = true };
}

static inline int minib_get_fd(struct minib_driver *d) {
    return d->fd;
}

static inline bool minib_alive(struct minib_driver *d) {
    return d->fd >= 0;
}

MINIB_API int minib_open_at(struct minib_driver *d, const char *dev);

static inline int minib_open(struct minib_driver *d) {
    return minib_open_at(d, "/dev/minibinder");
}

MINIB_API void minib_close(struct minib_driver *d);

MINIB_API int minib_ping(struct minib_driver *d, uint32_t in, uint32_t *out);

MINIB_API int minib_set_ctx_manager(struct minib_driver *d,
                                    struct minib_object *obj);

MINIB_API int minib_transact(struct minib_driver *d, struct minib_ref ref,
                             struct minib_transaction *t, struct minib_data *reply);

MINIB_API int minib_acquire(struct minib_driver *d, struct minib_ref ref);

MINIB_API int minib_release(struct minib_driver *d, struct minib_ref ref);

MINIB_API int minib_create_thread_pool(struct minib_driver *d);

MINIB_API int minib_join_thread_pool(struct minib_driver *d);

MINIB_API int minib_exit_thread_pool(struct minib_driver *d);

MINIB_API int minib_write_object(struct minib_data *data, struct minib_object *obj,
                                 uint32_t offset);

MINIB_API int minib_write_ref(struct minib_data *data, struct minib_ref ref,
                              uint32_t offset);

MINIB_API int minib_write_string(struct minib_data *data, const char *str,
                                 uint32_t size, uint32_t offset);

MINIB_API const char *minib_strerror(int err);

#ifdef __cplusplus
}
#endif

#endif
