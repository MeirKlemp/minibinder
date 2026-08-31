/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
#ifndef MINIBINDER_UAPI_H_
#define MINIBINDER_UAPI_H_

#include <linux/types.h>
#include <linux/ioctl.h>

#define MINIB_ABI_VERSION_MAJOR 0
#define MINIB_ABI_VERSION_MINOR 1

#define MINIB_VERSION(maj, min) (((maj) << 16) | ((min) & 0xffff))
#define MINIB_VER_MAJOR(ver) (((ver) >> 16) & 0xffff)
#define MINIB_VER_MINOR(ver) ((ver) & 0xffff)

#define MINIB_ABI_VERSION \
	MINIB_VERSION(MINIB_ABI_VERSION_MAJOR, MINIB_ABI_VERSION_MINOR)

struct minib_get_version {
	__u32 abi_version;
	__u32 caps;
	__u32 drv_version;
	__u32 reserved[5];
};

struct minib_ping {
	__u32 in;
	__u32 out;
};

struct minib_object_ref {
	union {
		__aligned_u64 ptr;
		__aligned_u64 handle;
	};
};

struct minib_set_ctx_manager {
	struct minib_object_ref object;
};

struct minib_write_read {
	__u32 write_size;
	__u32 write_consumed;
	__aligned_u64 write_buffer;
	__u32 read_size;
	__u32 read_consumed;
	__aligned_u64 read_buffer;
};

#define MINIB_DEFAULT_WRITE_READ_SIZE 256
#define MINIB_MAX_WRITE_READ_SIZE (MINIB_DEFAULT_WRITE_READ_SIZE * 4)

#define MINIB_IOCTL_MAGIC 'b'

#define MINIB_GET_VERSION _IOR(MINIB_IOCTL_MAGIC, 0, struct minib_get_version)
#define MINIB_PING _IOWR(MINIB_IOCTL_MAGIC, 1, struct minib_ping)
#define MINIB_SET_CTX_MANAGER \
	_IOWR(MINIB_IOCTL_MAGIC, 2, struct minib_set_ctx_manager)
#define MINIB_WRITE_READ _IOWR(MINIB_IOCTL_MAGIC, 4, struct minib_write_read)

#define MINIB_WRITE_MAGIC 'w'
#define MINIB_READ_MAGIC 'r'

#endif
