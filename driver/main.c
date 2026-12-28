// SPDX-License-Identifier: GPL-2.0
#define pr_fmt(fmt) "minibinder: " fmt

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/miscdevice.h>
#include <linux/mutex.h>
#include <linux/fs.h>
#include <linux/ioctl.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/cleanup.h>
#include <linux/capability.h>
#include <linux/pid.h>
#include <linux/rbtree.h>
#include <linux/kref.h>
#include <linux/list.h>
#include <linux/uaccess.h>
#include <linux/limits.h>
#include <linux/overflow.h>
#include <linux/highmem.h>

#include "types.h"
#include "debug.h"

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Meir Klemfner");
MODULE_VERSION("0.1.0");
MODULE_DESCRIPTION("A mini implementation of Android's binder");

static void minib_release_todos(struct minib_todos_queue *todos);
static void minib_thread_clear_stack(struct minib_thread *thread);
static bool minib_waiting_for_reply(struct minib_thread *thread);
static int minib_free_transaction_alloc(struct minib_transaction *t);
static void minib_transaction_put_refs(struct minib_proc *target,
				       struct minib_transaction *t);
static int minib_object_local_ref_inc(struct minib_object *obj,
				      struct minib_todos_queue *todos);
static int minib_object_self_ref_inc(struct minib_object *obj,
				     struct minib_todos_queue *todos);
static int minib_object_shared_ref_inc(struct minib_object *obj,
				       struct minib_todos_queue *todos);
static void minib_object_local_ref_dec(struct minib_object *obj,
				       struct minib_todos_queue *todos);
static int minib_object_self_ref_dec(struct minib_object *obj,
				     struct minib_todos_queue *todos);
static int minib_object_shared_ref_dec(struct minib_object *obj,
				       struct minib_todos_queue *todos);

struct minib_context minib_context = {
	.ctx_manager = {
		.obj = NULL,
		.mutex = __MUTEX_INITIALIZER(minib_context.ctx_manager.mutex),
	},
	.procs_mutex = __MUTEX_INITIALIZER(minib_context.procs_mutex),
	.procs = RB_ROOT,

	.procs_cache = NULL,
	.threads_cache = NULL,
	.todos_cache = NULL,
	.objects_cache = NULL,
	.handles_cache = NULL,
	.transactions_cache = NULL,
};

static void minib_release_thread(struct kref *ref)
{
	struct minib_thread *thread =
		container_of(ref, struct minib_thread, refcount);

	minib_put_proc(thread->proc);
	put_pid(thread->tid);

	kmem_cache_free(minib_context.threads_cache, thread);
}

void minib_put_thread(struct minib_thread *thread)
{
	if (thread)
		kref_put(&thread->refcount, minib_release_thread);
}

struct minib_thread *minib_get_thread(struct minib_thread *thread)
{
	if (thread)
		kref_get(&thread->refcount);
	return thread;
}

bool minib_thread_is_alive(struct minib_thread *thread)
{
	if (thread)
		return READ_ONCE(thread->is_alive);
	return false;
}

static int __minib_thread_set_error(struct minib_thread *thread,
				    struct minib_todo *error_todo, u32 cmd,
				    int errno)
{
	WARN_ON_ONCE(error_todo != &thread->return_error &&
		     error_todo != &thread->reply_error);
	minib_todos_dequeue_item(&thread->todos, error_todo);
	minib_init_todo(error_todo, cmd, errno, NULL, NULL, false);
	if (cmd != MBR_OK) {
		return minib_todos_enqueue(&thread->todos, error_todo);
	}
	return 0;
}

static int minib_thread_set_error(struct minib_thread *thread,
				  struct minib_todo *error_todo, int errno)
{
	u32 err_cmd;

	if (!errno)
		err_cmd = MBR_OK;
	else if (errno == -ESRCH)
		err_cmd = MBR_DEAD_REPLY;
	else
		err_cmd = MBR_FAILED_REPLY;

	return __minib_thread_set_error(thread, error_todo, err_cmd, errno);
}

static inline int minib_thread_clear_error(struct minib_thread *thread,
					   struct minib_todo *error_todo)
{
	return minib_thread_set_error(thread, error_todo, 0);
}

static int minib_wakeup_func(struct wait_queue_entry *wq, unsigned int mode,
			     int sync, void *key)
{
	struct minib_thread *waiter = container_of(wq, struct minib_thread, wq);
	struct minib_wakeup_filter *filter = key;

	// NULL key = plain wake_up(): wake everyone.
	if (!filter)
		goto wakeup;
	if (waiter == filter->thread_to_wakeup)
		goto wakeup;
	if (filter->wakeup_loopers && waiter->looper &&
	    !minib_waiting_for_reply(waiter))
		goto wakeup;
	return 0; // Don't wake up.
wakeup:
	return autoremove_wake_function(wq, mode, sync, key);
}

bool minib_has_work(struct minib_thread *thread)
{
	if (!minib_proc_is_alive(thread->proc))
		return true;
	if (READ_ONCE(thread->todos.items) > 0)
		return true;
	if (READ_ONCE(thread->return_from_looper))
		return true;
	if (minib_waiting_for_reply(thread))
		return false;
	return READ_ONCE(thread->looper) &&
	       READ_ONCE(thread->proc->todos.items) > 0;
}

static int minib_wait_for_work(struct minib_thread *thread)
{
	int result = 0;

	if (minib_has_work(thread))
		return result;

	init_wait(&thread->wq);
	thread->wq.func = minib_wakeup_func;

	for (;;) {
		prepare_to_wait_exclusive(&thread->proc->rq, &thread->wq,
					  TASK_INTERRUPTIBLE);
		if (minib_has_work(thread))
			break;
		if (signal_pending(current)) {
			result = -ERESTARTSYS;
			break;
		}
		schedule();
	}

	finish_wait(&thread->proc->rq, &thread->wq);
	return result;
}

void minib_wakeup_thread(struct minib_thread *thread)
{
	struct minib_wakeup_filter filter = { .thread_to_wakeup = thread,
					      .wakeup_loopers = false };

	__wake_up(&thread->proc->rq, TASK_NORMAL, 1, &filter);
}

void minib_wakeup_looper(struct minib_proc *proc)
{
	struct minib_wakeup_filter filter = { .thread_to_wakeup = NULL,
					      .wakeup_loopers = true };

	__wake_up(&proc->rq, TASK_NORMAL, 1, &filter);
}

static void minib_release_handle_mutex(struct kref *ref)
{
	struct minib_handle *h =
		container_of(ref, struct minib_handle, refcount);

	minib_u64_erase(&h->proc->handles_by_nr, &h->node_by_nr);
	minib_u64_erase(&h->proc->handles_by_obj, &h->node_by_obj);
	mutex_unlock(&h->proc->handles_mutex);

	minib_put_object_mutex(h->ref);
	minib_put_proc(h->proc);
	kmem_cache_free(minib_context.handles_cache, h);
}

void minib_put_handle_mutex(struct minib_handle *h)
{
	if (h)
		kref_put_mutex(&h->refcount, minib_release_handle_mutex,
			       &h->proc->handles_mutex);
}

struct minib_handle *minib_get_handle(struct minib_handle *h)
{
	if (h)
		kref_get(&h->refcount);
	return h;
}

static void minib_clear_threads(struct minib_proc *proc)
{
	struct rb_root tree;
	struct minib_pid_node *node, *tmp;
	struct minib_thread *thread;

	scoped_guard(mutex, &proc->threads_mutex)
	{
		tree = proc->threads;
		proc->threads = RB_ROOT;
	}

	rbtree_postorder_for_each_entry_safe(node, tmp, &tree, rb) {
		thread = container_of(node, struct minib_thread, node);
		WRITE_ONCE(thread->is_alive, false);
		minib_release_todos(&thread->todos);
		minib_thread_clear_stack(thread);
		minib_put_thread(thread);
	}
}

static void minib_clear_mmap(struct minib_proc *proc)
{
	struct xarray old;
	unsigned long off;
	struct minib_transaction *entry;

	scoped_guard(mutex, &proc->mmap_mutex)
	{
		old = proc->alloc_transactions;
		spin_lock_init(&old.xa_lock);
		xa_init(&proc->alloc_transactions);
		proc->nr_alloc_transactions = 0;
	}

	xa_for_each(&old, off, entry) {
		minib_transaction_put_refs(proc, entry);
	}

	scoped_guard(mutex, &proc->mmap_mutex)
	{
		xa_for_each(&old, off, entry) {
			gen_pool_free(proc->mmap_pool,
				      MINIB_MMAP_POOL_BASE + off,
				      entry->allocation_size);
		}

		gen_pool_destroy(proc->mmap_pool);

		for (int i = 0; i < MINIB_MMAP_MAX_PAGES; i++) {
			if (proc->pages[i]) {
				// TODO Bug if someone writes into proc->pages[i] without a lock.
				__free_page(proc->pages[i]);
				proc->pages[i] = NULL;
			}
		}

		proc->nr_alloc_pages = 0;
		proc->mmap_size = 0;
	}

	xa_for_each(&old, off, entry) {
		minib_put_transaction(entry);
	}
	xa_destroy(&old);
}

static void minib_release_acquired_objects(struct minib_proc *proc)
{
	struct rb_node *node;
	struct minib_u64_node *entry;
	struct minib_object *obj, *tmp, *release_obj = NULL;
	LIST_HEAD(release);

	scoped_guard(mutex, &proc->objects_mutex)

	{
		for (node = rb_first(&proc->objects); node;
		     node = rb_next(node)) {
			entry = rb_entry(node, struct minib_u64_node, rb);
			obj = container_of(entry, struct minib_object, node);
			minib_get_object(obj);
			list_add(&obj->release_node, &release);
		}
	}

	list_for_each_entry_safe(obj, tmp, &release, release_node) {
		scoped_guard(spinlock, &obj->acquire_lock)
		{
			if (obj->acquired) {
				obj->acquired = false;
				release_obj = obj;
			}
		}
		minib_put_object_mutex(obj);
		minib_put_object_mutex(release_obj);
		release_obj = NULL;
	}
}

