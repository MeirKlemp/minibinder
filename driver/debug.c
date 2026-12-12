// SPDX-License-Identifier: GPL-2.0
#define pr_fmt(fmt) "minibinder: " fmt

#include <linux/debugfs.h>
#include <linux/seq_file.h>

#include "debug.h"
#include "types.h"

static void seq_indent(struct seq_file *s, int indent)
{
	for (int i = 0; i < indent; i++)
		seq_putc(s, '\t');
}

static void minib_print_mmap(struct seq_file *s, struct minib_proc *p,
			     int indent)
{
	seq_indent(s, indent++);
	seq_puts(s, "memory:\n");

	guard(mutex)(&p->mmap_mutex);

	seq_indent(s, indent);
	seq_printf(s, "mmap size: %u\n", p->mmap_size);
	seq_indent(s, indent);
	seq_printf(s, "allocated pages: %u\n", p->nr_alloc_pages);
	seq_indent(s, indent);
	seq_printf(s, "allocated bytes: %lu\n", p->nr_alloc_pages * PAGE_SIZE);
	seq_indent(s, indent);
	seq_printf(s, "allocated transactions: %u\n", p->nr_alloc_transactions);
	seq_indent(s, indent);
	seq_printf(s, "gen pool size: %lu\n", gen_pool_size(p->mmap_pool));
	seq_indent(s, indent);
	seq_printf(s, "gen pool avail: %lu\n", gen_pool_avail(p->mmap_pool));
}

static const char *minib_reftype_str(u32 type)
{
	switch (type) {
	case MINIB_PTR:
		return "obj";
	case MINIB_HANDLE:
		return "handle";
	default:
		return "unk";
	}
}

static const char *minib_cmdstr(u32 cmd)
{
	switch (cmd) {
	case MBR_TRANSACTION:
		return "MBR_TRANSACTION";
	case MBR_TRANSACTION_COMPLETE:
		return "MBR_TRANSACTION_COMPLETE";
	case MBR_REPLY:
		return "MBR_REPLY";
	case MBR_FAILED_REPLY:
		return "MBR_FAILED_REPLY";
	case MBR_DEAD_REPLY:
		return "MBR_DEAD_REPLY";
	case MBR_ACQUIRE_RELEASE:
		return "MBR_ACQUIRE_RELEASE";
	case MBR_ACQUIRE:
		return "MBR_ACQUIRE";
	case MBR_RELEASE:
		return "MBR_RELEASE";
	default:
		return "MBR_UNKNOWN";
	}
}

static void minib_print_transaction(struct seq_file *s,
				    struct minib_transaction *t)
{
	seq_puts(s, "from=");
	if (!t->from)
		seq_puts(s, "null");
	else {
		seq_printf(s, "%u", pid_nr(t->from->tid));
		if (!minib_thread_is_alive(t->from))
			seq_puts(s, " (dead)");
	}

	seq_puts(s, " to=");
	if (!t->to)
		seq_puts(s, "null");
	else {
		seq_printf(s, "%u", pid_nr(t->to->tid));
		if (!minib_thread_is_alive(t->to))
			seq_puts(s, " (dead)");
	}

	seq_puts(s, " proc=");
	if (!t->to_proc)
		seq_puts(s, "null");
	else {
		seq_printf(s, "%u", pid_nr(t->to_proc->pid));
		if (!t->to && !minib_proc_is_alive(t->to_proc))
			seq_puts(s, " (dead)");
	}

	seq_printf(
		s,
		" target=0x%p (%s)%s code=%u sender pid=%u euid=%u size=%u offsets=%u alloc size=%u ref=%u\n",
		u64_to_user_ptr(t->data.target.ref),
		minib_reftype_str(t->data.target.type),
		minib_transaction_delivered(t) ? " delivered" : "",
		t->data.code, t->data.sender_pid, t->data.sender_euid,
		t->data.size, t->data.nr_offsets, t->allocation_size,
		kref_read(&t->refcount));
}

