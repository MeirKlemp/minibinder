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

#include <uapi/minibinder.h>

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Meir Klemfner");
MODULE_DESCRIPTION("A mini implementation of Android's binder");

struct minib_proc {
    pid_t pid;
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

static int minib_open(struct inode *inode, struct file *filp) {
    struct minib_proc *proc = kzalloc(sizeof(*proc), GFP_KERNEL);
    if (!proc) return -ENOMEM;

    proc->pid = current->group_leader->pid;
    mutex_init(&proc->mutex);

    filp->private_data = proc;
    pr_info("open by pid %d\n", proc->pid);
    return 0;
}

static int minib_release(struct inode *inode, struct file *filp) {
    struct minib_proc *proc = filp->private_data;

    scoped_guard(mutex, &minib_ctx_manager.mutex) {
        if (proc == minib_ctx_manager.proc) {
            minib_ctx_manager.object_ptr = NULL;
            minib_ctx_manager.proc = NULL;
        }
    }

    kfree(proc);
    return 0;
}

static long minib_ioctl(struct file *filp, unsigned int cmd, unsigned long arg) {
    struct minib_proc *proc = filp->private_data;
    void __user *ubuf = (void __user *)arg;

    switch (cmd) {
    case MINIB_GET_VERSION: {
        struct minib_get_version v;
        memset(&v, 0, sizeof(v));
        v.abi_version = MINIB_ABI_VERSION;
        if (copy_to_user(ubuf, &v, sizeof(v)))
            return -EFAULT;
        return 0;
    }
    case MINIB_PING: {
        struct minib_ping p;
        if (copy_from_user(&p, ubuf, sizeof(p)))
            return -EFAULT;
        p.out = p.in + 1;
        if (copy_to_user(ubuf, &p, sizeof(p)))
            return -EFAULT;
        return 0;
    }
    case MINIB_SET_CTX_MANAGER: {
        struct minib_set_ctx_manager ctx;
        if (copy_from_user(&ctx, ubuf, sizeof(ctx)))
            return -EFAULT;
        scoped_guard(mutex, &minib_ctx_manager.mutex) {
            minib_ctx_manager.object_ptr = (void __user *)ctx.object.ptr;
            minib_ctx_manager.proc = proc;
        }
        return 0;
    }
    default:
         return -EINVAL;
    }
}

static const struct file_operations minib_fops = {
    .owner          = THIS_MODULE,
    .open           = minib_open,
    .release        = minib_release,
    .unlocked_ioctl = minib_ioctl,
    .compat_ioctl   = compat_ptr_ioctl,
    .llseek         = noop_llseek,
};

static struct miscdevice minib_misc = {
    .minor = MISC_DYNAMIC_MINOR,
    .name = "minibinder",
    .fops = &minib_fops,
    .mode = 0666,
};

static int __init minib_init(void)
{
    pr_info("Hello, world!\n");

    return misc_register(&minib_misc);
}

static void __exit minib_exit(void)
{
    pr_info("Goodbye, world!\n");

    misc_deregister(&minib_misc);
}

module_init(minib_init);
module_exit(minib_exit);