static void minib_release_acquired_handles(struct minib_proc *proc)
{
	struct rb_node *node;
	struct minib_u64_node *entry;
	struct minib_handle *handle, *tmp, *release_handle = NULL;
	LIST_HEAD(release);

	scoped_guard(mutex, &proc->handles_mutex)
	{
		for (node = rb_first(&proc->handles_by_nr); node;
		     node = rb_next(node)) {
			entry = rb_entry(node, struct minib_u64_node, rb);
			handle = container_of(entry, struct minib_handle,
					      node_by_nr);
			minib_get_handle(handle);
			list_add(&handle->release_node, &release);
		}
	}

	list_for_each_entry_safe(handle, tmp, &release, release_node) {
		scoped_guard(mutex, &handle->acquire_mutex)
		{
			if (handle->self_ref_nr) {
				handle->self_ref_nr = 0;
				minib_object_shared_ref_dec(handle->ref, NULL);
				release_handle = handle;
			}
		}
		minib_put_handle_mutex(handle);
		minib_put_handle_mutex(release_handle);
		release_handle = NULL;
	}
}

static void minib_release_proc(struct kref *ref)
{
	struct minib_proc *proc =
		container_of(ref, struct minib_proc, refcount);
	put_pid(proc->pid);
	kmem_cache_free(minib_context.procs_cache, proc);
}

void minib_put_proc(struct minib_proc *proc)
{
	if (proc)
		kref_put(&proc->refcount, minib_release_proc);
}

struct minib_proc *minib_get_proc(struct minib_proc *proc)
{
	if (proc)
		kref_get(&proc->refcount);
	return proc;
}

bool minib_proc_is_alive(struct minib_proc *proc)
{
	return proc && READ_ONCE(proc->is_alive);
}

struct minib_object *minib_ctx_manager_get(void)
{
	struct minib_object *result = NULL, *release_obj = NULL;

	scoped_guard(mutex, &minib_context.ctx_manager.mutex)
	{
		struct minib_object *ctx_obj = minib_context.ctx_manager.obj;

		if (ctx_obj) {
			if (minib_object_is_alive(ctx_obj)) {
				result = minib_get_object(ctx_obj);
			} else {
				release_obj = ctx_obj;
				minib_context.ctx_manager.obj = NULL;
			}
		}
	}
	minib_put_object_mutex(release_obj);
	return result;
}

static void minib_insert_proc(struct rb_root *tree, struct minib_proc *proc)
{
	struct minib_proc *old_proc;
	struct minib_pid_node *old;

	if (minib_pid_insert(tree, &proc->node, &old)) {
		// Stale minib_proc, take its spot and free it.
		WARN_ON_ONCE(1);
		old_proc = container_of(old, struct minib_proc, node);
		minib_pid_replace(tree, old, &proc->node);
		minib_put_proc(old_proc);
	}
}

static void minib_erase_proc_from_context(struct minib_proc *proc)
{
	struct minib_object *ctx_manager_obj = NULL;

	if (!proc)
		return;

	scoped_guard(mutex, &minib_context.ctx_manager.mutex)
	{
		if (minib_context.ctx_manager.obj) {
			if (proc == minib_context.ctx_manager.obj->proc) {
				ctx_manager_obj = minib_context.ctx_manager.obj;
				minib_context.ctx_manager.obj = NULL;
			}
		}
	}
	minib_object_local_ref_dec(ctx_manager_obj, NULL);
	minib_put_object_mutex(ctx_manager_obj);

	scoped_guard(mutex, &minib_context.procs_mutex)
	{
		minib_pid_erase(&minib_context.procs, &proc->node);
	}
	minib_put_proc(proc);
}

static struct minib_proc *minib_find_proc(struct rb_root *tree, struct pid *pid)
{
	struct minib_proc *found_proc;
	struct minib_pid_node *found = minib_pid_find(tree, pid_nr(pid));

	if (!found)
		return NULL;
	found_proc = container_of(found, struct minib_proc, node);
	if (found_proc->pid != pid)
		// Stale minib_proc.
		return NULL;
	return found_proc;
}

static void minib_insert_thread(struct rb_root *tree,
				struct minib_thread *thread)
{
	struct minib_pid_node *old;
	struct minib_thread *old_thread;

	if (minib_pid_insert(tree, &thread->node, &old)) {
		// Stale minib_thread, take its spot.
		WARN_ON_ONCE(1);
		old_thread = container_of(old, struct minib_thread, node);
		minib_pid_replace(tree, old, &thread->node);
		minib_put_thread(old_thread);
	}
}

static struct minib_thread *minib_find_thread(struct rb_root *tree,
					      struct pid *tid)
{
	struct minib_thread *found_thread;
	struct minib_pid_node *found = minib_pid_find(tree, pid_nr(tid));

	if (!found)
		return NULL;
	found_thread = container_of(found, struct minib_thread, node);
	if (found_thread->tid != tid)
		// Stale minib_thread.
		return NULL;
	return found_thread;
}

static struct minib_thread *
minib_current_thread_or_null(struct minib_proc *proc)
{
	struct minib_thread *thread = NULL;
	struct pid *tid = get_pid(task_pid(current));

	scoped_guard(mutex, &proc->threads_mutex)
	{
		thread = minib_get_thread(
			minib_find_thread(&proc->threads, tid));
	}

	put_pid(tid);
	return thread;
}

// Creates a new minib_thread if doesn't exist.
static struct minib_thread *minib_current_thread(struct minib_proc *proc)
{
	struct minib_thread *thread = minib_current_thread_or_null(proc);
	struct pid *tid = NULL;

	if (thread)
		return thread;

	tid = get_pid(task_pid(current));
	thread = kmem_cache_zalloc(minib_context.threads_cache, GFP_KERNEL);
	if (!thread)
		goto out_put_pid;

	thread->proc = minib_get_proc(proc);
	thread->tid = get_pid(tid);
	kref_init(&thread->refcount);
	minib_pid_node_init(&thread->node, pid_nr(tid));
	minib_todos_init(&thread->todos);
	thread->transaction_stack = NULL;
	spin_lock_init(&thread->ts_lock);
	thread->nr_transactions = 0;
	thread->is_alive = true;
	thread->looper = false;
	thread->parked = false;
	thread->return_from_looper = false;
	thread->waiting_for_reply = false;
	minib_init_todo(&thread->return_error, MBR_OK, 0, NULL, NULL, false);
	minib_init_todo(&thread->reply_error, MBR_OK, 0, NULL, NULL, false);

	scoped_guard(mutex, &proc->threads_mutex)
	{
		minib_insert_thread(&proc->threads, thread);
		minib_get_thread(thread);
	}

out_put_pid:
	put_pid(tid);
	return thread;
}

static void __minib_thread_push_stack(struct minib_thread *thread,
				      struct minib_transaction *t, bool to)
{
	struct minib_transaction *parent = NULL;

	WARN_ON_ONCE(thread != t->from && thread != t->to);

	guard(spinlock)(&thread->ts_lock);
	parent = thread->transaction_stack;
	if (to)
		t->to_parent = parent;
	else
		t->from_parent = parent;
	thread->transaction_stack = minib_get_transaction(t);
	WRITE_ONCE(thread->nr_transactions, thread->nr_transactions + 1);
	WRITE_ONCE(thread->waiting_for_reply, t->to != thread);
}

static inline void minib_thread_push_sender_stack(struct minib_thread *thread,
						  struct minib_transaction *t)
{
	__minib_thread_push_stack(thread, t, false);
}

static inline void minib_thread_push_receiver_stack(struct minib_thread *thread,
						    struct minib_transaction *t)
{
	__minib_thread_push_stack(thread, t, true);
}

static struct minib_transaction *
__minib_thread_pop_stack(struct minib_thread *thread, bool to)
{
	struct minib_transaction *t = NULL, *parent = NULL;

	guard(spinlock)(&thread->ts_lock);
	if (thread->nr_transactions == 0)
		return NULL;
	t = thread->transaction_stack;
	if (to && t->to != thread)
		return NULL;
	if (!to && t->from != thread)
		return NULL;

	if (to) {
		parent = t->to_parent;
		t->to_parent = NULL;
	} else {
		parent = t->from_parent;
		t->from_parent = NULL;
	}
	thread->transaction_stack = parent;

	WRITE_ONCE(thread->nr_transactions, thread->nr_transactions - 1);
	WRITE_ONCE(thread->waiting_for_reply,
		   parent && (parent == t || parent->to != thread));
	return t;
}

// Pop stack of thread only if it's the receiver (the to).
// Otherwise returns NULL.
// Caller should put the transaction.
static inline struct minib_transaction *
minib_thread_pop_receiver_stack(struct minib_thread *thread)
{
	return __minib_thread_pop_stack(thread, true);
}

// Pop stack of thread only if it's the sender (the from).
// Otherwise returns NULL.
// Caller should put the transaction.
static inline struct minib_transaction *
minib_thread_pop_sender_stack(struct minib_thread *thread)
{
	return __minib_thread_pop_stack(thread, false);
}

// Current thread must be from thread to get the correct from_euid.
static void minib_init_transaction(struct minib_transaction *t,
				   struct minib_thread *from,
				   struct minib_thread *to,
				   struct minib_proc *to_proc)
{
	WARN_ON_ONCE(to && to->proc != to_proc);
	t->from = minib_get_thread(from);
	t->from_parent = NULL;
	t->from_euid = current_euid();
	t->to_proc = minib_get_proc(to_proc);
	t->to = minib_get_thread(to);
	t->to_parent = NULL;
	t->allocation_size = 0;
	t->delivered = false;
	kref_init(&t->refcount);
}

static void minib_release_transaction(struct kref *ref)
{
	struct minib_transaction *t =
		container_of(ref, struct minib_transaction, refcount);
	minib_put_thread(t->from);
	minib_put_thread(t->to);
	minib_put_proc(t->to_proc);
	kmem_cache_free(minib_context.transactions_cache, t);
}

void minib_put_transaction(struct minib_transaction *t)
{
	if (t)
		kref_put(&t->refcount, minib_release_transaction);
}

struct minib_transaction *minib_get_transaction(struct minib_transaction *t)
{
	if (t)
		kref_get(&t->refcount);
	return t;
}

