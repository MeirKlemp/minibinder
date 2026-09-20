// SPDX-License-Identifier: GPL-2.0
#include <linux/debugfs.h>
#include <linux/seq_file.h>

#include "debug.h"
#include "types.h"

static void seq_indent(struct seq_file *s, int indent)
{
	for (int i = 0; i < indent; i++)
		seq_putc(s, '\t');
}

static int minib_print_mmap(struct seq_file *s, struct minib_proc *p,
			    int indent)
{
	seq_indent(s, indent++);
	seq_puts(s, "memory:\n");
	scoped_guard(mutex, &p->mmap_mutex)
	{
		seq_indent(s, indent);
		seq_printf(s, "mmap size: %u\n", p->mmap_size);
		seq_indent(s, indent);
		seq_printf(s, "allocated pages: %u\n", p->allocated_pages);
		seq_indent(s, indent);
		seq_printf(s, "allocated bytes: %lu\n",
			   p->allocated_pages * PAGE_SIZE);
		seq_indent(s, indent);
		seq_printf(s, "gen pool size: %lu\n",
			   gen_pool_size(p->mmap_pool));
		seq_indent(s, indent);
		seq_printf(s, "gen pool avail: %lu\n",
			   gen_pool_avail(p->mmap_pool));
	}
	return 0;
}

static const char *minib_cmdstr(u32 cmd)
{
	switch (cmd) {
	case MBR_TRANSACTION:
		return "MBR_TRANSACTION";
	case MBR_TRANSACTION_COMPLETE:
		return "MBR_TRANSACTION_COMPLETE";
	default:
		return "MBR_UNKNOWN";
	}
}

static int minib_print_todos(struct seq_file *s, struct minib_todos_queue *t,
			     int indent)
{
	struct minib_todo *e;
	struct minib_transaction_data *td;

	scoped_guard(spinlock, &t->lock)
	{
		seq_indent(s, indent);
		seq_printf(s, "todos (%u):\n", t->items);
		list_for_each_entry(e, &t->head, node) {
			seq_indent(s, indent + 1);
			seq_puts(s, minib_cmdstr(e->cmd));
			switch (e->cmd) {
			case MBR_TRANSACTION: {
				// TODO get pid and euid from sender
				td = &e->data.transaction;
				seq_printf(
					s,
					": target=0x%p code=%u sender pid=%u euid=%u size=%u offsets=%u\n",
					u64_to_user_ptr(td->target), td->code,
					td->sender_pid, td->sender_euid,
					td->size, td->nr_offsets);
				break;
			}
			case MBR_TRANSACTION_COMPLETE: {
				seq_puts(s, "\n");
				break;
			}
			default:
				seq_printf(s, ": cmd=0x%0X\n", e->cmd);
				break;
			}
		}
	}
	return 0;
}

static int minib_print_threads(struct seq_file *s, struct minib_proc *p,
			       int indent)
{
	struct rb_node *node;
	struct minib_pid_node *e;
	struct minib_thread *t;

	seq_indent(s, indent);
	seq_puts(s, "threads:\n");
	scoped_guard(mutex, &p->threads_mutex)
	{
		for (node = rb_first(&p->threads); node; node = rb_next(node)) {
			e = rb_entry(node, struct minib_pid_node, rb);
			t = container_of(e, struct minib_thread, node);

			seq_indent(s, indent + 1);
			seq_printf(s, "%u:", pid_nr(t->tid));
			if (t->looper)
				seq_puts(s, " looper");
			if (t->parked)
				seq_puts(s, " parked");
			seq_printf(s, " ref=%u\n", kref_read(&t->refcount));
			if (t->todos.items)
				minib_print_todos(s, &t->todos, indent + 2);
		}
	}
	return 0;
}

static int minib_print_objects(struct seq_file *s, struct minib_proc *p,
			       int indent)
{
	struct rb_node *node;
	struct minib_u64_node *e;
	struct minib_object *o;

	seq_indent(s, indent);
	seq_puts(s, "objects:\n");
	scoped_guard(mutex, &p->objects_mutex)
	{
		for (node = rb_first(&p->objects); node; node = rb_next(node)) {
			e = rb_entry(node, struct minib_u64_node, rb);
			o = container_of(e, struct minib_object, node);

			seq_indent(s, indent + 1);
			seq_printf(s, "0x%p: ref=%u\n", o->ptr,
				   kref_read(&o->refcount));
		}
	}
	return 0;
}

