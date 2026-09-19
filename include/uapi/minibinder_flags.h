/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
#ifndef MINIBINDER_FLAGS_UAPI_H_
#define MINIBINDER_FLAGS_UAPI_H_

#define MINIB_ERR_BASE 6000
enum {
	MINIB_ERR_ABI_MISMATCH = MINIB_ERR_BASE,
	MINIB_ERR_NO_WORK,
};

#endif
