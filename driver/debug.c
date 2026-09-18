// SPDX-License-Identifier: GPL-2.0
#include <linux/debugfs.h>
#include <linux/seq_file.h>

#include "debug.h"
#include "types.h"

static int minib_print_mmap(struct seq_file *s, struct minib_proc *p)
{
	seq_puts(s, "\t\tmemory:\n");
	scoped_guard(mutex, &p->mmap_mutex)
	{
		seq_printf(s, "\t\t\tmmap size: %u\n", p->mmap_size);
		seq_printf(s, "\t\t\tallocated pages: %u\n",
			   p->allocated_pages);
		seq_printf(s, "\t\t\tallocated bytes: %lu\n",
			   p->allocated_pages * PAGE_SIZE);
		seq_printf(s, "\t\t\tgen pool size: %lu\n",
			   gen_pool_size(p->mmap_pool));
		seq_printf(s, "\t\t\tgen pool avail: %lu\n",
			   gen_pool_avail(p->mmap_pool));
	}
	return 0;
}

static int minib_print_threads(struct seq_file *s, struct minib_proc *p)
{
	struct rb_node *node;
	struct minib_pid_node *e;
	struct minib_thread *t;

	seq_puts(s, "\t\tthreads:\n");
	scoped_guard(mutex, &p->threads_mutex)
	{
		for (node = rb_first(&p->rb_threads); node;
		     node = rb_next(node)) {
			e = rb_entry(node, struct minib_pid_node, rb);
			t = container_of(e, struct minib_thread, node);

			seq_printf(s, "\t\t\t%u:", pid_nr(t->tid));
			if (t->looper)
				seq_puts(s, " looper");
			if (t->parked)
				seq_puts(s, " parked");
			seq_printf(s, " ref=%u\n", kref_read(&t->refcount));
		}
	}
	return 0;
}

static int minib_print_objects(struct seq_file *s, struct minib_proc *p)
{
	struct rb_node *node;
	struct minib_u64_node *e;
	struct minib_object *o;

	seq_puts(s, "\t\tobjects:\n");
	scoped_guard(mutex, &p->objects_mutex)
	{
		for (node = rb_first(&p->objects); node; node = rb_next(node)) {
			e = rb_entry(node, struct minib_u64_node, rb);
			o = container_of(e, struct minib_object, node);

			seq_printf(s, "\t\t\t0x%p: ref=%u\n", o->ptr,
				   kref_read(&o->refcount));
		}
	}
	return 0;
}

static int minib_print_handles(struct seq_file *s, struct minib_proc *p,
			       struct minib_object *ctx_manager_obj)
{
	struct rb_node *node;
	struct minib_u64_node *e;
	struct minib_handle *h;
	struct minib_proc *obj_proc;

	seq_puts(s, "\t\thandles:\n");

	if (ctx_manager_obj) {
		obj_proc = minib_object_try_get_proc(ctx_manager_obj);
		if (obj_proc)
			seq_printf(s, "\t\t\t0: pid=%u object=0x%p\n",
				   pid_nr(obj_proc->pid), ctx_manager_obj->ptr);
		else
			seq_printf(s, "\t\t\t0: dead object=0x%p\n",
				   ctx_manager_obj->ptr);
		minib_put_proc(obj_proc);
	}

	scoped_guard(mutex, &p->handles_mutex)
	{
		for (node = rb_first(&p->handles_by_nr); node;
		     node = rb_next(node)) {
			e = rb_entry(node, struct minib_u64_node, rb);
			h = container_of(e, struct minib_handle, node_by_nr);

			obj_proc = minib_object_try_get_proc(h->ref);
			if (obj_proc)
				seq_printf(s,
					   "\t\t\t%llu: pid=%u object=0x%p\n",
					   h->nr, pid_nr(obj_proc->pid),
					   h->ref->ptr);
			else
				seq_printf(s, "\t\t\t%llu: dead object=0x%p\n",
					   h->nr, h->ref->ptr);
			minib_put_proc(obj_proc);
		}
	}
	return 0;
}

static int minib_print_todos(struct seq_file *s, struct minib_proc *p)
{
	struct minib_todo *e;
	struct minib_transaction_data *t;

	scoped_guard(mutex, &p->todos_mutex)
	{
		seq_printf(s, "\t\ttodos (%u):\n", p->nr_todos);
		list_for_each_entry(e, &p->todos, node) {
			t = &e->transaction;
			seq_printf(
				s,
				"\t\t\ttarget=0x%p code=%u size=%u sender pid=%u euid=%u\n",
				u64_to_user_ptr(t->target), t->code, t->size,
				t->sender_pid, t->sender_euid);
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

			seq_printf(s, "\t%u:", pid_nr(p->pid));
			if (minib_proc_is_alive(p))
				seq_puts(s, " alive");
			else
				seq_puts(s, " dead");
			if (p == ctx_manager_proc)
				seq_puts(s, " ctx");
			seq_printf(s, " ref=%u\n", kref_read(&p->refcount));

			minib_print_mmap(s, p);
			minib_print_threads(s, p);
			minib_print_objects(s, p);
			minib_print_handles(s, p, ctx_manager_obj);
			minib_print_todos(s, p);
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