bool minib_transaction_delivered(struct minib_transaction *t)
{
	return READ_ONCE(t->delivered);
}

static inline bool minib_waiting_for_reply(struct minib_thread *thread)
{
	return READ_ONCE(thread->waiting_for_reply);
}

static inline bool minib_can_push_stack(struct minib_thread *thread)
{
	return READ_ONCE(thread->nr_transactions) <
	       MINIB_MAX_THREAD_TRANSACTIONS;
}

static void minib_release_object_mutex(struct kref *ref)
{
	struct minib_object *obj =
		container_of(ref, struct minib_object, refcount);

	minib_u64_erase(&obj->proc->objects, &obj->node);
	mutex_unlock(&obj->proc->objects_mutex);

	minib_put_proc(obj->proc);
	kmem_cache_free(minib_context.objects_cache, obj);
}

void minib_put_object_mutex(struct minib_object *obj)
{
	if (obj)
		kref_put_mutex(&obj->refcount, minib_release_object_mutex,
			       &obj->proc->objects_mutex);
}

struct minib_object *minib_get_object(struct minib_object *obj)
{
	if (obj)
		kref_get(&obj->refcount);
	return obj;
}

static void minib_insert_object(struct rb_root *tree, struct minib_object *obj)
{
	struct minib_u64_node *old;

	if (minib_u64_insert(tree, &obj->node, &old)) {
		// Stale minib_object, take its spot.
		WARN_ON_ONCE(1);
		minib_u64_replace(tree, old, &obj->node);
	}
}

static struct minib_object *minib_find_object(struct rb_root *tree, u64 ptr)
{
	struct minib_u64_node *found = minib_u64_find(tree, ptr);

	if (!found)
		return NULL;
	return container_of(found, struct minib_object, node);
}

// Caller should put obj.
static int minib_create_object(struct minib_object **obj,
			       struct minib_proc *proc, u64 ptr)
{
	struct minib_object *o = NULL;
	int result = 0;
	void __user *p = u64_to_user_ptr(ptr);

	guard(mutex)(&proc->objects_mutex);

	o = minib_find_object(&proc->objects, ptr);
	if (o) {
		minib_get_object(o);
		goto out_set_obj;
	}

	if (!access_ok(untagged_addr(p), 1)) {
		result = -EFAULT;
		goto out;
	}

	o = kmem_cache_zalloc(minib_context.objects_cache, GFP_KERNEL);
	if (!o) {
		result = -ENOMEM;
		goto out;
	}

	o->ptr = p;
	o->proc = minib_get_proc(proc);
	minib_u64_node_init(&o->node, ptr);
	kref_init(&o->refcount);
	spin_lock_init(&o->acquire_lock);
	o->todos = NULL;
	o->local_ref_nr = 0;
	o->shared_ref_nr = 0;
	o->self_ref_nr = 0;
	o->acquired = false;
	o->acquire_pending = false;
	INIT_LIST_HEAD(&o->release_node);

	minib_insert_object(&proc->objects, o);

out_set_obj:
	*obj = o;
out:
	return result;
}

bool minib_object_is_alive(struct minib_object *obj)
{
	if (!obj)
		return false;
	return minib_proc_is_alive(obj->proc);
}

static bool minib_object_in_proc(struct minib_object *obj,
				 struct minib_proc *proc)
{
	if (!obj || !proc)
		return false;
	return obj->proc == proc;
}

// If todos not set, use the obj's proc todos.
static int __minib_object_update_ref(struct minib_object *obj, bool local,
				     bool self, struct minib_todos_queue *todos,
				     bool inc)
{
	struct minib_object *release_obj = NULL;
	u32 *ref_nr;
	bool has_work = false, is_nr_one = false;

	if (!obj)
		return -EINVAL;

	if (!todos)
		todos = &obj->proc->todos;

	if (local)
		ref_nr = &obj->local_ref_nr;
	else if (self)
		ref_nr = &obj->self_ref_nr;
	else
		ref_nr = &obj->shared_ref_nr;

	scoped_guard(spinlock, &obj->acquire_lock)
	{
		if (inc && *ref_nr == U32_MAX) {
			if (!self)
				WARN_ON_ONCE(1);
			return -ERANGE;
		}
		if (!inc && *ref_nr == 0) {
			if (!self)
				WARN_ON_ONCE(1);
			return -ERANGE;
		}

		if (inc) {
			is_nr_one = !obj->local_ref_nr && !obj->self_ref_nr &&
				    !obj->shared_ref_nr;
			(*ref_nr)++;
			has_work = is_nr_one || !obj->acquired;
		} else {
			(*ref_nr)--;
			has_work = !obj->local_ref_nr && !obj->self_ref_nr &&
				   !obj->shared_ref_nr;
		}

		if (!has_work)
			return 0;

		if (obj->todos) {
			// The thread that acquired it must see the acquire
			// before its transaction complete, so don't move it to
			// the proc's queue.
			if (obj->todos == todos || todos == &obj->proc->todos)
				return 0;
			if (!minib_todos_dequeue_item(obj->todos, &obj->todo))
				return 0;
		} else
			minib_get_object(obj);

		obj->todos = todos;
		minib_init_object_todo(&obj->todo, MBR_ACQUIRE_RELEASE);
		if (minib_todos_enqueue(obj->todos, &obj->todo)) {
			obj->todos = NULL;
			release_obj = obj;
			goto out_put_obj;
		}
		if (obj->todos == &obj->proc->todos)
			minib_wakeup_looper(obj->proc);
	}
out_put_obj:
	minib_put_object_mutex(release_obj);
	return 0;
}

static inline int minib_object_local_ref_inc(struct minib_object *obj,
					     struct minib_todos_queue *todos)
{
	return __minib_object_update_ref(obj, true, false, todos, true);
}

static inline int minib_object_self_ref_inc(struct minib_object *obj,
					    struct minib_todos_queue *todos)
{
	return __minib_object_update_ref(obj, false, true, todos, true);
}

static inline int minib_object_shared_ref_inc(struct minib_object *obj,
					      struct minib_todos_queue *todos)
{
	return __minib_object_update_ref(obj, false, false, todos, true);
}

static inline void minib_object_local_ref_dec(struct minib_object *obj,
					      struct minib_todos_queue *todos)
{
	__minib_object_update_ref(obj, true, false, todos, false);
}

static inline int minib_object_self_ref_dec(struct minib_object *obj,
					    struct minib_todos_queue *todos)
{
	return __minib_object_update_ref(obj, false, true, todos, false);
}

static inline int minib_object_shared_ref_dec(struct minib_object *obj,
					      struct minib_todos_queue *todos)
{
	return __minib_object_update_ref(obj, false, false, todos, false);
}

static int minib_handle_self_ref_inc(struct minib_handle *handle)
{
	int result = 0;

	if (!handle)
		return -EINVAL;

	scoped_guard(mutex, &handle->acquire_mutex)
	{
		if (handle->self_ref_nr == U32_MAX)
			return -ERANGE;
		handle->self_ref_nr++;
		if (handle->self_ref_nr == 1) {
			result = minib_object_shared_ref_inc(handle->ref, NULL);
			if (result) {
				handle->self_ref_nr--;
				goto out;
			}
			minib_get_handle(handle);
		}
	}

out:
	return result;
}

static int minib_handle_self_ref_dec(struct minib_handle *handle)
{
	struct minib_handle *release_handle = NULL;
	int result = 0;

	if (!handle)
		return -EINVAL;

	scoped_guard(mutex, &handle->acquire_mutex)
	{
		if (handle->self_ref_nr == 0)
			return -ERANGE;
		handle->self_ref_nr--;
		if (handle->self_ref_nr == 0) {
			result = minib_object_shared_ref_dec(handle->ref, NULL);
			if (result) {
				handle->self_ref_nr++;
				goto out;
			}
			release_handle = handle;
		}
	}

	minib_put_handle_mutex(release_handle);
out:
	return result;
}

static int minib_insert_handle(struct rb_root *tree_by_nr,
			       struct rb_root *tree_by_obj,
			       struct minib_handle *h)
{
	if (minib_u64_insert(tree_by_obj, &h->node_by_obj, NULL))
		// handle with the same object already exists.
		return -EINVAL;
	if (minib_u64_insert(tree_by_nr, &h->node_by_nr, NULL)) {
		// handle with the same number already exists.
		minib_u64_erase(tree_by_obj, &h->node_by_obj);
		return -EINVAL;
	}
	return 0;
}

static struct minib_handle *minib_find_handle(struct rb_root *tree_by_nr,
					      u64 nr)
{
	struct minib_u64_node *found = minib_u64_find(tree_by_nr, nr);

	if (!found)
		return NULL;
	return container_of(found, struct minib_handle, node_by_nr);
}

static struct minib_handle *
minib_find_handle_of_object(struct rb_root *tree_by_obj,
			    struct minib_object *obj)
{
	struct minib_u64_node *found =
		minib_u64_find(tree_by_obj, (u64)(intptr_t)obj);

	if (!found)
		return NULL;
	return container_of(found, struct minib_handle, node_by_obj);
}

// Caller should put handle.
static int minib_create_handle(struct minib_handle **handle,
			       struct minib_proc *proc,
			       struct minib_object *obj)
{
	struct minib_handle *h = NULL;
	int result = 0;

	if (!obj->proc || proc == obj->proc)
		return -EINVAL;

	guard(mutex)(&proc->handles_mutex);

	h = minib_find_handle_of_object(&proc->handles_by_obj, obj);
	if (h) {
		minib_get_handle(h);
		goto out_set_handle;
	}

	h = kmem_cache_zalloc(minib_context.handles_cache, GFP_KERNEL);
	if (!h) {
		result = -ENOMEM;
		goto out;
	}

	h->nr = proc->next_handle++;
	h->ref = minib_get_object(obj);
	h->proc = minib_get_proc(proc);
	minib_u64_node_init(&h->node_by_nr, h->nr);
	minib_u64_node_init(&h->node_by_obj, (u64)(intptr_t)obj);
	kref_init(&h->refcount);
	mutex_init(&h->acquire_mutex);
	h->self_ref_nr = 0;
	INIT_LIST_HEAD(&h->release_node);

