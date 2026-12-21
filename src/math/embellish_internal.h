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
 * Embellished operators and space-like boxes (MathML Core, "Embellished operators", "Dictionary-based attributes" and
 * "Definition of space-like elements"): which boxes of a formula are one or the other, the core `mo` of each embellished
 * operator, its form, and its properties from its attributes and the dictionary (dict_internal.h).
 *
 * Nothing here knows of a box tree, a style or an attribute: the caller gives callbacks. A box and a core operator are
 * pointers of the caller's that are never read, only compared and handed back.
 *
 * What a box is (::GLAY_MathEmbellishment) is found from its children, bottom up, and kept by the caller:
 * glay__math_embellish() for a tree that has no answers yet, glay__math_embellish_update() after a change. Neither
 * recurses or allocates, however deep the tree is, and the first makes a bounded number of calls for each box. An
 * operator's properties are not kept: they are read when asked for, at a cost that does not depend on the tree.
 */

#ifndef GHOTI_IO_GLAY_MATH_EMBELLISH_INTERNAL_H
#define GHOTI_IO_GLAY_MATH_EMBELLISH_INTERNAL_H

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/error.h>
#include <ghoti.io/layout/unit.h>

#include <stdbool.h>
#include <stddef.h>

#include "dict_internal.h"

/** What the definitions ask of a box: its element, whatever its `display`. */
typedef enum GLAY_MathBoxKind {
  GLAY_MATH_BOX_OTHER,    ///< Neither embellished nor space-like, whatever is in it: `mi`, `mtable`, an HTML element.
  GLAY_MATH_BOX_OPERATOR, ///< `mo`.
  GLAY_MATH_BOX_SPACE,    ///< `mtext` and `mspace`.
  GLAY_MATH_BOX_GROUP,    ///< The grouping elements, `mpadded`, and an anonymous `mrow` box.
  GLAY_MATH_BOX_SCRIPTED, ///< The scripted elements.
  GLAY_MATH_BOX_FRACTION, ///< `mfrac`.
  GLAY_MATH_BOX_SQRT,     ///< `msqrt`, for a tree with no anonymous `mrow` box in it; harmless for one that has it.
} GLAY_MathBoxKind;

/** The kind of the element of the MathML namespace with this local name. An unknown one is a grouping element. */
GLAY_MathBoxKind glay__math_box_kind(const char * name, size_t length);

/** What a box is. The caller keeps one for each box; only the functions below write it. */
typedef struct GLAY_MathEmbellishment {
  const void * core; ///< The box is an embellished operator, and this its core operator (itself for an `mo`); else NULL.
  /** The form the box's place among its siblings gives it, meant only where `core` is not NULL. A `form` attribute of the
   * core operator comes before it: glay__math_operator_form(). */
  GLAY_MathForm placed;
  bool space_like; ///< Never together with a `core`.
} GLAY_MathEmbellishment;

/** The tree. Every callback is asked with `user` first, and none can fail. */
typedef struct GLAY_MathTree {
  void * user;
  const void * (*parent)(void * user, const void * box); ///< Never asked of the root.
  const void * (*first_child)(void * user, const void * box);
  const void * (*next_sibling)(void * user, const void * box);
  bool (*in_flow)(void * user, const void * box); ///< Not absolutely or fixed positioned. Asked of children only.
  GLAY_MathBoxKind (*kind)(void * user, const void * box);
  /** Where the box's answer is kept. NULL for a box that is ::GLAY_MATH_BOX_OTHER with nothing in it to look at, such as
   * the contents of a token: it counts as a child and is not entered. Never NULL for the root. */
  GLAY_MathEmbellishment * (*record)(void * user, const void * box);
  /** Called by glay__math_embellish_update() for each box whose answer it changed, after the change; may be NULL. A
   * changed `placed` is reported only of an embellished operator. */
  void (*changed)(void * user, const void * box);
} GLAY_MathTree;

/**
 * Find what `root` and every box in it is. Nothing is read from the records first, so they need not be initialized.
 * `root` itself is placed as infix, the text's "otherwise": where it has a parent of its own tree, update the parent next.
 */
void glay__math_embellish(const GLAY_MathTree * tree, const void * root);

/**
 * Bring the answers up to date after `box` got or lost a child, or one of its children went into or out of the flow. The
 * answers in a child that was added must have been found first, with glay__math_embellish(). `box` is looked at again, and
 * then each ancestor up to `root` or to the first whose answer stays as it was. Each costs one look at each of its
 * children, so after many changes among the children of one box, call this once.
 *
 * Several boxes may have changed at once: call this for each, in any order. Nothing else needs a call. In particular an
 * attribute or the text of an `mo` is in no record; it changes the properties of every box that has the `mo` as its core.
 *
 * Until it returns, a record may name a core operator that has left the tree.
 */
