#ifndef MINIBINDER_UAPI_H_
#define MINIBINDER_UAPI_H_

#include <linux/types.h>
#include <linux/ioctl.h>

#define MINIB_MAGIC 'b'
struct minib_ping { __u32 in; __u32 out; };
#define MINIB_PING _IOWR(MINIB_MAGIC, 1, struct minib_ping)

#endif
