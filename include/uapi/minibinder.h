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

enum minib_object_ref_type {
	MINIB_PTR,
	MINIB_HANDLE,
};

struct minib_object_ref {
	__aligned_u64 ref;
	__u32 type;
	__u32 __pad;
};
#define MINIB_OBJECT_REF_ALIGNMENT 8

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
#define MINIB_GET_EXTENDED_ERROR _IOR(MINIB_IOCTL_MAGIC, 5, __s32)
#define MINIB_RETURN_FROM_LOOPER _IO(MINIB_IOCTL_MAGIC, 6)

struct minib_transaction_data {
	struct minib_object_ref target;
	__u32 code;
	__u32 flags;
	__aligned_u64 buffer;
	__aligned_u64 offsets;
	__u32 size;
	__u32 nr_offsets;
	__u32 sender_pid;
	__u32 sender_euid;
};
#define MINIB_SIZEOF_OFFSET sizeof(__u32)

struct minib_free_buffer {
	__aligned_u64 buffer;
};

#define MINIB_WRITE_MAGIC 'w'
#define MINIB_READ_MAGIC 'r'

#define MBC_TRANSACTION \
	_IOW(MINIB_WRITE_MAGIC, 0, struct minib_transaction_data)
#define MBC_ENTER_LOOPER _IO(MINIB_WRITE_MAGIC, 1)
#define MBC_EXIT_LOOPER _IO(MINIB_WRITE_MAGIC, 2)
#define MBC_FREE_BUFFER _IOW(MINIB_WRITE_MAGIC, 4, struct minib_free_buffer)
#define MBC_REPLY _IOW(MINIB_WRITE_MAGIC, 5, struct minib_transaction_data)
#define MBC_ACQUIRE _IOW(MINIB_WRITE_MAGIC, 6, struct minib_object_ref)
#define MBC_ACQUIRE_DONE _IOW(MINIB_WRITE_MAGIC, 7, struct minib_object_ref)
#define MBC_RELEASE _IOW(MINIB_WRITE_MAGIC, 8, struct minib_object_ref)

#define MBR_TRANSACTION _IOR(MINIB_READ_MAGIC, 0, struct minib_transaction_data)
#define MBR_TRANSACTION_COMPLETE _IO(MINIB_READ_MAGIC, 1)
#define MBR_REPLY _IOR(MINIB_READ_MAGIC, 2, struct minib_transaction_data)
#define MBR_ACQUIRE _IOR(MINIB_READ_MAGIC, 3, struct minib_object_ref)
#define MBR_RELEASE _IOR(MINIB_READ_MAGIC, 4, struct minib_object_ref)
#define MBR_FAILED_REPLY _IO(MINIB_READ_MAGIC, 5)
#define MBR_DEAD_REPLY _IO(MINIB_READ_MAGIC, 6)

#endif