	result = minib_insert_handle(&proc->handles_by_nr,
				     &proc->handles_by_obj, h);
	if (result)
		goto out;

out_set_handle:
	*handle = h;
out:
	return result;
}

static int minib_get_version(void __user *ubuf)
{
	struct minib_get_version v;

	memset(&v, 0, sizeof(v));
	v.abi_version = MINIB_ABI_VERSION;
	if (copy_to_user(ubuf, &v, sizeof(v)))
		return -EFAULT;
	return 0;
}

static int minib_ping(void __user *ubuf)
{
	struct minib_ping p;

	if (copy_from_user(&p, ubuf, sizeof(p)))
		return -EFAULT;
	p.out = p.in + 1;
	if (copy_to_user(ubuf, &p, sizeof(p)))
		return -EFAULT;
	return 0;
}

static int minib_set_ctx_manager(struct minib_thread *thread, void __user *ubuf)
{
	struct minib_set_ctx_manager ctx;
	struct minib_object *ctx_obj, *release_obj = NULL;
	int result = 0;

	if (!capable(CAP_SYS_ADMIN)) {
		result = -EPERM;
		goto out;
	}
	if (copy_from_user(&ctx, ubuf, sizeof(ctx))) {
		result = -EFAULT;
		goto out;
	}
	if (!ctx.object.ref) {
		result = -EINVAL;
		goto out;
	}
	scoped_guard(mutex, &minib_context.ctx_manager.mutex)
	{
		ctx_obj = minib_context.ctx_manager.obj;
		if (ctx_obj) {
			if (minib_object_is_alive(ctx_obj)) {
				result = -EBUSY;
				goto out;
			}
			release_obj = minib_context.ctx_manager.obj;
			minib_context.ctx_manager.obj = NULL;
		}
		result = minib_create_object(&ctx_obj, thread->proc,
					     ctx.object.ref);
		if (result)
			goto out_put_release;
		result = minib_object_local_ref_inc(ctx_obj, &thread->todos);
		if (result)
			goto out_undo;
		minib_context.ctx_manager.obj = ctx_obj;
	}
	goto out_put_release;
out_undo:
	minib_put_object_mutex(ctx_obj);
out_put_release:
	minib_object_local_ref_dec(release_obj, NULL);
	minib_put_object_mutex(release_obj);
out:
	return result;
}

// caller must lock proc->mmap_mutex.
static int minib_populate_pages(struct minib_proc *proc, unsigned long off,
				u32 size)
{
	unsigned long i, last = (off + size - 1) >> PAGE_SHIFT;

	for (i = (off >> PAGE_SHIFT); i <= last; i++) {
		if (proc->pages[i])
			continue;
		proc->pages[i] = alloc_page(GFP_HIGHUSER | __GFP_ZERO);
		if (!proc->pages[i])
			return -ENOMEM;
		proc->nr_alloc_pages++;
	}
	return 0;
}

static long minib_alloc_payload(struct minib_proc *proc, u32 size,
				struct minib_transaction *t)
{
	struct minib_transaction_data *td = &t->data;
	unsigned long addr, off;
	long ret;

	guard(mutex)(&proc->mmap_mutex);

	if (!size || size > proc->mmap_size)
		return -EINVAL;

	addr = gen_pool_alloc(proc->mmap_pool, size);
	if (!addr) {
		ret = -ENOSPC;
		goto out;
	}
	off = addr - MINIB_MMAP_POOL_BASE;

	ret = xa_err(xa_store(&proc->alloc_transactions, off, t, GFP_KERNEL));
	if (ret)
		goto undo_gen_pool;

	ret = minib_populate_pages(proc, off, size);
	if (ret)
		goto undo_all;

	minib_get_transaction(t);
	proc->nr_alloc_transactions++;

	t->allocation_size = size;
	td->buffer = off;
	td->offsets = off + td->size;

	ret = off;
	goto out;

undo_all:
	xa_erase(&proc->alloc_transactions, off);
undo_gen_pool:
	gen_pool_free(proc->mmap_pool, addr, size);
out:
	return ret;
}

static int __minib_copy_alloc(struct minib_proc *proc, unsigned long offset,
			      struct iov_iter *iter, bool from)
{
	struct page *page = NULL;
	size_t len;

	while (iov_iter_count(iter)) {
		if (WARN_ON_ONCE((offset >> PAGE_SHIFT) >=
				 MINIB_MMAP_MAX_PAGES))
			return -EFAULT;
		page = proc->pages[offset >> PAGE_SHIFT];
		len = min(iov_iter_count(iter),
			  PAGE_SIZE - offset_in_page(offset));
		if (!page)
			return -EFAULT;
		if (from) {
			// copy from alloc into iter
			if (copy_page_to_iter(page, offset_in_page(offset), len,
					      iter) != len)
				return -EFAULT;
		} else {
			// copy from iter into alloc
			if (copy_page_from_iter(page, offset_in_page(offset),
						len, iter) != len)
				return -EFAULT;
		}
		offset += len;
	}

	return 0;
}

static int minib_copy_alloc(struct minib_proc *proc, unsigned long offset,
			    void *buffer, u32 size, bool from)
{
	struct iov_iter iter;
	struct kvec kv = { .iov_base = buffer, .iov_len = size };

	iov_iter_kvec(&iter, from ? ITER_DEST : ITER_SOURCE, &kv, 1, size);
	return __minib_copy_alloc(proc, offset, &iter, from);
}

static inline int minib_copy_from_alloc(struct minib_proc *proc,
					unsigned long offset, void *dst,
					u32 size)
{
	return minib_copy_alloc(proc, offset, dst, size, true);
}

static inline int minib_copy_to_alloc(struct minib_proc *proc,
				      unsigned long offset, const void *src,
				      u32 size)
{
	return minib_copy_alloc(proc, offset, (void *)src, size, false);
}

static int minib_copy_user_to_alloc(struct minib_proc *proc,
				    unsigned long offset,
				    const void __user *src, u32 size)
{
	struct iov_iter iter;
	int err = import_ubuf(ITER_SOURCE, (void __user *)src, size, &iter);

	if (err)
		return err;
	return __minib_copy_alloc(proc, offset, &iter, false);
}

static long minib_copy_transaction_payload(struct minib_proc *proc,
					   struct minib_transaction *t)
{
	struct minib_transaction_data *td = &t->data;
	void __user *buffer = NULL, __user *offsets = NULL;
	u32 buffer_size = td->size, offsets_size = 0, payload_size = 0;
	long off = 0;
	int result = 0;

	if (check_mul_overflow(td->nr_offsets, MINIB_SIZEOF_OFFSET,
			       &offsets_size))
		return -ERANGE;
	if (check_add_overflow(buffer_size, offsets_size, &payload_size))
		return -ERANGE;

	buffer = u64_to_user_ptr(td->buffer);
	if (!access_ok(untagged_addr(buffer), buffer_size))
		return -EFAULT;
	offsets = u64_to_user_ptr(td->offsets);
	if (!access_ok(untagged_addr(offsets), offsets_size))
		return -EFAULT;

	off = minib_alloc_payload(proc, payload_size, t);
	if (off < 0)
		return off;

	result = minib_copy_user_to_alloc(proc, off, buffer, buffer_size);
	if (result)
		goto out_free_alloc;

	result = minib_copy_user_to_alloc(proc, off + buffer_size, offsets,
					  offsets_size);
	if (result)
		goto out_free_alloc;
	return off;

out_free_alloc:
	// Nothing was translated yet, so avoid releasing refs.
	td->nr_offsets = 0;
	minib_free_transaction_alloc(t);
	return result;
}

static int minib_copy_object_ref_offset(struct minib_proc *target,
					struct minib_transaction_data *td,
					u32 offset_nr, u32 *offset)
{
	unsigned long page_offset = 0;
	int err = 0;

	// copy object offset from offsets buffer
	page_offset = td->offsets + offset_nr * MINIB_SIZEOF_OFFSET;
	err = minib_copy_from_alloc(target, page_offset, offset,
				    MINIB_SIZEOF_OFFSET);
	if (err)
		return err;
	if (range_overflows_t(u32, *offset, sizeof(struct minib_object_ref),
			      td->size))
		return -EFAULT;
	if ((td->buffer + *offset) % MINIB_OBJECT_REF_ALIGNMENT != 0)
		return -EINVAL;
	return 0;
}

static int __minib_copy_object_ref(struct minib_proc *target,
				   struct minib_transaction_data *td,
				   u32 offset, struct minib_object_ref *obj_ref,
				   bool from)
{
	unsigned long page_offset = 0;

	page_offset = td->buffer + offset;
	return minib_copy_alloc(target, page_offset, obj_ref, sizeof(*obj_ref),
				from);
}

static inline int
minib_copy_object_ref_from_alloc(struct minib_proc *target,
				 struct minib_transaction_data *td, u32 offset,
				 struct minib_object_ref *obj_ref)
{
	return __minib_copy_object_ref(target, td, offset, obj_ref, true);
}

static inline int
minib_copy_object_ref_to_alloc(struct minib_proc *target,
			       struct minib_transaction_data *td, u32 offset,
			       struct minib_object_ref *obj_ref)
{
	return __minib_copy_object_ref(target, td, offset, obj_ref, false);
}

// Puts the handles and the objects' local refs on the transaction's payload.
static void minib_transaction_put_refs(struct minib_proc *target,
				       struct minib_transaction *t)
{
	struct minib_handle *handle;
	struct minib_object *obj;
	struct minib_object_ref obj_ref;
	u32 i = 0, end = t->data.nr_offsets, offset = 0;
	int err = 0;

