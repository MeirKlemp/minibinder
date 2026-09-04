/* SPDX-License-Identifier: GPL-2.0 */
#ifndef MINIB_TYPES_H_
#define MINIB_TYPES_H_

#include <linux/mutex.h>
#include <linux/pid.h>
#include <linux/rbtree.h>
#include <linux/kref.h>

#include <uapi/minibinder.h>

#include "rb_pid.h"

struct minib_proc {
	struct pid *pid;
	struct mutex threads_mutex;
	struct rb_root rb_threads;
	struct kref refcount;
	atomic_t is_alive;
	struct minib_pid_node node;
	struct mutex todos_mutex;
	struct list_head todos; // TODO bound todos size and transaction size.
};

struct minib_thread {
	struct minib_proc *proc;
	struct minib_pid_node node;
	struct pid *tid;
	struct kref refcount;
};

struct minib_todo {
	struct list_head node;
	struct minib_transaction_data transaction;
};

struct minib_ctx_manager {
	void __user *object_ptr;
	struct minib_proc *proc; // strong reference
	struct mutex mutex;
};

struct minib_context {
	struct minib_ctx_manager ctx_manager;
	struct mutex procs_mutex;
	struct rb_root procs;
};

extern struct minib_context minib_context;

void minib_free_thread(struct minib_thread *thread);
void minib_release_thread(struct kref *ref);
void minib_put_thread(struct minib_thread *thread);
struct minib_thread *minib_get_thread(struct minib_thread *thread);

void minib_clear_threads(struct minib_proc *proc);
void minib_clear_todos(struct minib_proc *proc);
void minib_release_proc(struct kref *ref);
void minib_put_proc(struct minib_proc *proc);
struct minib_proc *minib_get_proc(struct minib_proc *proc);
bool minib_proc_is_alive(struct minib_proc *proc);

void minib_ctx_manager_get(struct minib_proc **proc, void __user **object_ptr);

#endif
