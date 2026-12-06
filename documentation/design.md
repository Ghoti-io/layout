# Ghoti.io Layout: design

This document is the library's own statement of how it works and why. The
headers name its sections as `design.md §N`.

## 1. Scope

A styled tree goes in and immutable fragments come out, laid out by the CSS
rules for each formatting context. Computed styles come from
[markup](https://github.com/Ghoti-io/markup); this library derives no style of
its own and computes only used values. Lines are broken, shaped and measured by
[layout-inline](https://github.com/Ghoti-io/layout-inline): this library builds
one inline paragraph per inline formatting context and places the line boxes it
returns, and it never breaks a line or measures an advance itself. Painting is
[layout-paint](https://github.com/Ghoti-io/layout-paint)'s.

What is built: the length unit (§2), the constraint space and the dependency
report (§3, §4), fragments, break tokens and results (§5), the box tree (§6),
the modes and the explicit stack that runs them (§7), and the limits (§8). **No
formatting context is built yet.** Block and inline layout come first, then
positioning, then flex and grid, then floats, tables, multi-column and
fragmentation. A feature that is not built is refused by name
(::GLAY_ERR_UNSUPPORTED, naming it), never approximated.

## 2. The length unit

A length is a `GLAY_Unit`: a signed 32-bit integer of 1/64 CSS pixel, wrapped in
a struct so that a raw `+` does not compile. Every operation saturates at
+/- (2^25 - 1/64) px and reports that it did through a `clamped` flag, which a
fragment carries (§5). The specification lets a user agent clamp an out-of-range
length, and both widely used engines do; saturating deterministically and saying
so is preferred to refusing a page.

Rounding is a property of where a length comes from:

1. A **computed length** (a `double` of px from the cascade) is snapped to a
   multiple of 2^-20 px (round half away from zero) and then truncated toward
   zero to 1/64. The snap absorbs the few ulps of error a `double` computation
   leaves, so a length that is mathematically a multiple of 1/64 is not
   truncated a unit short.
2. A **content measure** (a width from layout-inline) is snapped the same way
   and then rounded **up**, so a box sized to its content never wraps it again.
3. **Arithmetic between lengths** (`mul_div`, percentages, distribution) uses a
   64-bit intermediate and names its rounding mode at each call.

No libm call is made, and the library is built with `-ffp-contract=off`, so the
conversions are the same on every target. `tools/check-unit-ops.sh` fails when a
source file reaches inside a `GLAY_Unit`.

## 3. The constraint space: what crosses a subtree's boundary

A mode reads only two things: its box's style and subtree, and the **constraint
space** its parent gives it (`space.h`). The space holds the writing mode (as
markup's `GMARK_CSS_Flow`), the available inline and block sizes (each definite,
indefinite, or a min-content or max-content constraint), the sizes percentages
resolve against, any used size the parent imposes (flex, grid, stretch), the
box's offset in its block formatting context, the floats in force (an immutable,
reference-counted exclusion space), the margins collapsing into its block-start
margin so far, the fragmentainer, and the caller's environment (viewport, scroll
state). Nothing else from outside the subtree may be read.

What comes back is the fragment and its **propagated outputs** (§5): the
out-of-flow boxes whose containing block lies outside the subtree, the floats
that extend past it, the margins collapsing through its block-end edge, its
baselines and scrollable overflow, whether a length saturated, and a break token
if it did not finish. A mode keeps no state anywhere else.

Because the answer is a function of the space and the subtree alone, a cached
answer is sound, and a subtree that establishes its own formatting context and
contains every out-of-flow box inside it can be laid out on another thread.

**Writing modes are logical throughout.** Layout works in inline and block
coordinates; a rectangle becomes physical only at the edge, in
`glay_logical_to_physical()`, which asks markup which side each axis starts at,
so the mapping of `writing-mode`, `direction` and `text-orientation` is written
once.

## 4. The dependency report and the cache key

Every answer, of a layout or of a measure, reports which fields of its space it
read (`deps.h`). A size field read only to compare against a threshold is
recorded with the **interval** over which the answer would not change ("the
available inline size, anywhere at or above 412 px"); any other read is the
exact value, and the kind of a size (definite or not) is always part of it. An
answer is reused for a new space when every field it read still holds, so a
resize that stays inside the reported intervals is a cache hit.

Over-reporting costs a recomputation. Under-reporting serves a stale answer that
no later pass would find, so it is treated as a defect of the mode: a result
whose report does not hold the very space it was made for is refused when it is
made (::GLAY_ERR_INTERNAL), and a malformed report admits nothing. The gate that
will hold the cache to this compares an incremental relayout against a layout
from scratch over generated edit sequences; it is built with the first
formatting context.

## 5. Fragments, break tokens and results

A **fragment** (`fragment.h`) is immutable once sealed: the box it came from,
its writing mode, its logical size, its children at logical offsets in its own
writing mode, its first and last baselines, its scrollable overflow, its
`clamped` flag and its break token. A relayout makes new fragments and shares
every unchanged subtree by reference. Counts are atomic, so a sealed tree is
read from any thread with no lock.

A **break token** says where a box that did not finish stopped: the block size
consumed so far, the mode's own resume state (for inline content, the byte and
the line count), and the break tokens of the children that broke. Resuming
continues in a new fragmentainer of any size; pages, columns and regions are
fragmentation contexts of the same contract, not special cases.

A **layout result** gathers the fragment, the propagated outputs, the dependency
report, and a copy of the space it was made for (its exclusion space referenced,
its environment copied), so a cache can test it against a later space with
nothing else in hand. A **measure result** is the min-content and max-content
contributions with the same report and key; the fit-content size is
`min(max-content, max(min-content, stretch-fit))`, as CSS Sizing 4 defines it.

Freeing a tree drops each child's reference from a list threaded through the
dying nodes, so a tree as deep as the depth limit allows is freed on any C
stack, with no allocation.

## 6. The box tree

Each box (`box.h`) is made from a styled-tree node, from a pseudo-element of one
(`::before`, `::after`, `::marker`, `::backdrop`, which have no node of their
own), or anonymously by the box-generation rules. Each names its **mode** and
carries a style version and a content version, which are part of the cache key.
Boxes are carved from chunks the tree owns, so a box never moves and the tree is
freed without recursion. The number of boxes is a limit (§8). Generating boxes
from styles (`display`, anonymous wrappers, `display: contents`, generated
content) comes with block and inline layout.

## 7. Modes and the explicit stack

Every formatting context, and any mode outside CSS, is a table of functions
(`GLAY_Mode`, `run.h`), and the engine knows none by name. A mode answers three
operations: **measure** (intrinsic contributions), **layout** (children placed
for a space) and **resume** (the same from a break token); the fourth, the
report of what the answer depended on, is part of every answer (§4).

**No mode calls another on the C stack.** A mode is a resumable state machine:
at each step it either asks for a child to be measured, laid out or resumed, or
answers. The run keeps the frames on a heap stack and hands each answer back to
the parent's next step, so the C stack's depth does not grow with the tree's,
and the depth a hostile tree can reach is a limit with its own error. A tree a
million boxes deep is laid out on a 256 KiB C stack in the tests, and a
recursive walk of a chain that deep is shown to crash on that stack, so the
test is seen to measure something.

**The run holds every mode to the contract at every step.** It ends the run
with ::GLAY_ERR_INTERNAL, naming the mode, for: a step that neither asks nor
answers, or does both, or answers twice; an answer of the wrong kind for the
operation; a layout answer whose fragment is another box's; a request with a
space that fails its check; a resume without the child's own break token; and an
answer given while the mode still holds its scratch. A mode's refusal
(::GLAY_ERR_UNSUPPORTED, naming the feature) ends the run the same way. On
every failure the scratch of every live frame is released and nothing is left
allocated.

The answer a mode reads is borrowed for that step; a parent that keeps a
child's fragment takes its own reference. A space or break token passed in a
request is kept alive by the mode until the answer comes back.

## 8. Limits and errors

Trees come from the network, so every resource a tree can make large has a
named limit (`limits.h`) and a distinct error, never a crash, a wrapped value or
a silent truncation: depth, boxes, fragments, text bytes, flex items, grid
tracks and cells, table cells and spans, floats, columns, and restarts of any
algorithm that restarts. A limit's default is chosen, not yet measured; the
existence of each limit is part of the interface, its value is not. Errors use
the suite's vocabulary, and a `GLAY_Error` names the field, limit or mode
concerned.
