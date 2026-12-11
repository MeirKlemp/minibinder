// SPDX-License-Identifier: GPL-2.0

#include "todos.h"
#include "types.h"

void minib_todos_set_dead(struct minib_todos_queue *todos)
{
	scoped_guard(spinlock, &todos->lock)
	{
		todos->is_dead = true;
	}
}

static int __minib_todos_enqueue(struct minib_todos_queue *todos,
				 struct minib_todo *todo, bool first)
{
	guard(spinlock)(&todos->lock);

	if (todos->is_dead)
		return -ESRCH;

	if (first)
		list_add(&todo->node, &todos->head);
	else
		list_add_tail(&todo->node, &todos->head);
	todos->items++;
	return 0;
}

int minib_todos_enqueue(struct minib_todos_queue *todos,
			struct minib_todo *todo)
{
	return __minib_todos_enqueue(todos, todo, false);
}

int minib_todos_enqueue_first(struct minib_todos_queue *todos,
			      struct minib_todo *todo)
{
	return __minib_todos_enqueue(todos, todo, true);
}

static struct minib_todo *__minib_todos_dequeue(struct minib_todos_queue *todos,
						bool last)
{
	struct minib_todo *todo = NULL;

	guard(spinlock)(&todos->lock);

	if (todos->items > 0) {
		if (last)
			todo = list_last_entry(&todos->head, struct minib_todo,
					       node);
		else
			todo = list_first_entry(&todos->head, struct minib_todo,
						node);
		list_del_init(&todo->node);
		todos->items--;
	}

	return todo;
}

struct minib_todo *minib_todos_dequeue(struct minib_todos_queue *todos)
{
	return __minib_todos_dequeue(todos, false);
}

struct minib_todo *minib_todos_dequeue_last(struct minib_todos_queue *todos)
{
	return __minib_todos_dequeue(todos, true);
}

struct minib_todo *minib_todos_dequeue_item(struct minib_todos_queue *todos,
					    struct minib_todo *item)
{
	guard(spinlock)(&todos->lock);

	if (!todos->items)
		return NULL;

	if (item && !list_empty(&item->node)) {
		list_del_init(&item->node);
		todos->items--;
		return item;
	}
	return NULL;
}

void minib_init_todo(struct minib_todo *todo, u32 cmd, int errno,
		     struct minib_transaction *t, struct minib_object *obj,
		     bool free_on_release)
{
	todo->cmd = cmd;
	todo->errno = errno;
	todo->transaction = minib_get_transaction(t);
	todo->obj = minib_get_object(obj);
	todo->free_on_release = free_on_release;
	INIT_LIST_HEAD(&todo->node);
}

void minib_release_todo(struct minib_todo *todo)
{
	struct minib_transaction *t;
	struct minib_object *obj;

	if (!todo)
		return;

	t = todo->transaction;
	obj = todo->obj;

	if (todo->free_on_release)
		kmem_cache_free(minib_context.todos_cache, todo);

	minib_put_transaction(t);
	minib_put_object_mutex(obj);
}