static void minib_print_transactions(struct seq_file *s, struct minib_proc *p,
				     int indent)
{
	struct minib_transaction *t;
	unsigned long off;

	guard(mutex)(&p->mmap_mutex);

	seq_indent(s, indent);
	seq_printf(s, "allocated transactions (%u):\n",
		   p->nr_alloc_transactions);
	xa_for_each(&p->alloc_transactions, off, t) {
		seq_indent(s, indent + 1);
		seq_printf(s, "%llX: ", t->data.buffer);
		minib_print_transaction(s, t);
	}
}

static void minib_print_todos(struct seq_file *s,
			      struct minib_todos_queue *todos, int indent)
{
	struct minib_todo *e;
	struct minib_transaction *t;
	struct minib_object *o;
	u32 i = 0;

	guard(spinlock)(&todos->lock);

	seq_indent(s, indent);
	seq_printf(s, "todos%s (%u):\n", todos->is_dead ? ":dead" : "",
		   todos->items);
	list_for_each_entry(e, &todos->head, node) {
		seq_indent(s, indent + 1);
		seq_printf(s, "%d: %s", i++, minib_cmdstr(e->cmd));
		switch (e->cmd) {
		case MBR_TRANSACTION:
		case MBR_REPLY: {
			t = e->transaction;
			seq_puts(s, ": ");
			minib_print_transaction(s, t);
			break;
		}
		case MBR_FAILED_REPLY:
		case MBR_DEAD_REPLY: {
			seq_printf(s, ": errno=%pe\n", ERR_PTR(e->errno));
			break;
		}
		case MBR_TRANSACTION_COMPLETE: {
			seq_puts(s, "\n");
			break;
		}
		case MBR_ACQUIRE_RELEASE:
		case MBR_ACQUIRE:
		case MBR_RELEASE: {
			o = e->obj;
			seq_printf(s, ": ptr=0x%p %sproc=%u ref=%u\n", o->ptr,
				   minib_proc_is_alive(o->proc) ? "" : "dead ",
				   pid_nr(o->proc->pid),
				   kref_read(&o->refcount));
			break;
		}
		default:
			seq_printf(s, ": cmd=0x%0X\n", e->cmd);
			break;
		}
	}
}

static void minib_print_stack(struct seq_file *s, struct minib_thread *thread,
			      int indent)
{
	struct minib_transaction *t;
	u32 i = 0;

	guard(spinlock)(&thread->ts_lock);

	seq_indent(s, indent);
	seq_printf(s, "stack (%u):\n", thread->nr_transactions);
	for (t = thread->transaction_stack; t != NULL;) {
		seq_indent(s, indent + 1);
		seq_printf(s, "%d: ", i++);
		minib_print_transaction(s, t);

		if (t->from == t->to) { // from = to = thread
			seq_indent(s, indent + 1);
			seq_printf(s, "%d: ", i++);
			minib_print_transaction(s, t);
		}

		if (t->from == thread)
			t = t->from_parent;
		else
			t = t->to_parent;
	}
}

static void minib_print_threads(struct seq_file *s, struct minib_proc *p,
				int indent)
{
	struct rb_node *node;
	struct minib_pid_node *e;
	struct minib_thread *t;

	seq_indent(s, indent);
	seq_puts(s, "threads:\n");

	guard(mutex)(&p->threads_mutex);

	for (node = rb_first(&p->threads); node; node = rb_next(node)) {
		e = rb_entry(node, struct minib_pid_node, rb);
		t = container_of(e, struct minib_thread, node);

		seq_indent(s, indent + 1);
		seq_printf(s, "%u:", pid_nr(t->tid));
		if (t->looper)
			seq_puts(s, " looper");
		if (t->parked)
			seq_puts(s, " parked");
		if (minib_has_work(t))
			seq_puts(s, " work");
		seq_printf(s, " ref=%u\n", kref_read(&t->refcount));
		if (t->todos.items)
			minib_print_todos(s, &t->todos, indent + 2);
		if (READ_ONCE(t->nr_transactions))
			minib_print_stack(s, t, indent + 2);
	}
}