void glay__math_embellish_update(const GLAY_MathTree * tree, const void * root, const void * box);

/* ---- an operator's properties ---- */

/** The attributes of `mo` that have an effect. */
typedef enum GLAY_MathOperatorAttribute {
  GLAY_MATH_ATTRIBUTE_FORM,
  GLAY_MATH_ATTRIBUTE_STRETCHY,
  GLAY_MATH_ATTRIBUTE_SYMMETRIC,
  GLAY_MATH_ATTRIBUTE_LARGEOP,
  GLAY_MATH_ATTRIBUTE_MOVABLELIMITS,
  GLAY_MATH_ATTRIBUTE_LSPACE, ///< This and the rest are lengths.
  GLAY_MATH_ATTRIBUTE_RSPACE,
  GLAY_MATH_ATTRIBUTE_MINSIZE,
  GLAY_MATH_ATTRIBUTE_MAXSIZE,
} GLAY_MathOperatorAttribute;

/** What is read of a core operator. Strings are borrowed until the next call and need not be terminated. */
typedef struct GLAY_MathOperatorSource {
  void * user;
  /** The element's text content as it stands, or NULL when it has content that is not text. */
  GLAY_Result (*text)(void * user, const void * core, const char ** text, size_t * length, GLAY_Error * error);
  /** The value as written of one of the attributes that are not lengths, or NULL when it is absent. */
  const char * (*attribute)(void * user, const void * core, GLAY_MathOperatorAttribute attribute, size_t * length);
  /** One of the four lengths. `*given` false: the attribute is absent, or is not a valid `<length-percentage>`. Else `*out`
   * is its value, a percentage being of `basis` and a font-relative length of the core operator's own font. */
  GLAY_Result (*length)(void * user, const void * core, GLAY_MathOperatorAttribute attribute, GLAY_Unit basis, bool * given,
      GLAY_Unit * out, bool * clamped, GLAY_Error * error);
  /** The core operator's used `font-size`, which the dictionary's spacing is counted in. */
  GLAY_Unit (*em)(void * user, const void * core);
} GLAY_MathOperatorSource;

/** The properties of an embellished operator but for `minsize` and `maxsize`. */
typedef struct GLAY_MathOperatorProperties {
  GLAY_MathForm form;
  bool stretchy;
  bool symmetric;
  bool largeop;
  bool movablelimits;
  bool stretches_inline; ///< Its stretch axis is the inline axis; else the block axis.
  GLAY_Unit lspace;      ///< May be negative where the author's attribute is.
  GLAY_Unit rspace;      ///< The same.
} GLAY_MathOperatorProperties;

/** The two sizes a stretched operator is kept between, as given: neither is raised to 0 or to the other. */
typedef struct GLAY_MathOperatorSizes {
  GLAY_Unit minsize;
  GLAY_Unit maxsize; ///< Read only when `bounded`.
  bool bounded;      ///< False: `maxsize` is infinite.
} GLAY_MathOperatorSizes;

/** "The algorithm for determining the form of an embellished operator". `is_explicit`, which may be NULL, is set to whether
 * the form is the author's, by a valid `form` attribute. `record` is of an embellished operator, here and below. */
GLAY_MathForm glay__math_operator_form(
    const GLAY_MathOperatorSource * source, const GLAY_MathEmbellishment * record, bool * is_explicit);

/**
 * "The algorithm for determining the properties of an embellished operator", with percentages of `lspace` and `rspace`
 * resolved against what the dictionary gives. Two embellished operators with one core operator may differ, since each has
 * its own place and so its own form. An error is one of a callback's, and then `*out` means nothing.
 */
GLAY_Result glay__math_operator_properties(const GLAY_MathOperatorSource * source, const GLAY_MathEmbellishment * record,
    GLAY_MathOperatorProperties * out, bool * clamped, GLAY_Error * error);

/** `minsize` and `maxsize`, which do not depend on the form. `height`: what their percentages are of, the height of the
 * operator's glyph before it is stretched. An error is one of a callback's. */
GLAY_Result glay__math_operator_sizes(const GLAY_MathOperatorSource * source, const GLAY_MathEmbellishment * record,
    GLAY_Unit height, GLAY_MathOperatorSizes * out, bool * clamped, GLAY_Error * error);

#endif // GHOTI_IO_GLAY_MATH_EMBELLISH_INTERNAL_H
