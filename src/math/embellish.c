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
 * Embellished operators, space-like boxes and the properties of operators (embellish_internal.h).
 */

#include "embellish_internal.h"

#include <string.h>

/* ---- what a box is ---- */

GLAY_MathBoxKind glay__math_box_kind(const char * name, size_t length) {
  /* Every element that is not a grouping element. `mpadded` is under the same rules as those, and so needs no entry. */
  static const struct {
    const char * name;
    GLAY_MathBoxKind kind;
  } kinds[] = {
      {"mo", GLAY_MATH_BOX_OPERATOR},
      {"mi", GLAY_MATH_BOX_OTHER},
      {"mn", GLAY_MATH_BOX_OTHER},
      {"mtext", GLAY_MATH_BOX_SPACE},
      {"mspace", GLAY_MATH_BOX_SPACE},
      {"ms", GLAY_MATH_BOX_OTHER},
      {"mfrac", GLAY_MATH_BOX_FRACTION},
      {"msqrt", GLAY_MATH_BOX_SQRT},
      {"mroot", GLAY_MATH_BOX_OTHER},
      {"msub", GLAY_MATH_BOX_SCRIPTED},
      {"msup", GLAY_MATH_BOX_SCRIPTED},
      {"msubsup", GLAY_MATH_BOX_SCRIPTED},
      {"munder", GLAY_MATH_BOX_SCRIPTED},
      {"mover", GLAY_MATH_BOX_SCRIPTED},
      {"munderover", GLAY_MATH_BOX_SCRIPTED},
      {"mmultiscripts", GLAY_MATH_BOX_SCRIPTED},
      {"mtable", GLAY_MATH_BOX_OTHER},
      {"mtr", GLAY_MATH_BOX_OTHER},
      {"mtd", GLAY_MATH_BOX_OTHER},
      {"annotation", GLAY_MATH_BOX_OTHER},
      {"annotation-xml", GLAY_MATH_BOX_OTHER},
  };
  for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); ++i) {
    if (strlen(kinds[i].name) == length && memcmp(kinds[i].name, name, length) == 0) {
      return kinds[i].kind;
    }
  }
  return GLAY_MATH_BOX_GROUP;
}

/* Give a child its place, saying so if that changes an embellished operator's. */
static void place(const GLAY_MathTree * tree, const void * child, GLAY_MathForm form, bool notify) {
  GLAY_MathEmbellishment * record = tree->record(tree->user, child);
  if (record == NULL) {
    return;
  }
  bool differs = notify && record->core != NULL && record->placed != form;
  record->placed = form;
  if (differs && tree->changed != NULL) {
    tree->changed(tree->user, child);
  }
}

/* What `box` is, from what its children are, and the places of its children. Whether its answer changed, which is asked
   only with `notify`: without it the old answer is not read. */