	for (i = 0; i < end; i++) {
		err = minib_copy_object_ref_offset(target, &t->data, i,
						   &offset);
		if (err)
			continue;
		err = minib_copy_object_ref_from_alloc(target, &t->data, offset,
						       &obj_ref);
		if (err)
			continue;

		if (obj_ref.type == MINIB_PTR) {
			scoped_guard(mutex, &target->objects_mutex)
			{
				obj = minib_find_object(&target->objects,
							obj_ref.ref);
				minib_get_object(obj);
			}
			if (obj) {
				minib_object_local_ref_dec(obj, NULL);
				minib_put_object_mutex(obj);
			}
		}

		if (obj_ref.type == MINIB_HANDLE) {
			if (obj_ref.ref == 0) {
				obj = minib_ctx_manager_get();
				minib_object_local_ref_dec(obj, NULL);
				minib_put_object_mutex(obj);
				continue;
			}
			scoped_guard(mutex, &target->handles_mutex)
			{
				handle = minib_find_handle(
					&target->handles_by_nr, obj_ref.ref);
			}
			if (handle) {
				minib_object_local_ref_dec(handle->ref, NULL);
				// Put handle held by the transaction.
				minib_put_handle_mutex(handle);
			}
		}
	}
}

static int minib_translate_object_ref(struct minib_object_ref *obj_ref,
				      struct minib_thread *thread,
				      struct minib_proc *target)
{
	struct minib_handle *handle = NULL, *new = NULL;
	struct minib_object *obj = NULL;
	int result = 0;

	switch (obj_ref->type) {
	case MINIB_PTR: {
		result = minib_create_object(&obj, thread->proc, obj_ref->ref);
		if (result)
			goto out_put;
		// If target is thread's proc, then we shouldn't
		// create a handle.
		if (!minib_object_in_proc(obj, target)) {
			result = minib_create_handle(&new, target, obj);
			if (result)
				goto out_put;
			obj_ref->ref = new->nr;
			obj_ref->type = MINIB_HANDLE;
		}
		result = minib_object_local_ref_inc(obj, &thread->todos);
		if (result)
			goto out_undo;
		break;
	}
	case MINIB_HANDLE: {
		if (obj_ref->ref == 0)
			obj = minib_ctx_manager_get();
		else {
			scoped_guard(mutex, &thread->proc->handles_mutex)
			{
				handle = minib_find_handle(
					&thread->proc->handles_by_nr,
					obj_ref->ref);
				minib_get_handle(handle);
			}
			if (!handle || !minib_object_is_alive(handle->ref)) {
				result = -EINVAL;
				goto out_put;
			}
			obj = minib_get_object(handle->ref);
		}
		if (!obj) {
			result = -EINVAL;
			goto out_put;
		}
		if (minib_object_in_proc(obj, target)) {
			obj_ref->ref = (u64)(uintptr_t)obj->ptr;
			obj_ref->type = MINIB_PTR;
		} else if (obj_ref->ref != 0) {
			result = minib_create_handle(&new, target, handle->ref);
			if (result)
				goto out_put;
			obj_ref->ref = new->nr;
			obj_ref->type = MINIB_HANDLE;
		}
		result = minib_object_local_ref_inc(obj, NULL);
		if (result)
			goto out_undo;
		break;
	}
	default:
		result = -EINVAL;
		goto out_put;
	}

	goto out_put;
out_undo:
	minib_put_handle_mutex(new);
out_put:
	minib_put_object_mutex(obj);
	minib_put_handle_mutex(handle);
	return result;
}

// translates transaction objects and handles from one proc to another.
// goes through the offsets and the payload in target's mmap.
static int minib_translate_transaction(struct minib_thread *thread,
				       struct minib_proc *target,
				       struct minib_transaction *t)
{
	struct minib_transaction_data *td = &t->data;
	struct minib_object_ref obj_ref;
	u32 i = 0, offset = 0;
	int err = 0;

	for (i = 0; i < td->nr_offsets; i++) {
		err = minib_copy_object_ref_offset(target, td, i, &offset);
		if (err)
			goto out_undo;
		err = minib_copy_object_ref_from_alloc(target, td, offset,
						       &obj_ref);
		if (err)
			goto out_undo;

		err = minib_translate_object_ref(&obj_ref, thread, target);
		if (err)
			goto out_undo;

		WARN_ON_ONCE(minib_copy_object_ref_to_alloc(target, td, offset,
							    &obj_ref));
	}

	return 0;

out_undo:
	// When minib_free_transaction_alloc is called, release exactly [0, i).
	td->nr_offsets = i;
	return err;
}

static int minib_free_transaction_alloc(struct minib_transaction *t)
{
	struct minib_proc *proc = t->to_proc;
	struct minib_transaction *entry;
	unsigned long off = t->data.buffer;

	if (!t->data.size)
		return 0;

	scoped_guard(mutex, &proc->mmap_mutex)
	{
		entry = xa_load(&proc->alloc_transactions, off);
		if (t != entry)
			return -EINVAL;
		xa_erase(&proc->alloc_transactions, off);
		proc->nr_alloc_transactions--;
	}
	minib_put_transaction(entry);
	minib_transaction_put_refs(proc, t);
	scoped_guard(mutex, &proc->mmap_mutex)
	{
		gen_pool_free(proc->mmap_pool, MINIB_MMAP_POOL_BASE + off,
			      t->allocation_size);
	}
	return 0;
}

static struct minib_object *
minib_find_transaction_target(struct minib_thread *thread,
			      const struct minib_object_ref *target_ref)
{
	struct minib_proc *proc = thread->proc;
	struct minib_object *target = NULL;
	struct minib_handle *handle = NULL;

	switch (target_ref->type) {
	case MINIB_HANDLE: {
		if (target_ref->ref == 0)
			target = minib_ctx_manager_get();
		else {
			scoped_guard(mutex, &proc->handles_mutex)
			{
				handle = minib_find_handle(&proc->handles_by_nr,
							   target_ref->ref);
				if (handle)
					target = minib_get_object(handle->ref);
			}
		}
		break;
	}
	case MINIB_PTR: {
		scoped_guard(mutex, &proc->objects_mutex)
		{
			target = minib_find_object(&proc->objects,
						   target_ref->ref);
			minib_get_object(target);
		}
		break;
	}
	default:
		break;
	}

	return target;
}

static struct minib_thread *
minib_find_target_thread(struct minib_thread *thread,
			 struct minib_object *target,
			 struct minib_transaction *t)
{
	struct minib_transaction *fp = NULL;
	struct minib_thread *sender = NULL;

	if (target->proc == thread->proc)
		return minib_get_thread(thread);

	scoped_guard(spinlock, &t->from->ts_lock)
	{
		fp = minib_get_transaction(t->from_parent);
	}
	t = fp;
	while (t) {
		sender = t->from;
		if (target->proc == sender->proc) {
			minib_get_thread(sender);
			minib_put_transaction(t);
			return sender;
		}

		scoped_guard(spinlock, &t->from->ts_lock)
		{
			fp = minib_get_transaction(t->from_parent);
		}
		minib_put_transaction(t);
		t = fp;
	}
	return NULL;
}

static int minib_queue_transaction(struct minib_thread *thread,
				   struct minib_object *target,
				   const struct minib_transaction_data *user_td)
{
	struct minib_todo *complete = NULL, *transaction_todo = NULL;
	struct minib_transaction *t = NULL;
	struct minib_transaction_data *td = NULL;
	struct minib_todos_queue *target_todos = NULL;
	struct minib_thread *target_thread = NULL;
	long off = 0;
	int err = 0;

	t = kmem_cache_zalloc(minib_context.transactions_cache, GFP_KERNEL);
	if (!t)
		return -ENOMEM;
	minib_init_transaction(t, thread, NULL, target->proc);
	memcpy(&t->data, user_td, sizeof(t->data));
	td = &t->data;

	complete = kmem_cache_zalloc(minib_context.todos_cache, GFP_KERNEL);
	if (!complete) {
		err = -ENOMEM;
		goto out_free_todos;
	}
	minib_init_cmd_todo(complete, MBR_TRANSACTION_COMPLETE);

	transaction_todo =
		kmem_cache_zalloc(minib_context.todos_cache, GFP_KERNEL);
	if (!transaction_todo) {
		err = -ENOMEM;
		goto out_free_todos;
	}
	minib_init_transaction_todo(transaction_todo, MBR_TRANSACTION, t);

	td->target.ref = (__u64)(uintptr_t)target->ptr;
	td->target.type = MINIB_PTR;
	td->target.__pad = 0;

	if (td->size > 0) {
		off = minib_copy_transaction_payload(target->proc, t);
		if (off < 0) {
			err = off;
			goto out_free_todos;
		}

		err = minib_translate_transaction(thread, target->proc, t);
		if (err)
			goto out_free_alloc;
	}

	td->sender_euid = 0;
	td->sender_pid = 0;

	minib_todos_enqueue(&thread->todos, complete);
	minib_thread_push_sender_stack(thread, t);

	target_thread = minib_find_target_thread(thread, target, t);
	target_todos = target_thread ? &target_thread->todos :
				       &target->proc->todos;
	err = minib_todos_enqueue(target_todos, transaction_todo);
	if (err)
		goto out_undo_push;

	if (!target_thread)
		minib_wakeup_looper(target->proc);
	else {
		if (thread != target_thread)
			minib_wakeup_thread(target_thread);
	}
	minib_put_thread(target_thread);
	minib_put_transaction(t);
	return 0;

out_undo_push:
	minib_todos_dequeue_item(&thread->todos, complete);
	minib_thread_pop_sender_stack(thread);
	minib_put_transaction(t);
out_free_alloc:
	minib_free_transaction_alloc(t);
out_free_todos:
	minib_release_todo(complete);
	minib_release_todo(transaction_todo);
	minib_put_thread(target_thread);
	minib_put_transaction(t);
	return err;
}

static int minib_write_transaction(struct minib_thread *thread,
				   void __user *buf)
{
	struct minib_transaction_data user_td;
	struct minib_object *target = NULL;
	int err = 0;

	if (copy_from_user(&user_td, buf, sizeof(user_td)))
		return -EFAULT;

	if (minib_waiting_for_reply(thread)) {
		err = -EPROTO;
		goto out_err;
	}

	// From now on, the reply_error is for the new transaction.
	minib_thread_clear_error(thread, &thread->reply_error);

	if (!minib_can_push_stack(thread)) {
		err = -ENOSPC;
		goto out_err;
	}

	target = minib_find_transaction_target(thread, &user_td.target);
	if (!target) {
		err = -EINVAL;
		goto out_err;
	}

	if (!minib_object_is_alive(target)) {
		err = -ESRCH;
		goto out_err;
	}

	err = minib_queue_transaction(thread, target, &user_td);
	if (err)
		goto out_err;

	minib_put_object_mutex(target);
	return 0;

out_err:
	minib_put_object_mutex(target);
	minib_thread_set_error(thread, &thread->return_error, err);
	return 0;
}

