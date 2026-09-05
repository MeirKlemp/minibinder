// SPDX-License-Identifier: GPL-2.0
#include "rb_u64.h"

int minib_u64_insert(struct rb_root *tree, struct minib_u64_node *node,
		     struct minib_u64_node **existing)
{
	struct rb_node **link = &tree->rb_node;
	struct rb_node *parent = NULL;
	struct minib_u64_node *entry;
	int result = 0;

	while (*link) {
		entry = rb_entry(*link, struct minib_u64_node, rb);
		parent = *link;

		if (node->nr < entry->nr)
			link = &(*link)->rb_left;
		else if (node->nr > entry->nr)
			link = &(*link)->rb_right;
		else {
			if (node == entry)
				goto out;
			else {
				if (existing)
					*existing = entry;
				result = -EEXIST;
				goto out;
			}
		}
	}

	rb_link_node(&node->rb, parent, link);
	rb_insert_color(&node->rb, tree);
out:
	return result;
}

struct minib_u64_node *minib_u64_find(struct rb_root *tree, u64 nr)
{
	struct rb_node *node = tree->rb_node;
	struct minib_u64_node *entry;

	while (node) {
		entry = rb_entry(node, struct minib_u64_node, rb);

		if (nr < entry->nr)
			node = node->rb_left;
		else if (nr > entry->nr)
			node = node->rb_right;
		else
			return entry;
	}
	return NULL;
}
