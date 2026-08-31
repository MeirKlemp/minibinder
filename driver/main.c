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

#include <uapi/minibinder.h>

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Meir Klemfner");
MODULE_VERSION("0.1.0");
MODULE_DESCRIPTION("A mini implementation of Android's binder");

struct minib_proc {
	struct pid *pid;
	struct mutex mutex;
};

struct minib_ctx_manager {
	void __user *object_ptr;
	struct minib_proc *proc;
	struct mutex mutex;
};

static struct minib_ctx_manager minib_ctx_manager = {
	.object_ptr = NULL,
	.proc = NULL,
	.mutex = __MUTEX_INITIALIZER(minib_ctx_manager.mutex),
};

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
	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	if (copy_from_user(&ctx, ubuf, sizeof(ctx)))
		return -EFAULT;
	if (!ctx.object.ptr)
		return -EINVAL;
	scoped_guard(mutex, &minib_ctx_manager.mutex)
	{
		if (minib_ctx_manager.proc)
			return -EBUSY;
		minib_ctx_manager.object_ptr = u64_to_user_ptr(ctx.object.ptr);
		minib_ctx_manager.proc = proc;
	}
	return 0;
}

static int minib_write_read(struct minib_proc *proc, void __user *ubuf)
{
	struct minib_write_read wr;
	u32 cmd, wsize, rsize;
	void __user *wbuf, __user *rbuf;

	if (copy_from_user(&wr, ubuf, sizeof(wr)))
		return -EFAULT;

	wsize = wr.write_size;
	rsize = wr.read_size;
	if (wr.write_size > MINIB_MAX_WRITE_READ_SIZE)
		wsize = MINIB_MAX_WRITE_READ_SIZE;
	if (wr.read_size > MINIB_MAX_WRITE_READ_SIZE)
		rsize = MINIB_MAX_WRITE_READ_SIZE;

	if (wsize > 0) {
		while (wr.write_consumed < wsize - sizeof(cmd)) {
			wbuf = u64_to_user_ptr(wr.write_buffer) +
			       wr.write_consumed;
			if (copy_from_user(&cmd, wbuf, sizeof(cmd)))
				return -EFAULT;
			if (_IOC_TYPE(cmd) != MINIB_WRITE_MAGIC)
				return -ENOTTY;
			switch (cmd) {
			default:
				return -ENOTTY;
			}
		}
		if (wr.write_consumed != wsize)
			return -EFAULT;
	}

	if (rsize > 0) {
		// TODO handle waiting for response and handling interrupts.
		(void)rbuf;
	}

	return 0;
}

static int minib_open(struct inode *inode, struct file *filp)
{
	struct minib_proc *proc = kzalloc(sizeof(*proc), GFP_KERNEL);
	if (!proc)
		return -ENOMEM;

	proc->pid = get_pid(task_tgid(current));
	mutex_init(&proc->mutex);

	filp->private_data = proc;
	pr_info("open by pid %d\n", pid_nr(proc->pid));
	return 0;
}

static int minib_release(struct inode *inode, struct file *filp)
{
	struct minib_proc *proc = filp->private_data;

	scoped_guard(mutex, &minib_ctx_manager.mutex)
	{
		if (proc == minib_ctx_manager.proc) {
			minib_ctx_manager.object_ptr = NULL;
			minib_ctx_manager.proc = NULL;
		}
	}

	put_pid(proc->pid);
	kfree(proc);
	return 0;
}

static long minib_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	struct minib_proc *proc = filp->private_data;
	void __user *ubuf = (void __user *)arg;

	if (_IOC_TYPE(cmd) != MINIB_IOCTL_MAGIC)
		return -ENOTTY;

	switch (cmd) {
	case MINIB_GET_VERSION:
		return minib_get_version(ubuf);
	case MINIB_PING:
		return minib_ping(ubuf);
	case MINIB_SET_CTX_MANAGER:
		return minib_set_ctx_manager(proc, ubuf);
	case MINIB_WRITE_READ:
		return minib_write_read(proc, ubuf);
	default:
		return -ENOTTY;
	}
}

static const struct file_operations minib_fops = {
	.owner = THIS_MODULE,
	.open = minib_open,
	.release = minib_release,
	.unlocked_ioctl = minib_ioctl,
	.compat_ioctl = compat_ptr_ioctl,
	.llseek = noop_llseek,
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
}

module_init(minib_init);
module_exit(minib_exit);