// Transaction t must be already popped out of receiver stack.
static void minib_send_failed_reply(struct minib_transaction *t, int errno)
{
	struct minib_transaction *next = NULL;
	struct minib_thread *sender = NULL;

	while (t) {
		sender = t->from;

		next = minib_thread_pop_sender_stack(sender);
		WARN_ON_ONCE(next != t);
		minib_put_transaction(next);

		if (minib_thread_is_alive(sender) &&
		    !minib_thread_set_error(sender, &sender->reply_error,
					    errno)) {
			minib_wakeup_thread(sender);
			minib_put_transaction(t);
			return;
		}

		// Sender is dead, so whoever called it gets the error.
		next = minib_thread_pop_receiver_stack(sender);
		minib_put_transaction(t);
		t = next;
		errno = -ESRCH;
	}
}

static int minib_queue_reply(struct minib_thread *thread,
			     struct minib_thread *target,
			     struct minib_todo *complete,
			     const struct minib_transaction_data *user_td)
{
	struct minib_todo *reply_todo = NULL;
	struct minib_transaction *reply = NULL;
	struct minib_transaction_data *td = NULL;
	long off = 0;
	int err = 0;

	reply = kmem_cache_zalloc(minib_context.transactions_cache, GFP_KERNEL);
	if (!reply)
		return -ENOMEM;
	minib_init_transaction(reply, thread, target, target->proc);
	memcpy(&reply->data, user_td, sizeof(reply->data));
	td = &reply->data;

	reply_todo = kmem_cache_zalloc(minib_context.todos_cache, GFP_KERNEL);
	if (!reply_todo) {
		err = -ENOMEM;
		goto out;
	}
	minib_init_transaction_todo(reply_todo, MBR_REPLY, reply);

	if (td->size > 0) {
		off = minib_copy_transaction_payload(target->proc, reply);
		if (off < 0) {
			err = off;
			goto out_free_todo;
		}

		err = minib_translate_transaction(thread, target->proc, reply);
		if (err)
			goto out_free_alloc;
	}

	memset(&td->target, 0, sizeof(td->target));
	td->sender_euid = 0;
	td->sender_pid = 0;

	minib_todos_enqueue(&thread->todos, complete);

	err = minib_todos_enqueue(&target->todos, reply_todo);
	if (err)
		goto out_dequeue_complete;

	if (target != thread)
		minib_wakeup_thread(target);
	goto out;

out_dequeue_complete:
	minib_todos_dequeue_item(&thread->todos, complete);
out_free_alloc:
	minib_free_transaction_alloc(reply);
out_free_todo:
	minib_release_todo(reply_todo);
out:
	minib_put_transaction(reply);
	return err;
}

static int minib_write_reply(struct minib_thread *thread, void __user *buf)
{
	struct minib_todo *complete = NULL;
	struct minib_transaction *t = NULL;
	struct minib_transaction_data user_td;
	struct minib_thread *target = NULL;
	int err = 0;

	if (copy_from_user(&user_td, buf, sizeof(user_td)))
		return -EFAULT;

	complete = kmem_cache_zalloc(minib_context.todos_cache, GFP_KERNEL);
	if (!complete) {
		err = -ENOMEM;
		goto out_err_replier;
	}
	minib_init_cmd_todo(complete, MBR_TRANSACTION_COMPLETE);

	t = minib_thread_pop_receiver_stack(thread);
	if (!t) {
		err = -EINVAL;
		goto out_err_replier;
	}

	target = t->from;
	if (!target || !minib_thread_is_alive(target)) {
		minib_todos_enqueue(&thread->todos, complete);
		minib_send_failed_reply(t, -ESRCH);
		return 0;
	}

	err = minib_queue_reply(thread, target, complete, &user_td);
	if (err) {
		minib_todos_enqueue(&thread->todos, complete);
		minib_send_failed_reply(t, err);
		return 0;
	}

	minib_put_transaction(t);
	return 0;

out_err_replier:
	minib_release_todo(complete);
	minib_thread_set_error(thread, &thread->return_error, err);
	return 0;
}

static void minib_release_todo_with_transaction(struct minib_todo *todo)
{
	struct minib_transaction *t = todo->transaction;

	WARN_ON_ONCE(minib_free_transaction_alloc(t));

	if (todo->cmd == MBR_TRANSACTION) {
		minib_send_failed_reply(t, -ESRCH);
		todo->transaction = NULL;
	}

	minib_release_todo(todo);
}

// Try moving the todo into the proc todo, and otherwise release the todo.
static void minib_release_todo_with_object(struct minib_todo *todo,
					   struct minib_todos_queue *todos)
{
	struct minib_proc *obj_proc = todo->obj->proc;
	struct minib_object *release_obj = NULL;

	scoped_guard(spinlock, &todo->obj->acquire_lock)
	{
		if (todos != todo->obj->todos)
			goto release;

		if (&obj_proc->todos != todo->obj->todos) {
			// Move todo to proc todos instead of releasing it.
			if (!minib_todos_enqueue(&obj_proc->todos, todo)) {
				todo->obj->todos = &obj_proc->todos;
				minib_wakeup_looper(obj_proc);
				return;
			}
		}

		todo->obj->todos = NULL;
		release_obj = todo->obj;
	}

release:
	minib_release_todo(todo);
	minib_put_object_mutex(release_obj);
}

static void minib_release_todos(struct minib_todos_queue *todos)
{
	struct minib_todo *todo = NULL;

	minib_todos_set_dead(todos);
	todo = minib_todos_dequeue(todos);
	while (todo) {
		if (todo->transaction)
			minib_release_todo_with_transaction(todo);
		else if (todo->obj)
			minib_release_todo_with_object(todo, todos);
		else
			minib_release_todo(todo);

		todo = minib_todos_dequeue(todos);
	}
}

static void minib_thread_clear_stack(struct minib_thread *thread)
{
	struct minib_transaction *t = minib_thread_pop_receiver_stack(thread);

	if (t)
		minib_send_failed_reply(t, -ESRCH);
}

static void minib_enter_looper(struct minib_thread *thread)
{
	WRITE_ONCE(thread->looper, true);
}

static void minib_exit_looper(struct minib_thread *thread)
{
	WRITE_ONCE(thread->looper, false);
}

static int minib_free_buffer(struct minib_thread *thread, void __user *buf)
{
	struct minib_free_buffer fb;
	struct minib_transaction *t;
	unsigned long off;

	if (copy_from_user(&fb, buf, sizeof(fb)))
		return -EFAULT;

	off = fb.buffer;

	scoped_guard(mutex, &thread->proc->mmap_mutex)
	{
		t = xa_load(&thread->proc->alloc_transactions, off);
		minib_get_transaction(t);
	}

	if (!t)
		return 0;
	if (!minib_transaction_delivered(t)) {
		minib_put_transaction(t);
		return 0;
	}

	minib_free_transaction_alloc(t);
	minib_put_transaction(t);
	return 0;
}

static void minib_err_acquire_release(struct minib_thread *thread, bool acquire,
				      const struct minib_object_ref *obj_ref,
				      int err)
{
	const char *action = acquire ? "acquire" : "release";

	switch (err) {
	case -EINVAL:
		pr_err("minib_%s: Thread %u tried to %s non-existing object\n",
		       action, pid_nr(thread->tid), action);
		break;
	case -ERANGE:
		pr_err("minib_%s: Thread %u overflowed ref count of handle %llu\n",
		       action, pid_nr(thread->tid), obj_ref->ref);
		break;
	}
}

static int minib_acquire_release(struct minib_thread *thread, void __user *buf,
				 bool acquire)
{
	struct minib_object_ref obj_ref;
	struct minib_object *obj = NULL;
	struct minib_handle *handle = NULL;
	int err = 0;

	if (copy_from_user(&obj_ref, buf, sizeof(obj_ref)))
		return -EFAULT;

	switch (obj_ref.type) {
	case MINIB_PTR:
		scoped_guard(mutex, &thread->proc->objects_mutex)
		{
			obj = minib_find_object(&thread->proc->objects,
						obj_ref.ref);
			if (!obj || !minib_object_is_alive(obj)) {
				err = -EINVAL;
				goto out;
			}
			minib_get_object(obj);
		}
		if (acquire)
			err = minib_object_self_ref_inc(obj, NULL);
		else
			err = minib_object_self_ref_dec(obj, NULL);
		minib_put_object_mutex(obj);
		break;
	case MINIB_HANDLE:
		if (obj_ref.ref == 0)
			return 0;
		scoped_guard(mutex, &thread->proc->handles_mutex)
		{
			handle = minib_find_handle(&thread->proc->handles_by_nr,
						   obj_ref.ref);
			if (!handle || !minib_object_is_alive(handle->ref)) {
				err = -EINVAL;
				goto out;
			}
			minib_get_handle(handle);
		}
		if (acquire)
			err = minib_handle_self_ref_inc(handle);
		else
			err = minib_handle_self_ref_dec(handle);
		minib_put_handle_mutex(handle);
		break;
	default:
		return -EINVAL;
	}

out:
	if (err)
		minib_err_acquire_release(thread, acquire, &obj_ref, err);
	return 0;
}

static int minib_acquire_done(struct minib_thread *thread, void __user *buf)
{
	struct minib_object_ref obj_ref;
	struct minib_object *obj = NULL, *release_obj = NULL;
	bool release = false;
	int result = 0;

	if (copy_from_user(&obj_ref, buf, sizeof(obj_ref)))
		return -EFAULT;

	if (obj_ref.type != MINIB_PTR)
		return -EINVAL;

	scoped_guard(mutex, &thread->proc->objects_mutex)
	{
		obj = minib_find_object(&thread->proc->objects, obj_ref.ref);
		minib_get_object(obj);
	}

	if (!obj)
		return -EINVAL;

	scoped_guard(spinlock, &obj->acquire_lock)
	{
		if (!obj->acquire_pending)
			return -EINVAL;
		obj->acquire_pending = false;

		release = !obj->local_ref_nr && !obj->self_ref_nr &&
			  !obj->shared_ref_nr;
		if (release && !obj->todos) {
			minib_get_object(obj);
			minib_init_object_todo(&obj->todo, MBR_ACQUIRE_RELEASE);
			obj->todos = &thread->todos;
			if (minib_todos_enqueue(obj->todos, &obj->todo)) {
				obj->todos = NULL;
				release_obj = obj;
			}
		}
	}

	minib_put_object_mutex(obj);
	minib_put_object_mutex(release_obj);
	return result;
}

