#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Meir Klemfner");
MODULE_DESCRIPTION("A mini implementation of Android's binder");

static int __init minibinder_init(void)
{
    printk(KERN_INFO "Hello, world!\n");

    return 0;
}

static void __exit minibinder_exit(void)
{
    printk(KERN_INFO "Goodbye, world!\n");
}

module_init(minibinder_init);
module_exit(minibinder_exit);