static void minib_print_objects(struct seq_file *s, struct minib_proc *p,
				int indent)
{
	struct rb_node *node;
	struct minib_u64_node *e;
	struct minib_object *o;

	seq_indent(s, indent);
	seq_puts(s, "objects:\n");

	guard(mutex)(&p->objects_mutex);

	for (node = rb_first(&p->objects); node; node = rb_next(node)) {
		e = rb_entry(node, struct minib_u64_node, rb);
		o = container_of(e, struct minib_object, node);

		scoped_guard(spinlock, &o->acquire_lock)
		{
			seq_indent(s, indent + 1);
			seq_printf(
				s,
				"0x%p:%s%s%s local=%u self=%u shared=%u ref=%u\n",
				o->ptr, o->todos ? " queued" : "",
				o->acquired ? " acquired" : "",
				o->acquire_pending ? " pending" : "",
				o->local_ref_nr, o->self_ref_nr,
				o->shared_ref_nr, kref_read(&o->refcount));
		}
	}
}

static void minib_print_handles(struct seq_file *s, struct minib_proc *p,
				struct minib_object *ctx_manager_obj,
				int indent)
{
	struct rb_node *node;
	struct minib_u64_node *e;
	struct minib_handle *h;
	u32 self_ref_nr = 0;

	seq_indent(s, indent);
	seq_puts(s, "handles:\n");

	if (ctx_manager_obj) {
		seq_indent(s, indent + 1);
		seq_puts(s, "0: ");
		if (!minib_object_is_alive(ctx_manager_obj))
			seq_puts(s, "dead ");
		seq_printf(s, "pid=%u object=0x%p\n",
			   pid_nr(ctx_manager_obj->proc->pid),
			   ctx_manager_obj->ptr);
	}

	guard(mutex)(&p->handles_mutex);

	for (node = rb_first(&p->handles_by_nr); node; node = rb_next(node)) {
		e = rb_entry(node, struct minib_u64_node, rb);
		h = container_of(e, struct minib_handle, node_by_nr);

		scoped_guard(mutex, &h->acquire_mutex)
		{
			self_ref_nr = h->self_ref_nr;
		}

		seq_indent(s, indent + 1);
		seq_printf(s, "%llu: ", h->nr);
		if (!minib_object_is_alive(h->ref))
			seq_puts(s, "dead ");
		seq_printf(s, "pid=%u object=0x%p self=%u ref=%u\n",
			   pid_nr(h->ref->proc->pid), h->ref->ptr, self_ref_nr,
			   kref_read(&h->refcount));
	}
}

static void minib_print_procs(struct seq_file *s)
{
	struct rb_node *node;
	struct minib_pid_node *e;
	struct minib_proc *p;
	struct minib_object *ctx_manager_obj;
	int indent = 1;

	ctx_manager_obj = minib_ctx_manager_get();
	if (!ctx_manager_obj)
		seq_puts(s, "context manager: not set\n\n");
	else {
		seq_puts(s, "context manager: ");
		if (!minib_object_is_alive(ctx_manager_obj))
			seq_puts(s, "dead ");
		seq_printf(s, "pid=%u object=0x%p\n\n",
			   pid_nr(ctx_manager_obj->proc->pid),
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
			if (ctx_manager_obj && p == ctx_manager_obj->proc)
				seq_puts(s, " ctx");
			seq_printf(s, " ref=%u\n", kref_read(&p->refcount));

			minib_print_mmap(s, p, indent + 1);
			minib_print_threads(s, p, indent + 1);
			minib_print_objects(s, p, indent + 1);
			minib_print_handles(s, p, ctx_manager_obj, indent + 1);
			minib_print_transactions(s, p, indent + 1);
			minib_print_todos(s, &p->todos, indent + 1);
		}
	}

	minib_put_object_mutex(ctx_manager_obj);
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

void minib_debug_dump_to_dmesg(void)
{
	struct seq_file m = {};
	size_t size = SZ_16K;
	char *p, *line;

	/* +1 so the buffer is always NUL-terminated, even on overflow */
	m.buf = kvzalloc(size + 1, GFP_KERNEL);
	if (!m.buf)
		return;
	m.size = size;
	m.private = NULL;

	minib_debug_show(&m, NULL);

	if (seq_has_overflowed(&m))
		pr_warn("debugfs dump truncated, increase buffer\n");

	/* printk records are limited to ~1KB, so print line by line */
	p = m.buf;
	while ((line = strsep(&p, "\n")) != NULL)
		if (*line)
			pr_info("%s\n", line);

	kvfree(m.buf);
}