static int minib_write(struct minib_thread *thread, struct minib_write_read *wr)
{
	u32 cmd, cmd_size;
	void __user *ptr = NULL, __user *end = NULL;
	int result = 0;

	ptr = u64_to_user_ptr(wr->write_buffer) + wr->write_consumed;
	end = u64_to_user_ptr(wr->write_buffer) + wr->write_size;

	if (!list_empty(&thread->return_error.node)) {
		// Unread error: refuse to write.
		return 0;
	}
	minib_thread_clear_error(thread, &thread->return_error);

	while (ptr + sizeof(cmd) <= end && thread->return_error.cmd == MBR_OK) {
		if (copy_from_user(&cmd, ptr, sizeof(cmd)))
			return -EFAULT;
		if (_IOC_TYPE(cmd) != MINIB_WRITE_MAGIC)
			return -ENOTTY;

		ptr += sizeof(cmd);
		cmd_size = _IOC_SIZE(cmd);

		if (ptr + cmd_size > end)
			return -EINVAL;

		switch (cmd) {
		case MBC_TRANSACTION: {
			result = minib_write_transaction(thread, ptr);
			break;
		}
		case MBC_ENTER_LOOPER: {
			result = 0;
			minib_enter_looper(thread);
			break;
		}
		case MBC_EXIT_LOOPER: {
			result = 0;
			minib_exit_looper(thread);
			break;
		}
		case MBC_FREE_BUFFER: {
			result = minib_free_buffer(thread, ptr);
			break;
		}
		case MBC_REPLY: {
			result = minib_write_reply(thread, ptr);
			break;
		}
		case MBC_ACQUIRE: {
			result = minib_acquire_release(thread, ptr, true);
			break;
		}
		case MBC_ACQUIRE_DONE: {
			result = minib_acquire_done(thread, ptr);
			break;
		}
		case MBC_RELEASE: {
			result = minib_acquire_release(thread, ptr, false);
			break;
		}
		default:
			return -ENOTTY;
		}

		if (result)
			return result;
		ptr += cmd_size;
		wr->write_consumed += sizeof(cmd) + cmd_size;
	}
	return 0;
}

static int minib_park(struct minib_thread *thread)
{
	int result;

	WRITE_ONCE(thread->parked, true);
	result = minib_wait_for_work(thread);
	WRITE_ONCE(thread->parked, false);
	if (!minib_proc_is_alive(thread->proc))
		return -ENODEV;
	return result;
}

static int minib_do_cmd_work(void __user *target, u32 size, u32 cmd,
			     void *cmd_buf, u32 cmd_buf_size, u32 *out_size)
{
	u32 cmd_size = _IOC_SIZE(cmd);

	*out_size = 0;

	if (unlikely(cmd_size != cmd_buf_size)) {
		WARN_ON_ONCE(1);
		return -EINVAL;
	}

	if (sizeof(cmd) + cmd_size > size)
		return -ENOSPC;

	if (copy_to_user(target, &cmd, sizeof(cmd)))
		return -EFAULT;

	if (cmd_buf && copy_to_user(target + sizeof(cmd), cmd_buf, cmd_size))
		return -EFAULT;

	*out_size = sizeof(cmd) + cmd_size;
	return 0;
}

static int minib_do_transaction_work(struct minib_thread *thread, u32 cmd,
				     struct minib_transaction *t,
				     void __user *rbuf, u32 size, u32 *out_size)
{
	struct minib_transaction *t2 = NULL;
	int result = 0;

	t->data.sender_euid = from_kuid_munged(current_user_ns(), t->from_euid);
	t->data.sender_pid = pid_vnr(t->from->proc->pid);

	result = minib_do_cmd_work(rbuf, size, cmd, &t->data, sizeof(t->data),
				   out_size);
	if (result)
		goto undo;

	if (cmd == MBR_TRANSACTION) {
		t->to = minib_get_thread(thread);
		minib_thread_push_receiver_stack(thread, t);
	} else if (cmd == MBR_REPLY) {
		t2 = minib_thread_pop_sender_stack(thread);
		minib_put_transaction(t2);
		t2 = NULL;
	}

	WRITE_ONCE(t->delivered, true);

	return 0;

undo:
	t->data.sender_euid = 0;
	t->data.sender_pid = 0;
	return result;
}

static int minib_do_object_work(struct minib_thread *thread, u32 cmd,
				struct minib_object *obj, void __user *rbuf,
				u32 size, u32 *out_size)
{
	struct minib_object_ref obj_ref = {
		.ref = (u64)(uintptr_t)obj->ptr,
		.type = MINIB_PTR,
		.__pad = 0,
	};
	struct minib_todos_queue *todos;
	bool acquire = false;
	bool release_obj = true;
	int err = 0;

	*out_size = 0;

	scoped_guard(spinlock, &obj->acquire_lock)
	{
		todos = obj->todos;
		obj->todos = NULL;

		if (cmd != MBR_ACQUIRE_RELEASE) {
			WARN_ON_ONCE(1);
			goto out;
		}

		if (obj->acquire_pending)
			goto out;

		cmd = 0;
		acquire = obj->local_ref_nr || obj->self_ref_nr ||
			  obj->shared_ref_nr;
		if (acquire && !obj->acquired) {
			cmd = MBR_ACQUIRE;
			obj->acquired = true;
			obj->acquire_pending = true;
		} else if (!acquire && obj->acquired) {
			cmd = MBR_RELEASE;
			obj->acquired = false;
			obj->acquire_pending = false;
		}
	}

	if (!cmd)
		goto out;

	err = minib_do_cmd_work(rbuf, size, cmd, &obj_ref, sizeof(obj_ref),
				out_size);
	if (err)
		goto undo;

	if (cmd == MBR_ACQUIRE)
		minib_get_object(obj);
	else if (cmd == MBR_RELEASE)
		minib_put_object_mutex(obj);

out:
	minib_put_object_mutex(obj);
	return 0;
undo:
	scoped_guard(spinlock, &obj->acquire_lock)
	{
		obj->acquired = !acquire;
		obj->acquire_pending = false;
		if (!obj->todos) {
			obj->todos = todos;
			release_obj = false;
			if (minib_todos_enqueue_first(todos, &obj->todo)) {
				obj->todos = NULL;
				release_obj = true;
			}
		}
	}
	if (release_obj)
		minib_put_object_mutex(obj);
	return err;
}

static int minib_do_work(struct minib_thread *thread,
			 struct minib_todos_queue *todos, void __user *rbuf,
			 u32 size, u32 *out_size)
{
	struct minib_todo *todo = NULL;
	u32 s = 0, wrote = 0;
	int err = 0;
	bool is_transaction = false, is_object = false, enqueue_back = false;

	while (s < size) {
		todo = minib_todos_dequeue(todos);
		if (!todo)
			break;

		is_transaction = false;
		is_object = false;
		enqueue_back = false;

		if (todo->transaction) {
			err = minib_do_transaction_work(thread, todo->cmd,
							todo->transaction, rbuf,
							size, &wrote);
			is_transaction = true;
			enqueue_back = true;
		} else if (todo->obj) {
			err = minib_do_object_work(thread, todo->cmd, todo->obj,
						   rbuf, size, &wrote);
			is_object = true;
		} else {
			err = minib_do_cmd_work(rbuf, size, todo->cmd, NULL, 0,
						&wrote);
			enqueue_back = true;
		}

		if (err)
			goto undo;

		s += wrote;
		rbuf += wrote;
		size -= wrote;
		minib_release_todo(todo);

		if (is_transaction)
			break;
	}

	*out_size = s;
	return 0;

undo:
	// No space in user buffer is ok.
	if (err == -ENOSPC)
		err = 0;
	if (enqueue_back) {
		if (minib_todos_enqueue_first(todos, todo)) {
			if (is_transaction)
				minib_release_todo_with_transaction(todo);
			else
				minib_release_todo(todo);
		}
	}
	if (is_object)
		minib_release_todo(todo);
	*out_size = s;
	return err;
}

static int minib_read(struct minib_thread *thread, struct minib_write_read *wr)
{
	void __user *rbuf = u64_to_user_ptr(wr->read_buffer);
	u32 cmd, rsize, work_size;
	int result = 0;

	wr->read_consumed = 0;
	rsize = wr->read_size;

	if (wr->read_consumed + sizeof(cmd) > rsize)
		return 0;

	result = minib_park(thread);
	if (result)
		return result;

	result = minib_do_work(thread, &thread->todos, rbuf,
			       rsize - wr->read_consumed, &work_size);
	if (result || work_size) {
		wr->read_consumed += work_size;
		return result;
	}

	if (thread->looper && !minib_waiting_for_reply(thread)) {
		result = minib_do_work(thread, &thread->proc->todos, rbuf,
				       rsize - wr->read_consumed, &work_size);
		if (result || work_size) {
			wr->read_consumed += work_size;
			return result;
		}
	}

	return 0;
}

static int minib_write_read(struct minib_thread *thread, void __user *ubuf)
{
	struct minib_write_read wr;
	int result = 0;

	if (copy_from_user(&wr, ubuf, sizeof(wr)))
		return -EFAULT;

	if (wr.write_size > MINIB_MAX_WRITE_READ_SIZE)
		return -EINVAL;
	if (wr.read_size > MINIB_MAX_WRITE_READ_SIZE)
		return -EINVAL;

	if (wr.write_size) {
		result = minib_write(thread, &wr);
		if (result)
			goto out_copy_wr;
	}

	if (wr.read_size) {
		result = minib_read(thread, &wr);
		if (result)
			goto out_copy_wr;
	}

out_copy_wr:
	WRITE_ONCE(thread->return_from_looper, false);
	if (copy_to_user(ubuf, &wr, sizeof(wr)))
		return -EFAULT;
	return result;
}

