#ifndef MINIBINDER_UAPI_H_
#define MINIBINDER_UAPI_H_

#include <linux/types.h>
#include <linux/ioctl.h>

#define MINIB_ABI_VERSION_MAJOR 0
#define MINIB_ABI_VERSION_MINOR 1

#define MINIB_VERSION(maj, min) (((maj) << 16) | ((min) & 0xffff))
#define MINIB_VER_MAJOR(ver)    (((ver) >> 16) & 0xffff)
#define MINIB_VER_MINOR(ver)    ((ver) & 0xffff)

#define MINIB_ABI_VERSION       MINIB_VERSION(MINIB_ABI_VERSION_MAJOR, \
                                              MINIB_ABI_VERSION_MINOR)

struct minib_version {
    __u32 abi_version;
    __u32 caps;
    __u32 drv_version;
    __u32 reserved[5];
};

struct minib_ping {
    __u32 in;
    __u32 out;
};

#define MINIB_MAGIC 'b'

#define MINIB_GET_VERSION  _IOR(MINIB_MAGIC, 0, struct minib_version)
#define MINIB_PING         _IOWR(MINIB_MAGIC, 1, struct minib_ping)
#endif
