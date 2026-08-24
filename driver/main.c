#define pr_fmt(fmt) "minibinder: " fmt

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/miscdevice.h>
#include <linux/fs.h>
#include <linux/ioctl.h>
#include <linux/sched.h>
#include <linux/slab.h>

#include <uapi/minibinder.h>

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Meir Klemfner");
MODULE_DESCRIPTION("A mini implementation of Android's binder");

struct binder_proc {
    pid_t pid;
};

static int minib_open(struct inode *inode, struct file *filp) {
    struct binder_proc *proc = kzalloc(sizeof(*proc), GFP_KERNEL);
    if (!proc) return -ENOMEM;

    proc->pid = current->group_leader->pid;

    filp->private_data = proc;
    pr_info("open by pid %d\n", proc->pid);
    return 0;
}

static int minib_release(struct inode *inode, struct file *filp) {
    struct binder_proc *proc = filp->private_data;
    kfree(proc);
    return 0;
}

static long minib_ioctl(struct file *filp, unsigned int cmd, unsigned long arg) {
    struct binder_proc *proc = filp->private_data;
    void __user *ubuf = (void __user *)arg;

    switch (cmd) {
    case MINIB_GET_VERSION: {
        struct minib_version v;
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
