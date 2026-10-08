/* SPDX-License-Identifier: GPL-2.0 */
#ifndef MINIB_RB_U64_H_
#define MINIB_RB_U64_H_

#include <linux/rbtree.h>

struct minib_u64_node {
	struct rb_node rb;
	u64 nr;
};

static inline void minib_u64_node_init(struct minib_u64_node *node, u64 nr)
{
	RB_CLEAR_NODE(&node->rb);
	node->nr = nr;
}

// if the same node already on the tree, does nothing.
// if a node with the same nr exists, returns -EEXIST and existing
// will point to it.
// existing can be null.
int minib_u64_insert(struct rb_root *tree, struct minib_u64_node *node,
		     struct minib_u64_node **existing);

struct minib_u64_node *minib_u64_find(struct rb_root *tree, u64 nr);

static inline void minib_u64_erase(struct rb_root *tree,
				   struct minib_u64_node *node)
{
	if (!RB_EMPTY_NODE(&node->rb)) {
		rb_erase(&node->rb, tree);
		RB_CLEAR_NODE(&node->rb);
	}
}

static inline void minib_u64_replace(struct rb_root *tree,
				     struct minib_u64_node *old,
				     struct minib_u64_node *new)
{
	rb_replace_node(&old->rb, &new->rb, tree);
	RB_CLEAR_NODE(&old->rb);
}

#endif
