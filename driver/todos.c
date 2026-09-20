// SPDX-License-Identifier: GPL-2.0

#include "todos.h"
#include "types.h"

void minib_todos_clear(struct minib_todos_queue *todos)
{
	struct minib_todo *e, *tmp;

	guard(spinlock)(&todos->lock);

	list_for_each_entry_safe(e, tmp, &todos->head, node) {
		list_del(&e->node);
		minib_todo_free(e);
	}
	todos->items = 0;
}

int minib_todos_enqueue(struct minib_todos_queue *todos,
			struct minib_todo *todo)
{
	guard(spinlock)(&todos->lock);

	if (todos->items >= todos->max)
		return -EBUSY;

	list_add_tail(&todo->node, &todos->head);
	todos->items++;
	return 0;
}

void minib_todos_enqueue_first_nocheck(struct minib_todos_queue *todos,
				       struct minib_todo *todo)
{
	guard(spinlock)(&todos->lock);
	list_add(&todo->node, &todos->head);
	todos->items++;
}

struct minib_todo *minib_todos_dequeue(struct minib_todos_queue *todos)
{
	struct minib_todo *todo = NULL;

	guard(spinlock)(&todos->lock);

	if (todos->items > 0) {
		todo = list_first_entry(&todos->head, struct minib_todo, node);
		list_del(&todo->node);
		todos->items--;
	}

	return todo;
}

void minib_todo_free(struct minib_todo *todo)
{
	if (!todo)
		return;
	if (minib_cmd_with_trnc(todo->cmd))
		minib_put_thread(todo->data.sender);
	kfree(todo);
}