static bool look(const GLAY_MathTree * tree, const void * box, bool notify) {
  GLAY_MathBoxKind kind = tree->kind(tree->user, box);
  const void * core = NULL;          /* the core of the first in-flow child */
  const void * first = NULL;         /* the first in-flow child */
  const void * first_solid = NULL;   /* the first and the last that are not space-like */
  const void * last_solid = NULL;
  const void * solid_core = NULL;    /* the core of the last of those */
  for (const void * child = tree->first_child(tree->user, box); child != NULL;
       child = tree->next_sibling(tree->user, child)) {
    if (!tree->in_flow(tree->user, child)) {
      continue;
    }
    const GLAY_MathEmbellishment * record = tree->record(tree->user, child);
    if (first == NULL) {
      first = child;
      core = record != NULL ? record->core : NULL;
    }
    if (record == NULL || !record->space_like) {
      if (first_solid == NULL) {
        first_solid = child;
      }
      last_solid = child;
      solid_core = record != NULL ? record->core : NULL;
    }
  }

  bool several = first_solid != last_solid;
  bool row = kind == GLAY_MATH_BOX_GROUP || kind == GLAY_MATH_BOX_SQRT;
  bool in_flow_seen = false;
  for (const void * child = tree->first_child(tree->user, box); child != NULL;
       child = tree->next_sibling(tree->user, child)) {
    GLAY_MathForm form = GLAY_MATH_FORM_INFIX;
    if (row && several && child == first_solid) {
      form = GLAY_MATH_FORM_PREFIX;
    }
    else if (row && several && child == last_solid) {
      form = GLAY_MATH_FORM_POSTFIX;
    }
    else if (kind == GLAY_MATH_BOX_SCRIPTED && in_flow_seen && tree->in_flow(tree->user, child)) {
      form = GLAY_MATH_FORM_POSTFIX;
    }
    in_flow_seen = in_flow_seen || child == first;
    place(tree, child, form, notify);
  }

  bool space_like = false;
  switch (kind) {
  case GLAY_MATH_BOX_OPERATOR:
    core = box;
    break;
  case GLAY_MATH_BOX_SPACE:
    core = NULL;
    space_like = true;
    break;
  case GLAY_MATH_BOX_GROUP:
    core = several ? NULL : solid_core;
    space_like = first_solid == NULL;
    break;
  case GLAY_MATH_BOX_SCRIPTED:
  case GLAY_MATH_BOX_FRACTION:
    break;
  case GLAY_MATH_BOX_OTHER:
  case GLAY_MATH_BOX_SQRT:
    core = NULL;
    break;
  }
  GLAY_MathEmbellishment * record = tree->record(tree->user, box);
  bool differs = notify && (record->core != core || record->space_like != space_like);
  record->core = core;
  record->space_like = space_like;
  if (differs && tree->changed != NULL) {
    tree->changed(tree->user, box);
  }
  return differs;
}

void glay__math_embellish(const GLAY_MathTree * tree, const void * root) {
  const void * box = root;
  for (;;) {
    /* Down to the first box with nothing in it to look at. */
    if (tree->record(tree->user, box) != NULL) {
      const void * child = tree->first_child(tree->user, box);
      if (child != NULL) {
        box = child;
        continue;
      }
      look(tree, box, false);
    }
    /* On to the next box, looking at each that is left behind, whose children all have their answers. */
    const void * next = NULL;
    while (box != root && (next = tree->next_sibling(tree->user, box)) == NULL) {
      box = tree->parent(tree->user, box);
      look(tree, box, false);
    }
    if (box == root) {
      break;
    }
    box = next;
  }
  tree->record(tree->user, root)->placed = GLAY_MATH_FORM_INFIX;
}

void glay__math_embellish_update(const GLAY_MathTree * tree, const void * root, const void * box) {
  while (look(tree, box, true) && box != root) {
    box = tree->parent(tree->user, box);
  }
}

/* ---- an operator's properties ---- */

/* Whether `text` is `lower`, a lowercase ASCII word, but for ASCII case. */
static bool matches(const char * text, size_t length, const char * lower) {
  if (text == NULL || length != strlen(lower)) {
    return false;
  }
  for (size_t i = 0; i < length; ++i) {
    char c = text[i];
    if (c >= 'A' && c <= 'Z') {
      c = (char)(c - 'A' + 'a');
    }
    if (c != lower[i]) {
      return false;
    }
  }
  return true;
}

GLAY_MathForm glay__math_operator_form(
    const GLAY_MathOperatorSource * source, const GLAY_MathEmbellishment * record, bool * is_explicit) {
  static const struct {
    const char * name;
    GLAY_MathForm form;
  } forms[] = {
      {"infix", GLAY_MATH_FORM_INFIX},
      {"prefix", GLAY_MATH_FORM_PREFIX},
      {"postfix", GLAY_MATH_FORM_POSTFIX},
  };
  size_t length = 0;
  const char * text = source->attribute(source->user, record->core, GLAY_MATH_ATTRIBUTE_FORM, &length);
  for (size_t i = 0; i < sizeof(forms) / sizeof(forms[0]); ++i) {
    if (matches(text, length, forms[i].name)) {
      if (is_explicit != NULL) {
        *is_explicit = true;
      }
      return forms[i].form;
    }
  }
  if (is_explicit != NULL) {
    *is_explicit = false;
  }
  return record->placed;
}

