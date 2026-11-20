/* SPDX-License-Identifier: GPL-2.0 */
#ifndef MINIB_TYPES_H_
#define MINIB_TYPES_H_

#include <linux/mutex.h>
#include <linux/spinlock.h>
#include <linux/pid.h>
#include <linux/rbtree.h>
#include <linux/kref.h>
#include <linux/mm.h>
#include <linux/genalloc.h>
#include <linux/xarray.h>
#include <linux/wait.h>
#include <linux/slab.h>

#include <uapi/minibinder.h>
#include <uapi/minibinder_flags.h>

#include "rb_pid.h"
#include "rb_u64.h"
#include "todos.h"

/*
 * Locks order:
 * * never nest locking two minib_context locks
 * * never nest locking two minib_proc locks
 * * minib_context locks before minib_proc locks
 * * minib_context and minib_proc locks before minib_thread locks
 * * minib_context, minib_proc locks before minib_handle locks
 * * minib_context, minib_proc and minib_handle locks before minib_object
 *   locks
 * * minib_object locks before minib_todos_queue locks
 */

#define MBR_OK _IO(MINIB_READ_MAGIC, 0)
#define MBR_ACQUIRE_RELEASE _IO(MINIB_READ_MAGIC, 3)

#define MINIB_MAX_THREAD_TRANSACTIONS 64

#define MINIB_MMAP_MAX_SIZE (1UL << 20)
#define MINIB_MMAP_MAX_PAGES (MINIB_MMAP_MAX_SIZE >> PAGE_SHIFT)
#define MINIB_MMAP_POOL_BASE 0x100000UL

struct minib_proc {
	struct minib_pid_node node;
	struct pid *pid;
	struct kref refcount;
	bool is_alive;

	struct mutex threads_mutex;
	struct rb_root threads; // strong references threads

	struct minib_todos_queue todos;
	wait_queue_head_t rq;

	struct mutex objects_mutex;
	struct rb_root objects; // weak references objects

	struct mutex handles_mutex;
	struct rb_root handles_by_nr; // weak references handles
	struct rb_root handles_by_obj;
	u64 next_handle;

	// mmap_mutex locks mmap_size, allocated_pages, allocated
	// transactions, nr_alloc_transactions, pages and pool allocation.
	// shouldn't lock for writing inside the pages.
	struct mutex mmap_mutex;
	struct page *pages[MINIB_MMAP_MAX_PAGES];
	struct gen_pool *mmap_pool;
	struct xarray alloc_transactions; // strong references transactions
	u32 nr_alloc_transactions;
	u32 nr_alloc_pages;
	u32 mmap_size;
};

struct minib_todo {
	struct list_head node;
	u32 cmd;
	int errno;
	struct minib_transaction *transaction; // strong reference
	struct minib_object *obj; // strong reference
	bool free_on_release;
};

struct minib_thread {
	struct minib_pid_node node;
	struct pid *tid;
	struct kref refcount;
	bool is_alive;

	struct minib_proc *proc; // strong reference

	bool looper;
	bool parked;
	bool return_from_looper;

	struct minib_todos_queue todos;
	struct wait_queue_entry wq;

	struct minib_todo return_error;
	struct minib_todo reply_error;

	spinlock_t ts_lock;
	struct minib_transaction *transaction_stack; // strong reference
	u32 nr_transactions;
	bool waiting_for_reply;
};

struct minib_wakeup_filter {
	struct minib_thread *thread_to_wakeup;
	bool wakeup_loopers;
};

struct minib_transaction {
	struct kref refcount;
	struct minib_transaction_data data;
	u32 allocation_size;

	struct minib_transaction *from_parent; // strong reference
	struct minib_thread *from; // strong reference
	kuid_t from_euid;

	struct minib_transaction *to_parent; // strong reference
	struct minib_thread *to; // strong reference
	struct minib_proc *to_proc; // strong reference

	bool delivered;
};

struct minib_object {
	void __user *ptr;
	struct minib_proc *proc; // strong reference
	struct minib_u64_node node;
	struct kref refcount;

	spinlock_t acquire_lock;
	struct minib_todo todo;
	struct minib_todos_queue *todos; // queue containing todo
	u32 local_ref_nr;
	u32 shared_ref_nr;
	u32 self_ref_nr;
	bool acquired; // proc knows it's acquired
	bool acquire_pending; // waiting for proc to acknowledge with MBC_ACQUIRE_DONE.

	struct list_head release_node;
};

struct minib_handle {
	u64 nr;
	struct minib_u64_node node_by_nr;
	struct minib_u64_node node_by_obj;
	struct minib_object *ref; // strong reference
	struct minib_proc *proc; // strong reference
	struct kref refcount;

	struct mutex acquire_mutex;
	u32 self_ref_nr;

	struct list_head release_node;
};

struct minib_ctx_manager {
	struct minib_object *obj; // strong reference
	struct mutex mutex;
};

struct minib_context {
	struct minib_ctx_manager ctx_manager;
	struct mutex procs_mutex;
	struct rb_root procs;

	struct kmem_cache *procs_cache;
	struct kmem_cache *threads_cache;
	struct kmem_cache *todos_cache;
	struct kmem_cache *objects_cache;
	struct kmem_cache *handles_cache;
	struct kmem_cache *transactions_cache;
};

extern struct minib_context minib_context;

struct minib_proc *minib_get_proc(struct minib_proc *proc);
void minib_put_proc(struct minib_proc *proc);
bool minib_proc_is_alive(struct minib_proc *proc);

void minib_put_thread(struct minib_thread *thread);
struct minib_thread *minib_get_thread(struct minib_thread *thread);
bool minib_thread_is_alive(struct minib_thread *thread);

void minib_init_todo(struct minib_todo *todo, u32 cmd, int errno,
		     struct minib_transaction *t, struct minib_object *obj,
		     bool free_on_release);
void minib_release_todo(struct minib_todo *todo);

#define minib_init_cmd_todo(todo, cmd) \
	minib_init_todo(todo, cmd, 0, NULL, NULL, true)
#define minib_init_transaction_todo(todo, cmd, t) \
	minib_init_todo(todo, cmd, 0, t, NULL, true)
#define minib_init_object_todo(obj_todo, cmd)                              \
	minib_init_todo(obj_todo, cmd, 0, NULL,                            \
			container_of(obj_todo, struct minib_object, todo), \
			false)

struct minib_transaction *minib_get_transaction(struct minib_transaction *t);
void minib_put_transaction(struct minib_transaction *t);
bool minib_transaction_delivered(struct minib_transaction *t);

struct minib_object *minib_get_object(struct minib_object *obj);
void minib_put_object_mutex(struct minib_object *obj);
bool minib_object_is_alive(struct minib_object *obj);

struct minib_handle *minib_get_handle(struct minib_handle *h);
void minib_put_handle_mutex(struct minib_handle *h);

// the caller should put the object.
struct minib_object *minib_ctx_manager_get(void);

bool minib_has_work(struct minib_thread *thread);

void minib_wakeup_thread(struct minib_thread *thread);
void minib_wakeup_looper(struct minib_proc *proc);
#endif
