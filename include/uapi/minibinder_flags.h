/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
#ifndef MINIBINDER_FLAGS_UAPI_H_
#define MINIBINDER_FLAGS_UAPI_H_

#define MINIB_DEFAULT_WRITE_READ_SIZE 256
#define MINIB_MAX_WRITE_READ_SIZE (MINIB_DEFAULT_WRITE_READ_SIZE * 4)

enum minib_object_ref_type {
	MINIB_PTR,
	MINIB_HANDLE,
};

#endif
