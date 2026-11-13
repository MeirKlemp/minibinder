/* SPDX-License-Identifier: GPL-2.0 */
#ifndef MINIB_TODOS_H_
#define MINIB_TODOS_H_

#include <linux/spinlock.h>
#include <linux/list.h>

struct minib_todos_queue {
	spinlock_t lock;
	struct list_head head;
	u32 items;
	bool is_dead;
};

struct minib_todo;

static inline void minib_todos_init(struct minib_todos_queue *todos)
{
	spin_lock_init(&todos->lock);
	INIT_LIST_HEAD(&todos->head);
	todos->items = 0;
	todos->is_dead = false;
}

void minib_todos_set_dead(struct minib_todos_queue *todos);
int minib_todos_enqueue(struct minib_todos_queue *todos,
			struct minib_todo *todo);
int minib_todos_enqueue_first(struct minib_todos_queue *todos,
			      struct minib_todo *todo);
struct minib_todo *minib_todos_dequeue(struct minib_todos_queue *todos);
struct minib_todo *minib_todos_dequeue_last(struct minib_todos_queue *todos);
struct minib_todo *minib_todos_dequeue_item(struct minib_todos_queue *todos,
					    struct minib_todo *item);

#endif