/* A boolean attribute, or `fallback` when it is absent or invalid. */
static bool boolean(
    const GLAY_MathOperatorSource * source, const void * core, GLAY_MathOperatorAttribute attribute, bool fallback) {
  size_t length = 0;
  const char * text = source->attribute(source->user, core, attribute, &length);
  if (matches(text, length, "true")) {
    return true;
  }
  if (matches(text, length, "false")) {
    return false;
  }
  return fallback;
}

/* `lspace` or `rspace`: `parts` is the dictionary's, which is a length in em, so that it is cut down to a whole unit as the length
   of an attribute is: `lspace="0.16666666666666666em"` and none where the dictionary has that are one thing. */
static GLAY_Result space(const GLAY_MathOperatorSource * source, const void * core, GLAY_MathOperatorAttribute attribute,
    GLAY_Unit em, int parts, GLAY_Unit * out, bool * clamped, GLAY_Error * error) {
  GLAY_Unit dictionary = glay_unit_mul_div(em, parts, GLAY_MATH_SPACE_PER_EM, GLAY_ROUND_ZERO, clamped);
  GLAY_Unit value = dictionary;
  bool given = false;
  GLAY_Result r = source->length(source->user, core, attribute, dictionary, &given, &value, clamped, error);
  *out = given ? value : dictionary;
  return r;
}

GLAY_Result glay__math_operator_properties(const GLAY_MathOperatorSource * source, const GLAY_MathEmbellishment * record,
    GLAY_MathOperatorProperties * out, bool * clamped, GLAY_Error * error) {
  const void * core = record->core;
  bool is_explicit = false;
  out->form = glay__math_operator_form(source, record, &is_explicit);

  const char * text = NULL;
  size_t length = 0;
  GLAY_Result r = source->text(source->user, core, &text, &length, error);
  if (r != GLAY_OK) {
    return r;
  }
  if (text == NULL) {
    length = 0;
  }
  /* Both are read before the next callback, which may take the text away. */
  GLAY_MathOperatorValues values = glay__math_operator_values_of(text, length, out->form, is_explicit);
  out->stretches_inline = glay__math_stretches_inline(text, length);

  out->stretchy = boolean(source, core, GLAY_MATH_ATTRIBUTE_STRETCHY, values.stretchy);
  out->symmetric = boolean(source, core, GLAY_MATH_ATTRIBUTE_SYMMETRIC, values.symmetric);
  out->largeop = boolean(source, core, GLAY_MATH_ATTRIBUTE_LARGEOP, values.largeop);
  out->movablelimits = boolean(source, core, GLAY_MATH_ATTRIBUTE_MOVABLELIMITS, values.movablelimits);

  GLAY_Unit em = source->em(source->user, core);
  r = space(source, core, GLAY_MATH_ATTRIBUTE_LSPACE, em, values.lspace, &out->lspace, clamped, error);
  if (r != GLAY_OK) {
    return r;
  }
  return space(source, core, GLAY_MATH_ATTRIBUTE_RSPACE, em, values.rspace, &out->rspace, clamped, error);
}

GLAY_Result glay__math_operator_sizes(const GLAY_MathOperatorSource * source, const GLAY_MathEmbellishment * record,
    GLAY_Unit height, GLAY_MathOperatorSizes * out, bool * clamped, GLAY_Error * error) {
  GLAY_Unit value = height;
  bool given = false;
  GLAY_Result r = source->length(
      source->user, record->core, GLAY_MATH_ATTRIBUTE_MINSIZE, height, &given, &value, clamped, error);
  if (r != GLAY_OK) {
    return r;
  }
  out->minsize = given ? value : height; /* every category's is 100% */
  value = glay_unit_max();
  out->bounded = false;
  r = source->length(
      source->user, record->core, GLAY_MATH_ATTRIBUTE_MAXSIZE, height, &out->bounded, &value, clamped, error);
  out->maxsize = out->bounded ? value : glay_unit_max();
  return r;
}
