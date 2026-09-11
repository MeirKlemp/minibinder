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

#include <uapi/minibinder.h>

#include "types.h"
#include "rb_pid.h"
#include "debug.h"

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Meir Klemfner");
MODULE_VERSION("0.1.0");
MODULE_DESCRIPTION("A mini implementation of Android's binder");

struct minib_context minib_context = {
	.ctx_manager = {
		.obj = NULL,
		.mutex = __MUTEX_INITIALIZER(minib_context.ctx_manager.mutex),
	},
	.procs_mutex = __MUTEX_INITIALIZER(minib_context.procs_mutex),
	.procs = RB_ROOT,
};

static void minib_free_thread(struct minib_thread *thread)
{
	put_pid(thread->tid);
	kfree(thread);
}

static void minib_release_thread(struct kref *ref)
{
	struct minib_thread *thread =
		container_of(ref, struct minib_thread, refcount);
	minib_free_thread(thread);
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

static void minib_free_handle(struct minib_handle *h)
{
	if (h) {
		minib_put_object(h->ref);
		kfree(h);
	}
}

static void minib_clear_threads(struct minib_proc *proc)
{
	struct rb_root *tree = &proc->rb_threads;
	struct minib_pid_node *node, *tmp;
	struct minib_thread *thread;

	rbtree_postorder_for_each_entry_safe(node, tmp, tree, rb) {
		thread = container_of(node, struct minib_thread, node);
		minib_put_thread(thread);
	}

	*tree = RB_ROOT;
}

static void minib_clear_objects(struct minib_proc *proc)
{
	struct rb_root *tree = &proc->objects;
	struct minib_u64_node *node, *tmp;
	struct minib_object *obj;

	rbtree_postorder_for_each_entry_safe(node, tmp, tree, rb) {
		obj = container_of(node, struct minib_object, node);
		scoped_guard(mutex, &obj->proc_mutex)
		{
			obj->proc = NULL;
		}
		minib_put_object(obj);
	}

	*tree = RB_ROOT;
}

static void minib_clear_handles(struct minib_proc *proc)
{
	struct rb_root *tree = &proc->handles_by_nr;
	struct minib_u64_node *node, *tmp;
	struct minib_handle *h;

	rbtree_postorder_for_each_entry_safe(node, tmp, tree, rb) {
		h = container_of(node, struct minib_handle, node_by_nr);
		minib_free_handle(h);
	}

	proc->handles_by_nr = RB_ROOT;
	proc->handles_by_obj = RB_ROOT;
}

static void minib_clear_todos(struct minib_proc *proc)
{
	struct minib_todo *e, *tmp;

	list_for_each_entry_safe(e, tmp, &proc->todos, node) {
		list_del(&e->node);
		kfree(e);
	}
}

static void minib_release_proc(struct kref *ref)
{
	struct minib_proc *proc =
		container_of(ref, struct minib_proc, refcount);
	minib_clear_threads(proc);
	minib_clear_objects(proc);
	minib_clear_handles(proc);
	minib_clear_todos(proc);
	put_pid(proc->pid);
	kfree(proc);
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
	return proc && atomic_read(&proc->is_alive);
}

void minib_ctx_manager_get(struct minib_object **obj)
{
	struct minib_object *release_obj = NULL;
	*obj = NULL;
	scoped_guard(mutex, &minib_context.ctx_manager.mutex)
	{
		struct minib_object *ctx_obj = minib_context.ctx_manager.obj;

		if (ctx_obj) {
			if (minib_object_is_alive(ctx_obj)) {
				*obj = minib_get_object(ctx_obj);
			} else {
				release_obj = ctx_obj;
				minib_context.ctx_manager.obj = NULL;
			}
		}
	}
	minib_put_object(release_obj);
}

static void minib_insert_proc(struct rb_root *tree, struct minib_proc *proc)
{
	struct minib_proc *old_proc;
	struct minib_pid_node *old;

	if (minib_pid_insert(tree, &proc->node, &old)) {
		// Stale minib_proc, take its spot and free it.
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
			scoped_guard(mutex,
				     &minib_context.ctx_manager.obj->proc_mutex)
			{
				if (proc ==
				    minib_context.ctx_manager.obj->proc) {
					ctx_manager_obj =
						minib_context.ctx_manager.obj;
					minib_context.ctx_manager.obj = NULL;
				}
			}
		}
	}
	minib_put_object(ctx_manager_obj);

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
	struct minib_thread *old_thread;
	struct minib_pid_node *old;

	if (minib_pid_insert(tree, &thread->node, &old)) {
		// Stale minib_thread, take its spot and free it.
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

static int minib_current_thread(struct minib_proc *proc,
				struct minib_thread **thread)
{
	guard(mutex)(&proc->threads_mutex);
	int result = 0;
	struct pid *tid = get_pid(task_pid(current));
	*thread = minib_find_thread(&proc->rb_threads, tid);

	if (!*thread) {
		// TODO create a freelist of minib threads.
		struct minib_thread *t =
			kzalloc_obj(struct minib_thread, GFP_KERNEL);
		if (!t) {
			result = -ENOMEM;
			goto out_put_pid;
		}
		t->proc = proc;
		t->tid = get_pid(tid);
		kref_init(&t->refcount);
		minib_pid_node_init(&t->node, pid_nr(tid));
		minib_insert_thread(&proc->rb_threads, t);
		*thread = t;
	}

	kref_get(&(*thread)->refcount);

out_put_pid:
	put_pid(tid);
	return result;
}

static void minib_release_object(struct kref *ref)
{
	struct minib_object *obj =
		container_of(ref, struct minib_object, refcount);
	kfree(obj);
}

void minib_put_object(struct minib_object *obj)
{
	if (obj)
		kref_put(&obj->refcount, minib_release_object);
}

struct minib_object *minib_get_object(struct minib_object *obj)
{
	if (obj)
		kref_get(&obj->refcount);
	return obj;
}

static void minib_insert_object(struct rb_root *tree, struct minib_object *obj,
				struct minib_object **old_obj)
{
	struct minib_u64_node *old;

	if (minib_u64_insert(tree, &obj->node, &old)) {
		// Stale minib_object, take its spot and free it.
		minib_u64_replace(tree, old, &obj->node);
		*old_obj = container_of(old, struct minib_object, node);
	}
}

static struct minib_object *minib_find_object(struct rb_root *tree, u64 ptr)
{
	struct minib_u64_node *found = minib_u64_find(tree, ptr);

	if (!found)
		return NULL;
	return container_of(found, struct minib_object, node);
}

static int minib_create_object(struct minib_object **obj,
			       struct minib_proc *proc, u64 ptr)
{
	struct minib_object *o = NULL, *old = NULL;
	int result = 0;
	void __user *p = u64_to_user_ptr(ptr);

	guard(mutex)(&proc->objects_mutex);

	o = minib_find_object(&proc->objects, ptr);
	if (o)
		goto out_set_obj;

	if (!access_ok(untagged_addr(p), 1)) {
		result = -EFAULT;
		goto out;
	}

	o = kzalloc_obj(struct minib_object, GFP_KERNEL);
	if (!o) {
		result = -ENOMEM;
		goto out;
	}

	o->ptr = p;
	o->proc = proc;
	minib_u64_node_init(&o->node, ptr);
	mutex_init(&o->proc_mutex);
	kref_init(&o->refcount);

	minib_insert_object(&proc->objects, o, &old);
	if (old) {
		scoped_guard(mutex, &old->proc_mutex)
		{
			old->proc = NULL;
		}
		minib_put_object(old);
	}

out_set_obj:
	*obj = minib_get_object(o);
out:
	return result;
}

bool minib_object_is_alive(struct minib_object *obj)
{
	if (!obj)
		return false;
	guard(mutex)(&obj->proc_mutex);
	return minib_proc_is_alive(obj->proc);
}

struct minib_proc *minib_object_try_get_proc(struct minib_object *obj)
{
	if (!obj)
		return NULL;
	guard(mutex)(&obj->proc_mutex);
	if (!minib_proc_is_alive(obj->proc))
		return NULL;
	if (!kref_get_unless_zero(&obj->proc->refcount))
		return NULL;
	return obj->proc;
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

static int minib_create_handle(struct minib_handle **handle,
			       struct minib_proc *proc,
			       struct minib_object *obj)
{
	struct minib_handle *h = NULL;
	int result = 0;

	scoped_guard(mutex, &obj->proc_mutex)
	{
		if (!obj->proc || proc == obj->proc)
			return -EINVAL;
	}

	guard(mutex)(&proc->handles_mutex);

	h = minib_find_handle_of_object(&proc->objects, obj);
	if (h)
		goto out_set_handle;

	h = kzalloc_obj(struct minib_handle, GFP_KERNEL);
	if (!h) {
		result = -ENOMEM;
		goto out;
	}

	h->nr = proc->next_handle++;
	h->ref = minib_get_object(obj);
	minib_u64_node_init(&h->node_by_nr, h->nr);
	minib_u64_node_init(&h->node_by_obj, (u64)(intptr_t)obj);

	minib_insert_handle(&proc->handles_by_nr, &proc->handles_by_obj, h);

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

static int minib_set_ctx_manager(struct minib_proc *proc, void __user *ubuf)
{
	struct minib_set_ctx_manager ctx;
	struct minib_object *release_obj = NULL;
	int result = 0;

	if (!capable(CAP_SYS_ADMIN)) {
		result = -EPERM;
		goto out;
	}
	if (copy_from_user(&ctx, ubuf, sizeof(ctx))) {
		result = -EFAULT;
		goto out;
	}
	if (!ctx.object.ptr) {
		result = -EINVAL;
		goto out;
	}
	scoped_guard(mutex, &minib_context.ctx_manager.mutex)
	{
		struct minib_object *ctx_obj = minib_context.ctx_manager.obj;

		if (ctx_obj) {
			if (minib_proc_is_alive(ctx_obj->proc)) {
				result = -EBUSY;
				goto out;
			}
			release_obj = minib_context.ctx_manager.obj;
			minib_context.ctx_manager.obj = NULL;
		}
		result = minib_create_object(&minib_context.ctx_manager.obj,
					     proc, ctx.object.ptr);
		if (result)
			goto out_put_release;
	}

out_put_release:
	minib_put_object(release_obj);
out:
	return result;
}

static int minib_translate_transaction(struct minib_thread *thread,
				       struct minib_object *target,
				       struct minib_transaction_data *t,
				       void *payload)
{
	// TODO use transaction_data payload after it's properly in mmap.
	struct minib_proc *target_proc = NULL, *proc = thread->proc;
	struct minib_object_ref *obj_ref = NULL;
	struct minib_handle *handle = NULL;
	struct minib_object *obj = NULL;
	void __user *uoffsets = NULL;
	u32 *offsets = NULL;
	u32 offset = 0, i = 0;
	int result = 0;

	target_proc = minib_object_try_get_proc(target);
	if (!target_proc) {
		result = -EINVAL;
		goto out;
	}

	uoffsets = u64_to_user_ptr(t->offsets);
	offsets = kmalloc_obj(u32, t->nr_offsets, GFP_KERNEL);
	if (!offsets) {
		result = -ENOMEM;
		goto out;
	}

	if (copy_from_user(offsets, uoffsets, t->nr_offsets * sizeof(u32))) {
		result = -EFAULT;
		goto out;
	}

	for (i = 0; i < t->nr_offsets; i++) {
		offset = offsets[i];
		if (offset + sizeof(*obj_ref) > t->size) {
			result = -EINVAL;
			goto out;
		}

		obj_ref = (struct minib_object_ref *)(payload + offset);

		switch (obj_ref->type) {
		case MINIB_PTR: {
			result = minib_create_object(&obj, thread->proc,
						     obj_ref->ptr);
			if (result)
				goto out;
			result = minib_create_handle(&handle, target_proc, obj);
			if (result)
				goto out;
			obj_ref->handle = handle->nr;
			break;
		}
		case MINIB_HANDLE: {
			scoped_guard(mutex, &proc->handles_mutex)
				handle = minib_find_handle(&proc->handles_by_nr,
							   obj_ref->handle);
			if (!handle || !minib_object_is_alive(handle->ref)) {
				result = -EINVAL;
				goto out;
			}
			// TODO give ptr when the handle refs target object
			result = minib_create_handle(&handle, target_proc,
						     handle->ref);
			if (result)
				goto out;
			obj_ref->handle = handle->nr;
			break;
		}
		default:
			result = -EINVAL;
			goto out;
		}
	}

out:
	kfree(offsets);
	minib_put_proc(target_proc);
	return result;
}

static int minib_write_transaction(struct minib_thread *thread,
				   void __user *buf)
{
	struct minib_todo *todo = NULL;
	struct minib_transaction_data *t = NULL;
	struct minib_proc *target_proc = NULL, *proc = thread->proc;
	struct minib_object *target = NULL;
	struct minib_handle *handle = NULL;
	void __user *upayload = NULL, *payload = NULL;
	kuid_t euid = current_euid();
	int result = 0;

	todo = kzalloc_obj(struct minib_todo, GFP_KERNEL);
	if (!todo) {
		result = -ENOMEM;
		goto out;
	}

	t = &todo->transaction;

	if (copy_from_user(t, buf, sizeof(*t))) {
		result = -EFAULT;
		goto out;
	}

	if (t->size > MINIB_TRANSACTION_MAX_SIZE) {
		result = -EINVAL;
		goto out;
	}

	if (t->nr_offsets > MINIB_TRANSACTION_MAX_OFFSETS) {
		result = -EINVAL;
		goto out;
	}

	if (t->target == 0)
		minib_ctx_manager_get(&target);
	else {
		scoped_guard(mutex, &proc->handles_mutex)
		{
			handle = minib_find_handle(&proc->handles_by_nr,
						   t->target);
			if (!handle) {
				result = -EINVAL;
				goto out;
			}
			if (minib_object_is_alive(handle->ref))
				target = minib_get_object(handle->ref);

			// TODO clean handle if its ref is dead.
		}

		// TODO search in proc objects if target is not a handle.
	}

	if (!target) {
		result = -EINVAL;
		goto out;
	}

	t->target = (__u64)(uintptr_t)target->ptr;

	// TODO copy payload into target mmap
	upayload = u64_to_user_ptr(t->buffer);
	payload = kmalloc(t->size, GFP_KERNEL);
	if (!payload) {
		result = -ENOMEM;
		goto out_put_target;
	}

	if (copy_from_user(payload, upayload, t->size)) {
		result = -EFAULT;
		goto out_put_target;
	}
	t->buffer = 0;

	result = minib_translate_transaction(thread, target, t, payload);
	if (result)
		goto out_put_target;

	t->sender_euid = from_kuid_munged(current_user_ns(), euid);
	t->sender_pid = pid_nr(thread->proc->pid);

	target_proc = minib_object_try_get_proc(target);
	if (!target_proc) {
		result = -EINVAL;
		goto out_put_target;
	}

	scoped_guard(mutex, &target_proc->todos_mutex)
	{
		if (target_proc->nr_todos >= MINIB_MAX_TODOS) {
			result = -EBUSY;
			goto out_put_target;
		}

		list_add_tail(&todo->node, &target_proc->todos);
		target_proc->nr_todos += 1;
	}

	todo = NULL;

out_put_target:
	minib_put_object(target);
	minib_put_proc(target_proc);
out:
	kfree(payload);
	kfree(todo);
	return result;
}

static int minib_write_read(struct minib_thread *thread, void __user *ubuf)
{
	struct minib_write_read wr;
	u32 cmd, cmd_size, wsize, rsize;
	void __user *wbuf, __user *rbuf;
	int err;

	if (copy_from_user(&wr, ubuf, sizeof(wr)))
		return -EFAULT;

	wsize = wr.write_size;
	rsize = wr.read_size;
	if (wr.write_size > MINIB_MAX_WRITE_READ_SIZE)
		return -EINVAL;
	if (wr.read_size > MINIB_MAX_WRITE_READ_SIZE)
		return -EINVAL;

	if (wsize > 0) {
		while (wr.write_consumed + sizeof(cmd) <= wsize) {
			wbuf = u64_to_user_ptr(wr.write_buffer) +
			       wr.write_consumed;
			if (copy_from_user(&cmd, wbuf, sizeof(cmd)))
				return -EFAULT;
			if (_IOC_TYPE(cmd) != MINIB_WRITE_MAGIC)
				return -ENOTTY;
			cmd_size = _IOC_SIZE(cmd);
			if (wr.write_consumed + sizeof(cmd) + cmd_size > wsize)
				return -EINVAL;

			switch (cmd) {
			case MBC_TRANSACTION: {
				err = minib_write_transaction(
					thread, wbuf + sizeof(cmd));
				if (err)
					return err;
				break;
			}
			default:
				return -ENOTTY;
			}

			wr.write_consumed += sizeof(cmd) + cmd_size;
		}
		if (wr.write_consumed != wsize)
			return -EINVAL;
	}

	if (rsize > 0) {
		// TODO handle waiting for response and handling interrupts.
		(void)rbuf;
	}

	if (copy_to_user(ubuf, &wr, sizeof(wr)))
		return -EFAULT;

	return 0;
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

	proc = kzalloc_obj(struct minib_proc, GFP_KERNEL);
	if (!proc) {
		result = -ENOMEM;
		goto out_put_pid;
	}

	proc->pid = get_pid(pid);
	kref_init(&proc->refcount);
	atomic_set(&proc->is_alive, 1);
	minib_pid_node_init(&proc->node, pid_nr(proc->pid));
	mutex_init(&proc->threads_mutex);
	proc->rb_threads = RB_ROOT;
	mutex_init(&proc->todos_mutex);
	INIT_LIST_HEAD(&proc->todos);
	proc->nr_todos = 0;
	mutex_init(&proc->objects_mutex);
	proc->objects = RB_ROOT;
	mutex_init(&proc->handles_mutex);
	proc->handles_by_nr = RB_ROOT;
	proc->handles_by_obj = RB_ROOT;
	proc->next_handle = 1;

	minib_insert_proc(&minib_context.procs, proc);
	minib_get_proc(proc);

	filp->private_data = proc;
	pr_info("open by pid %d\n", pid_nr(proc->pid));
out_put_pid:
	put_pid(pid);
	return result;
}

static int minib_release(struct inode *inode, struct file *filp)
{
	struct minib_proc *proc = filp->private_data;

	filp->private_data = NULL;
	atomic_set(&proc->is_alive, 0);
	minib_erase_proc_from_context(proc);
	minib_put_proc(proc);
	return 0;
}

static long minib_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	struct minib_proc *proc = filp->private_data;
	struct minib_thread *thread = NULL;
	void __user *ubuf = (void __user *)arg;
	int result;

	if (_IOC_TYPE(cmd) != MINIB_IOCTL_MAGIC) {
		result = -ENOTTY;
		goto out;
	}

	result = minib_current_thread(proc, &thread);
	if (result)
		goto out;

	switch (cmd) {
	case MINIB_GET_VERSION:
		result = minib_get_version(ubuf);
		break;
	case MINIB_PING:
		result = minib_ping(ubuf);
		break;
	case MINIB_SET_CTX_MANAGER:
		result = minib_set_ctx_manager(proc, ubuf);
		break;
	case MINIB_WRITE_READ:
		result = minib_write_read(thread, ubuf);
		break;
	default:
		result = -ENOTTY;
	}

	minib_put_thread(thread);
out:
	return result;
}

static const struct file_operations minib_fops = {
	.owner = THIS_MODULE,
	.open = minib_open,
	.release = minib_release,
	.unlocked_ioctl = minib_ioctl,
	.compat_ioctl = compat_ptr_ioctl,
	.llseek = noop_llseek,
	// TODO add flush for cleaning stale threads.
};

static struct miscdevice minib_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "minibinder",
	.fops = &minib_fops,
	.mode = 0666,
};

static int __init minib_init(void)
{
	int result = misc_register(&minib_misc);

	if (result)
		goto out;

	minib_debug_create();
out:
	return result;
}

static void __exit minib_exit(void)
{
	struct minib_object *release_obj = NULL;

	minib_debug_destroy();
	misc_deregister(&minib_misc);

	scoped_guard(mutex, &minib_context.ctx_manager.mutex)
	{
		release_obj = minib_context.ctx_manager.obj;
		minib_context.ctx_manager.obj = NULL;
	}
	minib_put_object(release_obj);
}

module_init(minib_init);
module_exit(minib_exit);
