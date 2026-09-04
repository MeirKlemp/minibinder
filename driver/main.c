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

#include <uapi/minibinder.h>

#include "rb_pid.h"

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Meir Klemfner");
MODULE_VERSION("0.1.0");
MODULE_DESCRIPTION("A mini implementation of Android's binder");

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

static struct minib_context minib_context = {
	.ctx_manager = {
		.object_ptr = NULL,
		.proc = NULL,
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

static void minib_put_thread(struct minib_thread *thread)
{
	if (thread)
		kref_put(&thread->refcount, minib_release_thread);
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
	minib_clear_todos(proc);
	put_pid(proc->pid);
	kfree(proc);
}

static void minib_put_proc(struct minib_proc *proc)
{
	if (proc)
		kref_put(&proc->refcount, minib_release_proc);
}

static struct minib_proc *minib_get_proc(struct minib_proc *proc)
{
	if (proc)
		kref_get(&proc->refcount);
	return proc;
}

static bool minib_proc_is_alive(struct minib_proc *proc)
{
	return atomic_read(&proc->is_alive);
}

static void minib_ctx_manager_get(struct minib_proc **proc,
				  void __user **object_ptr)
{
	struct minib_proc *release = NULL;
	*proc = NULL;
	*object_ptr = NULL;
	scoped_guard(mutex, &minib_context.ctx_manager.mutex)
	{
		struct minib_proc *ctx_proc = minib_context.ctx_manager.proc;

		if (ctx_proc) {
			if (minib_proc_is_alive(ctx_proc)) {
				*proc = minib_get_proc(ctx_proc);
				*object_ptr =
					minib_context.ctx_manager.object_ptr;
			} else {
				release = ctx_proc;
				minib_context.ctx_manager.proc = NULL;
				minib_context.ctx_manager.object_ptr = NULL;
			}
		}
	}
	minib_put_proc(release);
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

static void minib_insert_proc_to_context(struct minib_proc *proc)
{
	minib_get_proc(proc);
	scoped_guard(mutex, &minib_context.procs_mutex)
	{
		minib_insert_proc(&minib_context.procs, proc);
	}
}

static void minib_erase_proc_from_context(struct minib_proc *proc)
{
	struct minib_proc *ctx_manager_proc = NULL;

	scoped_guard(mutex, &minib_context.ctx_manager.mutex)
	{
		if (proc == minib_context.ctx_manager.proc) {
			ctx_manager_proc = proc;
			minib_context.ctx_manager.proc = NULL;
			minib_context.ctx_manager.object_ptr = NULL;
		}
	}
	minib_put_proc(ctx_manager_proc);

	scoped_guard(mutex, &minib_context.procs_mutex)
	{
		minib_pid_erase(&minib_context.procs, &proc->node);
	}
	minib_put_proc(proc);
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
			kzalloc(sizeof(struct minib_thread), GFP_KERNEL);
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
	struct minib_proc *release = NULL;

	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	if (copy_from_user(&ctx, ubuf, sizeof(ctx)))
		return -EFAULT;
	if (!ctx.object.ptr)
		return -EINVAL;
	scoped_guard(mutex, &minib_context.ctx_manager.mutex)
	{
		struct minib_proc *ctx_proc = minib_context.ctx_manager.proc;

		if (ctx_proc) {
			if (minib_proc_is_alive(ctx_proc))
				return -EBUSY;
			release = ctx_proc;
		}
		minib_context.ctx_manager.object_ptr =
			u64_to_user_ptr(ctx.object.ptr);
		minib_context.ctx_manager.proc = minib_get_proc(proc);
	}
	minib_put_proc(release);
	return 0;
}

static int minib_write_transaction(struct minib_thread *thread,
				   void __user *buf)
{
	struct minib_todo *todo;
	struct minib_transaction_data *t;
	struct minib_proc *target_proc = NULL;
	void __user *target = NULL;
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

	// TODO implement handles per proc.
	if (t->target == 0)
		minib_ctx_manager_get(&target_proc, &target);

	if (!target_proc) {
		result = -EINVAL;
		goto out;
	}

	t->target = (__u64)(uintptr_t)target;

	// TODO use mmap instead of kernel payload.
	upayload = u64_to_user_ptr(t->buffer);
	payload = kmalloc(t->size, GFP_KERNEL);
	if (!payload) {
		result = -ENOMEM;
		goto out_put_proc;
	}
	t->buffer = (__u64)(uintptr_t)payload;

	if (copy_from_user(payload, upayload, t->size)) {
		result = -EFAULT;
		goto out_put_proc;
	}

	// TODO handle offsets.

	t->sender_euid = from_kuid_munged(current_user_ns(), euid);
	t->sender_pid = pid_nr(thread->proc->pid);

	scoped_guard(mutex, &target_proc->todos_mutex)
	{
		list_add_tail(&todo->node, &target_proc->todos);
	}

	payload = NULL;
	todo = NULL;

out_put_proc:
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

	return 0;
}

static int minib_open(struct inode *inode, struct file *filp)
{
	struct minib_proc *proc = kzalloc_obj(struct minib_proc, GFP_KERNEL);

	if (!proc)
		return -ENOMEM;

	proc->pid = get_pid(task_tgid(current));
	proc->rb_threads = RB_ROOT;
	mutex_init(&proc->threads_mutex);
	kref_init(&proc->refcount);
	atomic_set(&proc->is_alive, 1);
	minib_pid_node_init(&proc->node, pid_nr(proc->pid));
	mutex_init(&proc->todos_mutex);
	INIT_LIST_HEAD(&proc->todos);

	minib_insert_proc_to_context(proc);

	filp->private_data = proc;
	pr_info("open by pid %d\n", pid_nr(proc->pid));
	return 0;
}

static int minib_release(struct inode *inode, struct file *filp)
{
	struct minib_proc *proc = filp->private_data;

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
	return misc_register(&minib_misc);
}

static void __exit minib_exit(void)
{
	misc_deregister(&minib_misc);
	minib_put_proc(minib_context.ctx_manager.proc);
}

module_init(minib_init);
module_exit(minib_exit);