static int minib_get_extended_error(struct minib_thread *thread,
				    void __user *ubuf)
{
	s32 errno = 0;

	if (thread->return_error.cmd != MBR_OK)
		errno = thread->return_error.errno;
	else if (thread->reply_error.cmd != MBR_OK)
		errno = thread->reply_error.errno;

	if (copy_to_user(ubuf, &errno, sizeof(s32)))
		return -EFAULT;
	return 0;
}

static void minib_return_from_looper(struct minib_proc *proc)
{
	struct rb_node *node;
	struct minib_pid_node *e;
	struct minib_thread *thread;

	scoped_guard(mutex, &proc->threads_mutex)
	{
		for (node = rb_first(&proc->threads); node;
		     node = rb_next(node)) {
			e = rb_entry(node, struct minib_pid_node, rb);
			thread = container_of(e, struct minib_thread, node);

			WRITE_ONCE(thread->return_from_looper, true);
		}
	}
	wake_up_interruptible_all(&proc->rq);
}

static void minib_thread_exit(struct minib_thread *thread)
{
	if (!thread)
		return;

	WRITE_ONCE(thread->is_alive, false);
	scoped_guard(mutex, &thread->proc->threads_mutex)
	{
		minib_pid_erase(&thread->proc->threads, &thread->node);
	}

	minib_release_todos(&thread->todos);
	minib_thread_clear_stack(thread);
	minib_put_thread(thread); // Put the init +1 refcount.
}

static int minib_open(struct inode *inode, struct file *filp)
{
	struct pid *pid = get_pid(task_tgid(current));
	struct minib_proc *proc = NULL;
	int result = 0;

	guard(mutex)(&minib_context.procs_mutex);
	proc = minib_find_proc(&minib_context.procs, pid);
	if (proc) {
		result = -EBUSY;
		goto out_put_pid;
	}

	proc = kmem_cache_zalloc(minib_context.procs_cache, GFP_KERNEL);
	if (!proc) {
		result = -ENOMEM;
		goto out_put_pid;
	}

	proc->pid = get_pid(pid);
	kref_init(&proc->refcount);
	proc->is_alive = true;
	minib_pid_node_init(&proc->node, pid_nr(proc->pid));
	mutex_init(&proc->threads_mutex);
	proc->threads = RB_ROOT;
	minib_todos_init(&proc->todos);
	init_waitqueue_head(&proc->rq);
	mutex_init(&proc->objects_mutex);
	proc->objects = RB_ROOT;
	mutex_init(&proc->handles_mutex);
	proc->handles_by_nr = RB_ROOT;
	proc->handles_by_obj = RB_ROOT;
	proc->next_handle = 1;
	mutex_init(&proc->mmap_mutex);
	memset(proc->pages, 0, sizeof(proc->pages));
	// Creates a pool with objects minimum size of 2^5 = 32 bytes.
	proc->mmap_pool = gen_pool_create(5, NUMA_NO_NODE);
	if (!proc->mmap_pool) {
		result = -ENOMEM;
		goto out_put_pid;
	}
	gen_pool_set_algo(proc->mmap_pool, gen_pool_best_fit, NULL);
	xa_init(&proc->alloc_transactions);
	proc->nr_alloc_transactions = 0;
	proc->nr_alloc_pages = 0;
	proc->mmap_size = 0;

	minib_insert_proc(&minib_context.procs, proc);
	minib_get_proc(proc);

	filp->private_data = proc;
	pr_info("open by pid %d\n", pid_nr(proc->pid));
out_put_pid:
	put_pid(pid);
	return result;
}

static int minib_flush(struct file *filp, fl_owner_t id)
{
	struct minib_proc *proc = filp->private_data;

	minib_return_from_looper(proc);

	return 0;
}

static int minib_release(struct inode *inode, struct file *filp)
{
	struct minib_proc *proc = filp->private_data;

	filp->private_data = NULL;
	WRITE_ONCE(proc->is_alive, false);
	wake_up_interruptible_all(&proc->rq);
	minib_erase_proc_from_context(proc);
	minib_clear_threads(proc);
	minib_release_todos(&proc->todos);
	minib_clear_mmap(proc);
	minib_release_acquired_objects(proc);
	minib_release_acquired_handles(proc);
	minib_put_proc(proc);
	return 0;
}

static long minib_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	struct minib_proc *proc = filp->private_data;
	struct minib_thread *thread = NULL;
	void __user *ubuf = (void __user *)arg;
	int result = 0;

	if (_IOC_TYPE(cmd) != MINIB_IOCTL_MAGIC)
		return -ENOTTY;

	if (cmd == MINIB_THREAD_EXIT) {
		thread = minib_current_thread_or_null(proc);
		minib_thread_exit(thread);
		goto out_put_thread;
	}

	thread = minib_current_thread(proc);
	if (!thread)
		return -ENOMEM;

	switch (cmd) {
	case MINIB_GET_VERSION:
		result = minib_get_version(ubuf);
		break;
	case MINIB_PING:
		result = minib_ping(ubuf);
		break;
	case MINIB_SET_CTX_MANAGER:
		result = minib_set_ctx_manager(thread, ubuf);
		break;
	case MINIB_WRITE_READ:
		result = minib_write_read(thread, ubuf);
		break;
	case MINIB_GET_EXTENDED_ERROR:
		result = minib_get_extended_error(thread, ubuf);
		break;
	case MINIB_RETURN_FROM_LOOPER: {
		result = 0;
		minib_return_from_looper(proc);
		break;
	}
	default:
		result = -ENOTTY;
	}

out_put_thread:
	minib_put_thread(thread);
	return result;
}

static vm_fault_t minib_fault(struct vm_fault *vmf)
{
	struct minib_proc *proc = vmf->vma->vm_private_data;
	struct page *page = NULL;

	if (vmf->pgoff >= MINIB_MMAP_MAX_PAGES)
		return VM_FAULT_SIGBUS;

	scoped_guard(mutex, &proc->mmap_mutex)
	{
		if (vmf->pgoff >= proc->mmap_size >> PAGE_SHIFT)
			return VM_FAULT_SIGBUS;

		page = proc->pages[vmf->pgoff];
	}

	if (!page)
		return VM_FAULT_OOM;

	get_page(page);
	vmf->page = page;
	return 0;
}

static const struct vm_operations_struct minib_vm_ops = {
	.fault = minib_fault,
};

static int minib_mmap(struct file *filp, struct vm_area_struct *vma)
{
	struct minib_proc *proc = filp->private_data;
	unsigned long size = vma->vm_end - vma->vm_start;
	int result = 0;

	if (vma->vm_pgoff)
		return -EINVAL;
	if (size > MINIB_MMAP_MAX_SIZE)
		return -EINVAL;

	if (vma->vm_flags & VM_WRITE)
		return -EPERM;

	scoped_guard(mutex, &proc->mmap_mutex)
	{
		if (proc->mmap_size)
			return -EBUSY;
		result = gen_pool_add(proc->mmap_pool, MINIB_MMAP_POOL_BASE,
				      size, NUMA_NO_NODE);
		if (result)
			return result;
		proc->mmap_size = size;
	}

	vm_flags_clear(vma, VM_MAYWRITE);
	vm_flags_set(vma, VM_DONTEXPAND | VM_DONTDUMP);

	vma->vm_ops = &minib_vm_ops;
	vma->vm_private_data = proc;
	return 0;
}

static int minib_create_caches(void)
{
	minib_context.procs_cache = KMEM_CACHE(minib_proc, SLAB_HWCACHE_ALIGN);
	if (!minib_context.procs_cache)
		return -ENOMEM;

	minib_context.threads_cache =
		KMEM_CACHE(minib_thread, SLAB_HWCACHE_ALIGN);
	if (!minib_context.threads_cache)
		return -ENOMEM;

	minib_context.todos_cache = KMEM_CACHE(minib_todo, SLAB_HWCACHE_ALIGN);
	if (!minib_context.todos_cache)
		return -ENOMEM;

	minib_context.objects_cache =
		KMEM_CACHE(minib_object, SLAB_HWCACHE_ALIGN);
	if (!minib_context.objects_cache)
		return -ENOMEM;

	minib_context.handles_cache =
		KMEM_CACHE(minib_handle, SLAB_HWCACHE_ALIGN);
	if (!minib_context.handles_cache)
		return -ENOMEM;

	// Whitelist copying transaction data into userspace.
	minib_context.transactions_cache = KMEM_CACHE_USERCOPY(
		minib_transaction, SLAB_HWCACHE_ALIGN, data);
	if (!minib_context.transactions_cache)
		return -ENOMEM;

	return 0;
}

static void minib_destroy_caches(void)
{
	kmem_cache_destroy(minib_context.procs_cache);
	kmem_cache_destroy(minib_context.threads_cache);
	kmem_cache_destroy(minib_context.todos_cache);
	kmem_cache_destroy(minib_context.objects_cache);
	kmem_cache_destroy(minib_context.handles_cache);
	kmem_cache_destroy(minib_context.transactions_cache);
}

static const struct file_operations minib_fops = {
	.owner = THIS_MODULE,
	.open = minib_open,
	.flush = minib_flush,
	.release = minib_release,
	.unlocked_ioctl = minib_ioctl,
	.compat_ioctl = compat_ptr_ioctl,
	.llseek = noop_llseek,
	.mmap = minib_mmap,
};

static struct miscdevice minib_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "minibinder",
	.fops = &minib_fops,
	.mode = 0666,
};

static int __init minib_init(void)
{
	int result = 0;

	result = minib_create_caches();
	if (result)
		goto out;

	result = misc_register(&minib_misc);
	if (result)
		goto out;

	minib_debug_create();
out:
	return result;
}

static void __exit minib_exit(void)
{
	minib_debug_destroy();
	misc_deregister(&minib_misc);
	minib_destroy_caches();
}

module_init(minib_init);
module_exit(minib_exit);
