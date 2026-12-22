/*
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * Copyright (C) 2026 Corey Pennycuff
 *
 * This file is part of Ghoti.io Layout.
 *
 * Ghoti.io Layout is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Lesser General Public License version 3 as
 * published by the Free Software Foundation.
 *
 * Ghoti.io Layout is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
 * or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser General Public
 * License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/**
 * @file
 *
 * The covered slots of a line (table_slots.h): a complete binary tree over the slots. Covering a range marks the few
 * subtrees that make the range up. Every node has the least and the greatest value of its subtree, so a search goes past
 * a subtree that has nothing for it without looking inside.
 */

#include "table_slots.h"

#include <string.h>

typedef struct GLAY_TableSlotNode {
  uint32_t mark;        /* every slot below is covered up to this line */
  uint32_t least, most; /* over the slots below, but for the marks of the nodes above */
} Node;

static uint32_t larger(uint32_t a, uint32_t b) {
  return a > b ? a : b;
}

static void sum_up(Node * nodes, uint32_t n) {
  const Node * l = &nodes[2 * n], * r = &nodes[2 * n + 1];
  nodes[n].least = larger(nodes[n].mark, l->least < r->least ? l->least : r->least);
  nodes[n].most = larger(nodes[n].mark, larger(l->most, r->most));
}

bool glay__table_slots_reach(GLAY_TableSlots * s, uint32_t slots) {
  uint32_t capacity = s->capacity ? s->capacity : 8;
  while (capacity < slots) {
    capacity *= 2;
  }
  if (capacity == s->capacity) {
    return true;
  }
  /* The root is node 1 and the children of n are 2n and 2n + 1. */
  Node * nodes = (Node *)s->allocator->calloc_fn(s->allocator->ctx, (size_t)capacity * 2, sizeof *nodes);
  if (!nodes) {
    return false;
  }
  if (s->capacity) {
    /* The old tree is the leftmost subtree of its size: each of its levels goes to the start of a lower level. */
    uint32_t factor = capacity / s->capacity;
    for (uint32_t level = 1; level <= s->capacity; level *= 2) {
      memcpy(nodes + (size_t)level * factor, s->nodes + level, level * sizeof *nodes);
    }
    for (uint32_t n = factor / 2; n; n /= 2) {
      sum_up(nodes, n);
    }
    s->allocator->free_fn(s->allocator->ctx, s->nodes);
  }
  s->nodes = nodes;
  s->capacity = capacity;
  return true;
}

/* In each function below, node `n` is over the slots [low, low + size). */

static void cover(GLAY_TableSlots * s, uint32_t n, uint32_t low, uint32_t size, uint32_t from, uint32_t to, uint32_t until) {
  Node * node = &s->nodes[n];
  s->steps++;
  if (from <= low && low + size <= to) {
    node->mark = larger(node->mark, until);
    node->least = larger(node->least, until);
    node->most = larger(node->most, until);
    return;
  }
  uint32_t half = size / 2;
  if (from < low + half) {
    cover(s, 2 * n, low, half, from, to, until);
  }
  if (to > low + half) {
    cover(s, 2 * n + 1, low + half, half, from, to, until);
  }
  sum_up(s->nodes, n);
}

void glay__table_slots_cover(GLAY_TableSlots * s, uint32_t from, uint32_t to, uint32_t until) {
  if (from < to) {
    cover(s, 1, 0, s->capacity, from, to, until);
  }
}

/* Only the nodes `from` lies in can be entered in vain, and there is one of them on each level. */
static uint32_t first_free(GLAY_TableSlots * s, uint32_t n, uint32_t low, uint32_t size, uint32_t from, uint32_t line) {
  s->steps++;
  if (low + size <= from || s->nodes[n].least > line) {
    return GLAY_TABLE_NO_SLOT;
  }
  if (size == 1) {
    return low;
  }
  uint32_t half = size / 2, at = first_free(s, 2 * n, low, half, from, line);
  return at != GLAY_TABLE_NO_SLOT ? at : first_free(s, 2 * n + 1, low + half, half, from, line);
}

uint32_t glay__table_slots_free_from(GLAY_TableSlots * s, uint32_t from, uint32_t line) {
  if (from >= s->capacity) {
    return from;
  }
  uint32_t at = first_free(s, 1, 0, s->capacity, from, line);
  return at != GLAY_TABLE_NO_SLOT ? at : s->capacity;
}

static uint32_t first_covered(GLAY_TableSlots * s, uint32_t n, uint32_t low, uint32_t size, uint32_t from, uint32_t line) {
  s->steps++;
  if (low + size <= from || s->nodes[n].most <= line) {
    return GLAY_TABLE_NO_SLOT;
  }
  if (s->nodes[n].mark > line) {
    return larger(low, from);
  }
  /* A leaf's greatest value is its mark, so this is no leaf. */
  uint32_t half = size / 2, at = first_covered(s, 2 * n, low, half, from, line);
  return at != GLAY_TABLE_NO_SLOT ? at : first_covered(s, 2 * n + 1, low + half, half, from, line);
}

uint32_t glay__table_slots_covered_from(GLAY_TableSlots * s, uint32_t from, uint32_t line) {
  return from >= s->capacity ? GLAY_TABLE_NO_SLOT : first_covered(s, 1, 0, s->capacity, from, line);
}

void glay__table_slots_free(GLAY_TableSlots * s) {
  if (s->nodes) {
    s->allocator->free_fn(s->allocator->ctx, s->nodes);
  }
  s->nodes = NULL;
  s->capacity = 0;
}
