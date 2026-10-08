/* SPDX-License-Identifier: GPL-2.0 */
#ifndef MINIB_RB_PID_H_
#define MINIB_RB_PID_H_

#include <linux/rbtree.h>
#include <linux/pid.h>

struct minib_pid_node {
	struct rb_node rb;
	pid_t nr;
};

static inline void minib_pid_node_init(struct minib_pid_node *node, pid_t nr)
{
	RB_CLEAR_NODE(&node->rb);
	node->nr = nr;
}

// if the same node already on the tree, does nothing.
// if a node with the same pid nr exists, returns -EEXIST and existing
// will point to it.
// existing can be null.
int minib_pid_insert(struct rb_root *tree, struct minib_pid_node *node,
		     struct minib_pid_node **existing);

struct minib_pid_node *minib_pid_find(struct rb_root *tree, pid_t nr);

static inline void minib_pid_erase(struct rb_root *tree,
				   struct minib_pid_node *node)
{
	if (!RB_EMPTY_NODE(&node->rb)) {
		rb_erase(&node->rb, tree);
		RB_CLEAR_NODE(&node->rb);
	}
}

static inline void minib_pid_replace(struct rb_root *tree,
				     struct minib_pid_node *old,
				     struct minib_pid_node *new)
{
	rb_replace_node(&old->rb, &new->rb, tree);
	RB_CLEAR_NODE(&old->rb);
}

#endif
