/* SPDX-License-Identifier: GPL-2.0 */
#ifndef MINIB_TODOS_H_
#define MINIB_TODOS_H_

#include <linux/spinlock.h>
#include <linux/list.h>

struct minib_todos_queue {
	spinlock_t lock;
	struct list_head head;
	u32 items;
	// TODO remove max and set maximum transactions in proc.
	u32 max;
};

struct minib_todo;

static inline void minib_todos_init(struct minib_todos_queue *todos, u32 max)
{
	spin_lock_init(&todos->lock);
	INIT_LIST_HEAD(&todos->head);
	todos->items = 0;
	todos->max = max;
}

static inline bool minib_todos_can_enqueue(struct minib_todos_queue *todos)
{
	return todos && todos->items < todos->max;
}

void minib_todos_clear(struct minib_todos_queue *todos);
int minib_todos_enqueue(struct minib_todos_queue *todos,
			struct minib_todo *todo);
// Inserts todo as first in line without max checking.
void minib_todos_enqueue_first_nocheck(struct minib_todos_queue *todos,
				       struct minib_todo *todo);
struct minib_todo *minib_todos_dequeue(struct minib_todos_queue *todos);
struct minib_todo *minib_todos_dequeue_last(struct minib_todos_queue *todos);
struct minib_todo *minib_todos_dequeue_item(struct minib_todos_queue *todos,
					    struct minib_todo *item);

#endif