static int minib_print_handles(struct seq_file *s, struct minib_proc *p,
			       struct minib_object *ctx_manager_obj, int indent)
{
	struct rb_node *node;
	struct minib_u64_node *e;
	struct minib_handle *h;
	struct minib_proc *obj_proc;

	seq_indent(s, indent);
	seq_puts(s, "handles:\n");

	if (ctx_manager_obj) {
		seq_indent(s, indent + 1);
		obj_proc = minib_object_try_get_proc(ctx_manager_obj);
		if (obj_proc)
			seq_printf(s, "0: pid=%u object=0x%p\n",
				   pid_nr(obj_proc->pid), ctx_manager_obj->ptr);
		else
			seq_printf(s, "0: dead object=0x%p\n",
				   ctx_manager_obj->ptr);
		minib_put_proc(obj_proc);
	}

	scoped_guard(mutex, &p->handles_mutex)
	{
		for (node = rb_first(&p->handles_by_nr); node;
		     node = rb_next(node)) {
			e = rb_entry(node, struct minib_u64_node, rb);
			h = container_of(e, struct minib_handle, node_by_nr);

			seq_indent(s, indent + 1);
			obj_proc = minib_object_try_get_proc(h->ref);
			if (obj_proc)
				seq_printf(s, "%llu: pid=%u object=0x%p\n",
					   h->nr, pid_nr(obj_proc->pid),
					   h->ref->ptr);
			else
				seq_printf(s, "%llu: dead object=0x%p\n", h->nr,
					   h->ref->ptr);
			minib_put_proc(obj_proc);
		}
	}
	return 0;
}

static int minib_print_procs(struct seq_file *s)
{
	struct rb_node *node;
	struct minib_pid_node *e;
	struct minib_proc *p, *ctx_manager_proc;
	struct minib_object *ctx_manager_obj;
	int indent = 1;

	ctx_manager_obj = minib_ctx_manager_get();
	ctx_manager_proc = minib_object_try_get_proc(ctx_manager_obj);
	if (!ctx_manager_obj)
		seq_puts(s, "context manager: not set\n\n");
	else {
		if (ctx_manager_proc)
			seq_printf(s, "context manager: pid=%u object=0x%p\n\n",
				   pid_nr(ctx_manager_proc->pid),
				   ctx_manager_obj->ptr);
		else
			seq_printf(s, "context manager: dead object=0x%p\n\n",
				   ctx_manager_obj->ptr);
	}

	seq_puts(s, "procs:\n");
	scoped_guard(mutex, &minib_context.procs_mutex)
	{
		for (node = rb_first(&minib_context.procs); node;
		     node = rb_next(node)) {
			e = rb_entry(node, struct minib_pid_node, rb);
			p = container_of(e, struct minib_proc, node);

			seq_indent(s, indent);
			seq_printf(s, "%u:", pid_nr(p->pid));
			if (minib_proc_is_alive(p))
				seq_puts(s, " alive");
			else
				seq_puts(s, " dead");
			if (p == ctx_manager_proc)
				seq_puts(s, " ctx");
			seq_printf(s, " ref=%u\n", kref_read(&p->refcount));

			minib_print_mmap(s, p, indent + 1);
			minib_print_threads(s, p, indent + 1);
			minib_print_objects(s, p, indent + 1);
			minib_print_handles(s, p, ctx_manager_obj, indent + 1);
			minib_print_todos(s, &p->todos, indent + 1);
		}
	}

	minib_put_object(ctx_manager_obj);
	minib_put_proc(ctx_manager_proc);
	return 0;
}

static int minib_debug_show(struct seq_file *s, void *unused)
{
	seq_printf(s, "minibiner version %u.%u ABI 0x%x\n\n",
		   MINIB_ABI_VERSION_MAJOR, MINIB_ABI_VERSION_MINOR,
		   MINIB_ABI_VERSION);

	minib_print_procs(s);

	return 0;
}
DEFINE_SHOW_ATTRIBUTE(minib_debug);

static struct dentry *minib_debug_dent;

void minib_debug_create(void)
{
	minib_debug_dent = debugfs_create_file("minibinder", 0444, NULL, NULL,
					       &minib_debug_fops);
}

void minib_debug_destroy(void)
{
	debugfs_remove_recursive(minib_debug_dent);
}
