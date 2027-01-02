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

Dependencies point one way. This library may include and link cutil, markup,
layout-inline, [math](https://github.com/Ghoti-io/math) and
[font](https://github.com/Ghoti-io/font) (the faces the caller's font table
gives, and their metrics for the strut, the content area and replaced elements'
baselines), and nothing else: no `shape-*` library, no
painter, no window or GPU library, and no `unicode`, because the text
processing (white-space collapsing, case mapping, breaking) is layout-inline's.
The build allows exactly the libraries it declares (`DEPS`, checked by
`check-edges` against every `#include` and every linked library): cutil,
markup, layout-inline, font and `math`, whose functions give the same bits on
every host for the trigonometry of transforms (§12). Fonts are the caller's: a `GLAY_Fonts` table in the context's options
matches a query built from the computed font properties to faces (§12), so this
library never reads a file or a system font list.

What is built: the length unit (§2), the constraint space and the dependency
report (§3, §4), fragments, break tokens and results (§5), the box tree (§6),
the modes and the explicit stack that runs them (§7), the limits (§8), the
ledgers of what is built and what is refused (§9), the styled-tree
interface with its change contract (§10), the corpus (§11), and the layout
context with block layout (§12): block boxes in one block formatting context
and the independent ones nested in it, with their widths, heights and margin
collapsing, and the result cache; and inline formatting contexts (§12, "Inline
formatting contexts"): text and inline boxes set in lines through
layout-inline, anonymous block boxes, line heights, the strut and the
baselines a block takes from its lines; atomic inlines and the rest of the
baseline model; markers and run-in; the first line and letter; the text
properties; and vertical writing modes and bidi. Then positioned boxes with
sticky and anchor positioning, scrolling boxes and container queries; flex
containers, grid and subgrid with their gap decorations; floats and shapes,
exclusions, `shape-inside` and vertical rhythm; tables; and MathML. Boxes,
tables and lines divide between fragmentainers (§5), which a multi-column
container makes (§17). Elements that span the columns, and pages, are not
built. A feature that is not built is refused by name
(::GLAY_ERR_UNSUPPORTED, naming it), never approximated.

## 2. The length unit

A length is a `GLAY_Unit`: a signed 32-bit integer of 1/64 device pixel, wrapped in
a struct so that a raw `+` does not compile. Every operation saturates at
+/- (2^25 - 1/64) px and reports that it did through a `clamped` flag, which a
fragment carries (§5), and the layout result for all of its fragments
(glay_layout_result_clamped()). The specification lets a user agent clamp an out-of-range
length, and both widely used engines do; saturating deterministically and saying
so is preferred to refusing a page.

**Device pixels.** What is laid out is in device px: every length of a constraint
space, a fragment, a paint list and a scroll offset. A computed length is in CSS
px, and is multiplied by the device pixel ratio with the element's zoom, once,
where it is read. So a page at a ratio is laid out as the page with that ratio
for the `zoom` of its root is at a ratio of 1, apart from what reads the
viewport, and a border, a line and a font's metrics that have to be on whole
device px are on whole px. In 1/64 CSS px they could not be: at a ratio of 1.1 no
device px but each eleventh is a multiple of it. The range is then of device px
too, and 2^25 / ratio CSS px is the most a length can be.

What the caller says and is told of a style is in CSS px: the sizes in an
environment, an embedding rectangle and a page's size, an element's remembered
size, the CSSOM's answers, and the media and container queries'.
`glay_unit_from_css_px()` and `glay_unit_to_css_px()` are the one way across, the
second a `double`, so that a scroll offset that is read in CSS px and set again
is the same unit and moves nothing. The ratio is the environment's; the styles
say the one they were computed at (a computed border width is a whole number of
device px), and a layout where the two differ is refused. A result says its own
(`glay_layout_result_device_pixel_ratio()`). No length kept from a layout at one
ratio is of use at another, so a change of it lays the document out anew.

Rounding is a property of where a length comes from:

1. A **computed length** (a `double` of px from the cascade, scaled) is snapped to a
   multiple of 2^-20 px (round half away from zero) and then truncated toward
   zero to 1/64. The snap absorbs the few ulps of error a `double` computation
   leaves, so a length that is mathematically a multiple of 1/64 is not
   truncated a unit short.
2. A **content measure** (a width from layout-inline) is snapped the same way
   and then rounded **up**, so a box sized to its content never wraps it again.
3. **Arithmetic between lengths** (`mul_div`, percentages, distribution) uses a
   64-bit intermediate and names its rounding mode at each call.

A computed `<length-percentage>` is read by `glay_length_resolve()` (`length.h`)
and nowhere else. It arrives as a length in px, a zero, a percentage, or a
calculation that kept its tree because it mixes the two (`calc(50% - 3px)`).
The percentage is resolved by `markup`, through `gmark_css_percentage_resolve()`
or `gmark_css_math_resolve()`. Both round the product once, and keep the
remainder a folded calculation such as `calc(100% / 9)` left. The same product
computed here as `p / 100 * basis` in a `double` can land a ulp low exactly where
it matters. The value one half of a 2^-20 step below a 1/64 boundary must round up
onto it, and a ulp low truncates a whole unit short; the tests build that tie and
show the naive product missing it. `tools/check-percent.sh` fails on a division by
100, a multiplication by 0.01, or a read of the folded remainder anywhere in the
sources. A calculation is range-checked to its property's range where it is used
(CSS Values 4 §10.12), so `calc(10px - 50%)` is 0 as a `width` and negative as a
margin. A percentage with no basis is reported as needing one, and the property's
own rule for an indefinite basis decides. A computed length in any unit other than
px, or a calculation still holding a term only the cascade resolves, is an
internal error: neither is a computed value.

That markup keeps the tree is checked per property, not assumed
(`tests/unit/test_calc_kept.cpp`). Every length-reading layout and inline
longhand of the ledger is given `calc(50% - 3px)` in each form its grammar can
hold it: plain, in a basic shape, a transform function, a gradient stop, a
pair, `xywh()`, `circle()`, a path's offset, and `fade()`. Wherever markup
accepts it, the computed value must still hold the calculation with its
percentage. Where the calculation is the whole value, it must also resolve
through the reader above, to 97 px against 200 px, and report a missing basis.
Two properties fold the percentage at compute time because CSS says so:
`font-size` and `line-height`. Twenty-nine take no layout-time percentage in any
form. Both lists are fixed in the test, so a pin that changes either fails it.

No libm call is made, and the library is built with `-ffp-contract=off`, so the
conversions are the same on every target. `tools/check-unit-ops.sh` fails when a
source file reaches inside a `GLAY_Unit`.

What a computed length is multiplied by before use, and a used length divided by
where it is answered, is asked of one function, `glay__used_zoom()`
(`src/core/scale.h`); how many units a pixel has is `GLAY_UNIT_PER_PX`, reached
through `unit.h`. `tools/check-scale.sh` fails on any other read of an effective
zoom or a style's device pixel ratio, on a length read out of the environment
anywhere but in `src/core/space.c`, which gives it in device px, and on any 64
written as a scale, so that each can change in one place.

Which style a node has where its boxes are is asked of one function too,
`glay__gen_style()` (`src/flow/gen_style.c`), and `tools/check-styles.sh` fails on
a call of the styled tree's callback anywhere else in `src/flow`.

## 3. The constraint space: what crosses a subtree's boundary

A mode reads only two things: its box's style and subtree, and the **constraint
space** its parent gives it (`space.h`). The space holds the writing mode (as
markup's `GMARK_CSS_Flow`), the available inline and block sizes (each definite,
indefinite, or a min-content or max-content constraint), the sizes percentages
resolve against, any used size the parent imposes (flex, grid, stretch), the
box's offset in its block formatting context, the floats in force (an immutable,
reference-counted exclusion space), the margins collapsing into its block-start
margin so far, the fragmentainer, the caller's environment (viewport, scroll
state), and the nearest scroll container above the box as an orthogonal flow's
fallback reads it (`GLAY_Scrollport`: its scrollport's inner size in each axis
where that is fixed, else its max size floored by its min, else indefinite; §12,
"Writing modes"), and, for a grid item that is a subgrid, its parent's tracks
(`GLAY_Subgrid`; §14, "Subgrid"). Nothing else from outside the subtree may be
read.

Some members are there for layouts to come, and nothing sets them yet: a float's
outline (`GLAY_Exclusion::shape`), the contexts around the fragmentainer and
what precedes the box in it, the point the box is to break at (`stop_at`), a
table cell's halves of its collapsed borders (`GLAY_CellBorders`), the line
grid in force (`GLAY_LineGrid`), and the size a math operator is to be stretched
to (`GLAY_MathStretch`).

What comes back is the fragment and its **propagated outputs** (§5): the
out-of-flow boxes whose containing block lies outside the subtree, the exclusion
space as the subtree leaves it, the margins collapsing through its block-end edge, its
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

Three fields can be recorded by the one question an answer asked of them, because
nearly every box asks no more. `glay_deps_room()` says that the answer reached
no break and holds wherever that much room is left in a fragmentainer that
stands to pages as its own did (a page, one inside a page, or neither, which
takes in no fragmentainer at all): without it an edit on the first page would
lay out every later one again. The three are apart because a box can be another
one in each though nothing breaks: a scroll container is monolithic outside
pages and breaks in them (§16), and what balanced columns make of it differs.
One thing is held to though nothing was read of it: whether a space says that its
box is laid out for pages (`GLAY_Fragmentainer::paged`, §16). It says what the
box and all it holds are, so a result made for one is never the other's.
`glay_deps_clear_band()` says that no float reached the box's block
positions, so that it holds wherever none does. `glay_deps_whole_lines()` says
the like of a line grid (§12): the answer holds wherever the box is as far from
the line before it. An exact read of the same field, in the box or in what it
holds, takes the place of any.

Over-reporting costs a recomputation. Under-reporting serves a stale answer that
no later pass would find, so it is treated as a defect of the mode: a result
whose report does not hold the very space it was made for is refused when it is
made (::GLAY_ERR_INTERNAL), and a malformed report admits nothing. The gate that
holds the cache to this compares an incremental relayout against a layout from
scratch over generated edit sequences (§12).

## 5. Fragments, break tokens and results

A **fragment** (`fragment.h`) is immutable once sealed: the box it came from,
its writing mode, its logical size, its children at logical offsets in its own
writing mode, its first and last baselines, its scrollable overflow, what it
does with its overflow (`GLAY_FragmentScroll`, §12 "Overflow"), its transform
and the perspective it gives its children (§12 "Transforms"), its `clamped`
flag and its break token. A relayout makes new fragments and shares
every unchanged subtree by reference. Counts are atomic, so a sealed tree is
read from any thread with no lock.

A **break token** says where a box that did not finish stopped: the block size
consumed so far, the mode's own resume state (for inline content, the byte and
the line count), and the break tokens of the children that broke, one for each
parallel flow. It also says whether the box broke before it started or has only
its children's rest left, and why it broke: no room, a forced break (and of
what, with the page to go on on), or a box that spans the columns. What a mode
finds once for all of a box's fragments (a grid's tracks, a table's columns) is
a record its tokens share. Resuming continues in a new fragmentainer of any
size; pages, columns and regions are fragmentation contexts of the same
contract, not special cases. A token holds no reference to its box, only its
address and the **serial** the box had: a 64-bit number given to each box when
it is made, and again to it and its ancestors when its style changes in place
(`restyle.c`), and never given twice in the process. Resuming compares both with
the box it is given, so a token from before a change is refused with
`GLAY_ERR_INVALID` even where the new box is at the address of the old one; its
byte would be a place in another text. Between the report of a change and the
layout that shows it in the boxes, every token of the tree is refused, since a
box reads its node's text when it is laid out. The token's own box is never read. Two
tokens that `glay_break_token_equal()` finds equal resume alike, so none from
before a change of the box is equal to one from after it. Block boxes break so far (§16).

The **break contract** (`break.h`) is what a box tells its parent beside its
fragment and token: what the point before and after it asks for, its own values
and those propagated from its content (`GLAY_BreakWish`); how good the break it
took is, by which rules of CSS Fragmentation 4 it breaks (`GLAY_BreakAppeal`),
and the best one it passed (`GLAY_BreakPoint`), where a parent that finds it
better lays the box out once more, told to stop there; the least room more that
would have changed the break (the shortage), and the tallest piece no break may
divide, both for balancing columns; and the boxes whose `page` its content
starts and ends on.

A fragment says which of its box's fragments it is (`glay_fragment_part()`): the
first, one continued after so much of the box, or the box repeated whole on a
later page, which has no part in the box's own geometry.

Of what comes after it a fragment knows nothing, so the whole box is read from a
finished layout by a **fragment index** (`fragment_index.h`): of each fragment of
a divided box which of how many it is, the block size before it and that of the
whole box, on which sides the box goes on, and the column it is in; and of each
such box its fragments in order. The whole box is the sum of its fragments in the
layout (CSS Fragmentation 3, 5.4): the room a box fills up to the end of a
fragmentainer is a part of it (5.1), a gap between two is not, and one that a clamp
hides is not there, so that the last one shown says that the box goes on. A
fragment that only holds what overflows a box that has ended is marked, since
nothing of the box is drawn in it. Each copy of a repeated box is counted by itself.
Each page of a printed document is a layout of its own, and one page alone does not say
how long a box is that it divides: `glay_fragment_index_create_pages()` reads all the
pages as one layout, and `glay_fragment_index_create_recorded()` a record of them beside
the pages at hand ("Letting finished pages go").
Nothing is kept for a box that was not divided, and a layout that divided nothing
costs one walk. Inline boxes, divided between lines, are not in it.

A **layout result** gathers the fragment, the propagated outputs, the dependency
report, and a copy of the space it was made for (its exclusion space referenced,
its environment copied), so a cache can test it against a later space with
nothing else in hand. A **measure result** is a box's min-content and
max-content sizes, as border-box sizes in its own inline axis, found from its
content (an IFC's text, a block container's children's contributions), with the
same report and key. Its own sizing properties are not applied: the asker turns
the sizes into the box's contribution, or into a used size, with the box's
margins and its sizing properties in the asker's space (§12, "Intrinsic
sizing"). The fit-content size is `min(max-content, max(min-content,
stretch-fit))`, as CSS Sizing 3 defines it.

Freeing a tree drops each child's reference from a list threaded through the
dying nodes, so a tree as deep as the depth limit allows is freed on any C
stack, with no allocation.

## 6. The box tree

Each box (`box.h`) is made from a styled-tree node, from a pseudo-element of one
(`::before`, `::after`, `::marker`, `::backdrop`, `::first-letter`,
`::first-line`, and a list item `::before`'s or `::after`'s `::marker`, which
have no node of their own), from a page (its page box, margin boxes and footnote
area, whose node is the root and whose styles are the page's), or anonymously by
the box-generation rules. Each names its **mode** and
carries a style version and a content version, which are part of the cache key.
Boxes are carved from chunks the tree owns, so a box never moves and the tree is
freed without recursion. The number of boxes is a limit (§8). The layout
context generates boxes from styles (§12): block boxes, inline boxes (an
element or pseudo-element with `display: inline`, which a block inside it
splits into one box per side, each with the element as its node), a text run
(a box with the text node as its node and its parent element's style, holding
the text, whose content version is the text's), and anonymous block boxes
around the inline runs of a block container that also has block-level
children (no node, the container's style). What it does not generate yet
(table wrappers among others) it refuses by name.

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

**The same holds for the rest of layout.** Generating boxes, walking the
fragments (query containers, last remembered sizes), projecting a 3D rendering
context and reading an annotation's content each keep their own stack, and no
step of them walks back to the root for each node. A tree 100,000 elements
deep of blocks, inline-blocks, inline boxes and a mix of blocks is laid out
through the context on a 256 KiB C stack in the tests, and chains of 4,000 of
the rest on 64 KiB. Ruby nests at most 63 deep.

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
tracks and cells, table cells and spans, floats, columns, fragmentainers, pages,
the boxes a page moves out of its flow, and restarts of any algorithm that
restarts. A table has a limit on work as well (`max_table_steps`): a cell that
spans rows costs its row count for each different range, so a few thousand cells
can ask for billions of steps. So has the search for a place beside floats
(`max_float_steps`), which boxes with negative margins can start over. One limit is not an error, because the CSS text makes
it a choice: `max_position_options` bounds the entries of
`position-try-fallbacks` tried for a box, and the rest are not tried ("applying
position fallback" asks for at least five). `max_position_layouts` likewise: each
entry tried is one more layout of the box and what is in it, so boxes with
options nested in one another multiply, and a box inside another tries none once
the product along the chain passes the limit (the text says nothing of nesting).
Nor is `max_math_glyphs`: an operator stretched to a hostile `minsize` is drawn
with that many glyphs and falls short, as the text has one do whose font has
nothing larger. `max_fragments` counts the fragment tree a layout
would give, a subtree shared between two places once in each, so a relayout that
reuses fragments is held to it as the first layout was. A limit's default is chosen, not yet measured; the
existence of each limit is part of the interface, its value is not. Errors use
the suite's vocabulary, and a `GLAY_Error` names the field, limit or mode
concerned, the node of the caller's tree where the failure has one, and, where
it began in layout-inline, that library's own error. Every member is written
on a failure.

Allocation failure is one of these errors, `GLAY_ERR_OOM`, and nothing else: a
result already given stays as it was, and the same context lays the tree out
again when memory is there. A gate fails each allocation of a layout, and of a
relayout, in turn.

**Hostile input** is fuzzed (`tests/fuzz/fuzz_layout.cpp`, `make fuzz`). The
input chooses a tree, its styles and the rectangle or viewport it is laid out
in, or a run of operations on lengths. A layout ends in success or in a refusal
of a limit or of a feature, never an internal error; no fragment's size is
negative; arithmetic on lengths agrees with a model in wider integers, its
`clamped` flag included; and a layout after a change gives the fragments a new
context gives. `make test` replays the inputs a campaign kept.

## 9. The ledgers: nothing silently ignored

No subset of CSS is laid out quietly. Two ledgers between them classify all of
it, and a property or feature that is not built is refused by name
(::GLAY_ERR_UNSUPPORTED), never approximated and never dropped. They are the
denominator of the conformance figures: a refusal stays counted.

### The property ledger

Every property of markup's pinned CSS has an entry (`ledger.h`, listed in
[property-ledger.md](property-ledger.md)), in one of five classes:

- **layout**: layout reads its computed value and acts on it;
- **inline**: layout passes it into layout-inline's style, and layout-inline
  decides it, refusing by name what it does not build;
- **paint**: it changes no geometry, and drawing it is layout-paint's;
- **none**: neither layout nor painting reads it, and the entry says whose it
  is (an animation is markup's, which gives the computed style at a moment; a
  caret, a cursor or scroll snapping is the caller's; SVG geometry is
  vector's);
- **shorthand**: markup expands it, and its longhands are classified.

A property can be both: an opacity below 1 makes a stacking context, which
layout reports, and its drawing is layout-paint's. Such a property is layout's,
and the entry says what layout does with it. A layout or inline entry names the
planned steps that build it. The library is built in numbered steps, and a step's
number is what a refusal gives beside the feature's name: block and inline 3,
positioning 4, paint 5, flex and grid 6, floats, tables, multi-column and
fragmentation 7, MathML 8, layouts defined by script 9, and layout-inline's own
1b. A part of a step has a second number or a letter (`3.9`, `7.T1`). An entry no step owns is marked `?`, and a `?` needs a decision before
any work starts. An entry ruled out of scope is marked `out`, with the reason, and is
refused by name for good. Until a property is implemented, a style that gives it a value
other than its initial one is refused by name. An implemented entry carries its
saturation class and its rounding class (§2), and the generator refuses one that
lacks either.

`zoom` (CSS Viewport 1, step 3) is implemented. Markup gives each style its
effective zoom, the product of the zooms from the root down. Layout multiplies by
it the used value of every absolute length it reads: sizes, margins, padding,
borders, `overflow-clip-margin`, contain-intrinsic sizes, font sizes, line heights, spacing, indents, tab
sizes, transform lengths and the lengths in a `calc-size()` calculation. It
never multiplies a percentage or `auto`: their basis is a used size that is
already zoomed, so a `calc()` mixing the two scales only its length (it is
resolved against the basis unscaled, then scaled; for a sum of a length and a
percentage that is exact, and the error of any other shape is below the 2^-20
px snap). The lengths of a transform stay doubles, in the unit range: one that
is rounded to 1/64 px would be scaled up by the functions before it. A `matrix()` or `matrix3d()` is conjugated by the zoom: its
translations are multiplied by it and its perspective terms divided, which is
the transform the same functions written with scaled lengths give. A replaced
element's natural sizes, its frame size and the default object size are
multiplied too ("the image and iframe will be twice as large as their default
sizing"). Unscaled values go out: the size a container query is evaluated with
is the container's used size divided by its effective zoom, as markup's
environment takes computed values. Layout does not size backgrounds: a
background's lengths and its image's natural size are multiplied by the
element's effective zoom where it is painted (step 5). The lengths layout
reports as used values are divided by it again (§13). A scrollbar's
thickness is the platform's and is not zoomed.

**Painting is scheduled in the same ledger.** Every entry also names the
steps at which layout-paint draws it (`paint_steps`):

- every paint entry has them;
- a layout or inline entry has them where layout-paint reads the property
  itself, its drawing half (an opacity is a stacking context at 4 and is
  drawn at 5b);
- otherwise they are `-`, and a none entry always has `-`.

The steps are:

- **5**, the first lowering: backgrounds, borders, outlines, text and its
  decorations, images, clipping, paint order and visibility;
- **5b**: effects, which are shadows, opacity, filters, masks, clip paths,
  blending, transforms and dynamic range, and the fill and stroke of text;
- **6 and 7**: gap decorations and collapsed table borders, with the layouts
  that make them;
- **9**: the paint worklet.

The fill and stroke of HTML text (CSS Fill and Stroke 3) is drawn at 5b, built
from the spec text because neither pinned browser implements it. layout-paint reads this
ledger, as layout does, and reports a property it does not draw by name. The
generator refuses a paint rule without a painting step and a none rule with
one.

The ledger is generated, not written. `tools/ledger/pin-dump` prints the
property list of the markup library a build links. `tools/ledger/gen-ledger.py`
applies the rules in `tools/ledger/rules.tsv` to it. The rules give a default
for each module, a value for each logical property group (whose members share
one computed value), and an override for each property that differs from its
module; the most specific wins, and an alias takes its target's entry. The
generator refuses:

- a specification of the pin, or a property's source, with no module rule;
- a property whose source is not a specification of the pin;
- a rule naming a module, group or property the pin does not have;
- two rules for one name;
- a layout or inline rule without a step, a paint rule without a painting step, or a none rule with either;
- a none or unscheduled rule without a note;
- an implemented entry that is not layout or inline, or that lacks its classes.

`make check-ledger`, part of `make test`, first runs the generator on a small
pin it must accept and on each of those defects, one at a time, which it must
refuse with that defect's message. It then fails unless the installed pin gives
exactly the ledger checked in. So when the pin gains a property, the gate fails
until the ledger is regenerated (`make ledger`) and the new row is read.

**Every specification, property or not.** markup lists every specification of
its pin, including the ones that define no property (Pseudo-Elements, Values
and Units, Syntax), and the module check requires a rule for each of them. A
property whose source is not one of those specifications is refused, except
for what markup adds to the pin itself, which it marks as a supplement. A
specification that no property of the ledger comes from is classified by its
module rule alone, which says what layout does with what it defines. That
covers a specification with no properties, and an earlier level whose
properties are listed under a later one. The generated ledger lists those
specifications in a table of their own. Where one is layout's, its features
are in the feature ledger below.

**Refusal reporting** (`refusal.h`) is how "refused by name" reaches a style.
A check made from the caller's registry asks markup, for every layout and
inline longhand that is not implemented and not an alias, whether the style's
value is the initial one (`gmark_css_computed_is_initial_status()`, which
compares as markup writes computed values, in the style's own context). A value
that is not initial is refused with that property's entry. Markup computes a
value for every longhand of its pin, so an unstyled element refuses nothing; a
property markup had no value for would fail the check, naming it, rather than
be taken as initial.

The caller chooses how a refusal is reported. The non-strict form calls back
once per refusal, and a callback that returns false stops it. The strict form
fails with `GLAY_ERR_UNSUPPORTED` naming the first. A walk over a styled tree
asks every element in tree order, `::backdrop` for an element of the top layer,
and `::before` and `::after` where their `content` makes them, without
recursing. The root is a block container whose blockified display still counts
as initial, so its `::first-letter` and `::first-line` are asked too, where they have a style. Otherwise
`::marker`, `::first-letter` and `::first-line` exist only for a list item or a
block container, which a display that is not initial makes. Box generation
decides those and asks their styles where it makes them.

### The feature ledger

Algorithms and box-generation rules are not properties. They are classified here,
by hand, in the same way.

| Feature | Step | Note |
| --- | --- | --- |
| Box generation: `display`, anonymous boxes, `display: contents`, `::before`, `::after`, `::marker`, list markers, counters and generated content | 3 | counter scope is document order |
| Block layout, margin collapsing, collapsing through, independent formatting contexts | 3 | the margin strut is a propagated output (§3) |
| Inline layout: paragraphs built and placed through layout-inline, `::first-line`, `::first-letter`, `initial-letter`, the text properties | 3 | built (3.3a to 3.3f) |
| Inline layout in vertical writing modes: columns, `text-orientation`, `text-combine-upright`, the central baseline | 3 | built (3.3g; `initial-letter` in columns 3.9f, §12) |
| The bidirectional algorithm in lines: `unicode-bidi` and `direction` on inline boxes and block containers, inline boxes split by reordering | 3 | built (3.3g, 3.9e1, 3.9f: in quirks and limited-quirks mode too, §12) |
| Intrinsic sizing: the measure operation, contributions, the intrinsic size keywords and functions in both axes | 3 | built (3.5), `calc-size()` (3.9e3) |
| Cyclic percentage: a preferred size percentage inside a measure | 3 | behaves as `auto` (CSS Sizing 3, 5.2.1); built (3.5) |
| Cyclic percentage: a max size percentage inside a measure | 3 | behaves as `none`; built (3.5) |
| Cyclic percentage: a min size percentage inside a measure | 3 | resolves against zero; built (3.5) |
| Cyclic percentage: a margin or padding percentage inside a measure | 3 | resolves against zero; built (3.5) |
| Cyclic percentage: `fit-content()` with a percentage inside a measure | 3 | `fit-content`, `min-content` or `max-content` for a preferred, min or max size (CSS Sizing 4); built (3.5) |
| Cyclic percentage: an inline box's margin, border or padding percentage, `text-indent` percentage | 3 | zero in the intrinsic sizes (CSS Sizing 3, 5.2.1; CSS Text 4); built (3.5) |
| Cyclic percentage: a percentage of a containing block's block size that is not definite | 3 | the CSS 2 rules (§10.5, §10.7), as in a layout; an orthogonal flow's inline-axis percentage is of its fallback available space (CSS Writing Modes 4, 7.3.1); built (3.5, 3.9a) |
| Baseline alignment: inline-block (3), flex and grid (6), table (7.T3); first and last baseline sets | 3, 6, 7.T3 | inline-block built (3.4), flex and grid built (§14), tables built (§15) |
| The baseline model: `dominant-baseline`, `alignment-baseline` on inline boxes | 3 | built (3.9f): each box and atomic inline by its baseline set, from layout-inline's reading of its face (§12) |
| Text decorations: propagation across inline boxes (3); geometry from the face, style and color (5) | 3, 5 | propagation built (3.3d): the decorating boxes of each text run, recorded with its line; the boxes and styles that decorate a run, and their segments, are the text accessor's (5.1, §12) |
| Overflow: scrollable overflow, scrollports, clipping, `scrollbar-gutter` | 3 | the scroll offset and the scrollbar thickness are the caller's environment |
| Containment and `content-visibility`, size containment | 3 | containment changes intrinsic sizing |
| Replaced content: natural sizes, `aspect-ratio`, `object-fit`, `object-position` | 3 | built (3.4): the caller measures replaced content, form controls included, through the styled tree's `replaced` and `image` (§12, "Replaced elements"); `object-fit` and `object-position` draw inside the box and are layout-paint's |
| A root in a fixed containing block, as a `foreignObject`'s content has | 3 | built (§12, "A root in a fixed containing block") |
| `calc()` with a percentage or a layout-time size | 3 | resolved at use from markup's unresolved expression |
| Line clamping and `text-overflow` | 3 | built (3.7): the clamp point, the suppressed content, the automatic clamp point and the block overflow ellipsis (§12, "Line clamping"); `text-overflow`'s marks (§12, "`text-overflow`"); `continue: discard` is fragmentation (§17, "Discarded content"); a `text-overflow` mark judges a transformed atomic inline by where it is seen |
| Container queries | 3 | built (3.8): size, scroll-state and style queries and `cq*` units answered from the boxes, laid out again until the answers settle, with markup's report of which styles read a container (§12, "Container queries"); the box of a replaced element or a generated one has nothing in it to query it, and the root is no scroll container (§12) |
| Positioned layout, anchor positioning, sticky geometry, the top layer, stacking contexts, scroll markers and buttons | 4 | built (§12, "Positioning" and what follows it). The static position in a flex or grid container, grid-area containing blocks and flex and grid item stacking are built with flex and grid (§14); relative and sticky table parts with tables (§15); fragmented positioned boxes (7.B4b), a fixed box repeated on each page and `position: running()` are in §18 |
| CSSOM's resolved values that are used values, and the geometry of scroll and view progress timelines | 4 | built (§13), a grid's tracks with it (§14) |
| Flex, grid and subgrid | 6 | built (§14), `-webkit-box` and gap records with them; flex containers and grids break across fragments (§16) |
| Floats and clearance; `shape-outside` | 7.F1 to 7.F8 | the slices are listed below |
| Tables | 7.T1 to 7.T9 | boxes, widths, rows and baselines built (§15); the slices of the rest are listed below |
| Fragmentation; multi-column; pagination | 7.B1 to 7.B8; 7.M1 to 7.M5; 7.P1 to 7.P8 | pages are built (§18) |
| `continue: discard`; overflow fragments; regions; exclusions with text on both sides; page floats; footnotes | 7.R1; 7.Z1; 7.Z2; 7.Z3; 7.Z4; 7.Z5 | no pinned browser lays any of them out: built from the spec text with written cases. Exclusions (§12, "Exclusions"), `continue: discard` (§17, "Discarded content"), regions and overflow fragments (§21), page floats and footnotes (§18) are built |
| Ruby: `display: ruby` and the internal ruby boxes, the anonymous ruby boxes and pairing, `ruby-position`, `ruby-align`, `ruby-merge`, `ruby-overhang` | 3 | built (3.3h, 3.9f) |
| Vertical rhythm; line grids; text inside a shape, round displays | 7.Z6; 7.Z7; 7.Z8 | no pinned browser lays these out: built from the spec text with written cases (§12, "Vertical rhythm", "Line grids", "Lines in a shape"); `border-boundary` changes no layout and is layout-paint's |
| The HTML Standard's rendering rules that have no computed value, which markup's opt-in presentational hints report rather than map: aligning descendants for an `align` attribute and an image's `align=middle` on the parent baseline (3, through `gmark_css_html_alignment()`); which box an image makes from its loading state, the widgets' rendering and intrinsic sizes (`field-sizing`, a `textarea`'s `cols` and `rows`), a `marquee`'s natural height (3); `clear` on an inline `br` (7.F3); `col`, `colgroup`, `colspan` and `rowspan` (7.T1); frameset grids (built, §19) | 3, 7.F3, 7.T1 | markup's legacy value parsers read the attributes |
| The Quirks Mode Standard: quirks mode's block quirks (3.2), the line height calculation and blocks-ignore-line-height quirks (3.3e), the table quirks (7.T6) | 3, 7.T6 | the document mode is a layout context option; the block quirks and the line height quirks are applied (§12); the table quirks are in "In quirks mode", among the tables |
| MathML Core | 8 | built: modes of its own (§20) |
| MathML beyond Core | 8 | `menclose`, elementary math, lines in a formula and `maction` with `selection` are built, each where the caller asks (§20) |
| Layouts defined by a script worklet (CSS Layout API) | 9 | a mode through the mode table, once a script engine runs worklets; until then refused by name |

Floats, tables, fragmentation, multi-column and pages are owned by slices, and a
refusal or a ledger row names the slice. A bare `7` in the rules is refused by the
generator. The slices whose letter is Z hold what is still to be built:

| Slice | Builds |
| --- | --- |
| 7.F1 | the exclusion space and where a float goes |
| 7.F2, 7.F3 | block-level floats, `clear` and clearance; floats in text, `clear` on `br` |
| 7.F5, 7.T6 | floated first letters, floats in ruby and in a clamped box; tables beside floats |
| 7.F6, 7.F7 | a shape's outline; `shape-outside` on lines, image shapes |
| 7.T1 | table boxes: the `display` values, the anonymous boxes, spans |
| 7.T2, 7.T3, 7.T4 | column widths; row heights and baselines; collapsed borders |
| 7.T6 | quirks, tables as items and beside floats |
| 7.B1, 7.B2, 7.B3 | break tokens and forced breaks; breaks between lines, `orphans` and `widows`; choosing a break, `break-inside`, unbreakable boxes, `margin-break` |
| 7.B4, 7.B4b, 7.B4c | what a broken box itself needs: cloned edges, clamp points, scrollbars; floats and positioned boxes that break; one box with many fragments, wherever geometry is read |
| 7.B5, 7.B6, 7.B7 | flex, grid and tables across fragments |
| 7.M1, 7.M2 | columns; balancing |
| 7.M3, 7.M4 | `column-span`, nested columns; `column-height`, `column-wrap`, `::column` |
| 7.P1, 7.P2, 7.P5 to 7.P8 | pages, `@page`, named pages; margin boxes, page counters; container queries in pages; what goes past its page; positioned and fixed boxes in pages |
| 7.P3, 7.P4 | named strings and running elements; cross-references |
| 7.P3b | `string()` outside a margin box; a running root or pseudo-element |
| 7.R1 | `continue: discard` |
| 7.Z1, 7.Z2 | overflow fragments and `::nth-fragment()`; regions |
| 7.Z3, 7.Z4, 7.Z5 | `wrap-flow` and `wrap-through`; page floats; footnotes |
| 7.Z5b | footnotes in vertical text; in columns, one with no call; a footnote area of vertical text, positioned or at a side |
| 7.Z6, 7.Z7, 7.Z8 | `block-step-*` and `line-height-step`; line grids; `shape-inside` and `border-boundary` |
| 7.Z1c | fragment boxes whose contents differ from one to the next |
| 7.Z2b | regions that an outer break would divide, regions in pages, and rows and spanners in a region with columns |
| 7.Z4b | page floats that are pseudo-elements, in vertical text, with `float-reference: region`, or in columns without pages |
| 7.Z9 | what exclusions, `block-step-*`, line grids and `shape-inside` still refuse; a region break beside an initial letter several lines high |
| 7.Z10 | `copy-into`; `running()` on a `::backdrop`, a part of a `details` element or a scroll control. It waits for the draft's text, or a browser that builds it |
| 7.Z11 | `column-span` of some of the columns, for which the text gives no usable definition |
| 7.PT1 to 7.PT4 | layout-paint's part: floats; tables; fragments; pages |
| 7.F8, 7.T9, 7.B8, 7.M5 | the conformance suites' failures, each fixed or ruled on |
| 7.L1, 7.L2, 7.L3 | grid lanes (§14): the container and its tracks; placement; alignment, baselines, positioned boxes |
| 7.L4, 7.L5, 7.L6 | grid lanes: subgrids; gap decorations; fragmentation |

Step 8 is built. What a formula still refuses belongs to 7.Z9.

Painting's features are classified the same way, with layout-paint's steps:

| Feature | Paint step | Note |
| --- | --- | --- |
| Paint order (CSS Positioned Layout 4, "Painting order") and stacking contexts as the scene's ordering | 5 | the contexts come from layout (step 4); the scene is told them, it does not infer them |
| Backgrounds and borders of each fragment, `box-decoration-break`, border images, rounded and shaped corners, outlines | 5 | |
| Text: glyph runs through `font`, color, decorations from the face's metrics, emphasis marks, color fonts in their palette | 5 | decoration propagation is layout's (3) |
| Images: replaced content and generated content, `object-view-box`, orientation and resolution, `image-rendering`, an animated image's frame | 5 | the frame shown is the caller's timeline |
| Clipping: overflow, `overflow-clip-margin`, paint containment; `visibility`; `content-visibility`'s skipped contents | 5 | |
| Scrollbars and the scroll offsets as scene transforms, fixed backgrounds, sticky offsets | 5 | the offsets are the caller's input |
| Highlight pseudo-elements (`::selection`, `::target-text`, `::spelling-error`, `::grammar-error`, `::highlight()`) | 5 | the ranges are the caller's; layout answers the style (`highlight_style`) and maps a range to bytes of a line (§12, "The text accessor for painting") |
| Used color scheme, forced colors, `print-color-adjust`, `accent-color` passed to the caller's form controls | 5 | forced colors' cascade is markup's |
| Effects: shadows, opacity, filters and backdrop filters, masks, clip paths, blending and isolation, transforms and 3D rendering contexts, `dynamic-range-limit` | 5b | |
| Gap decorations (`column-rule`, `row-rule`) | 6, 7.PT3 | drawn between flex and grid items (6); between columns with multi-column (7.PT3) |
| Table backgrounds by layer, collapsed table borders, `empty-cells` | 7.PT2 |
| Floats' painting phase, floats in `background-clip: text` | 7.PT1 | built: the phase is the paint list's (§12, "Paint order") |
| Fragments of one box: `box-decoration-break`, clips and effects | 7.PT3 |
| `opacity` on a `::first-line` | 7.J20 | the group is the paint list's (§12, "Paint order") |
| Pages: margin boxes, `marks` and `bleed`, page backgrounds | 7.PT4 | built: layout resolves the conflicts, and the page's items are in the paint list (§18, "Painting") |
| A paint worklet (CSS Painting API) | 9 | once a script engine runs worklets |
| Fill and stroke of HTML text (CSS Fill and Stroke 3) | 5b | built from the spec text: neither pinned browser implements it |

## 10. The styled tree

A layout reads the caller's tree only through `GLAY_StyledTree` (`styled.h`), a
table of callbacks whose first field is its own size, as markup's element
interface is. A table from an older header is shorter, and a callback beyond
its size counts as absent. A callback a layout needs and the table lacks is
refused by name, never worked around. The optional callbacks are `replaced`,
without which the only replaced content is what is replaced whatever it holds,
unmeasured and said so (§12, "Replaced elements"); `element_name`, which tells
such an SVG `svg`; `html_name`; `lang`; `image`;
`html_rendering`; `style_with_parents` (below); the three container callbacks,
`containers`, `container_reads` and `container_style`, which go together (§12,
"Container queries"); and `counter_style`, which
answers a counter style name with markup's style of
that name in a declaration's tree scope and the version of the definitions.
Without it a counter in `decimal` is written and any other named style fails
the layout (::GLAY_ERR_UNSUPPORTED, the field `counter_style`). The version is
part of the cache key: a layout that reuses its boxes asks it again, and a new
one rebuilds them. The adapter answers it through markup's CSSOM document,
whose predefined styles and `@counter-style` rules it has. `feature_values`
answers a family name with the family's `@font-feature-values` (the union of
the document's rules for it, from markup's resource rules for the tree scope of
the declaration that wrote the family) and the version of those rules; without
it a function of `font-variant-alternates` is refused (`-`). Its version is an
input as the counter styles' is: a layout whose text read the rules asks it
again, and a new one generates the boxes again.

More optional callbacks answer what no element's computed style holds.
`cell_spans` gives the rows and columns a table's cell, column or column group
spans, from HTML's attributes or MathML's; without it each spans one.
`image_alpha` draws an image at a stated size, for a shape made from it;
without it such a shape is refused (`-`). `page_style` cascades the `@page`
rules for a page, one of its margin boxes or its footnote area, and
`page_descriptor` gives the descriptors of those rules, which are no
properties, with the lengths in them computed for the page's font. `viewport`
says what viewport units are to be of in the styles asked for next (§18). `link_target` finds the element a link leads to, for
`target-counter()` and its like. MathML's attributes have a pair:
`math_attribute` gives one as written, and `math_length` one that is a
`<length-percentage>`, computed as a declaration of the element would be, since
only the caller has the font and the containers its units are of. Without them a
formula has no attributes. `fragment_style` gives a fragment box of an element
with `continue: fragments` its style, and says whether a rule is for what is in
it; without it that value is refused (`-`). `style_in_fragments` gives the style of
what is in such boxes, for the parent and the boxes it is given, and `fragments_alike`
says of two numbers whether the same rules are for what is in them. The adapter over markup answers the
spans, the pair and the fragment boxes itself, the pages from the document's
rules, and the image through its options; it has no `link_target` yet. A page's
style is a cascade of its own, since no selector matches a page: each `@page`
block that matches it is one entry, with the origin, the layer and the
specificity of its rule.

The tree is the **flat tree**, of elements and text only. A shadow host's
children are its shadow tree, and a slot's children are the nodes assigned to
it. Comments and processing instructions are not nodes here. `display:
contents` and `display: none` belong to the style, not the tree. Every style
is markup's computed style (§1). The `style` callback hands layout a retained
reference, which layout releases. Its version changes exactly when the value
does, which is what makes it part of the cache key (§4). Markup compares
styles by a hash, so that is up to a collision, which would show an old layout.
The bound, which holds for styles that a page's author chooses, is in its
`css-cssom.md`, "What an equal version proves". A pseudo-element's style is
asked of its originating element. A `::before`, `::after`,
`::first-line` or `::first-letter` that nothing declares for may have no style:
the first two would make no box, their `content` being `normal`, and the others
would change nothing. The adapter asks markup whether anything declares for one
(`gmark_cssom_document_pseudo_element_declared()`) before its style, since most
elements have none of the four and each style is made and hashed for every
element.

`style_with_parents` asks for an element's (or pseudo-element's) style computed
from given parents rather than its own: the style it inherits from, and the
`::first-line` style that inherited properties come from on a first line (CSS
Pseudo 4 §2.4). Layout asks it for a `::first-line` whose line is a
descendant block's, with that block as its parent, and for each box on a
`::first-line`'s line, top down, so that what a box inherits from is made
before it, and for a `::first-letter` inside an inline box, whose parent is
that box (§3.2). Such a style has no version to compare: a context that holds one
builds its boxes again at every layout (§12). The adapter answers it with
markup's `gmark_cssom_document_computed_style_with_parents()`. Without it, a
box on the line of a `::first-line` that changes the font, line height or
spacing, a block on that line with a font, line height or spacing the
`::first-line` leaves as it is and the block does not, and a `::first-letter`
in an inline box of another font are refused (step `-`).

A replaced element reports its
natural width, height and ratio, each of which may be absent (CSS Images 3).
`glay_replaced_check()` holds them to their ranges. A replaced element with
none of them is laid out by the pinned fallback and reported.

**Change notification is part of the interface.** The caller names the node
and the reasons: style, text, child list, replaced content, a size given from
outside, or the environment (viewport, scrollbar thickness, scroll offsets).
An attribute or state change arrives only as the style or structure change it
causes. `glay_change_check()` is the contract. A reason that is not defined is
refused, as is an environment change that names a node or carries another
reason. Every other reason must name a node of its kind: text for a text
change, an element for the rest. The call that takes changes is the layout
context's `glay_context_changed()` (§12).

The adapter for markup's tree is part of this library (`markup_tree.h`). It
reads a Markup document through markup's CSSOM document. The caller makes that
document with markup's element interface over the same tree and keeps its
sheets current, so an element is the tree's own node. A Markup tree has no
shadow trees, so its flat tree is the tree itself. Elements, text and CDATA
sections are nodes; comments, processing instructions and doctypes are not.
An unresolved XML entity reference is a text node whose text is refused by
name, because its replacement text is not in the tree. Styles are the CSSOM
document's cached ones, with markup's per-element value versions. An element
markup reports as not rendered has no style and is refused. When markup fails,
the error names the class of failure (`glay_result_from_markup_status()`, whose
test pins markup's count of statuses so a new one must be classified), and the
adapter keeps markup's own status.

A text node's version is markup's per-node data stamp. It moves when that
node's data is set, and not when another node changes, the node moves or an
attribute changes. Markup also stamps each element's child list; the change
that list makes reaches layout as a `GLAY_CHANGE_CHILDREN` from the caller,
on which the layout context rebuilds its box tree (§12).
Replaced content is the caller's measurement: the adapter's `replaced` option
is the caller's function, which says which elements are replaced and what each
measures, and its `image` option measures a CSS `<image>`. Without them no
element is replaced, and an image in generated content is refused (step `-`).
The HTML Standard's rendering rules that no computed value carries (an `align`
attribute or a `center` element, a vertical `marquee`) the adapter asks of
markup (`gmark_css_html_alignment()`, the `marquee` element's `direction`) and
gives as the styled tree's `html_rendering`, after which its
`html_rendering` option adds the caller's part (an `img` that represents its
text). §12, "Replaced elements", says how layout uses each.

With the registry the CSSOM document was made with (the `registry` option),
the adapter answers container queries. It gives the document a conditions
object of its own, made from the caller's conditions (the `conditions` option,
or `glay_markup_tree_set_conditions()` later, which keeps it) or, without them,
from the options of the conditions the document had
(`gmark_css_conditions_options()`: its media environment, definitions and
policy), and a container interface whose content box and scroll state are
layout's; conditions that name no element interface take the document's, so
`selector()` in `@supports` is checked as the document checked it. Markup walks
the document's tree to find a query container, and needs no element interface
for it. It leaves `box_contains` unset: every box layout generates lies inside the
boxes of its element's ancestors (an absolutely positioned one too), but for the
top layer's, which are beside the root's. By the draft no ancestor is then a size
container of an element rendered there or of its `::backdrop`; both pinned
browsers keep them containers, as web-platform-tests asks, and so does layout. The
adapter keeps markup's report
of which styles read a container
(`gmark_cssom_document_track_container_reads()`), which survives a new compute
context. It gives the conditions the document had back when it is destroyed.
The document's conditions replaced behind it fail the next layout
(::GLAY_ERR_INVALID, the field `conditions`). A new compute context (the
document's `@property` registrations changed) is a new conditions object, and
the boxes are generated again. Without the registry the adapter has no
container callbacks.

Only an element of the top layer originates a `::backdrop` (CSS Positioned
Layout 4). The top layer is the caller's state, given to the adapter as an
ordered list; markup styles a `::backdrop` of any element, so the adapter
withholds the style of one outside the list.

## 11. The corpus

Layout is scored on two populations: the web platform tests, and a corpus of
its own in `tools/corpus/`. The authority is the specification text. The
browsers are evidence, and where they disagree a written ruling decides.

A case is one HTML file in `tools/corpus/cases/`. Each names the section it is
written from (`<meta name="spec">`) and what it asserts (`<meta name="assert">`),
and is laid out in the pinned fonts: Ahem, the web platform tests' font, and,
for the text properties, the fonts `tools/fonts/FONTS` names, each pinned by
SHA-256 there and in `tools/corpus/PINS`. Cases come from the specification's sections. They are not
grown from layout's own fixes. Every element with an `id` is measured: its
border box, as x, y, width and height; and, when it is a scroll container, its
scrolling area and scrollport as CSSOM View reports them (`scrollWidth`,
`scrollHeight`, `clientWidth`, `clientHeight`, `clientLeft`, `clientTop`). So
are the initial containing block (the viewport less its scrollbars) and the
viewport's scrolling area. A marquee's scroll values are not measured: what it
scrolls over is its animation's, which each browser makes by padding its
content.

**Elements' rectangles.** `glay_context_element_rects()` (`element_rects.h`) gives
what CSSOM View's `getClientRects()` lists, for every element of a result at
once, so that a caller drawing one page can say where on it an element is. The
corpus's printed rectangles, and the client rectangles of its unscrolled cases,
are that call's answers. A table is its table box and its caption's (the text,
and Firefox; Chromium gives the wrapper's one rectangle). Chromium 159 also
splits an inline box that nothing decorates into the rectangles of its
contents; the call gives one a line, as the text and Firefox do. A repeated
table header's boxes are listed, marked as repeats, because they are drawn and
a link in one must work. Every scroll container is at its initial position. A
`br` has no box: its rectangle is the run the line has of its break, of no
width, as high as the content area of the box it is in. The browsers differ
where its own style could count (margins, `position: relative`, a transform,
`float`) and where a line is higher than its text: layout takes Chromium's
rectangle, which none of those changes.

A case can also name elements whose **first and last baselines** are recorded
(`<meta name="baseline" content="ID">`). Neither browser exposes a baseline, so
the driver puts the element, at its measured size, into a flex row beside a
probe aligned `first baseline` and then `last baseline`, reads where the probe
lands, checks that nothing inside the element moved by more than 1/32 px, and
puts the element back. Only a block-level box in flow can be read this way.

A box broken across lines or columns has a client rectangle for each fragment,
and a case names the boxes whose rectangles are recorded one by one (`<meta
name="fragments" content="ID...">`); `getBoundingClientRect()` alone would give
only what holds them all. A case can also be **printed** (`<meta name="page"
content="ID...">`). No API reports a printed geometry, in either browser, so the
driver gives each named element a background of its own, has the browser print
the page to PDF, and reads where that color is filled, page by page, with the
size of each page. What is no element (a page-margin box, a pseudo-element) is
read by a color the case gives it itself (`page-mark` `NAME R G B`). Three
limits: Chromium paints backgrounds on whole CSS px, so a case places its boxes
on whole px, and Firefox's exact values enforce it; Firefox rounds a printed
border's width to 2/3 px, so borders are an even number of px; and a color fill
that is no rectangle is an error. Both kinds of value are lists, compared whole,
and a ruling gives the whole list.

The second oracle needs no browser. The web platform tests' `checkLayout` pages
carry their expectations in `data-expected-*` and `data-offset-*` attributes,
and `tools/wpt/checklayout.py` holds layout to them (`make wpt-layout-score`,
over a checkout `tools/wpt/fetch.sh` makes at the commit in `tools/wpt/COMMIT`).
It judges as the tests' own script does, a length within 1px. A page whose
script changes the tree is counted as `script` and stays in the denominator.
`make test` runs only its self-test, which plants wrong values and requires
each to be refused.

For work on a few things, `make corpus-cases CASES='grid-* flex-wrap-1'` scores
only the corpus cases named, and `make wpt-layout-score WPT_PAGES='...'` only
those pages or directories. Both say that the run is partial (the second writes
`wpt-layout-results-partial.tsv`), and neither stands for the gate or the score.
`make -j` runs the test programs, the gates and the builds at once. No test
reads a clock to judge by. `make check-work`, a gate of `make test`, holds the
work of a deep or long page to that of a smaller one: it links six of the test
programs to a library that counts its basic blocks as they run
(`-fsanitize-coverage=trace-pc`), so that a walk over all of a box's ancestors
or siblings fails on any machine. The bound is the growth of the page and a
twentieth. The blocks of layout-inline count too, where most of a paragraph's
work is: it installs an archive of itself compiled in the same way, which its
`.pc` file names in the variable `work_library`. Markup and font are not
counted, only how often they are called.

Two walks over ruby grow faster than what they are over, and each is held to one
element of the page, so that a page of many has work that grows as the page does.
Placing the rubies nested in the text of one ruby annotation compares each with the
others there: the square of how many annotations are nested in that one `rt`.
Setting the levels of one `ruby` whose annotations merge (`ruby-merge`) reads
all of the ruby's annotations for each of them: the square of how many that one `ruby`
has. A ruby that does not merge has no such walk.

`record.py` measures every case in pinned Chromium and Firefox, in a container
image with no network, with `geometry_driver.mjs`, in a 1280 by 800 viewport.
Each browser's values are kept as integers of its own unit, 1/64 px for Chromium
and 1/60 px for Firefox, and are never converted. Chromium's values are exact
multiples of 1/64. Firefox reports its integers through float32 arithmetic, a
few ulps off. The driver takes the integer when the value is within 1/8 of a
unit of it and refuses the case otherwise. Each case records the largest
distance it saw, and the first recording's largest is 0.0012 of a unit. The
driver checks its own conversion on planted reports before every recording.
A recording names the image, both browser versions, the fonts, the driver's
SHA-256 and each case's SHA-256. Editing a case or the driver without
recording again fails the check. `record.py --case PATTERN` records only those
cases and keeps the other lines, when the pins and the driver are unchanged. Each browser draws its own scrollbars: before
the cases the driver measures the thickness of a scrollbar and of a
`scrollbar-width: thin` one on a page of its own (15px and 10px in Chromium,
12px and 6px in Firefox), and the recording's header carries them.

Some web platform tests hold their expectations in a script, which layout does
not run. `tools/corpus/capture.py` turns those into documents without one: it
loads each page in both browsers, lets its script finish, saves the document it
leaves, with an `id` on every element, and records every element's border box as
above. The saved document is then loaded alone, and is kept only when both
browsers lay it out exactly as they did the page. A page is also dropped where
the browsers leave different documents, where it needs input from outside, where
its script reads no box, and where a font it loads is not pinned; the index says
which and why. `capture.py verify` measures the saved documents again, and
`capture.py check`, which needs no browser, plants each defect in turn and holds
the files to each other. Of the 217 script pages under `mathml/`, 154 are kept,
with 11,798 rectangles in each browser.

`capture.py score`, which `check-corpus` runs, lays each of them out and compares
every border box. `captured/expected.tsv` holds how each stands: equal to both
browsers, to one of them, to neither, or refused; all but the first with the
reason. A document that stands otherwise than it says fails, for the better too.
Most of the pages name no font, so what each browser falls back to there,
Liberation Serif or Liberation Mono, is pinned with the math fonts.

A recorded value must be the same every time the case is recorded. One browser
behaviour is not: Chromium can place the first box on a `ray()` in a containing
block before it knows that block's size, and does not place it again until
something else lays the block out, so the box is measured sometimes on its path
and sometimes unmoved. `motion-distance-rules` therefore begins that block with
such a box that is not measured (it has no `id`).

Two values agree when they are the same length (`c × 60 = f × 64`). Layout
answers each case once in each browser's environment, with that browser's
scrollbar thicknesses (layout holds no browser's number), and its value for a
browser is compared with that browser's. Where the browsers' values differ and
layout gives each its own, the difference is the environments', and the value
is right. Otherwise, where they do not agree, `rulings.tsv` says which value the
text supports, or gives the length, with the section. A value with no ruling
that layout gives only one browser's of is undetermined, and its case stays out
of the numerator; one it gives neither browser's of is wrong. A ruling where
the browsers agree is refused, unless it names the ruled disagreement of the
same case it follows from (the browsers then agree on a geometry neither has),
or says it is against both: where the pinned text gives a geometry both
browsers lay out otherwise, a property neither implements or a rule both read
alike against the text, the ruling gives the text's length, and one equal to
the agreed value is refused. A ruled length is one for both environments, or
two, the length in Chromium's environment and in Firefox's, where it depends
on the environment (a scrollbar's thickness). The numerator counts determined-correct cases, not cases
identical to a browser. A case layout refuses, or does not answer, stays in the
denominator. The first recording disagrees only on lengths that are not whole
multiples of either unit. CSS Values 4 §5 leaves precision to the
implementation, so those are ruled by rule 1 of §2, truncation to 1/64, which
is Chromium's value.

Neither pinned browser implements the standard `line-clamp`, `max-lines` or
`continue`, only `-webkit-line-clamp`. So the corpus checks line clamping
through the legacy form only, and the unit tests check the rest (the automatic
clamp point, `continue: collapse`, `block-ellipsis` strings, and the cases §12's
"Line clamping" names).

A case declares a state to be measured in with `<meta>` elements
(`geometry_driver.mjs`'s header), and layout is given the same state:

- `top-layer` `modal ID` or `popover ID`: `showModal()` or `showPopover()`, in
  the order declared.
- `scroll` `ID X Y`: the element, or `(viewport)`, scrolled to that CSSOM View
  `scrollLeft` and `scrollTop`, in whole CSS px. The offsets the browser took,
  after its own clamping, are part of the answer. Layout places boxes as at the
  initial position (scrolling moves what is painted), so `answers.c` moves a
  scroll container's contents by the offsets it clamps to its own scrolling
  area, and gives them to the context's view source, which scroll-state
  container queries read.
- `hit` `X Y`: the ids `elementsFromPoint()` answers there, topmost first. A
  ruling on one is an engine, or `[ID ID]`. Layout has no hit testing of its
  own: `answers.c` walks the paint list (§12, "Paint order") from its end,
  takes the point back through each item's chain, leaves out what is hidden or
  takes no pointer events, orders what shares a 3D rendering context by depth,
  and ends with the root element. It does not clip to `clip-path` or round
  corners, so no case asks a point those decide.
- `restyle` `ID DECLARATIONS`: the element's `style` attribute is replaced
  after the measurement and the page is measured again. Layout is told of the
  change (`glay_context_changed()`) and answers from what it kept, so a cache
  that misses an edit gives a wrong answer.

An answer that declares what layout does not build yet is `refused`, naming the
step that builds it.

The driver loads every font face a case declares before it measures, because a
face loads only when text uses it, and a case with no text uses none. A face
that is still not loaded fails the case, so no recording is of a fallback font.

`make test` runs `corpus.py check`. It validates the recordings against the
cases, the pins and the rulings. A self-test plants each defect the check
refuses, and each scoring mistake, in a corpus of its own, and the gate fails
unless every one is caught. Then `tools/corpus/answers.c` lays every case out
through the layout context (§12), in its reporting form, in the recordings'
1280 by 800 viewport, once with each browser's scrollbars (`corpus.py
scrollbars` reads them from the recordings). Its answers are, for each browser,
the viewport, the initial containing block, the viewport's scrolling area,
every element with an `id` in document order (an element with no box is all
zeros, as a browser reports it), every scroll container's scroll values, the
declared scroll positions and hit answers, and the same again after a restyle,
in 1/64 px; or `{case, refused}` naming every refusal, because a partial layout is
never offered as an answer. An answer laid out in another viewport, or with
other scrollbars than the recordings', is wrong. The gate prints the score and fails if any answer is wrong.
A refused case is counted, not failed. The answers program registers markup's
HTML presentational hints, because the body's 8px margin in a browser is one.

*At another device pixel ratio.* The corpus is recorded at 1.5 too
(`recorded/<engine>-1.5.jsonl`), each browser run at that ratio as a display of
it runs it, and `check-corpus` scores layout's answers there with
`tools/corpus/ratio.py`. WebDriver BiDi's own `devicePixelRatio` does not serve:
with it both browsers give every box the numbers of a ratio of 1. So the driver
reads the page's ratio back and refuses one it did not ask for. A value is the
browser's when it is within 1/16 px of it, since what is looked for is a length
that missed the ratio or was rounded in the wrong unit, a third of a px at the
least; the exact comparison is the one at 1. Which browser a value follows is
what `rulings.tsv` says at 1, and `ratio-rulings.tsv` has the few that follow
neither. What the two browsers do at 1.5 that nothing shows at 1:

- Chromium takes the width of a run of text up by 1/64 device px in many places
  (30.0156 for the 30 of two letters of Ahem at 15 device px). It adds up, and it
  has a float that would fit exactly go below the line (`float-intrinsic-mixed`).
- An inline box that is higher or lower than its line stands on whole device px in
  Chromium and between them in Firefox (14 and 14.75 device px in
  `bidi-override-inline`). Layout is with Chromium.

A ruling cites the pinned text, never the rendered pages, which follow the
newest commit. `tools/specs/fetch.sh` puts each pinned text in
`third_party/specs/`: the Editor's Drafts `tools/specs/DRAFTS_SHA256` names,
CSS 2.2 among them, as their Bikeshed sources at one commit of
`w3c/csswg-drafts`; and each text `tools/specs/OTHER_SHA256` names at a commit
of its own repository (the Quirks Mode Standard, and the HTML Standard at the
commit markup's user-agent sheet is generated from). A citation is
`DRAFT §SECTION` or `DRAFT #id`: the draft's pinned name (`css-inline-3`,
`css2`, `quirks`, `html`) and a section number or an id in it; a `§SECTION`
with no draft before it cites the one last named. `make test` runs
`tools/specs/sections.py check`: after a self-test that plants each kind of bad
citation (a number past the draft's, an id it lacks, an unpinned draft, a
continuation with no draft, an unnumbered design section) and requires each to
fail, every citation in `rulings.tsv` must resolve, by the number Bikeshed gives
the heading or by an id in the text, and every pinned file must hash as pinned.
A draft named with no section after it, a bare number (`css-ruby-1 2.2`), and an
older spelling (`CSS2 10.8.1`) fail it too. It checks that a section exists,
not that it says what the ruling quotes, so a ruling is also read against the
section it names.

The answers program sets text in the pinned fonts. `tools/fonts/FONTS` names
each file, the family a case's `@font-face` gives it, its SHA-256, its source
and its license:

| File | Family | Source | License |
|---|---|---|---|
| `Ahem.ttf`, `ahem.css` | Ahem | web platform tests, `fonts/` | 3-Clause BSD |
| `Lato-Medium.ttf` | Lato | web platform tests, `fonts/` | SIL Open Font License 1.1 |
| `RobotoExtremo-VF.subset.ttf` | RobotoExtremo | web platform tests, `css/css-fonts/support/fonts/` | 3-Clause BSD |
| `CSSFWOrientationTest.otf` | CSSFWOrientationTest | web platform tests, `fonts/adobe-fonts/` | SIL Open Font License 1.1 |
| `vertical-text.ttf` | VerticalText | this repository, `tests/data/fonts/` | LGPL-3.0-only |

`tools/fonts/fetch.sh [WPT_DIR]` puts them in `third_party/fonts/`: a web
platform tests file is copied from a checkout of the pinned commit
(`tools/fonts/WPT_COMMIT`) when one is given, a repository file is copied, and
each is checked against its SHA-256. `make check-fonts` checks every file by
its SHA-256 before anything sets text in it.

`tools/cldr/fetch.sh [SOURCE]` puts the CLDR data `quotes: auto` reads in
`third_party/cldr/`: LICENSE and every `main/<locale>/delimiters.json` of the
npm package `tools/cldr/MANIFEST` pins, fetched or taken from a copy of its
archive (both checked against the archive's SHA-256) or from an extracted
copy, and checked against the content digest pinned there.
`tools/cldr/gen_quotes.py` generates `src/flow/quotes_cldr.c` from it, and
`make check-cldr` fails when that file is not what the generator writes, or
when the data is missing, naming the fetch.

`tools/math/fetch.sh` puts MathML Core and its tables in
`third_party/mathml/`, at the commit `tools/math/SOURCES` pins, with the web
platform tests' operator dictionary. `tools/math/gen_operators.py` generates
the operator dictionary (`src/math/dict_table.c`) from the normative tables,
and only when the text's compact tables, its human-readable list and the web
platform tests agree on every entry but those listed in the generator;
`make check-math-operators` runs it, and proves that it sees a defect planted
in each. The normative text decides the two that are listed. `/` has no
spacing, which the text settled after the web platform tests' file was made;
that file still has 4/18 em. `||` between operands, with no `form` attribute,
takes its postfix entry's zero spacing, because the algorithm gives its infix
form no category and forces a default only for `|` and U+223C; the
human-readable list, which is informative, has 5/18 em. The table of combining
equivalences, informative too and with no other reading in the text, gives
U+20EF COMBINING RIGHT ARROW BELOW as a mark placed above, against Unicode's
combining class, and is kept as it stands. The algorithm also keeps the
two-character operators at U+0320 to U+0331, and refuses those characters
only on their own: one of them before U+0338 or U+20D2 finds the entry of a
two-character operator, as the text's steps say.

The answers program's font table
answers a query with the pinned families it names, in the query's order, so a
character the first lacks falls back to the next as in a browser, and a query
naming none of them has no face: a case whose text would fall back to another
font is refused rather than set in a font the browsers did not use. The
recording serves exactly the files `PINS` names, and fails a case with a face
of any other family or one not loaded. Both browsers run with the
platform's hinting off (`unhinted.conf`, pinned beside them), since a browser's token is as
tall as its ink as drawn, and hinting is a setting of the platform; no case without a formula measures otherwise with it on. The same table answers markup's
font-metric callbacks (§12, "Font-relative lengths"), so `ex`, `ch`, `cap`, `ic`
and `lh` are the pinned font's, and a metric the table cannot give is refused
rather than assumed. Each case's elements have the content language their
`lang` gives them, as in a browser. An element's answer is the union of its fragments, as
`getBoundingClientRect()` unions an element's client rects: when it has one
with both a width and a height, the union is of those with both. The text has it
of those "of which the height or width is not zero" (CSSOM View 1), and both
pinned browsers leave out one with a zero side: an empty block that breaks an
inline box, or an inline box's fragment on a line where it holds only a forced
break. With none sized, the answer is the first. An inline box has
one fragment a line, and an inline box split around a block covers the block
too, which both pinned browsers include in its rectangle. A box on a line inside
it (an atomic inline it holds, or a nested inline box) is not unioned in:
`getBoundingClientRect()` takes only the element's own boxes there, and an
inline-block taller than the inline box's content area sticks out of it.

With block layout, quirks mode's block quirks, `display: contents`, block
`::before` and `::after`, writing modes, list items, generated content and
inline formatting contexts (text, inline boxes, anonymous blocks, line heights,
`vertical-align` shifts, `text-align`, `text-indent`, white space,
`box-decoration-break`), the score is 97 of 97 cases determined-correct, with
none wrong and none refused. The 19 cases with text that block layout refused
are all answered, and 24 cases from CSS 2 §9.2.1.1, §9.4.2, §10.6.1 and §10.8,
CSS Inline 3 and CSS Text 3's white space were added with inline layout. Three
of them needed rulings. `line-height: normal` in Ahem, whose line gap metric is
zero, is one em (CSS Inline 3 §5.3), which is Chromium's 30px line and not
Firefox's 36px. How far `vertical-align: sub` and `super` move is left open (CSS
Inline 3, 4.2) and the browsers differ, so those values are ruled as Chromium's
(§12).

Intrinsic sizing (3.5) added 20 cases, from CSS Sizing 3 and 4 and CSS Text 4's
`text-indent`: the min-content and max-content sizes of text and of nested
blocks, forced breaks, inline box edges, anonymous blocks, `auto` margins in a
contribution, cyclic percentages, the keywords in the inline and block axes and
in min and max sizes, `stretch`, and indents. Fifteen values in five
cases needed rulings, every one for Chromium, which follows the text where
Firefox does not (§12, "Intrinsic sizing").

Atomic inlines (3.3b) added 22 cases, from CSS 2 §9.2.2, §10.3.9, §10.6.6 and
§10.8.1, CSS Inline 3 §4 and CSS Align 3 §9.1: an inline-block's fixed and
shrink-to-fit widths (text, nested blocks, percentages, min and max widths,
padding and border), its baseline from its last line, from a nested block's,
from `baseline-source`, and at its bottom margin edge when it has no line or
`overflow: hidden` (and not under `overflow: clip`), every `vertical-align`
keyword and length on it, `top` and `bottom` on an inline box's text, line
breaking around it, its margins (negative ones too), its contribution to its
container's intrinsic sizes, one inside an inline box, one in right-to-left
text, and an orthogonal one. Both pinned browsers agree on every value, so
none needed a ruling.

Markers (3.3c) added 25 cases, from CSS Lists 3 §3.1 to §3.5 and §4.5: ordered
and unordered lists, decimal and string markers, outside and inside, a
`::marker` content string and `content: none`, list items with padding,
borders, margins, a line height, a text indent, centered text and a narrow
width, empty and white-space-only list items, ones whose content starts with
a block or an empty block, a `flow-root list-item`, nested lists, a
right-to-left list, and markers larger and smaller than their text. The
corpus driver now registers markup's sheet of the CSS modules' user-agent
rules (the `::marker` rule among them) beside the HTML Standard's, as a browser
has both; every earlier case is unchanged by it. Two cases needed rulings,
both for Firefox: a tall outside marker's share of its list item's first line,
which CSS Lists 3 leaves undefined and layout takes as Firefox does (§12,
"Markers"), and the white space after an inside marker, which CSS Text 3
§4.1.1 keeps because the marker's own is preserved. `run-in` is in no pinned browser, so it
has no case.

Font-relative lengths (§12) added one case, `ex`, `cap` and `ch` in Ahem at
two sizes, which the answers program computes through the font-metric
callbacks over its one font. Chromium's `ch` is 1/64 px short of Ahem's
advance of "0" (exactly 1em), so the four values it reaches are ruled for
Firefox.

Counter styles and `br` added 27 cases. Eleven are counter styles, from CSS
Counter Styles 3 and CSS Lists 3 §3.4: `lower-roman`, `upper-alpha`, a large
negative value, nested `counters()` in a style, an `@counter-style` rule with
a prefix and suffix, `symbols()`, a string `list-style-type`, the CJK styles,
a representation past the length limit, a `::marker` content of counters, and
`disc`. Ahem has glyphs for the characters each one writes. Sixteen are `br`,
from the HTML Standard's rendering section and CSS Text 3 §4.1: one between
inline-blocks, inside an inline box, two in a row, at the end of a block,
with `clear`, under `nowrap` and `pre`, with spaces around it, in intrinsic
sizes, its own font, `display: block` and `none` on it, under `text-align:
justify`, a generated line feed under `pre-line` and under `pre`, and an inline
box's edges beside one, aligned and not. Both browsers agree on every value
but three, all in `counter-disc`. There the draft lets a user agent draw
`disc` as an image of its own, "sized to attractively fill a 1em by 1em
square", and each browser draws a shape of its own size; Chromium's is taken.
The `br` with `clear` was refused until floats were built in text.

The text properties (3.3f) added 36 cases, from CSS Fonts 4, CSS Text 4, CSS
Text Decoration 4 and CSS Writing Modes 4: kerning, ligatures and letter-spacing,
`font-feature-settings` over the keywords, numeric, caps and position variants,
`font-variation-settings` and optical sizing in RobotoExtremo,
`font-size-adjust`, case transforms (Turkish among them, by `lang`),
`full-width`, a transform and features on an inline box, `word-break`,
`overflow-wrap`, `line-break`, `auto-phrase` in Japanese, manual hyphens,
`tab-size`, `text-wrap-style: balance`, `text-justify`, `text-autospace`,
`text-spacing-trim`, Thai dictionary breaking (CSSFWOrientationTest maps Thai),
emphasis marks and horizontal `text-combine-upright`. The text is set at sizes
where a font unit is a whole 1/64 px (Lato and VerticalText at 31.25px and
25px, RobotoExtremo at 32px) in blocks of `max-content` width and a fixed
line-height, so a case measures advances and lines, and not ascents and
descents, which `font-metrics-whole-pixels`, `font-metrics-half-leading` and
`font-metrics-nearest-pixel` measure (§12, "Font metrics on device pixels").
Firefox rounds each glyph's advance to 1/60 px, so 50 values differ from
Chromium's exact sum by less than a tenth of a pixel; they are ruled for
Chromium by CSS Values 4 §5 as the earlier precision rulings are, and five where
Chromium adds 1/64 px to a max-content width for Firefox. Ten rulings follow
the text against a browser: `text-autospace: normal` is `ideograph-alpha
ideograph-numeric` (neither browser spaces it; ruled as a length), and
`ideograph-alpha` spaces Latin letters only (Firefox, as a length);
`text-spacing-trim: trim-both` trims the blank half of a fullwidth bracket that
the font has a `halt` form of, as VerticalText does (neither browser knows the
keyword; a length); `full-width` (Firefox; Chromium does not transform); Thai breaks between
dictionary words, under `keep-all` too (Chromium; Firefox keeps the words on one
line); `inter-character` justification puts no space after a line's last unit
(Chromium); and shaping is not broken at an inline box boundary with no edges
(Chromium). Two cases were undetermined, because the text leaves the value to
the user agent: the scale of synthesized small capitals ("scaled versions of
the glyphs for uppercase characters", CSS Fonts 4 §6.6), and the x-height and
cap height `font-size-adjust` reads ("Some fonts contain reliable metrics",
CSS Values 4, the `ex` unit), where Chromium reads the OS/2 table as layout does and
Firefox measures otherwise.

Those two are now settled. Small capitals are capitals "reduced to the size of
the lowercase letters" (CSS Fonts 4), so the synthesized scale is the face's
x-height over its cap height, 1016/1436 in Lato, and the width is ruled as a
length (7691/64 px; Chromium scales by 0.7 and Firefox by 0.8). The
`font-size-adjust` case was rewritten with ratios that keep each used size a
whole number of 1/64 px per font unit (1.016, and `cap-height 1.436` at
15.625px, both 62.5px or 31.25px used), and its two values are ruled for
Chromium, which reads the x-height and cap height from Lato's OS/2 table, the
font's own metrics CSS Values 4 prefers where it has them; Firefox's used
sizes come from another measure.

Vertical text and bidi (3.3g) added 33 cases, from CSS Writing Modes 4, CSS
Inline 3 and CSS 2: columns in `vertical-rl` and `vertical-lr`, right to left
and aligned, an inline box with padding and one broken across columns, a line
height, inline-blocks of the other writing mode, inside and outside markers, a
`::first-line`, Japanese, intrinsic heights of vertical blocks and of vertical
children of one, `text-orientation` mixed, upright and sideways and on an
inline box, `sideways-rl` and `sideways-lr` (with padding), `text-combine-upright`,
a vertical inline-block in a horizontal line; and `unicode-bidi` embed, isolate,
bidi-override, isolate-override and plaintext on inline boxes and on blocks, an
isolate of Arabic, and an isolate in a column. Hebrew and Arabic are set in
CSSFWOrientationTest and the text orientation cases in VerticalText, at 25px on
45px lines, so that every half-leading is a whole pixel: on 40px lines Chromium
truncates a 7.5px half-leading to 7px and Firefox keeps it. 126 values are
ruled. In those fonts at 25px Chromium's sums of advances drift by a few 1/64 px
where Firefox's are exact, and 90 values are ruled for Firefox as the earlier
precision rulings are. Firefox rounds each half of a vertical content area out
to a whole pixel (9.5px from the line's edge and 26px wide, where the text puts
the 25px content area on the central axis of a 45px column, 10px in) and each
upright glyph's vertical advance up to a whole pixel; 32 values are ruled for
Chromium, whose values are the exact ones. An inline-block in a column is
aligned by the middle of its margin box, its synthesized central baseline in
an inline formatting context (CSS Inline 3; Chromium), and in
`wm-text-orientation-span` a position after sideways and upright runs is ruled
as a length, 102.5px, between Chromium's float sum and Firefox's rounded
advances. Both browsers set a plaintext paragraph with no strong character left
to right, the default of UAX #9's rule P3, which layout had taken from the
block's `direction` and now follows.

Giving layout-inline the inline boxes as a tree (above, "Inline boxes") made
two refused cases correct, `first-letter-in-span` and `text-thai-keep-all`
(layout-inline now keeps the dictionary's breaks under `keep-all`, as CSS Text
4 says and Chromium does). One case was added, `text-emphasis-half-leading`:
marks on 20px Ahem in lines of 30px and 24px. Chromium grows the line past the
text's own half-leading (35px and 27px); Firefox keeps 30px and 24px, as the
text allows (§12 "Emphasis marks"), and its five values are ruled for Firefox.


Taking layout-inline's annotation text shaped without the base's inline boxes,
and the start edge of a box that begins at a forced break reported on the
break's run, made `text-emphasis-line-height` correct, and two cases were added
on which both browsers agree: `text-emphasis-inline-boxes` (marks on text in
inline boxes with edges, over and under, with and without half-leading) and
`br-start-edge` (a start edge before a `br` and before a segment break `pre`
keeps). The answers leave a fragment with no width out of an element's
rectangle when it has a sized one, as `getBoundingClientRect()` does, which no
earlier case had met.

Ruby (3.3h) added nine cases, from CSS Ruby 1: an annotation over a base with
and without half-leading, `rp`, an annotation over several characters under
three `ruby-align` values and one wider than its base, several bases in one
ruby and a ruby wider than its line, the anonymous ruby boxes and pairing,
levels and annotation containers over and under, a line broken between rubies,
`vertical-rl` and `vertical-lr` with over, under and inter-character, and `ruby-align: start`. 25 values are ruled. Firefox's are taken
where each base and annotation box spans its column (CSS Ruby 1, 3.1.1) and
annotation containers stand on their sides (3.1.2, 4.1), where Chromium sizes
the boxes to their own content and sets annotation containers in the line; and
where an annotation outside any ruby pairs with the base before it (2.2).
Chromium's is taken for a base ending in a collapsible space, which is removed
at the end of the line (CSS Text 4), where Firefox keeps it in the column. Two
things CSS leaves to the UA are kept out of the cases: an annotation wider than
its base beside other text (overhang, which Chromium does part of the way and
Firefox not at all), and a break inside a base. Horizontal inter-character is
left out too: both browsers lay it out as over, which CSS Ruby 1, 4.1 makes it
only in vertical text.

One case was added for marker images, `marker-image-ratio`: an inside marker
image with a ratio of 2 and no natural size. CSS Lists 3 sizes a marker image by
the default sizing algorithm with a default object size of 1em square. That
algorithm contains the ratio in the square, so the image is 20px by 10px at
20px, which is how layout sizes it. Both browsers make it 0.4em wide and leave
less room after it than the space CSS puts there. The three text positions are
ruled as lengths and the line heights for Chromium, as in
`marker-image-outside`.

Overflow (3.6) added scroll values to the recordings, for every case, and 18
cases, from CSS Overflow 3 and 4, CSS Scrollbars 1 and CSSOM View 1: `scroll`
in either axis or both, `auto` with and without overflow in each axis,
`hidden`, the end padding of in-flow content, a child's own overflow and a
scroll container child's border box, text past its line, `clip` in one axis
and both with `overflow-clip-margin`, `scrollbar-width` thin and none,
`scrollbar-gutter: stable` and `both-edges`, a right-to-left and a
`vertical-lr` scroll container, the intrinsic size of one, the independent
formatting context of one against `clip`'s, `overflow` on an inline box, and
the viewport's: the root's `overflow`, the body's propagated, content taller
than the viewport, and a body that is a scroll container of its own. In 11 of
them 61 values differ between the browsers only by their scrollbars, and
layout gives each browser's in its environment. Five values were ruled for
Firefox: an `overflow: auto` inline-block's width holding no scrollbar gutter,
read from CSS Sizing 4's "Interaction With overflow: auto". That section is
about a box sized by `contain-intrinsic-size`; re-read against the pinned text
at step 3.9e2, CSS Overflow 3 §5.1 adds the gutter of a scrollbar that turns
out to be needed to an intrinsically sized box, as Chromium does, and the five
are now ruled for Chromium (below, "An intrinsic size"). Measuring the viewport showed that
`quirks-margin-collapse`'s ruled html height (808px) overflows the 800px
viewport, which then shows a scrollbar in neither browser, since neither has
that height; the case's html element was given `overflow: hidden`, which the
viewport takes, and the viewport's 808px scrolling area is ruled as following
from the html height.

Containment (3.6) added 10 cases, from CSS Containment 2 and CSS Sizing 4:
size containment in both axes and the inline axis with `contain-intrinsic-*`,
its margins, the independent formatting context of layout and paint
containment against style containment's, paint containment's clip with
`overflow-clip-margin`, the baselines of layout- and size-contained
inline-blocks, `content-visibility: hidden`, style containment's counters,
size-contained images, and containment on the body (its `overflow` stays its
own) and on the html element (the body's writing mode stays its own). The
recording's driver no longer takes the body as the viewport's source when the
html element or the body has containment. Four values are ruled for Firefox:
a size-contained box's content block size is its explicit intrinsic inner
size, so its last child's block-end margin stays inside it (CSS Containment 2,
3.2; CSS Sizing 4, 5.2; Chromium collapses it through), and the boxes after
follow.

Transforms (3.6) added 12 cases, from CSS Transforms 1 and 2 and Motion Path 1:
a translation and its `-webkit-` alias, the order of the individual properties
and `transform`, quarter and half turns about the origin and the centre,
`transform-box` and a length and z origin, a parent's perspective against none,
`matrix()`, `matrix3d()` and a skew, an inline-block's transform against an
inline box's, a vertical-rl scroll container, a transformed scroll container,
the root's transform, the end padding past a translated block and
inline-block, and `offset-*` with `offset-path: none`. The recordings'
boxes are `getBoundingClientRect()`'s, which maps a box through its own and its
ancestors' transforms; the answers do the same (`answers.c`), and a box whose
mapped corners are not whole units in the engines' float arithmetic carries no
`id`, so the scroll values speak for it. Two values
are ruled for Chromium: a child's border box adds to its scroll container's
scrollable overflow as its accumulated 3D transformation matrix projects it,
which takes in the parent's perspective (CSS Overflow 3, 2.2; CSS Transforms 2,
6), so `translateZ(50px)` under `perspective: 100px` doubles a 60px box to
120px (Firefox has 110px).

Styling first lines and ruby from markup's parented styles added five cases: a
::first-letter inside a span of its own style, a block on a ::first-line's line
(its line styled as the ::first-line made with it as parent, CSS Pseudo 4, 2.3;
17 values ruled for Chromium, as Firefox does not apply an ancestor's
::first-line font there), a span of its own font on a ::first-line, a ruby
holding a block, and ruby in right-to-left text. Placing inline boxes from layout-inline's
box pieces, by their own direction, added four: edges on boxes whose direction
is not their block's (17 values ruled for Firefox, whose positions are the
exact sums of 25px advances where Chromium's are 1/64 px off them), the edges of
empty inline boxes, and emphasis marks and ruby annotations no taller than
twice their text's half-leading (8 values ruled for Firefox, CSS Ruby 1,
#line-height: the line does not grow).

Overhang and each inline box's own white space added two cases and answered
six refused ones. `ruby-overhang` hangs annotations longer than their bases
over the text beside a ruby: one pair, two pairs with the wider annotation
first, two wider annotations, an inline box holding the base's text, `ruby-align:
start`, an empty base and `ruby-overhang: spaces`. CSS Ruby 1, 5.1 leaves
whether, how much and when to overhang to the UA. Layout takes Chromium's
amount, at most 0.5ic of the annotation's font (the JIS X 4051 maximum the
section's example names), and Chromium's conditions: nothing hangs over an
empty base, over a space or past a line's edge. `spaces` hangs over all the
blank room next to the base and over nothing else, as the section lists it; so
does Chromium. Firefox hangs nothing over either, which
`auto` also allows. The ruby container box keeps spanning its columns, because
"neighbouring content may overlap the ruby container box"; Chromium narrows it
by the overhang. That ruling, and the overhang in the earlier
`ruby-multiple-bases`, are lengths (21 values ruled). `inline-white-space-own`
sets `nowrap`, `pre`, `normal`, `pre-line` and `break-spaces` on inline boxes
inside blocks that set others. Where a space ends a line, the white space of
the box holding it decides (CSS Text 3, 5.1): Chromium makes the three lines
that gives and Firefox two, and both put the inline box with the breaking
spaces on two lines where its text is on three (3 values ruled).

## 12. The layout context, block layout and inline layout

**The entry point** is the layout context (`context.h`). It is made over a
styled tree (§10) with the registry its styles were computed with. It
generates the box tree, lays it out in the initial containing block the
caller's environment gives, and returns the result of that block. That
result's fragment has an anonymous box and the viewport's size, and the root
element's fragment is its one child. The context keeps the box tree and each
box's last result between calls (below). A document mode is part of its
options, because the quirks of the Quirks Mode Standard are layout's to apply.

**Step 3 was built in slices**, listed here with what each built. All are
built. What step 3 does not lay out is refused by name, with the later step or
the library that owes it (below, "What is refused").

| Slice | Built |
| --- | --- |
| 3.1 | this section: the entry point, block boxes, block layout, the result cache |
| 3.2 | the rest of box generation: `display: contents`, `list-item` and `::marker`, `::before` and `::after` with content, counters and quotation marks; the principal writing mode, orthogonal flows and writing modes in block layout; quirks mode's block quirks |
| 3.3 | inline layout through layout-inline, and everything that holds text, in eight parts: |
| 3.3a | inline formatting contexts: text and inline boxes, anonymous block boxes, inline box edges, line heights and the strut, the lines' baselines |
| 3.3b | atomic inlines (`inline-block`, `inline flow-root`, an inline of another writing mode) and the baseline model: `vertical-align`, `baseline-source`, `dominant-baseline`, `alignment-baseline` |
| 3.3c | markers placed inside and outside, `marker-side`, `font-variant-numeric`, inline list items, `run-in`, `quotes: auto` from CLDR's delimiters, `leader()` |
| 3.3d | `::first-line`, `::first-letter`, `initial-letter`, `text-box-trim`, decoration propagation |
| 3.3e | the line height quirks of quirks and limited-quirks mode, the scripts that break by dictionary, the x-height and cap height measured from glyphs |
| 3.3f | the text properties: font features and variations, case transforms, line breaking, hyphenation by the caller's patterns, `tab-size`, justification and spacing, `inline-sizing`, `text-fit`, the content language |
| 3.3g | vertical text and bidi: inline formatting contexts in vertical writing modes, `text-orientation`, `sideways-rl` and `sideways-lr`, `text-combine-upright`, the central baseline, `unicode-bidi` on inline boxes and block containers, intrinsic sizes in vertical modes |
| 3.3h | ruby: the ruby container and internal ruby boxes, the anonymous ruby boxes and pairing, annotations laid out through layout-inline's, `ruby-position`, `ruby-align`, `ruby-merge`, `ruby-overhang` |
| 3.4 | replaced elements and aspect ratios: CSS 2's sizing of replaced elements, `aspect-ratio`, contain-fit sizing, `object-view-box`, `image-orientation`, `image-resolution`, `frame-sizing` and `appearance`, images in generated content, markers and counter styles, the HTML Standard's rendering rules |
| 3.5 | intrinsic sizing: the measure operation and the intrinsic size keywords |
| 3.6 | overflow and containment: scrollable overflow, scroll containers and scrollports, `overflow-clip-margin`, `scrollbar-gutter` and `scrollbar-width` with the thickness from the caller's environment; `contain`, `content-visibility` and `contain-intrinsic-*` with the last remembered size, style containment's scoping of counters and quotation marks; the transforms' and motion's share of scrollable overflow, `preserve-3d` and perspective |
| 3.7 | line clamping: `line-clamp`, `max-lines`, `continue: collapse` and `-webkit-legacy`, `block-ellipsis`, `-webkit-line-clamp`, and `text-overflow`'s share of layout; `continue: discard` makes a fragmentation container (§17) |
| 3.8 | container queries: `container-type` and `container-name`, size, scroll-state and style queries and `cq*` units answered from the boxes, the layout done again until the answers settle, `details` and its `::details-content` |
| 3.9 | orthogonal flows, block alignment and margin trimming, `zoom`, `calc-size()`, the initial-letter set and motion paths |

**Box generation.** An element makes a block box when its `display` is
`block` or `flow-root` (the root's display is blockified, CSS Display 3 §2.7),
and no box when it is `none`. An element whose `display` is `contents` makes
no box and is replaced by its contents, its `::before` and `::after` included
(CSS Display 3, box generation): its children's boxes go into the box its own
would have gone into, their flow is checked against that box's, and a text
node under it is judged by its own `white-space-collapse`, since a text node's
style is its parent element's. Its box properties apply to nothing. `contents`
computes to `block` on the root and to `none` on replaced elements and the
others whose rendering CSS does not wholly control (CSS Display 3, Appendix
B); those are computed values, markup's to give, and a replaced element makes
no box in any case. An element that only its `content` would replace is not
one of them (the CSS Working Group's resolution of 2026-10-07 on issue 14102):
with `contents` there is no box to replace, and its children are laid out.
`list-item` makes a block box that is a list item, and `flow-root list-item`
one that establishes an independent formatting context (below). `inline`
makes an inline box (below, "Inline formatting contexts"), and `inline-block`
and `inline flow-root` (which markup computes to `inline-block`) an atomic
inline (below, "Atomic inlines"). `inline list-item` (`inline flow
list-item`) makes an inline box that is a list item, and `inline flow-root
list-item` an atomic inline that is one. `run-in` makes a run-in box (below,
"Run-in boxes"). `ruby` (and `inline ruby`) makes a ruby container, and
`ruby-base`, `ruby-text`, `ruby-base-container` and `ruby-text-container` the
internal ruby boxes, each an inline box (below, "Ruby"); `block ruby` a
block box and `run-in ruby` a run-in, each the principal box of a ruby. Every other
value is refused with the step that builds it: `inline math` and `block math` on a MathML element are §20's, laid out by the element (on any other element markup computes them to `inline` and `block`, CSS Display 3, 2.6). MathML Core's default displays come from the CSS modules' user agent sheet: `block math` on every MathML element but the `math` root, and `inline-table`, `table-row` and `table-cell` on `mtable`, `mtr` and `mtd`, which are the tables of CSS (§15) with what a formula adds (§20, "Tables"). A replaced element, and an
element whose `content` is a single image, which makes it one (CSS Generated
Content 3; on an element any other `content` has no effect), make a replaced
box (below, "Replaced elements"). Also refused: a
property the property ledger refuses (§9), except an inline one, which is
refused only where it is set in an inline formatting context. Text is inline
content (below).

**`::before` and `::after`** whose `content` is not `none` (or `normal`, which
is `none` on them) generate a box as the first and the last child of the box
their element's children go into, which for a `contents` element is the box
its own would have gone into. The pseudo-element's own `display`, sizes,
flow and ledger properties are read as an element's are, and its refusals
name it. A `block` or `flow-root` one is a block box; a `contents` one is
replaced by its content, which for text is a text run in the pseudo-element's
style; the default, `inline`, is an inline box holding its text. A
`list-item` one is a list item: it increments `list-item` (CSS Lists 3 §4.5)
and has a `::before::marker` or `::after::marker` (§3.1), whose style the
styled tree gives as ::GLAY_PSEUDO_BEFORE_MARKER or
::GLAY_PSEUDO_AFTER_MARKER. markup's tree asks markup's style cache for the
chain `::before::marker`, which inherits from the `::before`'s style. A list
item always has its marker, so a tree that gives no style for one fails the
layout (`GLAY_ERR_INVALID`, field `style`), as one that gives an element no
style does. A `run-in` one goes into the block box after it when there is one
(CSS Display 3 §5): its element's first box-generating child that is a
block, past white space that collapses, elements that make no box and other
run-ins. It waits with the run-in sequence for that box and is generated on
its first line, before its text; with no such box it is an inline box in its
own element. Its content list is resolved item by item into the box's **generated
text** (`glay_box_text()`): a string, `attr()` (which markup has already
substituted) included, is itself; `counter()` and `counters()` are the
counters' values; `open-quote` and `close-quote` are quotation marks (below);
`no-open-quote` and `no-close-quote` move the quote depth and put nothing in;
`contents` is nothing, because the element itself always uses its contents
(its own `content` computes to `contents`, behaves as `normal`, or has no
effect; CSS Generated Content 3 §3's example, which moves the contents into
`::after` when the element's `content` is `none`, contradicts the definition
of `none`, and the definition is followed). `leader()` is a leader (below).
`target-counter()`, `target-counters()` and `target-text()` show what is where
a link leads (§18, "Cross-references"). `string()` is what a name is on the page
that the pseudo-element begins on (§18, "string() in the document"), and in a layout that is not in pages it is empty. `element()` with
a name "can only be used in page margin boxes", so a pseudo-element has no box with it. Text that is not empty
is inline content: in a block pseudo-element, the content of its own inline
formatting context. The alternative text after a slash is never
rendered. A restyled element that has a pseudo-element box, or would have one
now, rebuilds the boxes, since the change may have been the pseudo-element's.

*A flex or grid container's content.* The content of a pseudo-element whose
`display` is `flex`, `inline-flex`, `grid` or `inline-grid` makes items, as an
element's children do (CSS Flexbox 1 §4, CSS Grid 2 §6). Text that is
contiguous, its strings, counters, quotes, leaders and counter symbols, is
wrapped in one anonymous block box; an empty string is no text and makes none.
White space alone makes an item, as in both pinned browsers: what is "not
rendered" is a run of text nodes that is white space, and the sections do not
say whether generated text is one. An image is "an inline anonymous replaced
element" (CSS Generated Content 3 §2), so it is a child of the container and an
item of its own, blockified. Firefox does so; Chromium wraps the whole content
in one item, and the corpus rules those values. An image that is an item is
anonymous, and its container's style is not its own: `order`, the flex factors,
placement, margins and opacity would otherwise apply twice. So its box has the
style the styled tree's optional `anonymous_style` callback makes, the
pseudo-element's inherited values and the initial value of everything else, and
`glay_box_content_style()` gives a painter the style whose `content` holds the
image. Without the callback such an image is refused, naming the caller. A
`-webkit-box` or `-webkit-inline-box` does not blockify inline-level children,
so its whole content is one item (both browsers). The content of a `display:
contents` pseudo-element among the children of a flex or grid container is in
the anonymous item of the text beside it, or in one of its own where there is
none (Chromium; Firefox always starts an item), and its images are in that item
with its text, on its lines, as both pinned browsers have it (csswg-drafts 6532,
open). A `content` of one image alone makes the pseudo-element replaced,
whatever its `display`. A pseudo-element that is a flex or grid container has no
first letter and no first formatted line to give its element. A scroll marker
group that is one has the markers as its items; its box is size-contained by the
user-agent sheet, so they do not size it.

*Leaders* (CSS Generated Content 3 §5). `leader()` is a box of its own in the
pseudo-element, a text run of the leader string marked as one (`dotted`,
`solid` and `space` being `"."`, `"_"` and `" "`), its line breaks left out; a
string of line breaks alone, and an empty one, make none. In its paragraph it
is layout-inline's leader object: it takes the room its line has left, shared
where there are several, the line breaking before it where one copy does not
fit, and its line's run says where the copies go, on a grid from the line's end
edge. One copy is laid out as a paragraph of its own in the box's style, white
space in it following the box's (a run of spaces one space where it collapses,
kept where it does not), and gives the object its advance and painting its
glyphs (`glay__inline_fragment_leader()`). The object takes part in the line's
height as the box's text would. It is content before any letter after it, so
there is no `::first-letter` there. `text-fit` scales a line's text and not its
leader, as it does not scale an atomic inline.

**Counters** (CSS Lists 3 §4) are resolved while the boxes are generated, in
tree order: an element that generates a box, then its `::marker`, `::before`,
children and `::after`. An element that generates no box, `display: none` or
`contents`, changes no counter (§4.4.3), nor does a `contents` pseudo-element.
What a `contents` element holds counts as the children of the box around it:
a counter made there is in scope for what follows that element.
Each element instantiates (`counter-reset`), increments (`counter-increment`,
and a list item's implicit `list-item 1`, or `-1` on a reversed counter,
unless its `counter-increment` names `list-item`, §4.5) and sets
(`counter-set`), in that order. A counter stays in scope until the element one
level above its creator closes; an instantiation replaces a counter of the
same name made by the element itself or a preceding sibling, and nests inside
any other, so of several resets of one name only the last is left; `counter()`
or `counters()` with no counter of the name in scope instantiates one at the
pseudo-element. A `reversed()` counter with no starting value takes one
computed from the increments and the first set in its scope (§4.4.2), which
may come after the text that reads it, so the values are resolved when the walk
ends: each counter keeps its operations, a reading records how many had
happened, and the operations are replayed from the starting value, in the range
of a 32-bit integer: a reset or set outside it is clamped to it (§4), and an
increment that would leave it is ignored (csswg-drafts #9029). Names are case-sensitive.

**Counter styles** (CSS Counter Styles 3) are markup's: each value is written
by markup's counter style engine, which applies the style's range, negative
sign, pad, fallback and length limit (markup's default, 150 code points, more
than the draft's floor of 60; past it, and outside the range, the fallback's
representation). The style is the one `counter()`, `counters()` or
`list-style-type` names, looked up through the styled tree's `counter_style`
in the tree scope of the declaration (§10), or the anonymous style of a
`symbols()` value. `counters()` joins its values, outermost first, with its
separator, each in the style. A `<symbolic-glyph>` in `content` is the
predefined style's symbol, without prefix or suffix. A style that can put an
image in the text, through an image among its symbols, prefix, suffix, pad
symbol or negative sign, or its fallback's, makes the pseudo-element's text go
into text runs, as an image in its content does: markup's counter generator
lists the images of a representation with its text, and at the end of the walk
the run holding them is split there into text runs and anonymous inline
replaced elements. "Images are rendered as inline replaced elements. The
default object size of an image counter symbol is a 1em by 1em square" (CSS
Counter Styles 3, `symbols`); an image symbol is read back from its serialized
`<image>`, measured through the styled tree's `image` like any other image,
and an invalid one makes no box. Without `image` it is refused (step `-`). A
refused counter contributes nothing to the text.
The draft lets a user agent draw the `disc`, `circle`, `square` and disclosure
styles as images of its own. In horizontal writing `disc`, `circle` and
`square` are shapes, as Chromium's: from the font's ascent A in whole px, a
square of side (2A/3 + 1) / 2 whose top is 3 (A - 2A/3) / 2 below the ascent,
1px into an outside marker 2A/3 + 8 px wide, or at the start of an inside one
with its side, 1px and 1em before the text. The 1px and the 8px are device
pixels at any ratio or zoom, as in Chromium. The run of the text accessor says
the shape and its square (`GLAY_TextRun::symbol`), and a painter draws it in
place of the glyph. In vertical writing, and for the disclosure styles, the
characters are written.

**The size a face is set at** is the font size rounded down to 1/64 px, as
Chromium sets it (css-fonts-4 rounds nothing, and Firefox rounds each advance
instead). A length that is a multiple of the font size, a `line-height` number
included, is of the computed size. The text of a MathML token is set at
the exact size, as the sizes math layout reads from the face are.

**Alignment of blocks** by `center` and `align` goes on only while the
`text-align` they gave is inherited: a declared one ends it, as in both
browsers, and `markup` gives a `table` element the initial `text-align` where
the inherited one came from them.

**Quotation marks** (CSS Generated Content 3 §4) follow one quote depth
through all generated content in tree order: `open-quote` inserts the opening
mark of the pair at its depth and deepens it, `close-quote` shallows it and
inserts the closing mark of the pair at the new depth, and past the last pair
the last repeats. A close that would take the depth below 0 is ignored, mark
and all. `quotes: none` inserts nothing; `quotes: auto`, the initial value,
picks "a typographically appropriate quotation mark system" for the content
language of the parent (CSS Generated Content 3 §4.1), which the spec points
at CLDR for: CLDR's delimiters
(`quotationStart`, `quotationEnd`, `alternateQuotationStart`,
`alternateQuotationEnd` for each locale). Layout carries that data as a
generated table (`src/flow/quotes_cldr.c`, CLDR 49 under the Unicode License
v3, `THIRD_PARTY_NOTICES.md`): the first pair at depth 0, the alternate pair
deeper. "The parent" is the parent of the element whose content or
pseudo-element holds the mark, so a `<q lang=fr>` in German text is quoted
as German is (the draft's change for issue 5478, "rather than the content
language of the element itself"; both pinned browsers agree); the root
element, which has none, uses its own. The styled tree's `lang` gives it.
It is matched against CLDR's locale ids by RFC 4647 Lookup, ignoring case and
dropping subtags from the end; a tag that matches nothing, and an unknown
language, get the root locale `und`. Likely-subtag data is not used, so
`zh-TW` gets `zh`'s marks. Under style containment (CSS Containment 2 §3.4)
the depth starts inside the element where its context puts it, and goes back
there after it.

**List items** (CSS Lists 3 §2, §3) generate a `::marker` box as their first
child, before `::before`, when the marker has contents: its own `content` list
when that is not `normal`, else a marker image (`list-style-image`, an image
that loads: below, "Replaced elements"), else a marker string from
`list-style-type` (a string, which is the marker string itself, or the
`list-item` counter in the counter style, after the style's own prefix and
before its own suffix, never a fallback's); `none` makes none. Only `content` and a few text properties
apply to a marker, so its counter properties do nothing and its `display` is
not read. Nor does the `text-align` it inherits from its item: the lines of an
outside marker of several are at the marker's own start, as in Chromium, where
Firefox has them at its end. Its text is resolved as a `::before`'s, and it is placed against
the list item's first line box when `list-style-position` is `outside` and
inline at the start of its contents when `inside` (below, "Markers"). An element that is not a list item has no
marker, whatever its `::marker`'s `content` computes to. A change of a counter
property, of whether an element is a list item, or of whether its marker makes
a box rebuilds the boxes, since generated text anywhere after it may read it.

The walk is iterative, on a stack of the elements it is
inside, and checks `max_depth` against that stack (a `contents` element counts,
though it makes no box) and `max_boxes`.

The strict form fails on the first refusal (::GLAY_ERR_UNSUPPORTED, the
feature in the error's `field`). The reporting form reports each one at every
layout, once however many places find it (box generation, a container query,
the layout of each line or box of its node; a refusal is its node,
pseudo-element and feature), and lays out as if the refused thing were
absent. An element that
cannot make its box makes none, and its subtree is not asked. A refused
property is read as its initial value. Refused text is laid out as absent (text
whose block container cannot hold an inline formatting context, whose fonts
match no face, or with no fonts given), and
a refused item of generated content is absent from the box's text. A refused
element and its subtree change no counter. A marker whose placement is refused
is laid out as absent, its list item without it. Its output is never a conforming layout
when it reported anything.

**The parent places, the child sizes its block axis.** A block box's parent
solves the child's inline size and inline margins (CSS 2 §10.3.3, §10.4) and
gives it, in the space, the border-box inline size as fixed, the containing
block's inline size as available and as the percentage basis, and its own
content block size as the block percentage basis when that is definite. The
child computes its block size and reports its margins relative to itself, so a
result does not depend on where it is placed and a cached one can be placed
anywhere.

- **Widths.** `auto` margins become 0 when the width is `auto`. With a width
  and both margins `auto`, the two are equal. A remainder that does not halve
  in the unit is split with the inline-start half truncated toward zero (§2's
  rule 1), so the inline-end margin takes the odd 1/64 px. Both pinned browsers
  do the same (the corpus's `box-margin-auto-odd-unit`). An over-constrained
  box ignores its inline-end margin, which is the right margin under `ltr` and
  the left under `rtl` (the containing block's direction); what that margin
  answers as a used value is its own (section 13). `min-width` and
  `max-width` re-solve the equation with the clamped width, and when they
  conflict, `min-width` wins. `box-sizing: border-box` subtracts the padding
  and border from a specified size and never takes it below zero.
- **Heights.** An `auto` height is the content's (§10.6.3), clamped by
  `min-height` and `max-height` (§10.7). A percentage height of a containing
  block whose height is not definite computes to `auto`, a `min-height`
  percentage to 0 and a `max-height` percentage to `none` (§10.5, §10.7). A
  definite height, clamped, is the basis of the children's percentages.
  Negative margins never take a content height below zero.
- **Borders.** A border whose style is `none` or `hidden` is 0 wide. Markup
  keeps the computed width, and CSS Backgrounds 3 §4.3 zeroes only the used one.
- **Margin collapsing** (§8.3.1) is carried by margin struts (§3), the largest
  positive and the most negative of a set of adjoining margins. Each result
  reports a block-start strut (the margins inside that collapse with its own
  start margin), a block-end strut, and whether it collapses through. A box's
  own margins are added by its parent, which is what keeps them relative. The
  first child's margins collapse with the parent's when no border or padding
  separates them. The last child's do when nothing separates them and the
  parent's computed height is `auto`. A `min-height` or `max-height` that
  changes the tentative `auto` height applies the rules again with itself as the
  computed height (§10.7). That height is then not `auto`, so the last child's
  margin stays inside. Both pinned browsers agree (the corpus's
  `collapse-min-height-last-child`). A box with no border, padding or in-flow
  content, a zero `min-height` and a zero or `auto` height collapses through.
  It is placed where its top border edge would be with a bottom border, which
  is after the margins before it and not the ones after it.
- **Independent formatting contexts** are the root, `display: flow-root`, and
  a box whose writing mode is not its parent box's (CSS Writing Modes 4, 3.2
  makes its computed inner display type `flow-root`, which markup applies, so
  layout reads `flow-root`; both pinned browsers leave the computed value
  `block` and lay it out as an independent context all the same).
  Their margins do not collapse with their children's. The root's margins never
  collapse: it is placed at its margins in the initial containing block, whose
  size is the viewport and whose writing mode is the principal one (below).
- Floats and clearance are below ("Floats", "Floats in block layout"). A
  scroll container is an independent formatting context too ("Overflow",
  below), and so is a box with layout or paint containment ("Containment",
  below).

**Floats** (CSS 2 §9.5). The boxes, and the geometry that block and inline layout
both call.

- *Its box* is an out-of-flow child of the box it is met in, a block container
  or an inline box alike (`GLAY_OOF_FLOAT`), as an absolutely positioned one is:
  it breaks no inline box and neither starts nor ends the anonymous block box of
  the inline content around it. It is block-level (§9.7) and establishes an
  independent formatting context. A flex or grid item does not float.
- *The exclusion space* is a persistent value (`exclusion.c`). Adding a float
  copies one path of each of its two trees and shares the rest, so a layout that
  is only tried may add to its own copy, and an addition that runs out of memory
  leaves every earlier space as it was. One tree is the list of floats in order,
  whose shape follows from the count, so that a comparison (identity, then a
  hash, then contents) skips what two spaces share. The other is a balanced
  search tree of the block positions where the room between the floats changes,
  each node with the extremes of its subtree. A search over the floats
  themselves by block position is not enough: where long and short floats
  alternate, every subtree has one that reaches a position and a wider one that
  does not, and each question reads the whole list. An exclusion may hold the
  float's outline, which spaces share by reference and compare by identity;
  lines go up to that outline (`glay__exclusions_line_room()`), boxes and other
  floats to the margin box. Those of `wrap-flow`
  are no part of it (section 12, "Exclusions").
- *Its coordinates* run along the block axis and from line-left, in every box.
  The boxes of a block formatting context share a writing mode, because a block
  container with another one starts a context of its own (Writing Modes 4, 3.2),
  but not a `direction`: "inline start" would name different sides in a block
  and in the block around it, and neither knows the other's. Line-left is one
  side for all of them. A box's `bfc_offset` is likewise its block-start,
  line-left corner, and `GLAY_ContextFrame` (`float_internal.h`) turns the box's
  own logical rectangles into the context's and back.
- *Placement* (`float.c`) keeps the nine rules of §9.5.1 and the one `clear`
  adds. By rule 5 no float starts above an earlier one, so what is beside a
  float's top is all that is ever beside it, and its block size does not matter
  to where it goes. The heights a search passes over are above every later
  float, so n floats cost O(n log n) in all.
- *A departure from §9.5.1.* A float wider than its containing block asks for no
  more room than that block is wide. Where no float reaches into the block, it
  stays at the top and sticks out over a float beside the block, of either
  side. Rules 3 and 7 put it below that one, and so do web-platform-tests
  (`floats-rule3-outside-left-002` and `-right-002`,
  `floats-rule7-outside-left-001` and `-right-001`), but Chromium and Firefox
  agree on this, and no current engine passes those tests.
- A float takes up the positions from its outer top to its outer bottom, the
  bottom not included. One whose margin box has no block size, or a negative
  one, takes up none and constrains later floats by its top and `clear` by its
  bottom alone.
- *A second departure*: one whose margin box has no width, or a negative one, does
  the same. By the text a line is beside it, a later float may not pass its edge
  (§9.5.1, rules 2 and 3) and a formatting context root may not overlap it;
  Chromium and Firefox let all of them lie across it (csswg-drafts issue 2312 is
  open on what the text should say). Such a float fits anywhere itself: where
  others that stick out of the block leave less than no room, it is at the
  inline-start end of that.
- `left` and `right` are the line-left and line-right sides (CSS Writing
  Modes 4), and `inline-start` and `inline-end` go by the containing block's
  direction. `clear` takes every value of CSS Page Floats 3: for blocks and for
  floats that are no page floats, `block-start` and `block-end` are
  `inline-start` and `inline-end`, `both-inline` and `both-block` are `both`, and
  `top` and `bottom` are the logical side at that edge.
- A float's `auto` width is shrink-to-fit (§10.3.5) in the whole containing
  block: the floats beside it move it and do not narrow it.
- The root element floats, in the initial containing block, as in Chromium and
  as web-platform-tests has it (`float-root.html`). "User agents may treat float
  as none on the root element" (§9.5.1), and Firefox does.

**Floats in block layout** (`block_float.c`; CSS 2 §9.5, §8.3.1). A block container
hands the exclusion space from child to child, and answers with the whole space
as it leaves it, not only with the floats that reach past its end: a later
float's place depends on the top of every one, and `clear` on every bottom.

- *Where a box starts* is not known when its margins may still collapse with
  those of its content. Its space says where the margins before it begin
  (`margin_base`), what they are, and so where it would start if none were added
  (`bfc_offset`, `bfc_settled` false). The first line, content box, clearance or
  height that stops the collapsing settles it.
- *An estimate, corrected once.* A float met before that is placed as if no
  margin were added. If one is, the box stops where it settles, answers with its
  start alone (`settled_only`), and its parent asks again with the start given.
  A box that has itself placed floats at an estimate asks its first child for no
  more than its start (`settle_only`), so that nothing is laid out only to be
  discarded. A nest whose every level adds to the margins is then laid out a
  bounded number of times for each level, not twice at each, and a test counts
  it at 10, 20, 30 and 60 levels.
- *Clearance* (§9.5.2) is there when the margins alone would leave the box's
  border edge above the bottom of the floats it clears, nested boxes' margins
  counted; the edge is then exactly at that bottom, which makes the clearance
  negative where the margins would have reached further without collapsing. That
  is the second of the two amounts the text allows, and what both browsers do. A float that
  starts where the margins before the box end moves with them, so no margin
  takes the box past it, and there is always clearance (`adjoining`). Clearance
  separates the margins above from the box's own. An empty box with clearance
  collapses its margins with what follows, and not with its parent's end margin.
- *After a negative margin* the flow may be above the content box or an earlier
  block, and a float's position is then "undefined" (§9.5.1). It goes where the
  flow is, as in Chromium; in Firefox not above its containing block. Neither
  keeps it below the tops of earlier blocks.
- *`margin-trim`* does not trim a float's margins. Which margins at the block end
  are discarded is known only when everything is placed; where a float came after
  them, the box is laid out once more without them.
- *A formatting context root* is as high as its floats (§10.6.7), those nested
  in its descendants too.
- *What an answer depends on.* A box with a float or `clear` in it, or beside a
  float that reaches it, reads the exclusion space, its start and its margins
  exactly. Any other says only that no float may reach its block positions
  (`glay_deps_clear_band()`), and keeps its layout wherever that holds: a page
  without floats lays out no more than it did before there were any.
- *In the intrinsic sizes* (`block_measure.c`, `glay__inline_measure()`). "CSS 2 does
  not define the exact algorithm" (§10.3.5), and CSS Sizing 3 leaves it there. In
  the min-content size each float stands alone. In the max-content one floats
  that follow one another lie side by side, with a formatting context root after
  them or with the text of their line, up to a forced line break. Any other block
  ends them, also an empty one: it lies under them, and is as wide as it is
  without them. `clear` lets go of the width of the floats it clears, one side at
  a time, and keeps the largest sum met. A root's margin lies over the floats of
  its side, so the larger of the two counts. This is what Chromium and Firefox
  both do, but for two details: Firefox adds a root's margin to the floats, and
  Chromium sums otherwise in text where floats of both sides are there and one
  side is cleared, unlike in a block.
  A float just before text is beside its first line also where the text shares
  the container with blocks, and so is in an anonymous block box that does not hold
  the float: the container tells the text what the floats before it take.
- *A formatting context root beside floats* (§9.5): "may" be narrowed, and "should"
  go below where there is not "sufficient space", which the text does not define.
  What is built is what Chromium and Firefox both do. A replaced element, a flex
  container and a grid are placed the same way.
  - *The room* is what the floats leave of the content box over the whole height of
    the root. The root's border box has to fit in it. Its margins do not: they lie
    under the floats, and the root starts at the float's edge or its own margin's,
    whichever is further in.
  - *A departure*: a root wider than the block it is in, with no float reaching into
    that block, stays where it is and lies over a float beside the block, as a float
    does (above). "Must not overlap" puts it below, and so do four tentative
    web-platform-tests (`floats-wrap-bfc-with-margin-006` to `-009`), which Chromium
    and Firefox both fail.
  - *Its `auto` margins* resolve to what lies between the box and the containing
    block's edge, the floats there included; other margins to their own value
    (csswg-drafts issue 9174; Firefox leaves the floats out).
  - *Its width*, where that is automatic, `stretch` or `fit-content`, is of the room
    less what the margins take of it. A percentage is of the containing block.
    A root of no width fits where there is no room, but not where negative
    margins would take more than there is.
  - *Its height* is known only when it is laid out. If it reaches a float that
    leaves it less, it is laid out again in the smaller room, or goes on to the next
    position where the room changes. `max_restarts` bounds those layouts.
  - *Its margins* collapse with those before it, and with its parent's, where it
    fits at the position that gives. If it does not fit there, its start margin
    joins nothing: the block it starts begins without it, the floats in that block
    are placed so, and the root is sought from there. The block has then been told
    a start that it takes back, once (`resettle()`).
  - *The search* asks the exclusion space for the next position a box of that width
    fits at. A root that a negative margin moves up would pass the same floats again,
    so the block container remembers the last stretch it found nothing in. What that
    does not help with is bounded by `max_float_steps`.
  - *Where the browsers differ*: Chromium alone applies `justify-self` to such a box, and
    sizes `fit-content` and a stretched replaced element in the room; that is built. No text
    says how a margin that lies under a float counts for `justify-self`, and it counts as
    in Chromium. An orthogonal root is sized first and then placed like the others, where
    Firefox always puts it below.
- *A line that does not wrap*: where the block container has `text-wrap-mode:
  nowrap` a line stays beside the float and runs past the edge of the box. CSS 2
  §9.5 shifts a line box down that is "too small to contain any content"; both
  browsers leave these alone, since a line box moves down by a break before its
  first word, and here there is none (csswg-drafts issue 3038, open). `nowrap` on
  an inline box in a container that wraps changes nothing.

**Floats in text** (`inline_float.c`; CSS 2 §9.5). The block container lays out the
floats that stand in a paragraph before the paragraph itself, since what is in a
float does not depend on where it goes. layout-inline says when a line meets one,
and the answer is a place in the exclusion space.

- *Its line* is the one that holds its anchor, the place in the text where it
  stands. It goes beside that line if it fits there next to what is before it on
  the line, and the line is laid again in the room that leaves. Otherwise it waits
  and goes below the line. A float before anything else on its line goes where it
  fits, and the line starts beside it or below.
- *Taken back.* A line laid again may end before the anchor. The float then has no
  place, and the next line meets it. A word that overflows only because of the float
  met just before it stays on its line. The text does not say so, and both browsers
  do it.
- *No opportunity of its own.* A float neither makes a soft wrap opportunity nor
  removes one, and hanging and collapsible spaces beside it are as if it were not
  there.
- *A line's room* is asked for at its position and height, so a line that grows is
  asked for again. A line with no room for its first word goes down to the next
  position where the room is another, not by its own height.
- *`clear` on a `br`* starts the next line below the floats it clears (§9.5.2). At the
  end of a block it adds to the block's height. The break's box has the style of its
  parent, so the value is kept on the box.
- *`text-wrap: balance`* counts the floats in the text: one measure is tried for the
  whole paragraph, each float is placed anew in each trial, and the narrowest that
  makes no more lines is taken where it makes them more even.
- *`text-fit`* scales nothing in a paragraph with a float in it or beside it (CSS Text
  5: scaling is off where a line's size depends on its block position).
- *`text-box-trim`* moves the first line up, and a float met on it is drawn as much
  higher, above the content box. The room it takes begins at the content box all the
  same, by rule 4 of §9.5.1, and lines and `clear` go by that. Both browsers do
  both. A float that waits below the last line is below its trimmed edge.
- *An outside marker* of an item with floats before it is moved by what they take
  of the item's content box at the marker's height, so that it stands beside them
  with the item's text; the item's own floats do not move it. CSS 2 §12.5 leaves
  its position there undefined, and both pinned browsers place it so. Where the
  first line is tall and the floats end above the marker, Chromium leaves the
  marker at the item's edge, as this does, and Firefox moves it with the line.
- *A static position* of an inline-level box is beside the floats too, where a line
  of no height would start, in a block that has no line as well
  (`glay__block_static_room()`); that of a block-level box ignores them
  (csswg-drafts 9991). A line that needs no width, a forced break
  alone, stays where floats leave exactly none; where floats of the two sides cross
  every line goes below them (Chromium's; Firefox leaves such a line), and a static position is at the start of the content box (§10.3.7 lets
  a user agent guess it; Chromium's).
- *Cost.* Room, placement and taking back are each a search in the exclusion space's
  tree, counted in `GLAY_ContextStats::float_steps`. A test holds the count to linear
  growth, up to the tree's depth, in nine kinds of paragraph.

**Writing modes** (CSS Writing Modes 4). The *principal writing mode* is the
root's flow, except that when the root is an HTML `html` element with a `body`
child whose `display` is not `none`, the root's used `writing-mode` and
`direction` are the first such child's computed ones (8). The text lets
`text-orientation` propagate too and does not require it; it stays the
root's. The initial containing block and the root's box are laid out in it, and
the root's children are checked against it. The body is so in its parent box's
writing mode, whatever the root's computed one is, and margins collapse through
it. A tree without `html_name` has no
HTML elements here. Containment on the html element or on the body turns the
propagation off ("Containment", below). A restyle of a child of the root that
changes the principal writing mode rebuilds the boxes.

A box whose block direction is the reverse of its parent's (`vertical-lr` in
`vertical-rl`) is a parallel flow: an independent formatting context, laid out
as any block box, its own children in its own flow. A box whose inline axis is
its parent's block axis is an *orthogonal flow* (7.3). It is sized in its own
writing mode: its inline size is its inline-axis sizing property, clamped by
its min and max, against the containing block's block size; its padding and
border percentages are of the containing block's inline size, as every box's
are; its block size is its content's, and a percentage of it is of the
containing block's inline size, which is always definite. It is then
positioned in the parent's writing mode: its margins in the parent's block axis
collapse with its siblings', and its margins in the parent's inline axis are
solved by CSS 2 §10.3.3 with its extent as the width, so auto margins centre
it. Chromium centres it; Firefox leaves it at the start (the corpus's
`wm-orthogonal-*`, ruled for the text). The space stays in the parent's
flow, so an orthogonal box's own inline size arrives as the space's fixed block
size, and its dependency report names that field. An automatic inline size is
fit-content from its min-content and max-content sizes (7.3.2). The space that
fit-content fits into is the containing block's content block size when that is
definite, larger than the initial containing block or not (7.3.3: the special
sizing "triggers ... when their available inline space is infinite"; both pinned
browsers agree). Otherwise it is the fallback of 7.3.1, the smallest of the
containing block's `max-height` floored by its `min-height` when that is fixed,
the nearest ancestor scrollport's inner size when that is fixed (else its max
size floored by its min), and the viewport's size in that axis.
Fixed is a length: 7.3.1 does not define the term, and CSS Sizing 3 names "fixed
sizes (such as <length>s and <percentage>s)", but both pinned browsers take a
size, a max or a min with a percentage for none, of a definite size too
(`wm-orthogonal-fixed-sizes`). The nearest scroll
container is the only one read: one with no fixed size leaves the initial
containing block, whatever a farther one has. A scroll container
puts its own scrollport in its children's spaces (`GLAY_Scrollport`, in its own
flow), and every other box passes on its space's, turned into its own flow; an
answer that read it reports `scrollport` (§4), and one that read the initial
containing block reports the environment. By CSS 2 the initial containing block
leaves out the room the viewport's scrollbars take (§10.1, §11.1.1), and layout
lays the root in it so. The fallback is the whole viewport all the same, a
scrollbar the root forces or an `auto` one included, as both pinned browsers have
it (`wm-orthogonal-viewport-scroll`, `wm-orthogonal-nested`): the viewport passes
its size as the root's spaces' `GLAY_Scrollport`. Where the containing block's block size is indefinite the
box's inline-axis percentages (its inline size, min and max) resolve against
the same fallback ("a percentage of the containing block's inline size cannot
be defined ... an additional constraint is used as a fallback"; both pinned
browsers), which the parent resolves, handing the child its inline size
fixed. Chromium never reads the scrollport, and Firefox reads the scroll
container's specified size whatever its `box-sizing`; the corpus's
`wm-orthogonal-scroll*` cases are ruled for the text.
CSS Writing Modes 4, 7.3.2, would lay every orthogonal block container with an
automatic inline size out in columns. The section is at risk and neither pinned
browser does it, so layout does not. One that asks for columns itself is as wide
as any orthogonal block container, by its own intrinsic sizes (§17).

**Quirks mode's block quirks** (the Quirks Mode Standard §3.5 to §3.7) are
applied when the context's document mode is quirks. Limited-quirks mode has no
block quirk; the line height quirks are inline layout's, in both modes (below).
Finding the html and
body elements needs the tree's `html_name`, so a quirks-mode context over a
tree without it is refused when it is made.

- **The percentage height calculation quirk** (§3.5) applies to an element
  whose `height` is a percentage. Its containing block, for that, is the
  nearest ancestor that is not a block container with an `auto` height, or the
  initial containing block. A space carries that walk in its block percentage
  basis: a block box whose computed height is `auto` passes its own basis on
  instead of an indefinite one. The html and body elements, where they are
  filled (below), pass on the filled content box instead, so their margins,
  borders and padding come off the initial containing block's height. The text
  does not say so; Chromium, Firefox and web-platform-tests agree on it
  (whatwg/quirks issue 28). Its `min-height` and `max-height` are not
  walked, because the text names only `height`. Firefox resolves them so, and
  Chromium extends the quirk to them.
- **The html element fills the initial containing block** (§3.6) when it is
  the root and its computed height is `auto`: its border box is the larger of
  the initial containing block's block size less its block margins and its
  normal border box after `min-height` and `max-height`. A `max-height` does not
  cap the fill, because the text takes the larger of the two after the normal
  size is found. Chromium caps it; Firefox has no fill quirk.
- **The body element fills the html element** (§3.7): the first `body` child of
  an html root, with an `auto` height, gets the larger of the html element's
  content box less the body's own used block margins and its normal border box.
  Chromium subtracts the margin that collapses through the body's end instead,
  which the text does not say. The html element's content box is offered to the
  body as the space's available block size, and only to it. That content box
  is the html element's filled size (the initial containing block less its
  block margins), not a size that holds the body. Read the other way the two
  steps have no answer: the html element is at least the body's border box and
  margins, so each body size would make the html element larger and the body
  larger again, without end. (Re-read at step 3.9e2 against the pinned text.) A margin that
  collapses through the end of a filled box still does, since its computed
  height is `auto`.
- **A flex or grid container that fills** is laid out in the filled size, as in
  a `min-height` that no `max-height` takes from: its items stretch, flex and
  pack in it, and take percentages of it. Chromium does so but for a column's
  main axis, where it takes the percentages and neither flexes nor packs, and
  the text of Flexbox 9.5 and 9.7 reads the used size in both.
- The body fill's condition reads only what is built. A positioned or floated
  body does not fill, nor does one with a `column-span` other than `none`, which
  the quirk excepts by name.

The HTML Standard's margin collapsing quirks are markup's: its quirks sheet and
`substantial_siblings` decide the margins, and layout sees computed values.
Those depend on sibling text, so a text edit rebuilds the box tree (below) and
a style version that moves is never missed.

The block mode's dependency report names what it read: the fixed inline size,
both percentage bases exactly, the available block size exactly when a fill or
a quirks-mode height read it, and the flow; a flex item's also the fixed block
size, the `flex_block` mode its container asks for (§14) and its
`baseline_shim`, and a grid container's whether its parent found its inline size
from its content (`content_inline`). The initial
containing block's reads the environment.

**Inline formatting contexts** (step 3.3a; CSS 2 §9.2.1.1, §9.2.2.1, §9.4.2,
§10.6.1, §10.8; CSS Inline 3; CSS Text 3). A block container whose in-flow
children are all inline-level holds one inline formatting context. One that
has both block-level and inline-level children wraps each run of inline-level
content in an anonymous block box (no node, the container's style, zero
margins, borders and padding, its inline size the container's content box's),
so that every block container holds either block-level boxes or one inline
formatting context. Whether a container has block-level content is found
before its children are generated, through `contents` elements, inline boxes
and pseudo-elements. A block inside an inline box splits it: the inline box
(and every inline box it is inside, up to the container) becomes one box
before the block and one after it, each in its own anonymous block, all with
the element as their node; under `box-decoration-break: slice` the start edges
are drawn on the first part and the end edges on the last. A run of white
space that collapses generates nothing between block-level boxes or before
any inline content of its container, so it makes no anonymous block (§9.2.1.1).

The inline-level boxes are text runs (a text node, under its parent element's
style), inline boxes (`display: inline` elements and `::before`/`::after`),
and the text of a `contents` pseudo-element. The paragraph layout-inline sets
is built from them in tree order: each text run and each inline pseudo-element's
text is a span in its own computed style, and an inline box with no content is
a box over an empty range of the text. Every inline property is passed through as computed:
`font-family`, `font-weight`, `font-width` and `font-style` become the query the
caller's font table answers (a generic family by its keyword), `font-size`,
`line-height` (`normal`, a number or a length), `letter-spacing` and
`word-spacing` (lengths; a percentage, alone or in a calculation, is of the
box's used font size, CSS Text 4, resolved by layout, so an inherited one is
of each box's own size), `white-space-collapse` and `text-wrap-mode` (the
paragraph's white space: each of the six collapse values, with either wrap
mode), and, on the container, `text-align`,
`text-align-last` (with `justify`), `text-indent` (with `hanging` and
`each-line`, a percentage of the content box) and `direction`. markup
computes `match-parent` (to the parent's value, `start` and `end` made `left`
and `right` by the parent's direction) and `justify-all` (`justify` on both
longhands), so layout reads keywords. A computed value markup's grammar and
computation cannot hold (a `line-height` that is not `normal`, a number or a
length; a `baseline-shift` that is not a keyword or a length-percentage; a
`white-space-collapse` or `text-wrap-mode` that is not one of its keywords; a
`text-indent` without a length-percentage; a `text-align-all` or
`text-align-last` that is not one of its keywords, or a string for the first,
which is `right` but in a table's cell: §15)
is `GLAY_ERR_INTERNAL`, not a refusal. The content box's inline size is the
line width; layout breaks no line and measures no advance itself.

Text in a `display: contents` element is set in the element's style (CSS
Display 3, 2.5: what is in it inherits from it, its text included), and is
directly in the inline box the element is in. Layout-inline takes white space
per inline box, so an element whose `white-space-collapse` or `text-wrap-mode`
is other than what it is in is given a box of its own in layout-inline's tree:
no edges, no strut (`no_strut`), no shift and no `unicode-bidi` of its own, the
style of the box it is in otherwise, round only what it holds (its extent is
found from the element tree, since layout's box tree keeps no box for it). One
whose pair is the same is not. A break between two characters is then allowed
by their nearest common ancestor's `text-wrap-mode`, as CSS Text 3 (5.1) has
it, and a br in one is a segment break under its white space. Line heights are
not the element's: the glyphs directly in an inline box are placed by that
box's layout bounds (CSS Inline 3, 4.6). Where the box's `line-height` is not
`normal` its bounds come from its own first available font alone ("ignoring
glyphs from other fonts"), so the text of a `display: contents` element in it is
given to layout-inline with `box_bounds`: it adds nothing to the line's height
beyond what the box it is in does, whatever its font. Under `line-height:
normal` the box's bounds take in the glyphs in it, and the text counts its own.
The pinned browsers differ here (the corpus's `contents-white-space` and
`contents-font-line-height`): Firefox lays the text out on the box's line
height, as the text says; Chromium counts the text's own (an 80px line where the
box's lines are 20px) but not a br's.

A `font-size` of zero is passed through as it is: its text takes no room and
its content area has no height, so with `line-height: normal` or a number its
line is 0 tall and with a length the whole length is leading (§10.8.1), and
what is a share of the size (a spacing percentage) is 0. A length that `font-size`, `line-height`, `letter-spacing`,
`word-spacing`, `text-indent` or a `vertical-align` shift gives past the range
of §2 (an infinity, `calc(infinity * 1px)`, or a finite length such as 1e30px)
is saturated to +/- (2^25 - 1/64) px before it is passed on, as is a used
line height (a number times the size) past it, and the block container's
fragment, its lines and its inline boxes carry the `clamped` flag. A length in
the range is passed unrounded. layout-inline holds lengths within 2^30 steps
of its paragraph's grid (at most 1/1024 of the smallest em), which for Ahem at
20px is about 10.7 million px: a saturated length beyond that, or any length
beyond it, fails the layout with `GLAY_ERR_LIMIT`, its field `layout-inline`,
rather than being clamped further. An inline object's size and
`text-indent` are the exceptions: each is shortened to what the grid holds
(`text-indent: -1000000em` hides a line's text, wherever past the range it is
put), the indent layout-inline used is what every sum here takes
(`glayinline_paragraph_text_indent()`), and the fragment is flagged.

**Font-relative lengths** (CSS Values 4 §6.1.1). markup computes `ex`, `ch`,
`cap`, `ic` and `lh` (and `rex`, `rch`, `rcap`, `ric`, `rlh`) through two
callbacks of its environment, and where one is absent or declines it uses
what the section says to assume (0.5em for `ex`, 0.5em or upright 1em for
`ch`, 1em for `ic`, the ascent for `cap`) and marks every value made from the
assumption. `font_metrics.h` answers those callbacks from the caller's font
table, the one text is set in, asking it once per distinct query as inline
layout does, and for the face inline layout would ask for (the query's
`font-style` keyword: `italic`, and `oblique` with its angle where it has
one): `ex` and `cap` are the first face's `OS/2` `sxHeight` and `sCapHeight`
(version 2 and later, nonzero), at its variation through `MVAR`'s `xhgt` and
`cpht`; `ch` and `ic` the advance of U+0030 and U+6C34 in the first listed
face that maps it; `lh` of `normal` the first face's ascent, descent and line
gap, as inline layout's own `normal`. The advance is the horizontal one unless
the glyph is set upright, which in `vertical-rl` and `vertical-lr` U+6C34 is
under `text-orientation: mixed` and `upright` and "0" under `upright` (the
section: "the used advance measure", and css-writing-modes-4 for which glyphs
stand upright; the sideways writing modes and `sideways` rotate both). An
upright glyph's advance is the one inline layout sets it with, shaped top to
bottom: `vmtx`, or for a face without it the height of the face's line. Where
`cap` has no height, markup asks for the ascent, which is answered: the
section's own value ("the font's ascent must be used"), which markup does not
mark. Where the first face has no `sxHeight` (or `sCapHeight`), the height is
measured from a glyph at the face's variation: the top of its "x" (its "H" for
`cap`), the letters both browsers measure. A face without an "x" is measured by
the heuristic the section gives, the top of the bounding box of "o" less how far
the glyph extends below the baseline. The number is layout-inline's
(`glayinline_face_height()`), the one `vertical-align: middle` and
`font-size-adjust` have there: in both browsers `middle` is half an `ex` for
every face, whatever stands in for a metric it lacks.

All of them are read at the size the face is set at, which `font-size-adjust`
changes and the computed `font-size` (and so `em`) does not have: the query
carries the property, and the size is `glayinline_face_size()`, the one text is
set at, of the face that the metric is from. `ex`, `cap`, `ch`, `ic` and `lh` of
`normal` follow it in both browsers (Chromium 159, Firefox 162), as does the line
itself, and so does the 0.5em assumed for `ex`; the 1em assumed for `ic` does
not. For the assumed `ch` the browsers differ (Chromium's follows, Firefox has
another font's "0"), so it stays the specification's half em. `size-adjust` of an
`@font-face` rule has no effect of its own under a number of `font-size-adjust`.
For `rlh` of `normal` Firefox has the height before the adjustment; it is the
root's `lh` here, as in Chromium and in the specification.

A face that was matched and has none of these is answered too, with the value
the section says to assume where a metric is "impossible or impractical to
determine": `ex` is 0.5em where there is no letter to measure, or its outline is
empty or cannot be read; `ch` is 0.5em where no listed face maps "0", or 1em
where it would be set upright; and `ic` is 1em where none maps U+6C34. They are
what the specification makes of that font, as the ascent is for `cap`, so they
are not declined and nothing is marked. (Chromium has the ascent for such an
`ex`, and Firefox 0.5em; for `ch` Chromium has these values, and Firefox the "0"
of a font of the system. Both have 1em for `ic`.) A query whose font matches no
face, or that names no family, declines. Memory running out while reading the
outline or shaping is a failure, kept as the table's are, and a context given
the object (`font_metrics` in the options) fails its layout with it.

The context refuses a style that holds a marked value
(`gmark_css_computed_assumed_any()`), with or without the object: `ex units
without the font's metric` (step `-`: no face was matched, or no object was
given, and both are the caller's), one refusal per unit marked, and `rex units
without the font's metric` for a root form. markup's mark follows the value, so
an element that inherits an assumed length, or reads one through a custom
property or an animation, is refused too, and a style that stops using the unit
after a change is no longer refused. `font-size: math` is answered from the
first face's OpenType `MATH` table (`scriptPercentScaleDown` and
`scriptScriptPercentScaleDown`, MathML Core's "The math-depth property"): a
face without one is an answer, each level scaling by 0.71, and a table the font
library cannot read, or no object, leaves markup's assumption and its mark,
refused as `font-size: math without the font's MATH constants` (`-`). A
condition is no part of a style, so its assumption is reported beside it
instead. A `@container` query that measures in one of these units under a
declined metric is refused on the element whose style read it (markup's
container-read report). A media query (`@media`, `@import`, `@when`) decides
which rules apply to every element, so one that rests on an assumed metric of
the initial font (the styled tree's `media_assumed`, markup's
`gmark_css_rule_index_media_assumed()`) is refused at the root element at every
layout, as `a media query with ex units without the initial font's metric` and
so on (`-`: the caller's media environment answers the initial font's metrics,
`GMARK_CSS_Media_Environment::font_metric` and `normal_line_height`).

**Inline boxes.** A paragraph's inline boxes are given to layout-inline as a
tree (`GLAYINLINE_InlineBox`): each box names its parent box, the range of the
paragraph's text it holds, its own text style (font, size, line height,
`vertical-align` and language), its inline-start margin, border and padding
(`edge_start`), its inline-end ones (`edge_end`), whether
`box-decoration-break: clone` puts both on every line it is on, and its used
`direction`, which names the side each edge is on (CSS 2 §8.6); its margins and
padding are read against that direction too. layout-inline
counts each box's strut on every line that holds its content, whether or not
the box has text of its own there, and takes each box's `vertical-align`
against its parent box, so shifts nest (CSS 2 §10.8.1, CSS Inline 3 §4); a span
and an object take their alignment against the box they are in. The edges go
through the length unit, so they are whole 1/64 px. Every inline box but an
initial letter is in the tree, in quirks and limited-quirks mode too, where
one the line height calculation quirk sets aside (below) is there with its
strut not counted. An inline box with no content is a box over an empty range
at its place in the text, which layout-inline keeps on the line that place is
on, with its strut (unless the quirk sets it aside) and its edges; where a line
may wrap at that place it is on the line before, unless a box starting at the
following text holds it, as Chromium sets it. A box that holds only white space
which collapses away (`XX <span> </span>YYY`) is one with no content, on the
line before the wrap as in both pinned browsers.

layout-inline does not keep them so. It holds every length on its paragraph's
own grid (its `documentation/design.md` §3 and
`glayinline_paragraph_resolution()`): a length goes in as *n* =
round-half-away(*v* × *s*) and comes out as *n* / *s*, where *s* follows the
first span's face and size, so the step need not be a power of two. Ahem at 20px
has a step of 1/100 px: a padding of 5% of 1196px, 59.796875 px as a length,
comes back on the line as 59.8. That is layout-inline's documented behaviour,
not a defect. Each line names the pieces of each box on it
(`GLAYINLINE_Line::boxes`, a `GLAYINLINE_BoxPiece` each): where a piece starts
and how long it is, both including the edges drawn on it, and whether its start
and end edges are drawn there. A box's fragment on a line is each piece less
the margin of each edge drawn on it, on the side the box's direction names.
A segment break the paragraph keeps has no advance in its glyph, its run or
the piece that holds it (CSS Text 3, 4.1.2: it ends its line and is nothing
else), as layout-inline reports it.

A box whose content bidi reordering splits apart on a line (CSS 2 §9.10) is
divided as it would be on an infinitely long line: CSS Writing Modes 4,
2.4.5.1 counts such a box split wherever the reordering splits it, even where
its parts end up side by side on a shorter line, and layout-inline gives each
part a piece of its own. CSS Break 3, 5.4 asks `box-decoration-break` to apply
at each such break, and layout-inline draws the edges so: under `slice` the
start edge on the part that holds the box's first content and the end edge on
the part that holds its last, under `clone` both edges on every part.
The sizes that come back, on the grid, are
converted once by §2's rules, and the places along the line of atomic inlines, inline
boxes and static positions, and the lengths of inline boxes, to the nearest 1/64 px (`glay__inline_position()`): a sum
of whole 1/64 px is a little over or under itself on the grid, and rounded up as a
size is it would be 1/64 px too far from the line's start, to the left where the
line is right-to-left. Both pinned browsers have it exact. Atomic inlines themselves are
exact in layout-inline, however many stand on a line, so a row of them fits a room of
its own length and wraps in one that is 1/64 px shorter, as in Firefox and as CSS 2,
9.4.2 has it; Chromium keeps a line that is 1/64 px too long (the corpus's
`atomic-rows`). A line fits a room it is longer than by less than 1/64 px
(`GLAYINLINE_ParagraphOptions::fit_tolerance`): a width of `15ch` is cut to whole 1/64 px and the text of fifteen
zeros is not, and both browsers keep them on one line. The room is not made wider, so nothing is aligned by it.
Tab stops are counted from the content edge of the block container on the line's start side, past a float, an
initial letter or an indent (`tabs_from_container`, CSS Text 3 §4.1.2). A carriage return in the text (from a
character reference; the parser makes any other a line feed) is a space, as CSS Text 3 §4.1 says and Chromium has it
where white space collapses. So the geometry is within 1/64 px of the exact
lengths
(`Edges.PercentageEdgesAtSeveralWidthsAreLaidOut`, 1% to 20% at six viewport
widths). The block-axis margins
of an inline box do nothing (§10.6.1); its block-axis border and padding
extend its fragment beyond its content area without moving the line.

**Forced line breaks.** The HTML Standard's rendering section gives `br`
`display-outside: newline` and maps `br[clear]` to `clear`. An inline `br`
is a forced line break: no box of its own in the fragment tree, and in its
paragraph U+2029 in the style of the box it is in. layout-inline breaks a line
there under every `white-space-collapse`, those that drop a segment break or
make it a space too, and leaves the paragraph's other segment breaks to what
`collapse` makes of them (CSS Text 3 §4.1.3: removed between two East Asian
wide characters). U+2029 is of bidi class B, so a `br` ends its bidi paragraph
(CSS Writing Modes 4 §2.4, "forced paragraph break"): under `unicode-bidi:
plaintext` the text after it finds its own direction. The spaces before and
after the break are removed as at any line's end and start. Two `br`s make an
empty line between them. A `br` at the end of a block makes no line after it,
and a `br` alone makes one line. `nowrap` keeps its break. A `br`'s own font,
margins, borders and padding take no part in its line, in either axis; both
pinned browsers agree. The HTML Standard's rendering section gives `br`
`display-outside: newline`, a forced break that is no box, so any inline-level
display (`inline-block`, `run-in`, `inline list-item`, `inline flow-root`)
breaks as `inline` does, which both browsers do. `display: block` makes it an
empty block box. Under `display: none` it breaks nothing. `clear` is under
"Floats in text".

The edges of an inline box round a forced break are layout-inline's, on the
lines both pinned browsers draw them: a start edge before a `br` or a kept
segment break its content begins with is on the break's line, after the text
before it, and an end edge after the last break it ends with is on that break's
line. A box holding only forced breaks is a box like any other.

An atomic inline or an empty inline box directly before a forced break in a
right-to-left paragraph is placed with the text before it, as both pinned
browsers place it (`Tree.NestedInlineBoxesAreLaidOutAsBothBrowsersDo`, r5 and
e15).

**Font metrics on device pixels.** A font's ascent, descent and line gap are the
metrics "for the given font at its given size" (CSS Inline 3, 3.2.1), and no
text says to what precision: "the exact supported precision of numeric values,
and how they are rounded to match that precision, is generally
implementation-defined" (CSS Values 4, 5). Chromium 156 and 159 and Firefox 158
and 162 have the ascent and the descent on whole device pixels at every font
size, zoom and device pixel ratio, so layout does: each of the three at its
nearest device pixel, halves up, of the size after zoom. That is Chromium's
rule. Firefox's is the same for metrics given by an `@font-face` override or by
a face that asks for its OS/2 metrics; for the others it takes the next whole
pixel up, and it leaves the line gap exact. The leading of a line is shared out
as Chromium shares it, the whole device pixels at or below half of it over the
text and the rest under it, a negative one too, where Firefox halves it exactly.
A central baseline synthesized from the two (CSS Inline 3, Appendix A) is at the
whole pixel at or below the middle, as in Chromium. The x-height, the cap height
and a BASE table's baselines are not rounded. layout-inline rounds
(`GLAYINLINE_TextStyle::metrics_step`), and what layout measures itself goes
through the same function (`glay__font_line()`): line heights of `normal`,
markers, leaders, initial letters and ruby. The `lh` unit and the `cap` unit's
fallback are answered from the same metrics, at the size before zoom, which is
the only one a computed value has.

**Line heights** (§10.8.1). A used line height is a whole number of 1/64 px, so
the lines of a block stand as far apart as they are high. A length, which a
percentage or an `em` computes to, goes to the nearest unit, a half up. A number
multiplies the font size taken to the nearest unit, and the product is rounded
down (layout-inline's `GLAYINLINE_LineHeight.step`, so that a line `text-fit`
scales follows the same rule). The text leaves the precision open. This is
Chromium's in every one of 234 heights measured at ratios of 1 and 1.5, and in
every writing mode; Firefox keeps units of its own.

Each line starts from the strut: a zero-width
inline box in the container's first available font and line height, which
layout-inline makes from the container's style. An inline box's content area
is its font's ascent and descent at its size (§10.6.1), and its layout bounds
add half of the leading (its used `line-height` less the content area) above
and below ("Font metrics on device pixels", above, for its rounding), which
layout-inline applies to its text. `line-height: normal` is
the ascent, descent and line gap metrics (CSS Inline 3 §5.3). `vertical-align`
is read as markup computes it, into `alignment-baseline` and `baseline-shift`,
and both apply, the shift after the alignment (`vertical-align: text-top 5px`
aligns the text top and then raises it 5px): a baseline (`alphabetic`,
`ideographic`, `central`, `mathematical`, `hanging`, and `text-before-edge` and
`text-after-edge` as the legacy names of `text-top` and `text-bottom`, CSS
Inline 3 §4.2.2), `text-top`, `text-bottom` and `middle`, and a shift by a length, a percentage of
the box's own line height, or `sub` and `super`, given to layout-inline as
lengths. CSS Inline 3, 4.2 lets those two be of the parent's font metrics or a
fifth and a third of its font size, "appropriate"; no browser reads the font,
Firefox takes 0.2 and 0.34 of the size, and Chromium a fifth and a third and one
device px more, whatever `zoom` and the device pixel ratio are, with the size to
the nearest 1/64 px and the share of it down to one, which is taken here. A
box's alignment is against its parent inline box, so a box inside a shifted one
is shifted with it, and `top` and `bottom` make a box an anchor whose content
aligns within it. `dominant-baseline` is passed for the paragraph and for each
box (§4.1): each box is aligned by its baseline of its parent's dominant kind,
or of the kind `alignment-baseline` names, on its parent's baseline of the same
kind, from the font's BASE table or the synthesis of Appendix A.2. Each inline
box's place on a line is layout-inline's piece of it, its dominant baseline with
its ascent and descent about it, whatever moved it: a box inside a shifted one
too, whatever its own alignment. A block container exports one baseline of each
of its first and last baseline sets (CSS Align 3, 9.1): its alphabetic one, or
its central one in a column of mixed or upright text, wherever its dominant
baseline puts the line's, with the style of the root inline box of the line that
generated the set, whose face and dominant baseline give the set's other
baselines (CSS Inline 3, 3.3). An atomic inline is aligned by its baseline of the
kind its parent's dominant baseline or its `alignment-baseline` names: one with
a set generated from a line box has it that far from the exported one, in that
line's face; a scroll container's legacy last set has every baseline at its
block-end margin edge, as a replaced element's own baseline is every one of its;
and one with no set in the line's axis (no line, an orthogonal box, a replaced
element) has them synthesized from its margin box (Appendix A.3). A named
alignment is given to layout-inline as the parent's dominant baseline raised by
how far the parent's baseline of that kind is above it. Each of these heights is
layout-inline's own reading of a face (its BASE table, else Appendix A.2's
stand-ins), read from a one-character paragraph laid out in that face with that
dominant baseline, not computed again in layout. `vertical-align: center` puts
the middle of what it moves on the middle of the line box.

**The line height quirks** (steps 3.3e and 3.9f; the Quirks Mode Standard
§3.3 and §3.4, pinned with the other texts, §11). The text applies both quirks
in quirks and limited-quirks mode, and so do Chromium and Firefox, measured
with the same cases in each (`line-quirks-*` and `line-quirks-limited-*` in the
corpus). Both are laid out in rows and in columns alike:

- **Blocks ignore line-height.** A line box has no strut: its height comes
  only from what is on it. A line that holds only an atomic inline is the
  atomic inline's height; text directly in the block container still has the
  container's line height, because it is the container's text. layout-inline's
  `strut` option is turned off for the paragraph.
- **The line height calculation.** An inline box with no inline-axis border
  or padding and no text of its own on a line contributes nothing to that
  line's height: the text says it acts "as if the box had a 'line-height' of
  zero", read as nothing at all, as Chromium has it (a line height of zero
  alone would leave a point half the ascent less the descent above the
  baseline). In a vertical writing mode the inline-axis border and padding are
  the top and bottom ones, as the text names them. Its margins are not among the
  text's conditions ("the 'border-right-width', 'border-left-width',
  'padding-right' and 'padding-left' properties have a used value of zero", in
  a horizontal writing mode), so a box with an inline margin takes the quirk
  too. Before step 3.9e2 a margin kept it off (the text's source notes that
  Gecko's rule names margins too; neither pinned browser was measured on it).
  An inline box split across lines is one box on each (CSS 2 §9.4.2), so the
  text's "contains no text" is read per line. Such a box is one of
  layout-inline's boxes with its strut not counted (`no_strut`, step 3.9f): its
  shift, its `unicode-bidi`, its white space and the metrics its children are
  aligned against (`text-top`, `middle` and the rest name the parent's) are its
  own, its margins take their room, and on a line where it holds text of its
  own that text, set in its style, counts all its strut would. An empty one
  makes the struts of the boxes it is in count on its line, as their content.
  Its fragment is its content area as §10.6.1 gives it, from its baseline
  (Chromium's; Firefox gives it no height). One that holds only other
  inline boxes or an atomic inline is not given its own line height, and the
  nested box or the atomic inline alone decides the line.

  Keeping a set-aside box in the tree, with `no_strut`, is the decision of step
  3.9f. Making it an object of no line height instead (layout-inline's
  `no_line_height`) would leave its content's struts and
  alignments with nothing to go by, and an empty one could not make an
  enclosing bordered or padded box's strut count. Before 3.9f an empty box was
  such an object, or nothing, and two answers came out wrong without a refusal:
  an empty box with only an inline margin was a point on the baseline that
  counted beside a raised atomic inline (a 10px inline-block raised 30px, then
  `<span style="margin-left: 5px"></span>`: a 40px line, not 10px), and the
  text in a set-aside box was aligned against the metrics of the box it is in
  (`X<span style="font-size: 40px; line-height: 40px"><span
  style="vertical-align: text-top; font-size: 10px">Y</span></span>` in a 20px
  Ahem block of 50px lines: a 50px line, not 51px). Each has a unit test.
- **Only what stays on a line counts.** Collapsible white space removed at a
  line's start or end, before a forced break included, or removed by
  collapsing inside a line, adds nothing to its height
  (`removed_space_no_height`): `<img> ` in a table cell is the image's
  height. A space that stays is text of the box it is in, whose line height
  then counts. The text's note on Firefox keeping a line's last space is
  commented out of it, and is not followed.
- **A `<br>` counts where it is alone.** The text says nothing of a `<br>`.
  Here it is text of its own style, which counts only where the box it is
  directly in holds nothing else on the line that does
  (`lone_break_height`): `X<br style="line-height: 80px">` is a line of the
  text's height, as in both browsers, and `<br style="line-height: 0">` alone
  on a line leaves it no height, as in Chromium and the tests of
  web-platform-tests. Firefox gives that line the block's line height.

A space that collapsing removes anywhere on a line adds nothing either: `X
<span style="line-height:80px"> </span><img>` in a block of `line-height: 20px`
is a 20px line.

The probes the two browsers disagree on are not in the corpus: an empty inline
box with only block-axis padding or margin (Chromium sets it aside, Firefox
counts it), an empty inline box beside a shifted one (Chromium 10px, Firefox
30px), and an empty inline box with only an inline-axis margin (laid out as the
text reads, above; unit tests only).

**Dictionary line breaking** (step 3.3e; UAX #14, class `SA`). Thai, Lao, Khmer
and Myanmar have no spaces between words; a line may break only between words,
which takes a dictionary. The context makes one word-list segmenter
(unicode's `guni_sa_dictionary`) the first time a paragraph holds a character
of class `SA`, passes its provider to every paragraph after, and frees it with
the context. It is not shared between threads, and neither is the context. A
context's statistics count the segmenters it made
(`GLAY_ContextStats::sa_dictionaries`). The caller can give its own callback
instead (`GLAY_ContextOptions::sa_break_at` and `sa_break_user`), asked about
each position inside each run of such characters, and then no segmenter is
made. The segmenter allocates through the context's allocator, and unicode
answers "no break" when memory runs out inside it, so the context watches its
allocations: a paragraph during which one failed fails the layout with
`GLAY_ERR_OOM`, never laying out a paragraph without its breaks.

**The text properties** (step 3.3f; CSS Fonts 4, CSS Text 4 and 5, CSS Text
Decoration 4, CSS Inline 3). `src/flow/text.c` maps markup's computed values to
layout-inline's span and paragraph fields, by property name, so a property the
registry lacks reads as its initial value:

- Per span: the font features (`font-kerning`, whose `normal` takes a face's
  proportional widths for full-width glyphs with it and whose `auto` does not
  kern Han, kana and Hangul, every `font-variant-*` keyword,
  the feature indices `font-variant-alternates`' functions name, then
  `font-feature-settings`, applied last as CSS Fonts 4 §7.2 orders them;
  a nonzero `letter-spacing` turns the optional ligatures off), the variation
  coordinates (`font-optical-sizing: auto` sets `opsz` to the size in CSS px,
  whatever the device pixel ratio, then
  `font-variation-settings`, over the place the match gives the face on its axes,
  normalized as one where `GLAY_FontMatch::axes` says it. An `opsz` that the
  face's `@font-face` rule sets, `optical_size_set`, is left by automatic sizing:
  the specification orders the sizing after the rule, and both browsers do not),
  `font-variant-caps` and `-position` with `font-synthesis-*`,
  `font-size-adjust`, `font-language-override` or else the language system the
  content language maps to, `text-transform` with the language's case mapping
  (Turkish and Azerbaijani, Lithuanian), `text-combine-upright` (no effect in
  horizontal text), `text-autospace` and `text-spacing-trim`,
  `font-variant-emoji`, `hyphenate-character`, `word-space-transform`,
  `line-padding` and `line-fit-edge`. layout-inline chooses among a span's faces
  by its emoji presentation, and for a character none of them has in that
  presentation asks layout for a face: the fonts table's `presentation`
  callback; without one, for an emoji presentation, the faces the table's
  `match` gives the generic family `emoji`; else the fallback provider's face
  where it is of that presentation (color glyphs, or none). A `hyphenate-character` string longer than the 8
  characters layout-inline takes is cut to the longest start of whole grapheme
  clusters within 8 (CSS Text 4: the UA "may truncate the used value" but "must
  not truncate only part of a typographic character unit"), which is empty when
  the first cluster is longer. `text-transform: math-auto` (MathML Core) acts
  on a text node of a single character: a span is given it only where it is all
  of such a node, and not for a pseudo-element's text, for what an element
  shows in place of its content, or for one character of a longer node that a
  ::first-letter or a block overflow ellipsis sets apart.
- Per inline box, and for the paragraph from the style of its root inline box
  (the block container's, or its `::first-line`'s on the first line):
  `line-break`, `word-break` (with `keep-hangul`, `auto-phrase`, and `manual`, under which no
  word-list segmenter is made), `overflow-wrap`, `hyphens` and
  `hyphenate-limit-chars`, `text-justify` (`ruby`; `no-compress`, which asks
  nothing of layout-inline, whose justification never reduces spacing, is the
  value beside it or `auto` alone), `tab-size` (a number of the block
  container's space advances with its letter- and word-spacing, or a length,
  saturated at layout's largest) and `hanging-punctuation`. A box whose values
  are its parent's takes its parent's; a `display: contents` element whose
  values differ is a box of its own, as for white space. `first` and `last` of
  `hanging-punctuation` are the first and last formatted lines of the block
  container: an anonymous block box that comes after a sibling of the element
  is told so (as for `text-indent`), and one that a sibling with a line, or a
  block, follows is told that too, so that neither hangs a mark in the middle
  of the element (CSS Text 3, 8.2; CSS Pseudo-Elements 4, 2.1.1). Neither
  pinned browser hangs anything, so this follows the text.
- `text-group-align`, a block container's and not inherited: the line boxes of
  its block formatting context, its descendants' included, are each padded by
  the shortest room left on any of them (before alignment; 0 where one
  overflows), and `text-align` works in the rest. The box is laid out once to
  find that room and again with it; line breaking does not change. A box that
  begins a formatting context of its own is skipped, and a descendant with its
  own `text-group-align` groups its lines itself, the outer box still counting
  their room.
- The block container's alone: `text-wrap-style`, `hyphenate-limit-zone`,
  `-lines` and `-last` (CSS Text 4, 6.4), which an inline box's value does
  nothing to (see "Hyphenation").
- Breaking and white space: `wrap-before` and `wrap-after` (on inline boxes and
  atomic inlines), `wrap-inside` (on inline boxes), and `white-space-trim`: an
  inline box's own, an inline block's `discard-before` and `discard-after`
  (given to layout-inline as a box round its object alone), and for a block
  container `discard-inner` at the start of
  the paragraph that begins it and the end of the one that ends it (its
  `discard-before` and `discard-after` are outside it, where a block's edges
  leave no collapsible white space). `white-space` is a shorthand that resets
  `white-space-trim`.
- A `wbr` element (the HTML Standard's `display-outside: break-opportunity`) is
  no box but a U+200B in the box it is in, in its own style, which
  `word-space-transform` expands as it does one in the text.
- `inline-sizing: stretch`: the inline box's margin box fills its line box in
  the block axis, which the line box does not grow for.

**Emphasis marks** (CSS Text Decoration 4, 3) are annotations over each span of
text whose `text-emphasis-style` is not `none`, at half the span's size in its
faces, which layout-inline lays out as it does ruby, skipping the characters
its `text-emphasis-skip` names. They take room in the line
as ruby does (CSS Ruby 1, #line-height): a mark of height R over text whose
half-leading is h fits while R is at most 2h, standing in the previous line's
half-leading too, and past that the line grows by R - 2h, as Firefox lays it
out. layout-inline does the same, standing the mark in both half-leadings,
the line's own on the mark's side and the previous line's. Past 2h the
specification adds the leading so that three such lines would not overlap,
on "the appropriate side(s)"; layout-inline adds R - 2h on the mark's side,
a negative h (a line height below the content area) included, and layout lays
that out. Where h is 0 the line grows by R.

**Ruby** (step 3.3h; CSS Ruby 1). A ruby container is an inline box, and so is
each internal ruby box. markup's sheet has the HTML Standard's rendering rules:
`ruby` is `display: ruby`, `rt` is `ruby-text` and `rp` is `none`; `rb` and
`rtc` have no rule there and are inline boxes, as in Chromium. markup's CSS
modules sheet adds CSS Ruby 1's Appendix A.1, which the corpus driver
registers. An in-flow block-level box inside a ruby box is inlinified (2.2
step 1, recursively through inline boxes as CSS Display 3 §2.7 has it): markup
computes it an `inline-block`, so one that reaches layout block-level is an
internal error. Box generation inlinifies what markup cannot, here and in a
run-in: a form control or a fieldset whose `display` is a part of a table
(inlinification leaves a layout-internal display alone, but these make a block
container whatever part they name), a marker group and scroll buttons, which
go beside their scroll container and not in it, and a frameset, which is an atomic
inline there.

A float inside a ruby box takes no part in the ruby. Floats "are trapped by the ruby container's containing
block, not any of the ruby box types" (CSS Ruby 1, 2.1), so it is one of the floats of the paragraph the ruby is in: it goes to
the edge of the block container, and the ruby is made of what is left. Its anchor is where it stands in a base, or for
one in an annotation where the next base begins (the end of the ruby after the last), since the
base comes before its annotation in the document. An atomic inline in either keeps its own floats. Firefox does
so, but takes an annotation's floats before its base's; Chromium keeps the float in the base or annotation.

An annotation of font size 0 (`rt { font-size: 0 }`, or emphasis marks on text
of size 0) is given to layout-inline as any other is: it takes no room of its
own and draws nothing, and what its content takes all the same (its
letter-spacing, a line height given as a length, edges, a child of a size of its
own) it takes. An annotation whose edges are past its paragraph's grid range (a
padding of millions of pixels) fails with `GLAY_ERR_LIMIT`.

A ruby whose outer display type is not `inline` (`block ruby`, `run-in ruby`,
and a floated or positioned ruby, which computes to `block ruby`) "generates two
boxes: a principal box of the required outer display type type, and an
inline-level ruby container. All properties specified on the element apply to
the principal box (and if inheritable, inherit to the ruby container box)"
(2.1.2). The principal box is a block box or a run-in of the element, and the
ruby container is anonymous: its children are the principal box's (which markup
inlinifies), and what it inherits is the principal box's style, which is what
layout reads for it. The plan of a principal box's ruby (`glay__ruby_plan()` with
no container and its first child) takes every child, as a ruby container's
does; box generation checks it, and the inline layout lays it out, as any
other ruby, or the children as the inline boxes they are where it is refused.
Firefox lays a block ruby out so (`ruby-block`); Chromium sets the annotation in
the line over nothing.

The ruby container and its internal boxes are isolates (3.5: `normal` and
`embed` compute to `isolate`; below). In a paragraph that is not
bidirectional (no right-to-left block container or inline box, and no
character the bidirectional algorithm reorders by: a right-to-left or Arabic
letter, an Arabic number, or an explicit embedding, override or isolate) every
level is even and an isolate changes no order, so there layout gives them to
layout-inline as `normal`: layout-inline hangs an annotation over the text
beside its ruby (5.1, the UA's to decide under `auto`) only at the ruby's own
embedding level, and that overhang is kept where isolation would change
nothing else. In a bidirectional paragraph they are isolates and an annotation
hangs over nothing, which `auto` allows. A ruby
base or annotation is broken across lines only by a forced break in a base
(below), so its `text-wrap-mode` (the sheet's `nowrap`) is not compared with its
block container's. An annotation's
`text-justify` (the initial `auto`; markup's sheet has no `ruby` there) is read where `ruby-align` would spread it.

The anonymous boxes and the pairing (2.2, 2.3) are worked out when the inline
layout gathers its paragraph (`ruby.c`), as a plan over the boxes, and are not
added to the box tree, so an anonymous ruby box has no fragment. A run of
internal ruby boxes outside a ruby is wrapped in an anonymous ruby. In a ruby,
content that is not an internal ruby box is wrapped in an anonymous base, or in
an anonymous annotation inside an annotation container. A run of bases makes a
base container and a run of annotations an annotation container. White space
is discarded at the edges of the containers and between a base container and
its annotation containers. White space between bases and between segments is
kept as text. White space between two annotations of a level is
inter-annotation white space (2.2 step 6), paired (2.3.2) with the inter-base
white space between the bases its neighbors pair with or, where there is none,
with an anonymous empty base put between them: a column of its own, as wide as
the wider. It is one of layout-inline's annotations (`white_space`), in the
style of the level it is in, and it takes no room across the line: an
annotation container is sized "to contain exactly all of its ruby annotations'
margin boxes" ("Block-axis Interlinear Layout"), which it is not. A line break
in it is converted as any in an annotation is (2.2, "Suppress line breaks"), read
against the characters its neighbors end and begin with, so it is a space, or
nothing between two that a break is removed between. An annotation element
that holds white space alone, with annotations of its level on both sides, is
set the same way: it is in the middle of the level's line, so it is not
collapsed away. The anonymous empty white space of a column asks no room across
the line either. A `::before` or `::after` that is an annotation box holds its
own text. Each level
pairs its annotations with the segment's bases in order. An annotation past the
bases pairs with an anonymous empty base, which is an object of no advance
that is measured across the line as text of its ruby container would be
(`as_text`), so its annotation stands where one over a letter does. A level holding one anonymous
annotation spans the segment's bases, and so does an annotation container with
no in-flow content, which "is sized and positioned as if it contained a single
empty ruby annotation" (3.1.2) and is laid out as that.

An empty annotation spans its column as any annotation does ("Each ruby base
and ruby annotation is then sized to exactly span its column(s)"), takes no
room along the line, and takes its level across it. A hidden annotation (2.4:
`visibility: collapse`, and one whose text is its base's, which layout-inline
finds itself but where a ruby nested in either has an annotation: its text is
content of the base or annotation it is in, by which layout compares the two, as it does
where either holds an atomic inline, and two pictures without text are not the same) "has no impact on layout other than to separate adjacent
sequences of ruby annotation boxes": it takes no room along or across the line,
its base is laid out as plain text, and it has no fragment. Both pinned
browsers keep its level's room across the line, against that text; Chromium
does not hide either kind.

On the first formatted line a ruby is laid out in its boxes' styles there,
inherited from the `::first-line` (CSS Pseudo 4, 2.4), its annotations
included: their font, size and the rest are what they inherit through it, and
the ruby is checked in those styles as in its own.

Emphasis marks over text that has ruby are "placed outside the ruby" (CSS Text
Decoration 4, 3.6): a base's are set beyond its annotations on their side, and
the sheet's `rt { text-emphasis: none }` keeps them off the annotation.

The bases are the paragraph's text, in the ruby container's inline box and the
bases' own where they are elements. Each annotation is one of layout-inline's
annotations over its bases' bytes, and each annotation container a level, kept
in order. An annotation is set in its own style except for the line height,
which does not apply to it (3.3), so its track is its content area.
layout-inline sizes each column to its widest content. It places the base's
characters in the column, and the annotation's text over it, by `ruby-align`.
Every base and annotation spans its column (3.1.1): an annotation box is the
extent of its bases' runs, of its text and of the other annotations of the same
bases, and an annotation container box holds its annotations' boxes. Where an
annotation overhangs, layout-inline's runs stop short of it, and the piece of a
box that holds a whole base, or its first or last character, reaches the
annotation on that side (layout-inline widens it). A box that holds the bases
of more than one annotation, such as a ruby container over several columns, is
not widened there: layout takes a piece of it that starts or ends where the
first or last base's text does on to that annotation's end. A base is not broken
across lines (3.4.2 allows breaking inside a base and does not require it).

Annotations take room in the line as emphasis marks do (above): with R the
height of the annotations over and under together and h the ruby container's
half-leading, the line keeps its height while R is at most 2h and grows by
R - 2h past it (a negative h included), on the annotations' side.

- `ruby-position`: `over`, `under` and `alternate` (the first level over, the
  next under, and so on) are laid out. `inter-character` is `over` in vertical
  text (4.1). In horizontal text it makes inter-character annotations
  ("Inter-character Ruby Layout"), which layout-inline sets `vertical-rl` in a
  column of their own after their base, in the base level, as tall as the
  base's content box or their text, centered on it (from its top under
  `ruby-align: start`); the line grows to hold a longer one. Such an
  annotation's box is its column, as wide as the widest of what it holds. The
  ruby container and a base container hold the column, and a base and the boxes
  in it do not. Its annotation container coincides with the base container: its
  bases and their columns along the line,
  their content area across it. An interlinear level on the same base
  spans the base's column without the inter-character ones, and takes no room
  across the line from them. A ruby nested in an inter-character annotation is
  laid out in the annotation's column, in its writing mode: its ruby container,
  base container and bases over its base's runs down the column and across it
  the annotation's own content area, and its annotations beside their bases
  (on the column's over side, as `inter-character` is in vertical text). Their
  boxes are read along and across the annotation's text (`ann_axes()`), which
  for a column across a horizontal line is across and along the line. The
  annotation's own box is its column less its nested annotations' room.
- `ruby-overhang`: `auto` leaves whether, how much and when to overhang to the
  UA (5.1). Layout takes layout-inline's `GLAYINLINE_RUBY_OVERHANG_AUTO`, which
  hangs each side by at most half a character of the annotation or half the
  neighbor. It never hangs over a space, an object, annotated text, a change of
  bidi level, a line's edge, or text reaching further toward the ruby than the
  base does, and an annotation over a base of no width (an empty base) hangs
  over nothing. These are Chromium's limits. Firefox hangs nothing.
  Neighbors overlap the ruby container box, which keeps spanning its columns.
  `spaces` is `GLAYINLINE_RUBY_OVERHANG_SPACES`: over the spaces next to the
  base, all of them, and the blank part of a full-width mark after them.
- `ruby-merge`: `separate`, `merge` and `auto` are laid out (4.2). A merging
  level's annotations are set as one text over their bases, which layout-inline
  does for adjacent siblings (`auto`: where any is wider than its base, the
  specification's simplest rule), across the white space between their bases;
  inter-annotation white space in the level is part of the text, and inter-base
  white space with none pairs with an anonymous empty one, a column of its own
  (2.3.2). Each
  annotation keeps its own boxes and styles in the text, its nested rubies and
  emphasis marks with them, and its box is its own text's part of the track; the
  container spans them all. The merged text's strut and white space are the
  first's, and the track holds the most margins, borders and padding of any.
  Merged, it is aligned by the annotation container's `ruby-align` and justified
  by its `text-justify` (3.1.1: the individual annotations' `ruby-align` is
  ignored), whatever each annotation says; an annotation box whose own
  `text-justify` differs keeps it for the opportunities inside it, as any
  inline box does. Under `merge` it is also ordered by the container's
  `direction` (3.5) and nothing in it is hidden (2.4), and inter-character
  annotations are never merged. An annotation with nothing to merge with is
  merged alone under `merge`, so it is shown and aligned by its container. Where
  a forced break divides a base of a merged annotation whose text cannot be
  divided, that text stays with the base's first piece and each later
  annotation's goes to the line its base is on ("Breaking Within Bases"). An annotation whose
  text can wrap is divided with its own base's text alone, so each later one's
  goes where its base is.
- A ruby nested in a ruby base has its column inside the base's margins,
  borders and padding, and those of the boxes between, where the ruby around it
  has its own column over the same text (3.1.1).
- `ruby-align`: `start`, `space-around`, `center` and `space-between` are laid
  out, on an annotation and on its bases each by its own value (a base's is
  layout-inline's `base_align`). An annotation over more than one base has a
  column for each, and for each run of white space between them, a column of
  the pairing (2.3); what it is longer than them by is shared equally among the
  columns ("Column sizing"), each base placed by its own `ruby-align`. Under
  `space-around` and `space-between` an annotation narrower than its column is
  spread at its justification opportunities, by its own `text-justify` (CSS
  Text 4; `ruby`, where an author sets it: between two adjacent characters of which
  one is CJK, not both Bopomofo), and centered where it has none.
  `text-justify: no-compress` asks nothing more: layout-inline compresses no
  annotation.

Each base is a box in layout-inline's tree (`GLAYINLINE_Annotation::base_box`):
its `rb`, or where it has none an anonymous box of its own in its parent's
style, with no edges, strut, `vertical-align` or white space of its own; each
segment's base container and each ruby container likewise. (A `display:
contents` element's box goes inside an anonymous box that holds all it holds,
and round one it holds more than.) An annotation over one base stands
against that base's box, and one spanning a segment against its base
container's. A segment has one base container, its own or an anonymous one,
for all its bases, those with no annotation too, and the annotations of one
level over the bases of one box are one row, past the tallest of the bases and
past what is nested in any of them (Chromium stacks each column by itself
where a ruby is nested in one base). They share one
track, as thick as the union of theirs ("Block-axis Interlinear Layout": an
annotation container contains its annotations' margin boxes and stands on its
base container). Margin, border and padding do not apply to a base container
or an annotation container ("Styling Ruby Boxes") and are laid out as zero.

CSS Ruby 1, 3.5 makes the ruby container and every internal ruby box an
isolate, and orders segments by the ruby container's direction and bases by
their base container's: each of those boxes is isolated in layout-inline's
tree in its own direction (an element's `isolate-override` kept), which keeps
each base's text together as its column, and each annotation's text is laid
out in its own direction. A ruby in right-to-left or bidirectional text is laid
out so.

Each annotation and each base has its own `white-space-collapse` and
`text-wrap-mode` (CSS Text 3, 4.1.1 and 5.1): a base as the box it is, an
annotation as layout-inline's `has_white_space`. So a space ending a base whose
`text-wrap-mode` is `nowrap` (the sheet's on `rb`) is no soft wrap opportunity,
and an annotation that does not wrap is not divided where a forced break
divides its base.

Content that reaches past the content area of its base (text in a taller
font, a box in it set off the baseline, an atomic inline) is stood outside: the
annotations stand on the base's content area and on its content where that
reaches further, as Chromium does. The base's own block-axis margin, border and
padding do not move them, and the line does not grow. This is a departure: CSS
Ruby 1 sizes the base container to its bases' margin boxes, and both pinned
browsers leave them out (`ruby-base-padding`). An annotation's track likewise grows to hold content in it that reaches
past its content area. An atomic inline first in a base that is spread in a
wider column is placed at its glyph, past the room `ruby-align` puts before it.

A base's margins, borders and padding, and those of the inline boxes in it,
are part of its column (3.1.1: a column is as wide as the base's margin box): a
wider annotation spreads the base less by them, and a narrower one is set over
them too. A nested ruby's bases are boxes of the annotation's, which its own
annotations stand against (`base_box` in the parent's `boxes`), an anonymous
base, base container or ruby container having an anonymous box as in the
paragraph.

A base is broken across lines by a forced line break in it (a `br`, or a
segment break its white space keeps), and at a soft wrap opportunity in it
where "Breaking Within Bases" allows that: "the 'white-space' property of the
ruby base and all its parallel annotations allow it, and there exists a soft
wrap opportunity within ... the content of each base/annotation box". The
sheet's `white-space: nowrap` on `rt` and `rtc` leaves an annotation none, so
only a page that lets its annotations wrap has such a break. The text
recommends pieces about in proportion; it does not say what a forced break is
where the annotation has no opportunity. layout-inline divides each annotation
over a broken base at the soft wrap opportunity in it nearest each piece's
share of the base, or keeps it whole on the first piece where it has none, and
widens each piece of the base to its piece of the annotation, so nothing hangs
before a line's start. In a merged annotation each sibling's text is divided by
its own base's, and the others go whole with their bases.

A ruby nested in an annotation that is divided so stands on the line its text
goes to: layout-inline gives a line's piece of an annotation with byte offsets
in the whole annotation text, so the nested ruby's container and base boxes and
its own annotations are found there. In a merged annotation, whose text is its
siblings' set one after another, a sibling's text begins after those of the
siblings before it.

A ruby nested there whose annotations are set as one (`ruby-merge: merge` or
`auto`) is merged like any other: each of its annotations keeps its own base on
the piece it goes to.

A ruby container, base container or base set off the baseline by
`vertical-align` is an inline box like any other ("Styling Ruby Boxes"), and
so is an annotation but for line-height: a base's annotations move with it,
and the line grows to hold them. A box in an annotation or in a nested ruby is
set off its baseline the same way. Issue 4987 leaves open "the extent to which
'vertical-align' affects these ruby boxes"; this is the reading that the rest
of the section gives, every ruby box an inline box. So an annotation's own
`vertical-align` moves its box in its track from its annotation container's
strut, the track growing to hold both (`sub` and `super` lengths from its
annotation container's size, a percentage of its content area, its line height
not applying), and its box fragment is its content area about its own
baseline; its block-axis margin, border and padding are in its container's
height. An interlinear annotation container is sized and
positioned "to contain exactly all of its ruby annotations' margin boxes", the
containers "then stacked outward" from the base container ("Block-axis Interlinear Layout"): its
position is its annotations', and theirs is the stacking's, so its own
`vertical-align` moves nothing, its annotations standing against their bases as
with none. Issue 4987 leaves this open too; this is the reading the sizing text
gives. `vertical-align: top` and `bottom` on a ruby container, base
or annotation "must be ignored (treated as zero)" there, and are: no shift is
passed for them. On what is in a base (an inline block, an image, a
box) they are not ignored: it is aligned to the line as it is without what its
annotations add, and they stand in the line, in the room they added ("Line
Spacing"; corpus case `ruby-line-aligned-base`).

**Nested ruby.** A ruby container inside an annotation, and the internal ruby
boxes an annotation or annotation container does not hold properly (any in an
annotation; a base, base container or annotation container in an annotation
container), which CSS Ruby 1, 2.2 wraps in an anonymous ruby container and that
in an anonymous annotation, are a ruby nested in the annotation. A ruby
container inside a base, and internal ruby boxes a base or base container does
not hold properly (2.2), are a ruby nested in that base: layout-inline takes
annotations over ranges inside an annotated base, each level stacking column by
column, and a spanning level over bases another level annotates one by one is
laid out the same way. `ruby-position: alternate` is resolved by level as the
levels are paired here, not by where the annotations end. layout-inline
lays an annotation's text out as a paragraph of its own and takes annotations
of that text as the annotation's children, growing its track by them, which is
"Block-axis Interlinear Layout": an annotation container contains "the base
and annotation containers of descendant ruby containers". So the nested
ruby's bases are part of its annotation's text, and its annotations are the
annotation's children over their bases' bytes; it is planned and checked as
any ruby, in the annotation's track, where line-height does not apply (3.3):
its annotations grow the outer annotation's room across the line, which the
outer ruby's leading check counts. An annotation's box is its own content area
across the line; its annotation container's holds the nested ruby too. The
nested ruby's container, base container and base boxes span the runs of their
text along the line and the annotation's content area across it, as an inline
box's content area does. Chromium lays nested ruby out so; Firefox lets the
nested annotations overflow the outer annotation's room, and the corpus rules
against it (ruby-nested-over, ruby-nested-under). A nested ruby is never a
ruby of its own in its line, and is never checked as one. Its container,
base containers and bases are inline boxes in the annotation's content, each
in its own style and white space (a base container with no edges, "Styling
Ruby Boxes"), and its bases hold inline boxes and atomic inlines as any base
does. A base with no text there (an anonymous empty one, or one the
annotation's white space processing removes) is an object of no advance in the
annotation, as an empty base of the paragraph is, its annotations over it.
In a vertical writing mode
the nested ruby's annotations stand beside the outer annotation's text on
their side, the outer annotation's track grown by them, as in a row.

Emphasis marks over an annotation's own text (where the sheet's
`rt { text-emphasis: none }` is overridden) are its child in layout-inline,
over the whole of its text, set as a span's marks are; they grow its track as
the base's marks grow the line.

A ruby container or ruby base or annotation whose writing mode is not its
line's (its block container's) is laid out in its line's writing mode, as
the same ruby with no `writing-mode` is. CSS Writing Modes 4, 3.2
changes a box of another writing mode than its parent box's in three ways: an
in-flow box whose computed `display` would be `inline` computes to
`inline-block`, a block container establishes an independent block formatting
context, and a box whose specified inner display type is `flow` gets
`flow-root`. A ruby container is none of these (its display is `ruby`, its
inner display type `ruby`), so it stays "a non-atomic inline-level box"
(CSS Ruby 1, 2.1.1) whose contents "participate in the same inline formatting
context that contains the ruby container", while `writing-mode` applies to it
and to the ruby bases and annotations (its "Applies to" leaves out only "ruby
base containers, ruby annotation containers", whose contents inherit theirs).
No pinned text says how ruby content is laid out in a writing mode other than
its line's: the only such layout CSS Ruby 1 names is the inter-character
annotation, a `vertical-rl` annotation in a horizontal ruby, which its
`ruby-position` makes. The reading built is the one 2.1.1 gives: the contents
are in the line's inline formatting context, which has one writing mode, its
block container's. A `block ruby`'s principal box is a block container, so 3.2
makes it a formatting context of its own in its own writing mode, and its ruby
is laid out in that box's line. The pinned browsers lay such a ruby out
differently from each other (corpus `ruby-writing-mode`).

A replaced element whose `display` is a ruby one is not a ruby box: one of a
layout-internal display "is handled as having a used value of 'inline'"
(CSS Display 3, 2.4), and `ruby` is an inner display type a replaced element
does not have, so it is an atomic inline wherever it is.

**Annotation content.** An annotation is an inline box but for `line-height`
("Styling Ruby Boxes"), and what it holds is inline content: its text, inline
boxes and atomic inlines are layout-inline's spans of the annotation, and the
annotation and the boxes in it its inline boxes (`GLAYINLINE_Annotation::spans`
and `boxes`), each in its own style, white space, direction and text rules
(`tab-size` and the rest of what CSS sets per element), an inline box's
edges and `box-decoration-break` its own. The annotation's own inline-axis
margin, border and padding are its box's edges: its margin box spans its column
(3.1.1). Each span and box takes its font's content area as its line height,
since line-height does not apply in an annotation and the track is its
content area. An atomic inline is laid out in its block container's writing
mode and is an object in the annotation's text, on the baseline of the box it
is in.

An inter-character annotation is `vertical-rl` (4.1: the computed value, which
markup forces on the annotation box; an element directly in an annotation
container keeps the container's), so it and what it holds have their margins,
borders and padding on their sides of a column: inline start at the top, block
end on the left. An atomic inline is an object of the column, its margin box's
height along it and its width across it, centered across it, the annotation
box as wide as the widest thing in it ("laid out exactly like inline blocks").
It is sized for the column rather than for its block container: the column is
as long as its content and never wraps (4.1.1), so a vertical atomic inline
there has no limit on its height and its automatic height is its max-content
one, and a horizontal one, an orthogonal flow, fits into the nearest
scrollport's width or the initial containing block's (CSS Writing Modes 4,
7.3.1). The annotation box's own margin, border and
padding on the left of the column, its block end, stand left of its text. A percentage or a `stretch` in the column is of
the annotation box, which is laid out "exactly like inline blocks", and whose
height is not known until its content is laid out. Its column's height is found
first with them cyclic (CSS Sizing 3, 5.2.1): a percentage margin or padding is
0, and a percentage or `stretch` preferred, minimum or maximum size of an atomic
inline is its initial value, as for an indefinite height; the column is as long
as that content or the base's content box. They are then resolved against that
height, less the annotation box's own margins, borders and padding, and the
column keeps it: content that they make longer overflows it, and content that
they make shorter starts at its top, held there by an empty box at its end,
since layout-inline gives a column the length of its content. A percentage of
the column's width, which is its content's, is an initial value. The box's
intrinsic sizes are found with the percentages cyclic. The work is bounded:
one paragraph for the columns' heights, the atomic inlines that read a column
laid out once more, then with the sizes resolved one paragraph for each
column's length, and a second where one comes out shorter than its height,
before the one that is laid out (`columns_pin()`).
Emphasis marks are set over each run of text with them in its own style.

An annotation's text is set by layout-inline under the white space of each box
it is in: text whose `white-space-collapse` or `text-wrap-mode` is not its box's
(a `display: contents` element's) is in an anonymous box of its own with them.
CSS Ruby 1, 2.2 says to "Convert all forced line
breaks inside ruby annotations (regardless of 'white-space' value) as defined
for collapsible segment breaks": a `br` in an annotation is a segment break in
its text. Under `discard` layout-inline drops it as it does any in the
paragraph. Under the other values layout converts each run of them (one break,
CSS Text 3, 4.1.1), with the spaces and tabs beside it where they collapse
(`collapse` and `preserve-breaks`: the text layout-inline would make under
`collapse`, made here because the paragraph's may be the other), to nothing at the annotation's start or end,
and elsewhere to a space or nothing by the rule layout-inline applies in every
paragraph and annotation and exports (`glayinline_segment_break_removed()`, by
the annotation's content language): 4.1.3 leaves the rule to the UA, and this is
the one the CSS Text 4 editors drafted, which the block overflow ellipsis takes
too. A `::first-letter` in
a base is an inline box in the base like any other. A ruby has as many
annotation levels as it has annotation containers.

A ruby refused in a non-strict layout is laid out as the inline boxes it is
made of.

**The content language** is the styled tree's optional `lang` callback
(`styled.h`): the language an element declares, from its `xml:lang` or HTML
`lang` attribute (the markup adapter's), or else the element it inherits its
language from. A context keeps the answers for the length of one layout
(`lang.c`), so each element is asked once however many texts are below it, and
none is kept past a change of the tree. A tree that offers it reports
a change of an element's language as a style change of every element whose
language changes, as for a property that inherits. It selects the case mapping,
the OpenType language system and the hyphenation patterns, and the writing system lines are broken by: the script the
tag states or else the language's usual one (CSS Text 3, Appendix F), Chinese and Japanese having breaks of their own
(5.3). The side an underline is on in a column goes by the language of the box that decorates (CSS Text Decoration 4).

**Hyphenation** is the caller's data: `GLAY_ContextOptions::hyphenation` gives
Liang's patterns and exceptions per BCP 47 language, built into hyphenators
when the context is made. Under `hyphens: auto` each span's words are broken
by the entry for its own content language (CSS Text 4: "the content language
... determines the hyphenation dictionary"), the entry whose language is the
element's or the longest prefix of it ending at a subtag. An element in a
language no entry serves is refused by name (step `-`, the caller's to give),
and its text is hyphenated by hand only. Text in no known language is hyphenated
by hand only too, and is not refused: there are no patterns to give for it
(CSS Text 3 has automatic hyphenation "only" for a known content language).
layout-inline asks one hyphenator for
the paragraph, telling it each span's `hyphenation_key`, which layout sets to
name the span's patterns, so two languages of one OpenType language system are
each broken by their own.

`hyphenate-limit-zone` (a length, scaled by the zoom as every computed length,
plus a fraction of the line's width; a calculation that is not such a sum with
neither part negative, `min(8px, 10%)`, is resolved against each line's width,
one below 0 being 0), `hyphenate-limit-lines`
and `hyphenate-limit-last` are the block container's, given to layout-inline
with the paragraph. Where a paragraph is laid out by more than one call (the
::first-line's paragraph and then its element's, or a text-fit line laid
again, or the part of it after a break), each is told how many lines before it
ended hyphenated one after another, so the limit counts across. The last line
before a break is told what it is a break of (§16), for `column` and `page`. A
::first-line's values of them do nothing: they apply to block containers, and a
::first-line takes "any typesetting properties that apply to inline elements"
(CSS Pseudo 4, 2.4), which layout does not widen.

**Text fitting** (`text-fit`, CSS Text 5). layout-inline measures each line's
factor (glayinline_layout_text_fit()) on the paragraph laid without
justification, which would have used the room. Each line whose factor is not 1
is laid again as a paragraph of its own: the same text and spans at their sizes
times the factor (an inline object keeps its size; the root inline box's strut
is scaled with the text, and a `letter-spacing` or `word-spacing` given as a
percentage, as it is proportional to the size), as a flow of one line from the line's first byte to
its last in the same room, where the paragraph's alignment, justification
included, is applied. The line fragment carries that paragraph's line, its
inline boxes' content areas are scaled with it, and the lines after it move by
the change in its height. The factor fills the room in real arithmetic, and the
scaled advances are on layout-inline's grid, so a line that comes out one step
too wide is laid again at a factor a thousandth smaller. Scaling is off beside
an initial letter, whose room depends on the block position. A block with a
::first-line has its first line in a paragraph of its own, laid to where the
ordinary one goes on; the two are measured in the flows they were laid in and
are one block's lines: under `consistent` they take the smallest factor of both
("all lines in the container are scaled with a single scaling factor"). A blank
line, having nothing to scale, has 1 and holds the others to it, which is what
the text says; a line treated as not existing, as what follows a last forced
break is, does not. Under `per-line` the first line is left where it ends at a forced break or is
the block's last. Intrinsic sizes are of the unscaled text.

**Line boxes and fragments.** The paragraph is laid out once per layout of the
container, with `glayinline_paragraph_layout_boxes()` under the layout budget.
Each line is a fragment with no box, a child of the container's fragment, at
the content box's inline start, as wide as the content box and as tall as the
line box. Each inline box on a line has a fragment there, a child of the line's,
covering its content area and block-axis border and padding, and its
inline-axis edges where it starts or ends on that line; so an inline box broken
across lines has one fragment a line, and its rectangle is their union. A
line's fragment holds its paragraph and its line as layout-inline laid them out,
with the glyphs, for painting; `paint_text.h` gives them to a painter ("The text
accessor for painting", below). The container's auto height is the lines' total (§10.6.3), and its
first and last baselines are its first and last lines'. A line that holds no
text but collapsible white space, no preserved white space and no inline box
with a nonzero margin, border or padding, and nothing else, is phantom
(§9.4.2): it is zero tall, the inline boxes on it are empty rectangles at its
top (as both pinned browsers measure them), and it is not there for margin
collapsing, so margins collapse through a container that has only phantom
lines.

**Atomic inlines** (step 3.3b; CSS 2 §9.2.2, §10.3.9, §10.6.6, §10.8.1; CSS
Inline 3 §4; CSS Align 3 §9.1). `inline-block`, `inline flow-root`, and an
inline box whose writing mode is not its parent's (CSS Writing Modes 4, 3.2,
which markup computes to `inline-block`) make an atomic inline: an inline-level box that is a block container and the
root of an independent block formatting context, laid out by the block mode.
Box generation puts it in its parent's inline formatting context as it would
an inline box, and generates its own content inside it, where it is the block
container (its own inline formatting context, or block-level children with
anonymous blocks). A `::before` or `::after` of that display is one too, its
text its content. A restyle of one rebuilds the boxes, as an inline box's does.

The block container holding it lays each atomic inline out, in paragraph order,
before it lays its paragraph out. Its used width is shrink-to-fit (§10.3.9):
`min(max-content, max(min-content, available))`, the available width the
container's content box less its margins (`auto` ones are 0); a percentage width
is of the content box, as are its padding and margin percentages, and its
height's of the container's height when that is definite. It is measured first
when its width reads its intrinsic sizes. An orthogonal one is sized as an
orthogonal block child is (CSS Writing Modes 4, 7.3), against the container's
block size. Its fragment is then one inline object in the paragraph, its
margin box: the object's advance is the margin box's inline size, and a margin
box narrower than nothing (negative margins) is carried by the span's letter
spacing, so the content after it is pulled back by that much; its ascent and
descent are its margin box above and below its baseline. It is an unbreakable
unit with a soft wrap opportunity before and after it (CSS Text 3, 5.1),
whatever text is beside it, and its span is in the style of the box it is in,
whose font `text-top`, `text-bottom` and `middle` read (layout-inline reads the
block container's for an object, which is that box's: one in an inline box of
another font is refused, below).

Its baseline (§10.8.1; CSS Align 3, 9.1) is its last baseline under
`baseline-source: auto` and `last`, its first under `first`: its content's,
its first or last line box's or in-flow block child's that has one. Under `auto`
a flex or grid container that gives it its last gives its first instead, however
deep in it, as both pinned browsers have it (csswg-drafts 7638, open); `last`,
and `last baseline` alignment of a box that holds one, take its last row or line. A
block container that scrolls has its block-end margin edge for its last baseline
(CSS Align 3, 9.1), and both pinned browsers have that for an inline-block of
`auto` alone, itself or around it. For `last`, and for `last baseline` alignment
of what holds one, its last baseline is that of the last line in it, held in its
border box, and one without a line gives none, so the one before it is taken.
(Where one without a line is in a flex item Firefox still takes the margin edge;
Chromium does not, nor does either in a grid.) Under
`auto` a scroll container's (here, `overflow: hidden` in either axis) is its
bottom margin edge, and a scroll container's baseline outside its border box is
taken at that edge. One with no baseline, an orthogonal one among them (CSS
Writing Modes 4, 4.3), has its baseline synthesized at the bottom of its margin
box, the alphabetic baseline of a box with no font metrics. A baseline above
the margin box's top or below its bottom (negative margins) is given to
layout-inline as the object at that edge, shifted back by the difference,
since layout-inline takes no negative ascent or descent.

Its own `vertical-align` applies to it as to an inline box: an alignment against
the parent's baseline, text top, text bottom or middle, and a shift by a length
or a percentage of its own line height. `vertical-align: top` and `bottom`
(here and on an inline box's text) put the aligned box's top or bottom at the
line box's, and the line grows to hold it (CSS Inline 3, 4.2). Its fragment is
a child of its line's, placed where layout-inline put the object: its border box
at the object's left edge plus its left margin, and its top at the object's pen
position less the ascent it was given, plus its top margin.

In the container's intrinsic sizes it is one unbreakable item of its min-content
contribution in the min-content size and of its max-content contribution in the
max-content size (CSS Sizing 3, 5.1), its margins included; a percentage width
there is cyclic and behaves as `auto`. layout-inline's own min-content and
max-content measure counts inline objects, so the paragraph is made twice, once
with each contribution.

**Markers** (step 3.3c; CSS Lists 3 §3.5, §3.7; CSS 2 §12.5.1). The
`content`, `white-space`, `unicode-bidi` and `font-variant-numeric` a marker
uses are its own; CSS Lists 3 §3.1.1 has user agents give every marker
`unicode-bidi: isolate`, `font-variant-numeric: tabular-nums` and `white-space:
pre`, which markup's sheet of the CSS modules' rules does.
`font-variant-numeric` is read on every inline-level style, a marker's among
them, as the OpenType features it names (`lnum`, `onum`, `pnum`, `tnum`,
`frac`, `afrc`, `ordn`, `zero`; CSS Fonts 4 §6.7, `font-variant-numeric`), and `marker-side` is read on
the list item.

An **inside** marker is an inline box at the start of its list item's inline
content, before `::before`, isolated in its own direction (its `unicode-bidi:
isolate`), and checked as any inline box is. Its white space is its own, `pre`
by the user-agent rule whatever its list item's, as every inline box's is: the
space after its text is preserved and takes room. An inline list item has an inside marker whatever its
`list-style-position` (§3.5: for an inline box `outside` "is equivalent to
`inside`"); an atomic inline one is a block container, and its outside marker
is placed as a block-level one's.

An **outside** marker is a block container (§3.5) whose inline formatting
context is its text. Its list item lays it out at its max-content inline size
before its own content, and places it once its content is laid out. The spec
leaves the position open except that it is on the inline-start side ("CSS does
not specify the precise location of the marker box"), so layout puts its
inline-end margin edge on the list item's border-box inline-start edge, as
both pinned browsers do. Under `marker-side: match-parent`, when the list
item's parent's direction is not the list item's, the marker is on the
parent's inline-start side, which is the list item's inline-end side. In the
block axis it is aligned by its baseline of the kind of the list item's
dominant baseline on the list item's first baseline of that kind (CSS Inline 3
§4.2.2): each exported baseline is generated from its line's root inline box
(CSS Align 3 §9.1), and the one of that kind is as far from it as layout-inline
reads that box's first face, so on central baselines a 40px marker's middle,
not its alphabetic baseline, meets the item's central baseline. A list item
with no baseline (no line box in it, an orthogonal or empty one) has the
marker's top at its content-box top.

How the marker's size affects the first line box "is also not defined"
(§3.5). Layout follows Firefox's model, the one that makes an empty list item
one line tall as both browsers do: when the list item's first line box is its
own, or that of the anonymous block box its inline content starts in, the
marker joins that line as a zero-width object at its start that cannot be
broken at, whose height above and below the baseline is the marker's font
ascent and descent with the half-leading of the marker's own `line-height`,
measured from its baseline of the line's dominant kind at its own size, and
above that baseline at least as high as a marker image in it (an image aligned by
its synthesized baseline of that kind). A tall marker grows its line; a marker whose descent is above the baseline is
given as a shift. A list item whose first line is a descendant's (its content
starts with a block) is aligned with that line by baseline and adds nothing to
it. A list item with no inline content but its marker makes an inline
formatting context to hold the marker's line. Where the browsers differ the
corpus rules for Firefox (`marker-tall-outside`).

**Run-in boxes** (step 3.3c; CSS Display 3 §5). An element whose outer
display is `run-in` is an inline box (`run-in flow-root`, an atomic inline; so are
`run-in flex` and `run-in grid`, whose insides are a flex and a grid container).
Box generation follows the section's text: a run-in sequence (run-ins, with
the white space between them that collapses) followed in its block container
by a block box that establishes no formatting context of its own (past white
space that collapses, elements that make no box and other run-ins) is moved
into that block box, "as direct children of its first inline formatting
context": the run-ins and the white space between them are generated at the
start of that box's content, after its marker and before its `::before`, and
when its content starts with a block box, at the start of that box's, down to
the first box that holds inline content ("This re-parenting recurses if
possible"). A sequence may still wait while the walk meets another, inside an
element between it and its block box: the first is set aside until the walk
leaves that element, unless the second goes into the same box, in which case the
two are one sequence, in document order. A block box's `::before` and `::after` are siblings of its
children's boxes, so a block `::before` is the first such box (the sequence
goes into it, before its generated content), and a run-in that is the last
child (or a run-in `::before` with no children after it) goes into its parent's
block `::after`, when that establishes no formatting context. Before step 3.9e2
both pseudo-elements were passed over, and a last-child run-in stayed an inline
box on a line of its own above the `::after`. White space after the last run-in is
not between two, so it stays where it was, and collapses. Any other run-in is
an inline box like any other, in an anonymous block box with the inline
content after it. A run-in inlinifies its contents (CSS Display 3 §5, and
§2.7 through the inline boxes in it), which markup computes: a block inside it
is an `inline-block`. Where a box is made it is known which box holds it, so that is
where one that is block-level is an internal error, as in a ruby box: not a child
element's, since a details' children are in its `::details-content` and a control's in
the control's own box, which are atomic inlines there and hold blocks. No pinned browser implements `run-in`, so its cases are unit
tests only (`test_marker.cpp`), worked from the section's text. A restyle that
makes or unmakes a run-in rebuilds the boxes.

**The first line and the first letter** (step 3.3d; CSS Pseudo 4 §2 and §3;
CSS Inline 3 §6 and §7; CSS Text Decoration 4 §2.1).

*The first formatted line* (CSS Pseudo 4 §2.3) of a block container is its own
first line when it holds an inline formatting context, and otherwise the first
formatted line of its first in-flow child, when that is a block container in
the same block formatting context (an anonymous block box included, an outside
marker passed over). One that establishes an independent formatting context of
its own, a flow root, a scroll container or a box with layout containment,
takes part in its parent's block formatting context all the same, and its
first line is the parent's: the note excludes only "a block container that does
not itself participate in a block formatting context" (an inline-block, or a
flex, grid or table formatting context, which no block container's first line
enters). Chromium carries the line, its first letter and `text-box-trim`
through a flow root; Firefox carries none of them (nor an ancestor's
`::first-line` font into any descendant block, below), and the text is
followed. One predicate, `glay__inline_first_line_child()`, decides
it for box generation's checks and for the layout's walk up; its mirror for
the last line box serves `text-box-trim`.

*`::first-line`.* Box generation asks the tree for each block container's
`::first-line` and keeps the style, for the layout, when its cascade has a
winner (a style made from a block, which has no cascade, counts). The layout of
an inline formatting context walks up the first-line chain from its container
to the nearest kept one. The properties it sets that inline layout reads are
those of its style whose value is not its element's: the font (family, size,
weight, style, width), `line-height`, `letter-spacing`, `word-spacing`,
`font-variant-numeric`, and the inherited text properties a span reads or is
checked for (the font features and variations, `font-size-adjust`,
`text-transform`, the emphasis marks, `text-autospace` and
`text-spacing-trim`, and the values refused on a span), each a span's own in
layout-inline (§2.4: the rest that apply to it, color and background, are the
painter's). Each style on the line that differs from its box's own so is
checked as inline layout checks a style it sets text in, the root inline box's
under the `::first-line`'s name, so a value refused on an element is refused
on the line. The paragraph is then made twice over the same
text: once in the first-line styles and once in its own. Each box on the line
has a first-line style of its own, made by the styled tree's
`style_with_parents` (§10) from its parent's first-line style, top down from
the `::first-line`: an inline box inherits from the `::first-line` what it does
not set, and keeps what it sets (§2.4). When the line is a descendant block's,
the `::first-line` is made with that block as its parent: §2.3 nests the
line's contents, its root inline box included, in the `::first-line`, and its
fictional tag sequence puts the `::first-line` inside the block
(`<P><DIV::first-line><P::first-line>`), so what the `::first-line` sets wins
over what the blocks between set, and what it does not set is the block's.
Chromium does this; Firefox styles none of a descendant block's line with an
ancestor's `::first-line`.
A text run and an anonymous box take their parent's. `glayinline_first_line_stop()` says where the
first line ends, from both paragraphs (the ordinary one's `balance` or
`pretty` included, which only it can weigh); the first-line paragraph is laid
out to that byte (`end_byte`) and the ordinary one from it (`start_byte`), its
line count and its first line box's top continuing the first's. When all the
text fits on the first line the first-line paragraph holds it all. An atomic
inline's and a marker's own style are not read through the `::first-line`:
they are not the line's text. The intrinsic sizes lay both out the same way, at
zero width and at the wider of the two max-content widths.

A line that holds nothing but formulas is no first formatted line, and is laid
out and painted as any other, the one after it too: elements whose `display` is
`inline math` or `block math` "do not contribute a first formatted line" to
their ancestors (MathML Core, "CSS styling"). What else counts is what makes a
line box: with text, a forced break, another atomic inline or a border
beside the formula there is one. The pinned browsers paint the background there still; the
web-platform-tests hold the text.

The paint list has an item for the background of the `::first-line`
(`GLAY_PAINT_FIRST_LINE`), first of all that is on its line: in the fictional
inline box round the line's content, as long as that without the spaces that
hang at its end (Chromium's; Firefox counts them, and the text does not say)
and as thick as the content area of the `::first-line`'s font.

An `opacity` below 1 on it makes that fictional inline box a stacking context,
which the paint list has round what is on the line (`GLAY_PaintItem::first_line`):
the background, the text, the part on this line of an inline box that goes on in
the next, the atomic inlines, and the floats and positioned boxes that stand in
the line's text ("Paint order"). Firefox groups the line so; Chromium does not
apply the property, although the text lists it. Only the line's own
`::first-line` counts, as below.

Where the first formatted line of a block is an ancestor's too and both have
a `::first-line`, §2.3 nests them "in the same order as their originating
elements". Both pinned browsers have the innermost of them alone: it is made as
if it were the only one, and nothing of the others styles, sizes or decorates
the line. `layout` does the same (`first-line-innermost`), and the block whose
rule it is makes the line. A block without a `::first-line` between the line
and an ancestor that has one changes nothing: the nearest that has one is the
line's, as above. A `::first-line` that decorates is a decorating box inside
the innermost block.

An atomic inline on the first line is one fragment of a child there ("the
fragment of a child that occurs on the first line inherits any standard
inherited properties ... from the ::first-line pseudo-element", §2.4), so its
whole content inherits from the line and is set in the line's font. By the
text its own `em` lengths are of that font size too. Both browsers leave every
property that is not inherited as it is off the line, a width or a padding in
`em` included, at any depth (Chrome because it gives an atomic inline nothing
of the line, Firefox while it inherits the rest), and `layout` does what they
agree on: each box of the twin has the inherited properties of its style on
the line over the others of its style off it
(`gmark_css_computed_with_inherited()`). Which line it is on is
known only once the paragraph is laid out, so box generation gives it a line
twin: its subtree again, each box styled through `style_with_parents` from the
twin of the box it is in (its own style as an inline box's on the line,
inheriting the rest from its element's parent), with its own `::first-line`
and `::first-letter` remade from there. The first line's paragraph lays the
twin out in its place; the other lines keep the box. One whose style on the
line is its own in every property the line changes has none. The twin's boxes
are checked as box generation checks the others', and what its original is
refused for is not refused again. Twins are made at every box generation,
as every style made from parents is, so a change inside the atomic inline
reaches its twin. A block whose first in-flow block child has no line has no first
formatted line ("If no such line exists, it has no first formatted line"), so
neither its `::first-line` nor its `::first-letter` applies to anything, and a
block after that child is set in its own style.

The text properties apply on a first line as to any text: what layout-inline
takes per span or per box is read from the line's own styles, its white space
and line-breaking rules included, since the first line is a paragraph of its
own.

Refused: without `style_with_parents`, more than one `::first-line`
on a line, a box on the line that the `::first-line` changes, or a block whose
line style is not the `::first-line` as its element has it, or an atomic
inline under a `::first-line` that changes what its content inherits (`-`); and the ledger's properties, where the `::first-line`'s value is not
its element's (each for the ledger row's step).

*`::first-letter`.* A block container's `::first-letter` that sets anything
waits for the first text of its first formatted line: box generation carries
it into a first in-flow block child before any inline content, drops it at an
atomic inline (content before any letter: there is no first letter, and the
inline-block's own first letter is not the block's), carries it into a flow
root as into any block box (the first-letter text of a block container "that
does not participate in a block formatting context cannot be the first-letter
text of an ancestor element", §3.2, and a flow root does), and drops it when its
block closes. The first-letter text of the first text node that is not all
white space is §3.1's pattern over typographic character
units (grapheme clusters, each classed by its first code point):
(Zs|P)* (L|N|S) ((Zs|P−(Ps|Pd))* (P−(Ps|Pd)))?, Zs without U+3000 and,
after the letter, without the word separators; white space that collapses is a
space there, and a preserved segment break or, after punctuation, a preserved tab
is not. The text's own pattern
takes spaces before the letter only after punctuation. A departure: a space
before any (a no-break space, an em space, a preserved space or tab) is taken in too, as
both pinned browsers do and csswg-drafts 9413 says the intent is; what collapses
away at the line's start stays before it (`first-letter-punctuation-classes`,
`first-letter-leading-space`). An ideographic space with no punctuation is before
the first-letter text, and punctuation that only a U+3000 parts from the letter
leaves none; the browsers differ on both. A Dutch content language (§3.1:
the unit is tailored to it) makes an initial "ij" one letter, with its stressed
form "íj́". The pattern is matched by `layout-inline`'s
`glayinline_first_letter()`. The letter is an inline box
of the `::first-letter`'s style, node its element and pseudo
`GLAY_PSEUDO_FIRST_LETTER`, holding that text; it is the first child of the box
the text was in, and the rest of the text node is a text run after it. It is
checked as an inline box is. Where blocks nested on the first formatted line
each have a `::first-letter`, §3.2 nests them "in the same order as their
originating elements". Both pinned browsers make the innermost's alone, from
the box it is in, and `layout` does the same (`first-letter-innermost`).

Preserved white space before the letter in a text node of its own is text before
it on its line, and the letter after it is the first-letter text: §3.2 asks that
it be "not preceded by any other in-flow content (such as images or inline
tables)", and white space is not other content but the start of the same text, as
both pinned browsers have it (`first-letter-preserved-white-space`). A preserved
segment break before the letter ends the first formatted line before any letter, so there
is none. Punctuation after the letter in
another element stays out of it: "the user agent may create the
::first-letter pseudo-element ... from one of the elements" (§3.3), and it is
made from the letter's. A departure: the same goes for the text nodes of one
element. The text's first-letter text does not stop where a comment parts two of
them, and both browsers stop at the node (`first-letter-text-nodes`). Punctuation before the letter in another element is
the other case of the same sentence, and the box is made from the first
element, the punctuation's: a text whose first-letter match is punctuation (and
the spaces between) to its end waits, as ordinary text, for the text after it;
a letter there makes the box around the punctuation and leaves the letter out,
as both pinned browsers do (`first-letter-punctuation-before`), in one element's
next text node too. More punctuation in another text node keeps it waiting
outside the box; anything else on the line first (an atomic inline, a forced
break, a block, the block's end) means there is no first-letter text ("If no
qualifying text exists, then there is no first-letter text", §3.2), where
Firefox enlarges the punctuation and Chromium does not.

Generated content is looked in as the element's own: "if an element has in-flow
::before or ::after content, the first-letter text is selected from the content
of the element including that generated content" (§3.2). While a
`::first-letter` waits, a `::before`'s or `::after`'s text goes to text runs
(as content with images does), and is set at once rather than at the end of
the walk: its quotes and counter values are already what they will be. Each
run is then looked in as a text node is, and the letter's box goes inside the
pseudo-element's box and inherits from it: an inline one's, a `display:
contents` one's place, or a block one's, whose text is then the first
formatted line (with no letter there, the block has none). An image before any
letter, or an atomic pseudo-element, is content before it. A value of a
reversed counter that the walk has not reached (CSS Lists 3 §4.4.2: its
starting value is computed from the increments after it) is set at the end
of the walk as usual, and the boxes are then generated once more with every
counter's starting value from that walk (`box_builds` counts both).

*A floated first letter* (CSS 2 §5.12.2: "similar to a floated element") is a
float like any other pseudo-element's: a block container with the letter as its
text, so its height is that of its line, with its own sizes and edges.
(Firefox makes it as tall as its font where the line is lower.) It is on the
first line and no other, and inherits from the `::first-line` as an inline one
does ("Properties set on :first-line are inherited by :first-letter"), where
Firefox leaves the `::first-line` out. The box is made before the first line's
styles are known, and takes its style there afterwards (`float_letter_style()`).
`initial-letter` other than `normal` leaves its `float` without effect
(csswg-drafts issue 8842, resolved); Chromium floats it all the same.

Refused: without `style_with_parents`, one
inside a box whose font or line height is not its element's (§3.2 has it
inherit from the box it is in, `-`).

*`initial-letter`* (CSS Inline 3 §7) on a `::first-letter` makes it an initial
letter, laid out in layout-inline's terms. Its size and baseline are
`glayinline_initial_letter_box_aligned()`'s, against the body's line pitch and
first baseline (§7.2: the lines are its containing block's). Its alignment
points "are matched to corresponding over and under points of the root inline
box" (§7.3), whose fragment on the first line is the `::first-line`'s where
one styles it (CSS Pseudo 4 §2.4: "Setting line-height on ::first-line
inherits to the fragment of the root inline box that wraps the contents of the
first line"): the first baseline and the cap height are that fragment's. The
pitch is "the 'line-height' of the containing block" (Font Sizing of Initial
Letters), the block's own, which the `::first-line` does not change, and the
letter is shifted "(sink - 1) × 'line-height' of containing block" below the
first baseline (Block-axis Positioning). `border-box` alignment is layout's:
the letter's border box spans the root inline box's over alignment point on
the first line to its under point on its last line (below), and its font size
is what makes its content area fill the rest. Its content is its own paragraph at that size. In its line
it is one object as wide as its margin box's exclusion on the first line
(`glayinline_initial_letter_exclusion()`), of no height (§7.4: it does not add
to the line's height). Every line box after the first that its margin box
reaches is narrowed by its exclusion beside that band (through the line box
callback). A raised letter, whose margin box starts above the first line box,
moves every line down by the difference. Its fragment is its border box with its baseline
where it was put, carrying its own laid-out line
(`glay__inline_fragment_letter()`). An automatic inline size is that of its
glyphs' outlines and not of their advances ("in that dimension ... sized to fit
... the glyph outlines"), so its box has no side bearings (`letter_bearings()`:
layout-inline's ink box against its runs' positions, negative where the outlines
reach past the pen), on each line of a letter of several, and its outlines start
where its content box does: at the line's start where it has no edges, which is
what Inline Kerning asks, and inside its padding where it has some, as in
Chromium. A space or a preserved tab at the letter's start is content and no
bearing: it keeps its advance (Chromium keeps the tab's and drops the space's).
The stops of the tab are the block container's, in its own font size, and
`tab-size` on a `::first-letter` has no effect, as in both pinned browsers.
An `initial-letter-wrap` length moves the first line's start by it; its
percentages are "relative to logical width of (last fragment of) initial
letter" (§7.5), the letter's border box, which is known once its paragraph is
laid out.

Ruby and emphasis marks on the first line that need room before it (CSS Ruby
1, Line Spacing) move that line down, and the letter with it: the letter is
aligned to the line, and only its place among the lines after it is "not
affected by line height inconsistencies". So a taller atomic inline, a
`line-height` or a raised box on the line does not move the letter, and ruby
moves it by what layout-inline reports the marks added
(`GLAYINLINE_Line::annotation_over`), beyond the line box the rest of the line
makes. A raised letter has the ruby in its own room, and only what that does
not hold moves anything. The marks are known when the lines are laid, so the
paragraph is laid again with the letter lowered
(`glay__inline_letter_lowered()`). Chromium does the same; the
web-platform-tests' `initial-letter-block-position-*-ruby` pages ask for it
(corpus `initial-letter-ruby`).

Its box: "if the initial letter's preferred width/preferred height is
definite, use that value (clamped as required by the min size and max size
properties, and handling 'box-sizing' as required) for that dimension of the
box" (Sizing the Initial Letter Box; `glay__letter_size()`); otherwise its
automatic size: its glyphs' outlines, and in the block axis also from its over to its
under alignment point and as far past them as its glyphs' outlines reach ("sized
to fit both: The specified sink ... The glyph outlines of all the glyphs it
contains"), which is less than its content area wherever a face's ascent is
above its capitals: a letter that sinks as many lines as it is tall does not
move its lines down. Without padding or a border at its block start its content
edge there is its over alignment point exactly, and what is over that point, an
accent, an overshoot or a taller atomic inline, overflows ("ignored for the
purpose of layout"); not in `vertical-lr`, whose block start is the letter's
line-under side. Ahem cannot show any of this, its ascent being its cap height and
its outlines its content area, so a letter's box and place are tested in a face
where they differ (Lato) besides. A percentage is of the block container's size in that axis, automatic while the
block is measured or its block size is indefinite; an intrinsic keyword is the
automatic size (its content is one line as wide as it is); the min and max
sizes hold the automatic size too, as they do for any box that accepts `width`
(CSS Sizing 3, 5.2). Its content stays at its content box's start, where the
alignment put the glyphs; under `border-box` its line-under border edge stays
on its under alignment point and the box grows or shrinks upward. Its font
size is the alignment's either way (§7.2: "no layout is required in this
calculation"). The exclusion and the line's object are the box's margin box.
In the intrinsic sizes it is counted once: the lines its margin box reaches
after the first hold it and the widest stretch after the first line's. markup
applies neither `width` nor `height` to a `::first-letter` (it denies the size
properties there), so only a first-most inline box takes them.

A size need not be a whole number of lines. A letter whose size is less than its
sink is put by its over point on the first line's instead of by its under point
on line `sink` (Block-axis Positioning; the block-start side's point, as
layout-inline reads it in `vertical-lr`, whose line-over side faces the block
end), its content box's over edge for an atomic one. Its content box is as tall as its sink ("sized to fit ... the
specified sink"), so that the lines it sinks into are all beside it, as in Chromium.

`initial-letter-wrap: grid` grows the exclusion to a multiple of "(''1ic'' +
'letter-spacing') as computed on the containing block", `1ic` being U+6C34's
advance in the block's fonts (upright in `vertical-rl` and `vertical-lr`), 1em
where no face says it (CSS Values 4), and `justify-self` puts the letter box in
the room that adds ("can then be used to align the initial letter box within the
exclusion area"; `center` and `end`, everything else at the start).

`text-box-trim` on the letter's box trims its content box as any inline box's
("to match its content edge to the metric specified by 'text-box-edge'", CSS
Inline 3, `text-box-trim`): its own box in the letter's paragraph has the
trimmed content area, about the baseline the alignment put, and the letter box
is sized from it; under `border-box` alignment, where the box's edges are the
alignment points (7.3), the font size is the one at which the trimmed area
spans them.

CSS Inline 3 gives a size and a sink no upper bound, and neither has one here
short of what can be computed. A size or a sink past `INT32_MAX` lines, one that
`calc()` made infinite included, fails the layout with `GLAY_ERR_LIMIT`, its
field `initial-letter`, on every target. A letter longer or taller than the
range of a length is saturated and flagged, as any box is (above, the range of
a length); layout-inline shortens one that its grid cannot hold and says so.

A line beside a letter that leaves it no room
goes on below, where there is some, as a line beside a float does (CSS 2 §9.5):
below the letter's margin box, or under `all` the first band its outline
leaves room in; so does one whose room beside the letter is too short for what
comes next ("If a shortened line box is too small to contain any content, then
the line box is shifted downward").

Collapsible white space between a letter that sinks more than one line and what
follows it is collapsed away (7.8.1), whatever box it is in, and stays after a
raised one: Chromium drops both. The letter's box has `white-space-trim:
discard-after` in layout-inline for it. The space still counts for
`initial-letter-wrap: first`, which asks for the character after the letter.
The letter's own trailing `letter-spacing` is suppressed there too (7.8.1), as
Chromium does: it is outside the letter's outlines, which its box is as wide as,
and only a raised letter's exclusion adds it back. A letter of a definite inline
size is its box whatever its text, and has none.

*Initial letters, later blocks and floats* (CSS Inline 3, 7.8.2 and 7.9). A
block whose lines are fewer than its letter's ends with its lines, and the
letter's "exclusion area continues into any subsequent blocks ... exactly as if
that block's text were part of its own containing block". So a paragraph adds
its letter to the exclusion space it hands on
(`glay__inline_floats_letter()`), marked `GLAY_Exclusion::letter`: a rectangle,
the letter's margin box, and under `initial-letter-wrap: all` a contour, the
letter's `shape-outside` or its glyphs' outline in bands a device px high. What
reads the space treats it as a float but for these:

- An independent formatting context holds it, as it holds a float. "The margin
  box of an initial letter contributes to the size of its containing element"
  (7.9.1) is read so, since a block that grew would leave no subsequent block
  beside the letter; Chromium 159 does the same. A line-clamp container holds
  it only where it has no clamp point, and a letter after the clamp point is
  not exported. Where the clamp point is among the letter's own lines the block
  still grows to hold it.
- `clear` on a block clears the letters of that side, and a block that starts
  with an initial letter or establishes an independent formatting context
  clears them all: clearance, as `clear` gives, so the block itself is moved.
  Chromium keeps such a block's box where it was and moves the line in it; "it
  must clear" is said of the block. Whether a block starts with a letter is
  read from its boxes (`glay__inline_starts_with_letter()`).
- `clear` on a float or a `br` does not see a letter ("nor clears them when
  applied to nearby floats"), and rule 5 of CSS 2 §9.5.1, no float above an
  earlier one, does not count it. The space keeps the letters' ends apart
  (`glay__exclusions_letters_end()`).
- A float on the letter's own side goes below it, unless it is met in the
  letter's own line, where it "moves past the initial letter towards the
  containing block edge". One on the other side may stand beside it, which the
  text leaves open; Chromium does so.
  A line shortens or moves for a float beside the letter where the letter
  "shifts inward or moves downward to clear a float" (7.9.3), and where the
  letter overlaps none, only for one that the line is itself next to (CSS 2
  §9.5). Chromium asks the letter's line for the room along the whole letter,
  and breaks it early for a float on the other side, or a wide part of a shape,
  that begins below the line (corpus `initial-letter-float-beside`).

The letter's line takes its place among floats by the letter's margin box
(`glay__inline_floats_letter_room()`): it "is shifted inward or downward until
either it fits without overlapping or there are no more floats present", and the
line's start goes with it, past every float along the letter's height. A float
below the line but beside the letter therefore moves the line in too. Later
lines have the nearer of the floats' room and the letter's. A letter of several
lines is as wide as the content box on each, so all of it goes below the floats
that stand before it, which layout-inline is then not told of
(`LineFloats::above`).

`text-indent` "causes a shift in the start of the line's contents including the
initial letter itself", and "subsequent lines affected by the exclusion are
shortened ... depending on the resulting position". The first line's alignment
moves the letter as well. The letter's place is read from the line once it is
laid out, and where that is not the indent the lines are laid out once more
with it (`glay__inline_lay_paragraphs()`); the first line does not depend on it.

*Multi-line initial letters.* "If an initial letter is too long to fit on one
line, it wraps (according to the usual text-wrapping rules), each line filled
and formatted exactly as if it were the first line and the initial letter too
long to fit any subsequent normal text. Any normal text after the initial
letter starts on its last line, affected exactly as if that line were the first
line" (Multi-line Initial Letters). A letter whose margin box is wider than the
first line's room (the content box less the first line's `text-indent` and the
start edges of the inline boxes it is in), and whose text has a wrap
opportunity in the room its edges leave, or one holding a forced line break, is
broken into lines (`letter_lines()`): its own paragraph made again with its
inline-axis margin, border and padding as an inline box's, laid out in that
room by the usual rules. An atomic letter is one unit and never wraps; one with
no opportunity is one line, past the block's end. The text leaves open what
"each line formatted as if it were the first line" makes of the lines' block
positions, edges and sizes. The readings built:

- Each line of the letter before its last is a line box of its own holding the
  letter's line and nothing after it (it is "too long to fit any subsequent
  normal text"): the block container's paragraph laid out from its start to the
  letter's end for the first, so an outside marker and the start of an inline
  box the letter is in are there, and from the letter's start for the others
  (`glay__inline_letter_only_make()`). The letter's line sits on each as on the
  first line,
  its baseline where its alignment puts it. The next line box is below the
  letter's margin box on the one before, a line beside it having no room, and
  at least that line box's height below; a raised letter moves each line down
  as it does the first (§7.4). The normal text is laid out from the letter's
  start, its first line holding the letter's last line, and is otherwise laid
  out as with a one-line letter: the exclusion, the wrap and what it
  takes of the blocks after it are the last line's. Each of these line boxes is a line fragment, carrying its
  laid-out line; it counts as a line for a line clamp and gives the first
  baseline. A forced break at the end of the letter's content leaves its last
  line empty, as it would an inline box's: the normal text starts on it, beside
  the letter's box there, which is its edges.
- Its edges are an inline box's broken across lines (CSS Break 3, 5.4): its
  start margin, border and padding on its first line and its end ones on its
  last, or all of them on each under `box-decoration-break: clone`. An inline
  box the letter is in starts on its first line, and its start edges are on
  each line from the letter on as well, each being formatted as if it were the
  first.
- Its box on each line is its fragment there. An automatic inline size is that
  line's content's (min and max sizes hold each); a definite one is the box
  whatever its text, which no wrapping can make fit, so such a letter is broken
  only where its content forces it, each line its box at that size. Every
  fragment has the same block size: the content box holds the tallest content
  of any of its lines.
- Each line is indented by the first line's `text-indent` and aligned as the
  first line is (Inline Flow Layout: an initial letter "participates in ...
  alignment and justification"): an automatic-width line as its content, by the
  block's `text-align` (a line before the last ends at a break, so
  `text-align-last` where it was forced); a definite-width line as one box.
- In the intrinsic sizes a letter breaks at every opportunity at min-content,
  each line before its last needing its margin box and the indent, and is one
  line at max-content.
- A clamp point between two of its line boxes, or right after the last of
  them, suppresses the rest: the letter's later lines and the text among them.
  The block ends at the margin box of the letter's last line kept.
- The block overflow ellipsis then goes on a line box whose only content is a
  line of the letter (`glay__inline_letter_mark()`). CSS Overflow 4 leaves open
  whose mark
  that is; the reading built takes each of its sentences as on any line. The
  mark "is wrapped in an anonymous inline whose parent is the block container's
  root inline box", in that box's style, and "placed after any remaining
  content": after the letter's fragment, outside it and the inline boxes it is
  in. "The user agent makes room as necessary ... by displacing content from the
  end of the line as if wrapping, until the last soft wrap opportunity ... that
  would still allow the entire block overflow ellipsis to fit": the letter's
  line is the line's content, broken "according to the usual text-wrapping
  rules", so its text is what is displaced. The line keeps the whole of it if
  the mark fits after it; else it is cut at layout-inline's cut in it; else none
  of it stays, and "the line box is considered to contain a strut styled
  according to the root inline box", the letter having no fragment there (and
  none at all where that is its first line). A letter of a definite inline size
  is its box whatever its text, which no displacing makes narrower: its line
  stays whole or goes. The block container's paragraph is made again with the
  mark in, the letter's object on that line its margin box there, and laid out
  from the line box's start to the mark's end, so the mark and what is left of
  the letter's line are aligned together. Neither pinned browser makes an
  initial letter of an inline box, so neither can be probed for this (corpus
  `initial-letter-clamp-ellipsis`, ruled against both).

Firefox makes no initial letter of a span or a letter that wraps, and Chromium
lays a letter that would wrap out as one line (corpus `initial-letter-wider`,
`initial-letter-multi-line`, `initial-letter-forced-break`,
`initial-letter-multi-line-edges`, ruled against both where they differ from
the readings).

`initial-letter` applies to "any inline-level box ... that is the first child
of its parent box and whose ancestors (if any) that are descendants of its
containing block are all first-child inline boxes that have a computed
'initial-letter' value of normal" (Applicability), and elsewhere its used
value is `normal` (`glay__inline_initial_applies()`). An inline box there
whose content is its text, its own or one text run's, is an initial letter as
a `::first-letter` is, that text its own paragraph, checked as one. So is an
inside `::marker` first in its list item, which the property applies to
("inside ::marker boxes"): its whole string, its trailing space kept by the
CSS Lists 3 sheet's `white-space: pre`, is the letter. markup leaves the
property out of an outside marker's style (CSS Inline 3 makes it apply to no
other marker), which stays an ordinary one. Both pinned browsers ignore it on
a marker, and the corpus rules against both (initial-letter-marker-inside).

An initial letter's content may hold inline boxes, the outermost whose
ancestors there have `initial-letter: normal` being the letter (Applicability).
Its own paragraph is then made as any other is
(`glay__inline_paragraph_make()`), rooted at the letter, every box and run in it
set at the
letter's used size; "These used font size calculations do not affect the
computed font-size" (§7.2). The letter's edges are its fragment's; each box in
it is a fragment in the letter's, with its own edges, from that paragraph's
one line. A letter with no text, which the property applies to as to any
other first-most box, has a content box that fits "the specified sink" and
"the glyph outlines of all the glyphs it contains" (Sizing the Initial Letter
Box), none: it is as tall as any letter at its used size (its font's content
area, which holds the sink) and as wide as its edges. Its content may hold
atomic inlines, forced line breaks and ruby too: its paragraph is made of them
as any other is, the atomic inlines being the block container's, laid out
before it, and placed in the letter's fragment of the line they are on. A
ruby container that is itself the letter is laid out the same way, as ruby in
its own paragraph, and not as a ruby of the block's. Its
content box fits "the margin boxes of any atomic inlines it contains" (Sizing
the Initial Letter Box), and its ruby annotations, both above and below its
glyphs' content area: its glyphs stay where its alignment puts them (Block-axis
Positioning aligns the letter by them), so taller content raises its box, and a
letter raised so moves the lines down. A ruby annotation in it is set at its
used size, as everything in it is (below). A forced line break breaks it into
lines (above).

A box in the letter whose computed font-size is not the letter's is set at
the letter's used size too. Font Sizing of Initial Letters calculates "the
font size used for sizing the initial letter contents", says "These used font
size calculations do not affect the computed font-size, and therefore have no
effect on the computation of em length values", and then asks "What about
inheritance to descendants?" (ISSUE 4988). The reading built is the one the
first sentence gives: there is one used size, for all of the contents, a
descendant's included, so a descendant's own computed font-size changes no
glyph in the letter; it, like the letter's, still resolves the descendant's
`em` lengths (its padding, say). Neither pinned browser makes a span an
initial letter (corpus `initial-letter-descendant-size`, ruled against both).
`font-size-adjust` changes no glyph there either, on the letter or in it: the
used size is what the section calculates, and adjusted again it would not fill
the lines. The body's own adjustment is in the cap height the letter is measured
to. (Chromium sets a letter with a value of its own at the adjusted computed
size, 20px where two lines need 45px, and one whose value is `none` as here.)

An atomic inline there (an inline-block or a replaced element) is an *atomic
initial letter* (Initial Letter Layout: "the sizing of the box ... and layout
of the contents within the box follows the usual rules: it is primarily the
positioning of the box which is special"). Box generation marks it
(`glay__box_atomic_letter()`, and its `::first-line` twin) once its values are
taken. Its automatic block size is definite: "if the box has an automatic
block size (height: auto), then its block size is determined as for an inline
initial letter with border-box alignment" (Sizing the Initial Letter Box), its
border box spanning the root inline box's over alignment point on the first
line to its under point on line `size` (`glay__inline_letter_block()`, from
the block container's styles and fonts alone). The block mode takes it as a definite height (a percentage of
an indefinite basis included), the replaced sizer as a preferred size, and an
aspect ratio transfers it, in layout and in a contribution alike; its min and
max hold it. Its alignment points are "its over and under content-box edges"
(§7.3), or its border edges under `border-box`: its under point on the root
inline box's under point `sink - 1` lines below the first, with its block-end
padding and border below that. In its line it is the letter object, as wide as its margin
box (`initial-letter-wrap: none`, and `first` followed by a space, which
"behaves as none"); a length "behaves the same as first except that the
adjustment to the first line is given explicitly", so it moves the first
line's start only where no space follows (an inline letter's too).

The root inline box's alignment points, wherever layout aligns a letter itself
(an atomic letter, and any letter's border box under `border-box`), are
layout-inline's (`glayinline_initial_letter_alignment_points()`), the ones its
own sizing of an inline letter's glyphs uses: for `alphabetic` the cap height
and the alphabetic baseline, for `ideographic` the ideographic character
face's edges (the ascent and descent where the font has no BASE `icft` and
`icfb`, as Appendix A allows), for `hanging` the hanging baseline (`.6em`
without a BASE `hang`) and the alphabetic baseline, and for `leading` the
half-leading edges of the line.

`initial-letter-wrap: all`, and `first` where no space follows (which
"behaves as for all on the first line"), fit the lines to "the initial
letter's glyph outline", which the text does not define for an atomic inline.
The reading built takes its margin box as that outline: Sizing the Initial
Letter Box sizes an inline letter's content box to "The glyph outlines of all
the glyphs it contains ... as well as the margin boxes of any atomic inlines
it contains", counting an atomic inline's margin box where a glyph's outline
would be. `shape-margin` expands the outline and "the resulting outline is
clipped by the initial letter's margin edges", so both values lay out as
`none` does. Neither pinned browser makes an atomic inline an initial letter
(corpus `initial-letter-atomic-outline`, ruled against both).
Where `shape-outside` is set, "`shape-outside` is used instead of the glyph
outline" (§7.7), for any letter: its shape is made as a float's is and held in
an exclusion space of its own, which the lines beside it ask as they ask one
with a float ("Lines beside a shape", below). The letter is as wide in its line
as its exclusion on the first line, and stays at the line's start where that is
less than its box. While the block is measured it takes its margin box, as a
float with a shape does.

One orthogonal to its block container is laid out too. "If the box has an
automatic block size (height: auto), then its block size is determined as for
an inline initial letter with border-box alignment": the parenthesis names the
physical height, which in a horizontal block container is the box's own
inline size, while "block size" read in the box's own writing mode is its
width. The reading built is the one the rest of the sentence decides: a size
"determined as for an inline initial letter" is the span from the over
alignment point on the first line to the under point on line `size`, which
lies in the block container's block axis, and is a size only there. So an
orthogonal letter's automatic size in that axis, its own inline size, is the
span, definite, and held by its min and max
(`glay__fit_inline_size()`'s `letter_inline`); its own block size is its
content's, as any orthogonal box's (CSS Writing Modes 4, 7.3). An inline
replaced element is sized in its block container's axes whatever its writing
mode, which is the same reading. Neither pinned browser makes an atomic
inline an initial letter (corpus `initial-letter-atomic-orthogonal`, ruled
against both).

*`text-box-trim`* (CSS Inline 3 §6.1). An inline formatting context's first
line box is trimmed at its over side when its container, or a box up the
first-line chain with no block-start border or padding below it, has
`trim-start` or `trim-both`; its last line box at its under side likewise
with the last-line chain and `trim-end`. The chains pass through a flow root
as the first formatted line does, and through an inline box into a block that comes
first or last in it (what is left of the inline box there makes no line box,
unless it has an inline-axis edge), where a `::first-line` does not follow in
either pinned browser. A clamp point (CSS Overflow 4) ends every last-line chain
up to the line-clamp container: the last line before it is the last line, since
what is suppressed "does not affect layout". The text: "Like ::first-line, this property does not
apply to, or propagate through, flex, grid, or table formatting contexts". The
edges are the container's
`text-box-edge`, and the amounts `glayinline_text_box_trim()`'s, against the
root inline box's font on that line. The lines move up by the first and the
block's content ends short by the last. On an inline box, a ruby box or a box
in an annotation, its content area is trimmed to its own `text-box-edge` on the
sides `text-box-trim` names (layout-inline's `content_over` and
`content_under`), block-start being the line-over side but in `vertical-lr`;
the line's height is not changed. An initial letter's box is one of these
(above).

*Decorations* (CSS Text Decoration 4 §2.1) move nothing; layout records what
the painter needs to draw them where they belong. For each span of a
paragraph it keeps the list of decorating boxes, innermost first: from the
box its text is in, up through every box whose `text-decoration-line` is not
`none` (an anonymous box shares its parent's style and a text run its
element's, so each is counted at its own box), to the nearest atomic inline,
whose ancestors' decorations do not reach its content. On the first formatted
line a `::first-line` that decorates is one more, just inside its element, as
a record with `first_line` set. An atomic inline and an outside marker have no list, nor what is in
the marker, which is out of flow; an inside one is an inline box as any.
The list is a run's `decorations` in the text accessor ("The text accessor for
painting", below), each record naming the box and the style that decorates, which
the painter draws from with the face's metrics. It names the box whose font that
is too (`font_box`): the box itself where it is an inline box of the text's block
container, else that block container, because a decoration of a block, or of an
inline box that a block splits, is propagated to the anonymous inline box of the
block the text is in (2.1). Chromium does that; Firefox keeps the outer box's. On a `display: contents` element,
which has no box, it does nothing: decorations "have no effect on descendants
when specified on an element with display: contents" (CSS Text Decoration 4,
2.1).

*The box accessor for painting* (`paint_box.h`). A percentage `padding` is a
percentage of the width of the containing block (CSS Box Model 3, 5.1); an
absolutely positioned box's is of its containing block's padding box, and an inline
box's of the block it is in. A painter that needs the content box of a box
(`background-clip: content-box`, a replaced element's `object-fit` box) cannot work
that out from the fragment's rectangle, so `glay_fragment_padding()` gives what layout
used, physical in the order top, right, bottom, left, the element's zoom in it, read from the
box's own fragment. It is the record the CSSOM's used `padding` is read from (design.md,
13), made callable; a line's fragment, which is no box's, and a fragment of a mode that
records none say false and leave the output alone. Flex and grid containers and their
items record theirs; a table's grid and cells do too. `tests/unit/test_paint_box.cpp`
checks the arithmetic against the specification's (blocks, inline boxes, absolutely
positioned boxes, a replaced element, flex and grid, lengths, zero, the writing modes, zoom), and plants the
sides rotated, a percentage kept as a length, and the box's own width in place of its
containing block's, each seen to fail the check the clean accessor passes.

*The text accessor for painting* (`paint_text.h`). A painter draws the text of a
line without laying it out again, so layout gives it what it holds, read from the
line's fragment (the `fragment` of a `GLAY_PAINT_TEXT` item) without a copy, valid
as long as the layout result is. `glay_fragment_line_text()` says whether a
fragment is a line and gives its layout-inline line, the paragraph's text the line's
byte offsets index, its run and annotation counts, whether it is the block's
first formatted line set in its `::first-line`, visually suppressed (a line after a
clamp point, which the paint list leaves out), phantom, whether it holds the block
overflow ellipsis and the ellipsis's bytes, and whether `text-overflow` marks it.

`glay_text_run()` gives each run of the line, text or not: its layout-inline run
(face, glyphs with their cluster bytes, orientation, leader copies), what it is
(text, marker, atomic inline, leader, block ellipsis, initial letter's object,
another object, a line-end hyphen, a truncation mark), the box it is of and the
style it is drawn in, the effective zoom of that style, the byte of the box's text
it begins at, its rectangle in the fragment's physical px, how far `position:
relative` moved it, the origin that turns a glyph's paragraph coordinates into the
fragment's, the quarter turns of its glyphs (0, or 1 clockwise and 3
counterclockwise, about each glyph's origin), whether the line is a column, whether
`text-overflow` hides every glyph of it, and its decorating boxes. The displacement
is the sum, over every inline box around the run, of the offset `position: relative`
gives it (CSS Positioned Layout 3, 3.3), taken in the line's flow and given
physically: it is in the rectangle (which is what the paint list holds) and not in
the glyphs, so a painter that draws glyphs adds it. `text-overflow` and clamping
move nothing (a line with no text box has one paint item for its marks, its block container's, and an
atomic inline a mark hides has none), and a sticky shift is the paint chain's. A leader's copies are moved
with its box; an atomic inline's displacement is its own fragment's. A ruby annotation's
(`glay_text_annotation()`) is that of its own box and the boxes it is in, not its base's, and that of a run of its text
(`glay_text_annotation_run()`) also that of the boxes inside it; an
emphasis mark's is its text's.

The box of a text run is the text run's box, whose parent is the inline box it is in
(or an anonymous one). The text of a box that is an inline box of its own, a
`::before`, a `::first-letter` or a marker inside, is a run of that box, painted
and moved with it. `style` is the style the run is set in: its box's, and on a
first line where the `::first-line` changes something layout reads (a font, a
line height, spacing), `color` or `text-shadow`, that style as box generation
made it on the line. The inline boxes on that line have the same styles
(`glay_box_first_line_style()`), which a painter draws their fragments there in.
A run's style lasts as long as the box tree does,
except under `display: contents`, where it is the box's.

Each box that holds text says where in its text node's data it is
(`glay_box_text_source()`): a text run is the whole of the node's text, or where a
`::first-letter` took part of it the part before the letter, the letter's box's
and the rest after it, each with its byte offset in the node. Text that is not a
slice of one node's data has none: generated content and an element's own text. The
paragraph's text is the text of its spans, one after the other and uncollapsed (a
collapsed space is a glyph of no advance, its cluster the byte of the source
space), so a byte of the paragraph is a byte of its box's text at the offset from
its span's start and a byte of the node's data at the box's offset more.
`glay_text_source()` maps a byte to its box, kind, byte in the box and byte in the node;
`glay_text_range()` maps a range of a node's data (a selection, a registered
highlight, a spelling error, a found match) to the bytes of the line's paragraph it
covers, across the boxes the node is in; `glay_text_utf16_to_utf8()` and
`glay_text_utf8_to_utf16()` convert a DOM range's UTF-16 offsets to and from the
node's UTF-8 bytes. Annotation text is white-space processed and not source text, so
an annotation maps to its base's bytes and its own box, not to bytes of a node.

`glay_text_decoration_layout()` is layout-inline's decoration geometry over the
paragraph and layout of the line, for the bytes of a run, clipped to the line:
the caller gives the kind, offset and thickness it read from the face, and gets
the visible segments with the skip-ink gaps. `glay_text_overflow()` gives the
`text-overflow` marks (each laid out as a paragraph of its own, with its position)
and the clusters they hide; `glay_text_letter()` the glyphs of an initial letter's own fragment and
`glay_text_letter_origin()` where their coordinates begin in it; the letter's
fragment is a line of its own to every function that takes a line's, so its
runs, styles, decorations and emphasis marks are read as any line's; `glay_text_leader()` the string of a leader run, whose
`leader_count` copies stand `leader_pos` along the line, one string's advance apart;
`glay_text_annotation()` each ruby and emphasis track of the line with its
rectangle, runs and kind, the annotation's box and its container's (none for an
emphasis mark, whose owner is the box of the text it marks), the style of that box,
and the displacement of its own boxes. An annotation's text can be in boxes of its own, so
`glay_text_annotation_run()` tells each run of it, and of the annotations nested in it, as
`glay_text_run()` tells the line's: its box, style, displacement and decorating boxes, and
the paint list has an item for each. What decorates it ends at its annotation container: a
decoration of the ruby, or of what the ruby is in, is "propagated only to the ruby base" (CSS Text
Decoration 4, 2.1). Under `ruby-align: space-around` the room at the two ends of the annotation is
part of its text's spread, which a decoration covers, and the runs there say how much it is.
`glay_text_annotation_box_shift()` is `glay_text_box_shift()` among the annotation's boxes, from
the outermost one's baseline: an underlined `rtc` whose `rt` has a `vertical-align` is underlined
by that `rt`'s baseline.

*Highlight pseudo-elements* (`::selection`, `::target-text`, `::search-text`,
`::spelling-error`, `::grammar-error`, `::highlight()`) make no box, so they are not
`GLAY_Pseudo` values, which each stand for a box. The styled tree has an optional
`highlight_style` callback that answers an element's style of one of them with the
highlight cascade and its per-element inheritance (CSS Pseudo-Elements 4, "Cascading
and Per-Element Highlight Styles"), and `glay_context_highlight_style()` asks it;
`glay_context_box_element()` gives the element of a run's box to ask it of. The
adapter for markup answers through the document's computed style of the pseudo-element
selector. Which text a highlight covers is the caller's: it names a node and a
range, and `glay_text_range()` resolves it.

*Restyles.* An element that had, or now has, a `::first-line` or
`::first-letter` that sets anything rebuilds the boxes, as does a change of an
element's `text-decoration-line` or `text-box-trim`, which reach past its own
box.

**Vertical text and bidi** (step 3.3g; CSS Writing Modes 4 §2 to §5 and §7;
CSS Inline 3 §3 and §4; CSS 2 §8.6 and §9.10).

*Columns.* In a vertical writing mode layout-inline sets each line as a
column: its length is the block container's content height, its thickness its
line height, and its text runs down it (up it in `sideways-lr`, whose lines
read from the bottom) from the inline-start side, the bottom under `direction:
rtl` (the top in `sideways-lr`). The columns stack in the block direction, from
the right in `vertical-rl` and `sideways-rl` and from the left in `vertical-lr`
and `sideways-lr`. Line fragments stay logical: a column's inline size is the
container's content height and its block size its thickness, which
glay_logical_to_physical() turns into the physical column. `text-orientation`
(mixed, upright, sideways) is passed for the paragraph and for each span, an
inline box's own; `upright` makes the used direction `ltr` and its characters
strong left-to-right (§5.1). `text-combine-upright` sets its text in one em of
the column.

*Baselines.* Under `mixed` and `upright` in `vertical-rl` and `vertical-lr`
the `auto` dominant baseline is central (CSS Inline 3 §4.1), and in the
sideways modes and under `sideways` it is alphabetic. A column is aligned as a
row is: each box on its parent's baseline of the dominant or named kind, shifts
toward the line-over side (the right, but the left in `sideways-lr`), and the
column as thick as its boxes' layout bounds about the root's baseline. An inline
box's content area is its font's ascent and descent about its own dominant
baseline, with its block-axis padding and border outside it, the block-start
side the right in the `-rl` modes and the left in the `-lr` ones. An atomic
inline is aligned by its own baseline of the kind its parent's dominant baseline
(or its alignment) names: one of the other axis, or one with no line, by the
baselines A.3 synthesizes from its margin box (the middle for central, the
line-under edge for alphabetic), and it thickens the column it is wider than.
`text-box-trim`, `text-fit` and a `::first-line` of another font or line height
apply to columns as to rows.

*Bidi.* An inline box's computed `unicode-bidi` and its used direction are its
box's in layout-inline's tree, which opens the embedding, override or isolate
round all its content, nested in the boxes round it and opened again after a
paragraph break (CSS Writing Modes 4, 2.4.4: embeddings and isolates are closed
at a forced paragraph break and reopened on the other side of it). A block
container's `unicode-bidi` and direction are its paragraph's: `bidi-override`
and `isolate-override` override each of its bidi paragraphs in its direction,
and under `plaintext` each bidi paragraph takes the direction of its first
strong character outside isolates (UAX #9, P2), left to right where it has none
(P3: CSS Writing Modes 4 sets the direction "rather than by the direction
property"). Each line's base direction is layout-inline's
(`GLAYINLINE_Line::rtl`): the block container's direction, except under
`plaintext`, where it is the direction of the bidi paragraph the line holds
content of, and for a line with no strong character the line before's, the first
line taking the block container's (CSS Text 3, 7.3). That direction, not the
block container's, places the line's start and end: its alignment, its
`text-indent`, its hanging punctuation and its `text-overflow` end edge (where
one value is given; two values are the line-left and line-right edges). An
outside marker's side is not the line's: `marker-side` names the list item's
directionality or its parent's (CSS Lists 3, `marker-side`). Both pinned
browsers align a line with no strong character by its paragraph's direction,
against 7.3, and the corpus rules for the text. A paragraph whose text is
reordered can split an inline box apart on a line (CSS 2 §9.10; Inline boxes,
above): its fragments on the line are its pieces there, in visual order, each a
fragment of its own.

*Intrinsic sizes.* A vertical block's min-content and max-content heights are
layout-inline's two sizes of its column text, its longest unbreakable piece and
its whole length (CSS Sizing 3), as a horizontal block's widths are.

*Initial letters in columns* are laid out as in rows along the block axis: its
size, baseline, box, sink, raise and exclusion are distances from the
block-start edge of the first line box (layout-inline's
`GLAYINLINE_InitialLetterFrame`, given the block's writing mode and the
dominant baselines of the body's paragraph and the letter's), its advance and
its lines run down the column (up it in `sideways-lr`), and only where its
fragments are placed are they mapped to the column's physical sides. Its
content area is its font's ascent toward the line-over side and its descent
toward the line-under side, and `border-box` puts its alphabetic baseline that
far from its border box's block-start edge. In `vertical-lr` the line-over side
faces the block end: the alignment points are layout-inline's reading there,
the letter's under point on the first column's and its over point on the
sink's, so its descent faces the block start, and a face whose descent reaches
past the first column's half-leading and descent puts its margin box before
the block start, which moves every line toward the block end (§7.4.1, as a
raised letter does). An initial letter on any dominant baseline is measured
from the dominant baselines of the body's paragraph and its own: its alignment
points are its face's and the body's, so it lies where it would on alphabetic
baselines.

In quirks and limited-quirks mode an inline box the line height calculation
quirk sets aside is one of layout-inline's boxes with its strut not counted
(The line height quirks, above), so its `unicode-bidi` is opened round all its
content as in no-quirks mode (step 3.9f; before it, the box was left out of
the tree and its control opened round each text run, refusing what that could
not carry).

**Replaced elements** (step 3.4; CSS 2 §10.3.2, §10.3.4, §10.4, §10.6.2,
§10.7; CSS Images 3 and 4; CSS Sizing 4 §4.4, §5, §7; CSS Generated Content 3
§2; CSS Lists 3 §3; CSS UI 4 §7.1; the HTML Standard's rendering section). A
replaced element's content is the caller's: the styled tree's `replaced` says
whether an element is replaced and measures it, and `image` measures a CSS
`<image>` (§10). A measurement gives what the content has of a natural width,
a natural height and a natural ratio, and, as the caller knows them, a
baseline (a widget's text), whether it is a raster image and its own
resolution, whether its orientation data turns it a quarter, whether it is a
devolvable widget, and an embedded document's internal layout size. Layout
applies the properties to it itself, so that a change of them is a style change
and not a new measurement: `image-orientation: from-image`, the initial value,
swaps the natural width and height of a quarter-turned image, and `none` does
not (markup takes no angle and no `flip`, as no browser does);
`image-resolution` scales a raster image's natural size by its resolution
(`from-image` the image's own, else the one given, else 1dppx, the initial
value), and `snap` rounds that resolution to the nearest one that maps an image
pixel to a whole number of device pixels, `GLAY_Environment`'s
`device_pixel_ratio` of them to a CSS px (the nearer of the two around it, a
tie to the larger; boxes are made again when the ratio changes);
`frame-sizing` other than `auto` takes the document's internal size in the
axis it names, its logical keywords by the element's own writing mode (the
size is the caller's to measure, below); and
`object-view-box` (CSS Images 5, 4), on an element with both a natural width
and height, resolves its `inset()` (to which markup computes `xywh()` and
`rect()`) against them and
makes the view box's size the natural size and its ratio the natural ratio (a
view box of no or negative size, which the draft leaves undefined, has no
effect). Placing the contents in the view box is painting's (5).

**A frame sized by its content** (CSS Sizing 4, "Responsively-sized iframes") is two layouts of two documents, which the caller
drives. It lays the page out, lays the framed document out in the frame's content box, and, where `glay_frame_sizing()` names
an axis and the document opted in (markup's `gmark_html_responsive_embedded_sizing()`), gives the frame
`glay_result_content_size()` of that layout as its internal size, reports ::GLAY_CHANGE_REPLACED and lays the page out again.
The framed document is then laid out in the new frame with its initial containing block locked, in that axis alone (CSSWG,
2026-11-11), at what it was (`GLAY_Environment::icb_height`): percentages do not change, so the size does not run away;
fixed boxes are of the frame, which the initial containing block's fragment has the size of, and viewport units are the cascade's, which the caller gives the frame's size. The measured
size is how far the content reaches, not CSSOM View's "scrolling area", which is never smaller than the viewport: Chromium 159
and the web-platform-tests measure it so. Chromium locks the block only while it measures, and paints percentages of the new
frame; layout follows the text. Firefox 162 has no `frame-sizing`. When to measure (at `DOMContentLoaded`, at `load`, at
`requestResize()`, and afresh after a navigation to another origin) is the caller's, which alone runs scripts and loads
documents.

A replaced element makes a replaced box: inline-level, an atomic inline, set in
its line like any other (§12, "Atomic inlines"); block-level, a block-level box
in normal flow. A replaced box is a leaf, laid out by the replaced mode
(`replaced.c`), which sizes it and gives it its baselines: a measurement's
baseline, else, as CSS 2 §10.8.1 has it for a replaced element, none, so that
an inline one sits on its bottom margin edge. Its size is found in physical
axes, where the natural sizes are, and given in its containing block's: CSS 2
§10.3.2 and §10.6.2 for each axis, the natural size where there is one, the
other side through the ratio where one side is known, and the default object
size where nothing is, 300px by 150px (CSS Images 3 §4.3; the HTML Standard
gives no other). A ratio with no natural size takes, as CSS 2 §10.3.2
suggests, the stretch-fit inline size of a containing block whose size does
not depend on it; where it does (the box's own intrinsic contribution), the
width is undefined there and a box whose width and height are `auto`
contributes nothing, held to its min and max, as both pinned browsers have it
(so does one whose height is a percentage of an indefinite size; one with a
percentage in its inline axis contributes the default object size of that axis,
as Chromium does). With a ratio and both sizes
`auto`, §10.4's constraint table resolves the min and max sizes; otherwise
each axis is clamped by its own. A block-level replaced element's inline
margins are §10.3.4's, the equation of §10.3.3 with its used width. The
intrinsic keywords are the natural size, or the default object size, or the
other axis's definite preferred size through the ratio. A replaced box's
min-content and max-content contributions are its outer size under each
constraint: a cyclic percentage in its preferred or max size resolves against
zero for the min-content contribution (CSS Sizing 3 §5.2.1, the "compressible"
replaced element) and behaves as its initial value for the max-content one.
The compression is of the element's own inline size: in an orthogonal one the
containing block's inline axis is the block axis, where such a percentage is
`auto` or `none` (both browsers). With a ratio, a content keyword is the
automatic size, held to the min and max sizes of both axes as `auto` is; as a
min or max size it is the natural size held to the other axis's own limits
(Chromium; Firefox so for `width: max-content` and the block axis's preferred
size).

A form control that is not drawn as a button (`select`, `textarea`, `progress`,
`meter`, `marquee`, and an `input` other than a button, submit, reset or
date-like one; `GLAY_HtmlRendering::button_input`) is compressible too (CSS
Sizing 3 §5.2.2), though it is not replaced to layout: a cyclic percentage in its
preferred inline size is zero for its min-content contribution. Against the text,
one in its max inline size stays `none`, as in both pinned browsers
(csswg-drafts issue 5665). Where they differ, over checkboxes, radio buttons and
the `month` and `week` states, the text is followed for the first two and
Chromium's date picker for the last. A `range` input whose width or height is a percentage
has no min-content size in that axis either, so `min-width: min-content` or
`min-height: min-content` is zero for it (csswg-drafts issue 15140; both pinned
browsers, a flex column's `min-height` excepted, where they differ).

An absolutely positioned box whose insets give its block size is measured with
that size: a percentage of it, in a replaced element's height, goes through the
ratio into the width the box is fitted to (both browsers).

`aspect-ratio` (CSS Sizing 4 §5) is the box's preferred aspect ratio: a
`<ratio>` alone replaces a replaced element's natural ratio, and is of the
border box under `box-sizing: border-box`; with `auto` the natural ratio is
used where there is one, else the `<ratio>`, of the content box; a degenerate
ratio is `auto`. On a replaced element a `<ratio>` alone also sets aside the
natural size of the ratio-dependent axis, the block axis when both sizes are
automatic ("an unspecified natural size in that dimension"). On a block-level
or atomic non-replaced box, an automatic block size is ratio-dependent: the
used inline size through the ratio, definite, so that a child's percentage
resolves against it and its margins do not collapse through it. Its automatic
minimum is its content's block size, capped by its max (§5.3), unless its
`min-height` is not `auto` or it is a scroll container (`overflow: clip` makes
none, and keeps the floor). That content size is an automatic height's, so
it ends at the last child's border edge and leaves its margin out (both
browsers). A content keyword is an automatic block size here, the ratio's size
and not the content's in `min-height` and `max-height` too, and in a vertical writing mode
the ratio is taken along the box's own axes. An
automatic inline size with a definite block size (a length, or a percentage
of a definite containing block) is that through the ratio, for the used size,
shrink-to-fit sizing and the intrinsic contributions alike (§5.1), and the
content keywords are that size too. Its automatic minimum is then its
min-content size, capped by its `max-width`, unless it is a scroll container
(§5.3). Where the block size is not definite, its definite `min-height` and
`max-height` are carried through the ratio and hold an automatic or
content-based width: the minimum capped by a definite `max-width`, the maximum
floored by a definite `min-width` and by the carried minimum (§5.4). A width
that is definite, `stretch` among them, is not held. A flex item's
content-based main size is held in the same way by its cross limits, and its
content size suggestion is at least what its content needs. `contain`
(§7.1) is contain-fit sizing for a box with a ratio: the largest size with the
ratio inside its containing block, each side held to its max first, an
indefinite side infinite; for a replaced element both axes at once, for a
non-replaced box the inline axis against the containing block's block size and
the block axis from the used inline size. Without a ratio it is `stretch`.

`appearance` (CSS UI 4 §7.1): `none` turns a devolvable widget into an ordinary
element, laid out from its children; `auto` and the compatibility keywords
keep the caller's widget, which layout sizes as replaced. The initial value is
`none`; the HTML user-agent sheet gives the form controls `auto`.
`object-fit` and `object-position` place the content inside the content box
layout sized and change no size: they are painting's (§9's ledger).

**Outer display types on a replaced element** (CSS Display 3 §2.1: "Outer
display types do affect replaced elements"). `run-in` makes it an atomic
inline that joins the block box after it as a run-in element does, and is an
atomic inline in its own line without one. `list-item` makes it a list item
that increments `list-item` (CSS Lists 3, 4.5), and its `::marker` makes no
box: a replaced element's content is not CSS's (2.2), so there is nowhere to
put one.

**An element nothing measured.** Where the table has no `replaced`, an HTML
`img` that does not represent text, `video`, `canvas`, `iframe`, `embed` or
`audio`, and an SVG `svg` (by `element_name`, which gives an element's local name
and namespace), is still replaced content, with no natural size and no ratio: CSS 2's
300px by 150px where its style gives no size. The layout result names each such
node once (glay_layout_result_diagnostics(), ::GLAY_DIAG_MISSING_MEASURE), and
a context made with `strict_diagnostics` fails such a layout with
::GLAY_ERR_INVALID. A table with the callback has answered: an element it says
is not replaced is an ordinary one. In a tree without `element_name` no element
is an SVG `svg`, so one with no `replaced` is laid out as any element.

**Generated images.** An element whose `content` is a single image is replaced
by it, and so is a pseudo-element whose `content` is one (CSS Generated
Content 3 §2, `<content-replacement>`): the pseudo-element's own sizing
properties apply to it. An image that fails to load (the styled tree's `image`
says it is invalid) makes it replaced with a natural size of 0 by 0, what the
section leaves undefined, and which is "nothing". An image among other content
is an anonymous inline replaced element in the pseudo-element's box, between
the text before and after it; one that fails to load is skipped, as the section
says. An anonymous replaced element's non-inherited properties are their
initial values (no margin, border or padding, automatic sizes, no
`aspect-ratio`, `vertical-align: baseline`); `image-orientation` and
`image-resolution` are inherited, and read from the pseudo-element's style. A
marker image (`list-style-image` that loads, CSS Lists 3 §3) is an anonymous
replaced element followed by a space in the ::marker box, sized by CSS Images
3's default sizing algorithm alone, with a default object size of 1em square,
so a ratio with no natural size is contained in that square; one that fails to
load leaves the marker string of `list-style-type`. A `display: contents`
replaced element makes no box (CSS Display 3 §2.7: it computes to `none`).

**The HTML Standard's rendering rules.** A `center` element, and an element
whose `align` attribute markup reports (`gmark_css_html_alignment()`), align
their block-level descendants: a box in normal flow whose inline margins are
both not `auto`, over-constrained by the equation of CSS 2 §10.3.3, has the
leftover put on the side the alignment says (`left` and `right` the physical
sides; a center alignment halves it), down the tree until an element sets
another. An `img` whose `align` is `middle` (or another value markup reports
as aligning its middle) has its baseline at the middle of its margin box, so
that its vertical middle is on its line's baseline. A `marquee` whose
`direction` is `up` or `down` has a natural height of 200px, which its
automatic height is. An `img` the caller says represents text (its `alt`, with
no image to show) is laid out as that text in an inline box, as the rendering
section's "Images" has it.

A `details` (step 3.9d4; the rendering section's "The details and summary
elements", CSS Pseudo 4 §9.4) is laid out as its shadow tree has it: first its
first `summary` child, wherever that is among its children, then its
`::details-content`, a box of the `details` (`GLAY_PSEUDO_DETAILS_CONTENT`)
generated as an element's would be from the style markup gives it, whose
children are every other child of the `details`, text included, in tree order.
They inherit from the slot, on a `::first-line` too (the slot is made there
with the line's style as its first-line parent, whether it is a box or
`display: contents`). The user agent sheet gives the slot `display: block`, and
`content-visibility: hidden` when the `details` is closed, so a closed
`details` skips its contents (3.6's containment) and its slot keeps only its
own margins, borders and padding. Its display, edges, sizes and the rest are
its own, so a slot can be a flow root, an inline box beside an inline summary,
`display: contents` (no box), `none`, or a query container. A `details` with no
`summary` child has its default summary (`GLAY_PSEUDO_DEFAULT_SUMMARY`), a list
item whose `::marker` (`GLAY_PSEUDO_DEFAULT_SUMMARY_MARKER`) is the disclosure
triangle markup's style gives it, and whose text is the context's
(`GLAY_ContextOptions.details_summary`, `Details` by default: the Standard
leaves it "implementation-defined (and probably locale-specific)"). A change of
`open` is a change of the `details`' style. The slot is an element-backed
pseudo-element (CSS Pseudo 4 §9.4), so it has the pseudo-elements an element
does, each styled by its selector from the slot's style: a `::marker` when it
is a list item (`GLAY_PSEUDO_DETAILS_CONTENT_MARKER`), and a `::before` and
`::after` (`GLAY_PSEUDO_DETAILS_CONTENT_BEFORE`, `_AFTER`), its first and last
children, generated as an element's are (a run-in one runs into the block box
after it in the slot, a list item one has its own marker,
`GLAY_PSEUDO_DETAILS_CONTENT_BEFORE_MARKER` and `_AFTER_MARKER`), and skipped
with the rest of its contents when the `details` is closed. On a `::first-line`
the default summary is made from the line's style as an element is. The slot's
own `::first-line` and `::first-letter` (`GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LINE`
and `_FIRST_LETTER`) are a block container's, built as an element's are below:
the first styles the slot's first formatted line, and the second is an inline
box of the `details` and that pseudo-element around the slot's first letter,
nested in the box the letter is in. The `details`' own `::first-line` and
`::first-letter` are those of its first formatted line, the summary's, and do
not reach the slot. A pseudo-class after `::details-content` (CSS Pseudo 4 lets
one follow an element-backed pseudo-element) is the slot's state: markup
derives `:defined`, `:read-only` and `:has-slotted`, and the caller gives the
dynamic ones (`:hover`, `:focus` and the like) through its own element
interface, markup's adapter options (`backing_state`), as it gives an
element's (`state`); a pseudo-class after a pseudo-element that is no element
(`::before:hover`, `::file-selector-button:hover`) is that pseudo-element's
own, `pseudo_state` there. Layout reads only the styles markup computes, so the
state reaches it in them.

**What is refused**, by name, the box's or the text's element named:

- An image in generated content or a marker image when the styled tree has no
  `image` (step `-`: the caller's to measure).

- No fonts in the options: `inline content (no fonts given)`; a style whose
  query matches no face: `font-family: no face matches` (both step `-`: the
  caller's to give).
- A style holding a value markup made from an assumed font metric, which is a
  unit of a font no face was matched for, or any with no `font_metrics` given:
  `ex units without the font's metric`, and likewise `ch`, `cap`, `ic`, `lh`
  and the root forms (step `-`). The reporting form lays the style out with
  the assumed value.
- The inline properties the property ledger refuses, on a style set in an
  inline formatting context (§9).
- An `offset-path` that is a `url()` in a styled tree without `url_shape`
  (`-`: the caller decides it; "Motion paths" below).
- `font-variant-alternates`: without the styled tree's `feature_values`, any
  function (`-`); and a value of a family whose own faces are not in the list's
  (below; `-`).
- `text-autospace: punctuation` (out: the pinned text defines it only by a
  reference outside the pin).
- `hyphens: auto` in a language no patterns were given for (`-`, above).

**Faces a style sheet describes** (`@font-face`, CSS Fonts 4 and 5). Layout reads
no such rule and loads no file: the caller does, and gives the faces through
`GLAY_Fonts::match` like any others. What a rule says of its face is in the face
itself (font's `gfnt_face_load_described()`): the characters it is for, so that
a list goes on to the next face for others; its line metrics; and `size-adjust`,
which scales "all metrics associated with this font" and the units made of them
(`ex`, `ch`, `cap`, `ic`, `lh`), and not the font size or `em`. Of the values
assumed for a face that lacks a metric, it scales that of `ex`, as both browsers
do, and not those of `ch` and `ic`: both leave `ic` alone, and for `ch` they
differ. A location on
its axes is given beside it (`variations`), and so are its features
(`features`), which come before every feature the style asks for ("Feature and
variation precedence"). To load the file of a rule, to leave out a face whose
file cannot be used, and to lay out again when one arrives are the caller's. The
query says which entries of `font-family` are names
(`GFNT_FontQuery::family_named`), because `"serif"` in quotation marks is a
family that a rule may describe and never the generic one.

Text that something else sets is in the document's fonts as well: that of an
inline `svg` element, which its renderer sets. `glay_context_font_for()` answers
for one character with the face, its place on its axes and its features, out of
the same table and the same kept answers, so that the renderer needs no fonts of
the page from the caller a second time.

**font-variant-alternates** (CSS Fonts 4, 6.8 and 6.9). `historical-forms` is
`hist`. The functions name feature indices through the family's
`@font-feature-values`: `stylistic()` is `salt` *n*, `styleset()` `ss`*nn* for
each index its names give (1 to 99; others enable nothing),
`character-variant()` `cv`*nn* set to its second value or 1 (the first 1 to
99), `swash()` `swsh` and `cswh` *n*, `ornaments()` `ornm` *n*,
`annotation()` `nalt` *n*. A name is case-sensitive; one the family does not
define, or with a count of values its type does not take, selects nothing ("must
be ignored when choosing glyphs"). The indices are "defined and used for a given
set of font families but ignored if fallback occurs", and "never apply to
generic font families": a family's own indices apply to its faces only.
layout-inline shapes each face of a span with its own list
(`GLAYINLINE_TextStyle::face_features`), so each face takes the features its own
family selects: each family of `font-family` is asked of the caller's table
alone, and a face of the span is the first family's that gives it (the face
object is the same in both answers, `GLAY_Fonts::match`). A generic family
selects none, and so do a face no family gives and the fallback provider's
faces, which no family names. A family that selects values and gives, alone, a
face the list does not hold is refused (`-`), and the span is set without the
values: a table that gives new face objects to each query and one that leaves a
family's face out of a list answer the same, and in the first the values would
otherwise be dropped unsaid. A family that matches no face, or selects nothing,
loses nothing and is not refused. Where every face takes the same list and no
provider can add one, the span is given that list alone. Both pinned browsers
select the same glyphs (`text-font-variant-alternates`).

**Intrinsic sizing** (step 3.5; CSS Sizing 3 and 4). The measure operation
(§5, §7) answers a box's min-content and max-content sizes in its own inline
axis, as border-box sizes, for a containing block whose flow is the space's.

- **An inline formatting context** is measured by layout-inline: the widest
  unbreakable stretch and the widest line between forced breaks, inline box
  edges counted where they fall, an atomic inline as one item of its
  contribution (above). layout-inline's two sizes leave `text-indent`
  out, so a paragraph with an indent is laid out at zero width and with no
  limit, and the size is its widest line with the indent that line has: the
  first line, each line after a forced break under `each-line`, and the other
  lines instead under `hanging` (CSS Text 4). A line never needs less than
  zero. A measured size rounds up (§2, rule 2).
- **A block container** takes the largest of its in-flow children's
  contributions, plus its own inline padding and border. A child's contribution
  is its outer size under a min-content or a max-content constraint: its
  margins (an `auto` margin is zero) and the size its sizing properties give,
  where an automatic size is the child's own measure. An anonymous block
  contributes its measure. An orthogonal child is laid out, and contributes its
  block size and its margins in that axis (CSS Writing Modes 4, 7.3).
- **Cyclic percentages** (CSS Sizing 3, 5.2.1): the children's percentages
  inside a measure are of the size being found, so they have no basis. A
  preferred size percentage behaves as `auto`, a max size as `none`, and a min
  size and a margin or padding percentage resolve against zero. A
  `fit-content()` whose argument is such a percentage is `fit-content` in a
  preferred size, `min-content` in a min size and `max-content` in a max size
  (CSS Sizing 4). `text-indent` and an inline box's edge percentages are zero
  in the intrinsic sizes (CSS Text 4). A box's own padding percentages are of
  the containing block in the space, which its measure then reports reading.
- **The keywords in the inline axis.** `min-content` and `max-content` are the
  box's measured sizes; `fit-content` fits them into the available space
  (`min(max-content, max(min-content, stretch-fit))`, with a min-content or
  max-content constraint giving that size); `fit-content(L)` fits them into L
  (CSS Sizing 4); `stretch` is the stretch-fit size, whose margin box fills the
  available space with `auto` margins as zero, and `stretch(L)` fits into L.
  Its room in the block axis is the containing block's: an anonymous block box
  passes on its own, and a body that fills the viewport in quirks mode offers
  the filled height, which stays `auto` to a percentage. A definite one goes
  through a preferred aspect ratio as a length does. The block-start margin of
  an in-flow block-level box counts as zero there where the containing block has
  no block-start border or padding and is not an independent formatting context,
  and the block-end one likewise (CSS Sizing 3, "Stretch-fit Sizing": it stands
  for collapsing with the parent's margin, whether or not the margins do). The
  parent says so in the constraint space, by the physical side
  (`stretch_joined`), so that it holds for a child of any writing mode: an
  orthogonal one's `stretch` in that axis is its inline size. Its automatic size
  and `fit-content` keep both margins, and so does `stretch(L)`, which ignores
  margin collapsing (CSS Sizing 4).
  Under a min-content or max-content constraint, which is how a contribution
  is found, `stretch` is the property's initial value. A preferred size is
  clamped by the max and then the min, which wins, and every one of them may be
  a keyword: a box asks for its measure only when one of them, or the automatic
  size of an orthogonal flow, needs it. `contain` is contain-fit sizing for a
  box with a preferred aspect ratio, and `stretch` for one without (below,
  "Replaced elements").
- **The keywords in the block axis.** In `height` they behave as `auto`, which
  is the content's height. In `min-height` and `max-height` they are the
  content's height, so they clamp nothing in a box whose height is `auto`
  (CSS Sizing 3, 3.2; the corpus's `sizing-block-axis-keywords`). `stretch`
  fits the margin box to the available block size, and is the initial value
  where that is not definite.
- **The measure cache.** Each box keeps its last two measure results, the most
  recent first. A request to measure is answered from one whose dependency
  report admits the new space (§4). A measure reads the flow always; the
  containing block's inline size only through the box's own padding
  percentages; the block-axis basis it derives its children's spaces from; the
  available block size, and which margins count as zero, when it stretches; the environment where an orthogonal
  flow fell back on the initial containing block, its own or a descendant's;
  and the space's scrollport where such a fallback read it (a scroll container
  hands its children its own, which is of its style alone). A measure asked by
  an orthogonal parent carries that parent's flow, which every measure reports,
  so it is never answered from a parallel one's result. A change that drops a box's layout results drops its measure
  results with them.

Where the two pinned browsers disagree, the corpus's rulings take the text.
Firefox ignores the intrinsic keywords in `min-height` and `max-height`
(`sizing-block-axis-keywords`), treats `height: stretch` as `auto`
(`sizing-stretch`, `sizing-stretch-block-margins`), ignores `stretch` in `min-width` and `max-width`
(`sizing-min-max-stretch`), and counts an indent on the first line only, and
on no line under `hanging`, in a min-content size
(`sizing-text-indent-each-line`). Its min-content size of a paragraph whose
inline box has edges is narrower than that inline box, so the box overflows
(`sizing-inline-box-edges`). Chromium follows the text in each. Neither
pinned browser takes `fit-content()` in `width`, so it is tested in the unit
tests only.

`calc-size()` (CSS Sizing 4, 7) is read on every sizing property. The property
behaves as its basis "for all purposes except resolution" (a nested
`calc-size()` as the basis inside it, and `any` as a length of zero, which the
calculation does not read), so everything that asks whether a size is
automatic, intrinsic or definite asks the basis. Where the basis resolves, the
calculation is applied to that size, in the property's box-sizing terms (a
border box under `box-sizing: border-box`), innermost first; its percentages
are of the property's basis, and of zero where that is indefinite (7.2). Where
the basis is automatic, so is the property, and the calculation is applied to
the automatic size once it is found: the stretched or fit-content inline size,
the content's block size after layout, an automatic contribution, the size a
replaced element's axis has with `auto` before its own min and max. A min whose
basis is automatic applies it to zero, the automatic minimum size of every box
sized here. A max whose basis behaves as `none` is none. An automatic height
the calculation changes is one a min or max changes: the last child's margin
stays inside, and an empty box it gives a height does not collapse through.
Markup does every interpolation; the result is computed again before layout
reads it.


**Overflow** (step 3.6; CSS Overflow 3 and 4, CSS Scrollbars 1, CSSOM View 1
§6). `overflow-x` and `overflow-y` are read with their computed pairing
(CSS Overflow 3, 3.1: `visible` beside `hidden`, `scroll` or `auto` is
`auto`, and `clip` beside them `hidden`). A box with `hidden`, `scroll` or
`auto` in either axis is a *scroll container*: it establishes an independent
formatting context, and its fragment carries a `GLAY_FragmentScroll`
(`fragment.h`) with the used value in each of its own axes, its scrollport
(the padding box less the scrollbar gutters), its overflow clip edge, the
four gutters, and which scrollbars show. Its fragment's overflow is then its
scrollable overflow, and `glay_fragment_scrolling_area()` gives the area its
scrollport scrolls over, which is what CSSOM View's `scrollWidth` and
`scrollHeight` report (the scrollport's size is `clientWidth` and
`clientHeight`). `clip` makes no scroll container: the box clips at its
overflow clip edge, which `overflow-clip-margin` moves from the box edge it
names (`padding-box` by default; a negative length shrinks the box), and its margins collapse as any block's.
A box that is no scroll container has a scrolling area all the same: its padding
box grown to what it holds, which `glay_fragment_unscrolled_area()` gives. Its
own fragment's overflow has its whole border box, its contribution to its
ancestors, and so is not that area. A `clip` does not cut it (both pinned
browsers).
`overflow` does not apply to an inline box.

*Scrollbars.* Their thickness is the caller's: `GLAY_Environment` gives the
thickness of a scrollbar and of a `scrollbar-width: thin` one, and `none`
takes none (the box stays a scroll container). What is used is the nearest whole
number of device px, the greater of two: 15px and 10px are 23 and 15 at a ratio
of 1.5, 19 and 13 at 1.25 and 26 and 18 at 1.75 in Chromium 159, and Firefox
162's 6px is 8 at 1.25. A box that reads it says so in
its dependency report. The scrollbar that scrolls the block axis sits in a
gutter at the inline-end edge, and the one that scrolls the inline axis at the
block-end edge, in horizontal-tb. A gutter sits between the border and the padding and comes
out of the content box, never out of a specified size: a box smaller than its
scrollbar keeps that size, and has no room for content. `scroll` shows its
scrollbar always; `auto` shows it once the box's scrollable overflow passes
its scrollport's end in that axis: the box is laid out, and laid out again
with the scrollbar when it does, which can make the other axis overflow in
turn, so a box is laid out at most three times, and a scrollbar once shown
stays. `scrollbar-gutter: stable` reserves the block-axis gutter on a scroll
container with no scrollbar there, and `both-edges` a second one at the
inline-start edge. An intrinsic size holds a gutter the box always has
(`scroll` or `stable`), and the gutter of an `auto` scrollbar that shows at
it: CSS Overflow 3 §5.1, "When the box is intrinsically sized, this reserved
space is added to the size of its contents", the UA starting "with the
assumption that no scrollbars are needed" and recalculating "if it turns out
they are". An intrinsic size is the box's size under a min-content or
max-content constraint (CSS Sizing 3), so the measure of a box whose
block-axis `overflow` is `auto` lays the box out at its max-content size, and
at its min-content size where that differs, as no scrollbar leaves them; each
at which the scrollbar shows holds its gutter. Those layouts are answers in
their own spaces, cached as any other, and what they read is part of the
measure's report but for the size they were given, which is the measure's own
answer. Under size containment in the block axis the box is sized "as if it
generated those scrollbar(s)" when content of its `contain-intrinsic-block-size`
would overflow it (CSS Sizing 4 §5.2.2), from its block size, min and max, and
shows one only when its real content overflows. Before step 3.9e2 an intrinsic
size held only the gutters the box always has, read from that section's
example, which is about a box sized by `contain-intrinsic-size`.

Which edge a scrollbar is on is UA defined (CSS Overflow 3, 3: "whether
scrollbars appear on the start or end edge of the box, is UA defined"), so
outside horizontal-tb it is the caller's: `GLAY_Environment`'s
`scrollbar_placement`. By default the horizontal scrollbar is at the physical
bottom and the vertical one at the physical right, in every vertical and
sideways writing mode and either direction, which is where both pinned
browsers put them (the corpus's `overflow-scrollbar-sides`), except that
Firefox puts a box's vertical scrollbar at the left in `vertical-rl` and
`sideways-rl`: `GLAY_SCROLLBAR_RL_LEFT` says so, and
`GLAY_SCROLLBAR_RL_LEFT_VIEWPORT` the same of the viewport's, which both put at
the right (`overflow-viewport-vertical-rl`). The bottom is the inline-end or
the inline-start edge as the inline axis runs down or up; the right is the
block-start edge in `vertical-rl` and `sideways-rl`, where a gutter there moves
the content after it. An orthogonal flow inside a scroll container falls back on its scrollport, which
the space carries down ("Writing modes" above).

*Scrollable overflow* (CSS Overflow 3, 2.2). A fragment's overflow is its own
rectangle grown by its children's contributions: a child that is a scroll
container adds its border box, any other its own overflow. A line box adds its
own rectangle, its text's extent past it (as layout-inline sets the glyphs,
before any transform), and its atomic inlines and inline boxes. A scroll
container's scrollable overflow is its padding box, its children's
contributions, and its in-flow content grown by its end padding in each axis:
the margin boxes of its in-flow block children, and the lines of its inline
content. Margins at the content's end that collapse (CSS 2, 8.3.1), those of
the last child's own content and of the boxes that collapse through after it,
count as the one margin they make (both pinned browsers); a margin that
`margin-trim` discards counts as specified. In an axis a box clips (`clip`, or any axis of a scroll container) the
overflow it adds to its ancestors stops at its overflow clip edge. An atomic
inline's own overflow on a line is counted as the line's in-flow content, so
the container's end padding is added past it; the in-flow content is as layout
placed it, before any transform, so the end padding is never added past what a
transform moves (both pinned browsers). A box a scroll container is the
containing block of, whose border box (as transformed) lies wholly within the
container's unreachable scrollable overflow region, before the scroll origin
in either axis (2.3; the origin is the scrollport's start, less what content
alignment made reachable; a box of no extent in an axis that ends on the
origin is not before it), adds nothing: CSS Overflow 3, 3.3 takes the border
boxes of the boxes "positioned not wholly within" that region, and "the
scrollable overflow rectangles of all of the above boxes", which is read as the
boxes so chosen, so the box's own scrollable overflow goes with it (both
pinned browsers keep what its descendants add, ruled against them; Firefox
keeps the box as well). Its margin box is in the in-flow content all the same.
A line counts whatever, with what is on it. The root, in the viewport, alike.
What has no area, by itself or through its transform, adds nothing, an empty line
box too (both pinned browsers); a box of no area with content that has some adds
the rectangle that holds both. Its margin box is still in-flow content, so a
tall block of no width makes its own scroll container scroll. A scrollport empty
in exactly one axis, past which nothing reaches in that axis, scrolls to
nothing, whatever its display: it makes a rectangle of no area with its content.
Both pinned browsers do so, and the text, which would count the content, is not
followed there. It is where the scrollport is empty in both axes, on which the
browsers differ.

*The viewport* (CSS Overflow 3, 3.3). The viewport takes the root's
`overflow`, or, when that is `visible` in both axes and the root is an HTML
`html` element, the first `body` child's whose `display` is not `none`; that
element is then no scroll container itself, and `visible` there is `auto`
and `clip` `hidden`. The viewport's `scrollbar-width` and `scrollbar-gutter`
are the root's. The initial containing block is the viewport less its
scrollbars, and its fragment is the viewport's scrollport, whose scrolling
area holds the root's margin box. Descendants are given the caller's
environment as it is, its viewport size taken without the scrollbars (the
fallback size of an orthogonal flow, CSS Writing Modes 4, 7.3.1, "Writing
modes" above). A
restyle that changes which element the viewport takes its overflow from, or
the overflow of the root or of a root's child, rebuilds the boxes. A viewport
scrollbar on a side this model does not reach is refused as a box's is when
the style asks for one (`scroll` or `stable`); an `auto` one found only by
laying the page out fails the layout (`GLAY_ERR_UNSUPPORTED`, naming the
feature), as a partial layout is never offered.

*Scroll positions.* A position is on whole device px: `glay_fragment_scroll_range()`
gives the ends an axis has, and `glay_fragment_scroll_position()` the position
used for one a caller asks for, at the nearest whole px and within them. Sticky
shifts, anchors, scroll-state queries, scroll timelines and painting all take
the caller's state through it, and a caller that answers `scrollTop` has its
answer there. cssom-view-1 has the attribute as an `unrestricted double` and
says nothing of a position's precision. This is Chromium's rule, measured at
ratios of 1, 1.5 and 2.25: halves go toward the right and the bottom, an end of
the range on the right or below to the nearest px, one on the left or above to
the one inside the area. Firefox keeps the fraction.

The layout does not read the scroll offset: it moves the content under the
scrollport, which is painting's (5), and how far it moves a sticky box is a
query on the fragments (`glay_fragment_sticky_shifts()`, "Positioning").

**Containment** (step 3.6; CSS Containment 2, and CSS Sizing 4, 5.2 for
`contain-intrinsic-*`). `contain` and `content-visibility` are read where box
generation makes a block container, an atomic inline or a replaced element
(`contain.c`); of them only style containment applies to an inline box, and
none to a `::marker`.

- *Size containment* (`size`, `strict`): the box is laid out as if it had no
  contents, and the size of its contents is then its explicit intrinsic inner
  size in each axis, `contain-intrinsic-width` and `-height` (`none` is
  zero). Its children are laid out all the same and overflow it. In the
  inline axis this is its min-content and max-content size; in the block axis
  its content block size, so the last child's block-end margin is inside the
  box, while the first child's block-start margin still collapses through its
  top, size containment making no formatting context (the corpus's
  `contain-size-margins`, ruled). `inline-size` contains the inline axis
  alone. A replaced element is sized as having a natural width and height of
  zero, or its `contain-intrinsic-*` sizes, and no natural ratio; under
  `inline-size` it has that natural size in its own inline axis, its content's
  in the block axis, and no natural ratio, which the draft does not settle and
  both pinned browsers drop (`contain-inline-size-replaced`).
- *Layout containment* (`layout`, `content`, `strict`) makes the box an
  independent formatting context, and gives it no baseline: as an
  inline-block it sits on its bottom margin edge. It is the containing
  block of fixed and absolutely positioned descendants ("Positioning").
- *Paint containment* (`paint`, `content`, `strict`) makes the box an
  independent formatting context and clips its contents as `overflow: clip`
  does in both axes, at the overflow clip edge `overflow-clip-margin` gives;
  a scroll container clips at its padding box already. Drawing the clip is
  painting's (5).
- *Style containment* (`style`, `content`, `strict`) scopes
  `counter-increment` and `counter-set` inside the box to its subtree: there
  they act on counters of their own, instantiated as if none were in scope,
  which end with the box, and the counters outside go on unchanged. The box
  itself is outside its subtree ("the effects of the property on that element
  are unaffected by scoping"): its own `counter-increment` and `counter-set`
  act on the counters outside. A
  `counter()` or `counters()` inside still reads the counters outside ("The
  counter() and counters() value of the content property is not itself scoped,
  and can refer to counters established outside of the subtree", 3.4). On a
  `::before` or `::after` it scopes nothing: what is inside one is its own
  `content`, which "the effects of the property on that element" leave
  unscoped, and its `::marker`, whose counter properties do not apply.
- *`content-visibility: hidden`* gives size, layout, style and paint
  containment and skips the contents: its children, its `::before`, `::after`
  and `::marker` generate no boxes; on a `::before` or `::after` its contents
  are its generated content and its `::marker`, and its own counter properties
  still act. `auto` gives layout, style and paint containment, and skips the
  contents, with the size containment that gives, while the element is not
  relevant to the user. Relevance is the caller's: the environment's view
  source (`GLAY_ViewSource`, `relevant`) gives each element's "currently
  relevant to the user" flag, which the draft makes "initially false" and has
  the caller update from a layout's geometry; without one every element is
  irrelevant and skips. It is asked at each layout, and an answer that changed
  generates the boxes again.
- *Last remembered size* (CSS Sizing 4, 5.2.2): `contain-intrinsic-*: auto`
  takes the element's last remembered size while it skips its contents and has
  one, and its length otherwise. The draft records the size "at the time that
  ResizeObserver events are determined and delivered", which is the caller's:
  after each layout `glay_context_remembered_sizes()` lists the inner sizes of
  the elements that have `auto` and no size containment, the caller keeps them
  (and removes one whose style no longer has `auto`, box or not), and gives
  them back through the view source (`remembered`). A pseudo-element, which no
  ResizeObserver observes, has none, and an inline box records none (size
  containment does not apply to one).

Containment of any kind on the html element or on the body keeps the body's
`overflow` and writing mode from propagating to the viewport and the root.
A restyle that changes `contain` or `content-visibility` rebuilds the boxes.

**Transforms** (step 3.6's share; CSS Transforms 1 and 2, Motion Path 1). A
transform changes no box's layout: it extends scrollable overflow. A
transformable box (a block-level box, an atomic inline or a replaced element;
an inline box takes none, and an anonymous box or a `::marker` has none) whose
`transform`, `translate`, `rotate` or `scale` is not `none` carries its
*current transformation matrix* on its fragment (`GLAY_FragmentTransform`,
`fragment.h`): sixteen numbers, column by column as `matrix3d()` lists them,
in px, in the fragment's own physical coordinates with the origin at its
border box's top-left. It is the product, in this order, of a translation to
the `transform-origin`, `translate`, `rotate`, `scale`, the offset transform,
each function of `transform`, and the translation back (CSS Transforms 2, 6).
The reference box is the border box, or the content box under
`transform-box: content-box` (`fill-box` is `content-box` and `stroke-box` and
`view-box` are `border-box` for a box with a CSS layout box). A percentage in
a translation or an origin is resolved by markup against the reference box as
a `double`, not as a layout length; a length is a computed length (§2). Sines,
cosines, tangents and square roots are `math`'s, so a matrix has the same bits
on every host. The `-webkit-` aliases are the same properties (markup's).

A box with a `perspective` other than `none` carries the perspective matrix it
gives its children (translate to `perspective-origin`, `perspective(d)`, and
back; a length below 1px is 1px). The origin is an offset from the top-left
of the reference box, and its percentages are of that box's size, so
`transform-box: content-box` moves the vanishing point with the content box
(neither pinned browser's result changes with `transform-box`; the case is
ruled with the text). What a child adds to its parent's
scrollable overflow is its own (its border box when it is a scroll container)
mapped through the parent's perspective, its place in the parent and its own
matrix, a point (x, y, 0, 1) drawn at (x/w, y/w); the part of it at or behind
the viewer is cut away first, at w = 2^-20, and what is left is bounded by the
smallest rectangle of whole layout units around it, each coordinate first
snapped to 2^-20 px as a computed length is, so that a quarter turn lands on
the units it should. A box whose used `transform-style` is `flat` flattens
its content: the bound is taken at it. One whose used value is `preserve-3d`
(computed `preserve-3d` with no grouping property, markup's
`gmark_css_computed_used_preserve_3d()`) establishes or extends a 3D
rendering context, and its members are not flattened into its plane: each is
mapped by its accumulated 3D transformation matrix (its own transform, its
place, its parent's perspective, and so on up through the context) to the
plane of the context's root, where the bound is taken. CSS Overflow 3
projects each box "onto the plane of the element that establishes its 3D
rendering context", so the perspective of the root's parent, which the
rendering applies, does not reach a member's bound: the root is flat in its
parent, its overflow transformed as any box's (Chromium agrees; Firefox
carries that perspective through, ruled against it). The members a
box gives its context, and the children a perspective reaches, are those
whose parent element it is: a line or an anonymous block box is passed
through, so a transformed atomic inline on a block container's line takes
that block's perspective and joins its context, measured once the block's
size, and so its `perspective-origin`, is known; one inside an inline box has
that box as its parent element, whose `perspective` (which applies only to
transformable elements) is none. The root's transform reaches the viewport's
scrollable overflow in the same way.

**Motion paths** (step 3.9e5; Motion Path 1, the basic shapes of CSS Shapes 1,
the Paths chapter of SVG 2, and CSS Viewport 1's zoom). A transformable box
whose `offset-path` is not `none` is placed on that path by its *offset
transform*, which its current transformation matrix takes between `scale`
and `transform` (above); with `none` the other `offset-*` properties move
nothing. The offset transform is, in the box's own coordinates, a translation
by P - B, the rotation, and a translation by -A: P the point on the path at
the used offset distance, B the box's place in its containing block, and A
the anchor point (`offset-anchor`, a position in the transform reference box;
`auto` is the `transform-origin`). It changes no box's layout: like any
transform it extends scrollable overflow. A box's place is known only when its
containing block's size is, so the boxes of a block container are placed on
their paths when the container finishes, through the lines and anonymous
boxes in it (a line's overflow is found again with them), and the root when
the initial containing block does.

*The reference box* is a box of the element that establishes the containing
block, as the `<coord-box>` after the path names it (`border-box` without one;
`fill-box` is `content-box`, and `stroke-box` and `view-box` are `border-box`,
as a CSS box has them). An anonymous block box that is a containing block has
no element: its three boxes are its border box. The root's is the initial
containing block. The path is in the reference box's coordinates, origin at
its top-left, but a `path()`'s at the box's own ("The browsers" below); `offset-position: auto` is the box's own top-left, and a
`<position>` is a point in the reference box ("the containing block", read as
the reference box the path is drawn in).

*The path.* `ray()` runs from its `at` position, the offset starting position,
or else the reference box's centre, on its bearing (`0deg` up, clockwise); its
length is its size keyword's distance to the reference box's sides or corners,
`sides` the distance to where it leaves the box (zero from outside it, and from
its edge as "The browsers" below says), and `contain` shortens it by half the larger side of the box's border box,
floored at zero. A basic shape is its equivalent path (Motion Path 1, 3):
`circle()` and `ellipse()` four quarter arcs clockwise from the rightmost
point; `inset()`, `rect()` and `xywh()` the outline of the rectangle, rounded by
`round` with the corner-overlap rule, from the left end of its top edge, right
of any corner; `polygon()` its vertices in order and back, and with `round`
each vertex rounded by the arc of that radius tangent to both sides (reduced to
fit the shorter side's half), starting where the first vertex's rounding ends,
as a rounded rectangle starts right of its corner; `path()` the SVG path data,
every number multiplied by the box's zoom (CSS Viewport 1: zoom applies to
"values inside of path() strings"); `shape()` its commands, `to` points in the
reference box and `by` points from the current point, a control point under
`to` in the reference box and under `by` from the command's start, or as its
`from start`, `from end` or `from origin` says, an `arc` with one radius
resolved against the reference box's direction-agnostic size. A value that
is no shape, which no grammar allows but a caller's own style can hold (an
`ellipse()` with one radius, a `polygon()` with none of its vertices), does as
`none` does, here and for `shape-outside`: no style ends a layout. A shape whose
`at` is omitted takes the offset starting position when `offset-position`
gives one, else its own default. A `<coord-box>` alone is `inset(0 round X)`
on that box, X the `border-radius` of the element establishing the containing
block (none for an anonymous box or the initial containing block), its corners as
that element's `corner-shape` shapes them. A `url()`
is "the referenced element's equivalent path": the styled tree's `url_shape`
gives it, in the reference box's coordinates and before `zoom`, its percentages
of that box (markup's `gmark_cssom_document_svg_shape()` for a markup tree), or
none where the URL names no shape element, or one with no geometry, which is laid
out as `path("m 0 0")`. The geometry has no version, so a
context that placed a box on one generates its boxes again at every layout.
Without `url_shape` it is refused (step `-`: the caller decides it).

*The point and the direction.* The used offset distance is a length or a
percentage of the path's total length (Motion Path 1, 2.5): taken modulo the
length on a closed loop (a `path()` or `shape()` whose last command closes
it, and every other basic shape; read so because the text's "Offset paths ...
are closed loops only if the final command in the path list is a closepath
command" names path commands, and its "All basic CSS shapes are closed loops"
predates `path()` and `shape()` being basic shapes), clamped to the ends on any other path and on a `ray()`
with `contain`, and as given on a `ray()` without. Its point and direction are
SVG 2's (Path directionality): segments are taken endpoint-exclusive, so a
distance on a boundary is in the later segment, a zero-length segment is passed
over, and a move between subpaths adds no length; the whole length is the end
of the last segment of nonzero length. A cubic's direction where its first
derivative is zero is that of its first derivative that is not, from the side
the distance is taken; through a cusp (first derivative zero, second not) the
incoming and outgoing directions are opposite, and the direction "between"
them is taken a quarter turn counter-clockwise on the screen from the outgoing
one. A path of no length points along the x axis. `offset-rotate: auto` turns
the box by the direction, `reverse` by half a turn more, and an angle is added
to either; an angle alone is the rotation. Quarter turns are exact, so a box
turned by 90deg lies on the units it should.

*Arc length.* A quadratic is raised to a cubic, and an elliptical arc is
converted to centre form after SVG 2's out-of-range rules (radii scaled up to
reach the end point, a zero radius a straight line, an arc to its own start
left out). A line's length is its own and a circular arc's is its radius times
its angle; a cubic or elliptical arc (split in quarter turns) is halved until
each piece's bracket, from its chord to its control polygon or the polyline of
its end tangents, is no wider than its share of the tolerance, and each piece
counts as the middle of its bracket. The tolerance eps is the larger of 2^-14
px and 2^-30 of the sum of the segments' upper bounds; a piece is accepted when
its bracket is no wider than eps times its own upper bound over that sum (which
over all such pieces is at most eps) or than the starting piece's share of eps
halved at each level of halving (at most eps over the pieces of a binary tree,
which a cusp, bent however small, falls to). The total length is so within eps
of the true one, and a point is found by bisection inside the piece the
distance falls in, against the middle of the length's bounds there, so that it
is within twice eps along the curve. (Pieces are not halved past 48 levels,
which only coordinates near the 2^30 px bound reach.) Every operation is a
`double` one in a fixed order, with `math`'s sines, cosines and square roots
and no `fmin` or `fmax`, so the result has the same bits on every host.

*The browsers.* The corpus cases `motion-*` and `overflow-unreachable` are
ruled where the pinned browsers differ from the text as read here. Both start
a `path()`, and what a `url()` that names no shape or an empty one stands for, at the box's own
place rather than in the reference box, whatever `offset-position` and the
`<coord-box>` are, and so does layout: the text puts every basic shape in the
reference box, and fxtf-drafts issue 504 resolved to give `path()` an `at
<position>`. A `shape()` starts in the reference box in both. For a `url()` that
names a shape Chromium takes the box's own place too, and Firefox the reference
box, as the text has it. A `ray()` with `sides` that starts on the
box's edge has no length in the text ("on the containing block's boundary ...
the distance is zero"); both browsers, and web-platform-tests, measure to where
it leaves the box, and so does layout. Along an edge Chromium has the length on
some sides and in some directions and zero on others (up the left side, not
down it), and Firefox and layout have it on all. Firefox leaves a box placed on a basic shape other than
`path()` out of its scroll container's scrollable overflow, and does not
multiply `path()` numbers by zoom; Chromium takes the direction before a
segment boundary rather than after it, starts a rounded `polygon()` at the
middle of its closing side, wraps an unclosed `shape()` as a closed loop, does
not clamp a `ray()` with `contain` to its reduced length, and points a cusp
along its incoming direction. Both leave a box placed on a `<coord-box>` alone
or on an `inset()` out of the scrollable overflow, though not one on a
`path()` of the same rectangle (ruled against both).

A transform, a `perspective` and a computed `transform-style:
preserve-3d` (with a grouping property or not) also establish the containing
block for all descendants and a stacking context ("Positioning");
the culling of a hidden back face, the depth sorting and intersection of a 3D
rendering context, and the drawing are painting's (5b).

**A float's shape** (CSS Shapes 1 and 2; CSS Borders 4's border contour
path). `shape_outside.c` answers one question for a float with a
`shape-outside`: over a band of block positions, how much room is there
between each side of its margin box and its float area. It is geometry alone,
built once from the style and the used sizes; floats are placed, and lines
shortened by it, elsewhere ("Lines beside a shape"). It and motion paths build their basic shapes with
the same code (`outline.c`).

The float area is the shape and every point within `shape-margin` of it,
clipped to the margin box. No offset curve is built: the furthest point of
that area in a band is the furthest of the discs around the *outline's* points,
so for each piece of the outline the answer is the greatest p + sqrt(m² - d²),
p being its position along the line and d its distance from the band. A
line's is a formula; a curve's is found by bounding its control polygon and
halving what could still change the answer by 1/64 px, so a curve is never
flattened. A tree over the pieces leads to those that matter. One question
takes a bounded number of steps however long the path is; if the bound is met
the answer is the upper bound found so far, which can leave a line less room
than there is and never more. The ends of the area are lengths, rounded down to
1/64 px as every length is (both pinned browsers round them so).

An outline that encloses nothing counts by its edges, and one that is only a
horizontal line is an empty float area (Shapes 1, "Relation to the box model
and float behavior"). Only the outermost edge matters, so the fill rule never
does. Three answers follow both pinned browsers and not the text: a shape wholly
past an edge of the margin box still reaches that edge, where the text clips it
away; insets that add up to more than the box are not reduced, and leave an area
of no size where the first of them ends; and a position alone (a line of no
height) is beside an area whose edge it is at, but not at the margin box's own
top, nor where it only touches an edge of a `polygon()`. A
`<shape-box>` alone is the border contour path at that box's inset, so
`border-radius` and `corner-shape` both shape it; where a thick border makes
two corners' cuts overlap, what is left is outside both.

*An image* (`shape_image.c`) is the alpha the caller's `image_alpha` draws, one
pixel to a device px of the float's content box, or fewer, larger ones where that
would be more than `max_shape_pixels`. The pixels above `shape-image-threshold`
are the shape. Only the first and last of each row are kept, and equal rows
once. `shape-margin` counts from pixel center to pixel center, as both browsers
do it, so the area is made of whole pixels. An image that is not valid gives no
shape; without the callback the float is refused, naming the caller. The caller
says that an image changed as it says that a style did.

**Lines beside a shape** (`exclusion.c`, `float_shape.c`; CSS Shapes 1, 4.1). An
exclusion holds its margin box and, for a shape, the contour. Floats, clearance
and formatting context roots go by the margin box; only lines and static
positions ask the contour (`glay__exclusions_line_room()`), over the whole height
of the line. A line that does not fit goes down: beside a contour the room may be
another at every position, so `glay__exclusions_line_fit()` looks for the first
whole number of device px down where the piece has room over the line's height. The
text names no step, and whole px is what both browsers take (csswg-drafts 2949
asks for the algorithm). It does not try each: a contour that leaves too
little room at the middle of a line does so for every position whose line holds
that place, so one question rules out a line's height of positions. The steps
of a layout's searches are counted and end at `max_shape_steps`.

A line's height depends on its pieces, and its room on its height. A piece that
makes the line taller than there is room for it goes to the next line, and what
stays has the room of its own height. If the piece would then fit again, no
height answers itself, and the line keeps the narrower room, as in both
browsers.

**Lines in a shape** (`wrap.c`, `shape_inside.c`; CSS Shapes 2). No browser has
`shape-inside`, so the text alone decides, and `test_shape_inside.cpp` holds
values worked by hand. "The exclusion areas are defined by subtracting the shape
from the element's content area": lines keep out of them, and so do the lines of
the boxes in the element's block formatting context, while blocks go where they
went. A float goes into the shape, to the first place that has room for its margin
box over its whole height, for "floats will avoid exclusion areas"
(css-exclusions-1, "Effect of exclusions on floats"); one with no place in it goes
below the content box. Below the content box nothing is excluded, so what the shape has
no room for "continues outside the rectangular bounds of the element".

*The geometry.* The outline is the same as a float's (`shape_outside.c`), taken as
line segments at most 1/1024 px off the curve. A line may be where, over its whole
height, no point of the outline is nearer than `shape-padding` and the inside is on
that side. Each segment within reach takes away the stretch its points, grown by
the padding, cover in the band; what is left between the stretches is in the shape
or out of it as a whole, which one point of it tells by the fill rule. The segments
are in a tree by block position, so that a line asks only for those near it. For
`outside-shape` with a `shape-margin` the shape is grown first. An outline that
crosses itself is cut where it does, and only what divides the inside from the
outside is kept, so padding is measured from the boundary. The pixels of an image
are taken as the squares they are.

*The lines.* Every stretch is a segment of the line box for layout-inline: one
line, whose pieces share a baseline and a height, and which `::first-line` and a
clamp count as one. A piece of text with no room in any goes to the next whole CSS
px where one is wide enough, the steps being counted against `max_shape_steps`. The
stretches are cut by the floats beside them. A box in a shape with a shape of its
own keeps to both.

*The height.* A definite one is known. An automatic one is laid out within the
shape where that is the same at every height, and is no larger than the shape:
"an auto-sized element should use the shape as a constraint". Where the shape
depends on the height, the box is laid out without it, and once more with the
height that gave held. An image is always laid out so, for it is drawn over the
content box.

**Exclusions** (`wrap_flow.c`, `block_exclusion.c`; CSS Exclusions 1). No
browser has `wrap-flow`, so the text alone decides, and `test_wrap_flow.cpp`
holds values worked by hand. A block-level box, positioned or in flow, whose
`wrap-flow` is not `auto` keeps the inline content of its containing block out
of its area: its border box, or that of its `shape-outside`.

*Two layings.* The processing model has the containing block laid out first
"without a wrapping context", which gives each exclusion its place and size, and
then again with "all exclusion boxes in that wrapping context ... removed from
the normal flow". The box that is the containing block (or the viewport's step)
does both. In the first it notes its exclusions; where there are any, the set of
them (`GLAY_WrapSet`) goes with it into the second, in which they stay where they
were and nothing else of them is in the flow, the height of an automatic
containing block included. A box that is also inside another's context leaves
that out of the first laying. So a box is laid out twice for its own exclusions
whatever is around it, and results that did not change are the cache's.

*The wrapping context* (`wrap.c`) is a chain, the innermost first, of shapes
that hold lines and areas that keep them out, immutable and shared. A box with a
formatting context of its own sees the same chain through a view, which is one
link that moves the origin. `minimum` and `maximum` compare the room before the
whole area with the room after it in the content box of the line, and take the
start side of two that are equal.

*Order.* An exclusion's own content wraps around those painted over it. They are
in the order of the stacking contexts between each and the containing block, so
the chain of exclusion `i` is the first links of the containing block's. It is
laid out again with that and keeps the block size it had: "the position and size
of the exclusions are not re-processed".

*Boxes whose place follows from their size.* What a positioned box, or an item of
a flex or grid container, wraps around depends on where it is, and that on how
high it became. It is laid out with nothing, then with what is round the place
that gave, until the two agree. So are an in-flow box of another writing mode,
which grows across the lines round it, the cells of a table, whose rows are
where the heights of the rows before them put them, and content that
`align-content` or a cell's `vertical-align` moves.

*A box that no place settles.* At the end of something, or in the middle of it, a
box may be one line high on an exclusion, two beside it, and one again where two
put it. Each place follows from the one before it alone, so one that comes back
comes back for ever: a place is kept at the first, second, fourth, eighth round
and so on, and later ones are compared with it. The text does not say what such a
box does. It is laid out from the start again, around what is where it was
"without a wrapping context", as the text finds the places of exclusions, and
then stands where its size puts it, which may be on one of them. That does not
depend on the round it was found in. A box that `box-snap` moves down is compared by
its place in the lines of the grid once nothing is round it so far down, as a whole
line lower is then the same; and by the place itself before that. A box that only takes more rounds than the
bound is not such a one, and is refused by name.

*Another writing mode.* A context is turned for a box whose lines run another way
(`glay__wrap_turn()`): each link is mapped to the box's own axes, once for each of
the eight ways, and the turned shape is kept with the shape. The start and the
end of an exclusion are those of the line beside it.

*Columns.* Each column of a multi-column container is told what is round its place, and
where the line grid of the box around it is from there.

*Tables.* The cells wrap, and the captions; `wrap-through` applies to the table and
not to its parts, which are no block-level elements. A row or a row group that
contains an exclusion has a set of its own (`GridExclusions`): all are found in one
layout of the table without what is round it, and those of a group are round the
content of all its rows. A positioned box that a row or a group contains is told what
is round it, and where the line grid is, from where that part is.

*The root element* is an exclusion to the boxes beside it, whose containing block is
the initial one, and they go over it. It wraps round them itself, from its own place,
which is found first: under what `block-step-size` puts before it. Its lines run as
the principal writing mode has them, whatever its own `writing-mode` computes to. A rendered legend is one to the content of its fieldset. A positioned box
wraps around what its containing block does, wherever in the tree it is. A
transform or an offset path moves neither an area nor what wraps.

*Floats* avoid the areas: a float goes to the highest place with room for its
margin box between them and the other floats, from its own side on. The search
goes down a CSS px at a time, or to the end of an area where that is nearer,
counted against `max_shape_steps`. In a fragmentainer that may divide the float it
needs room for what is there of it: an area past the end is not in its way. One in
a paragraph is placed by the height it has undivided, whatever part of it is there;
one between blocks goes only further down when it is asked for again. So neither
moves back and forth between two places that ask for each other.

*An inline box as the containing block.* An exclusion whose containing block is a
positioned inline box affects "the inline flow content descended from" that box, and
what is laid out in it: the text beside the box on the same lines goes on over the
area. Such a link of the chain names the box. The lines are the block container's,
and the room of a line is asked for before its content is known, so they are laid
without the area and then again with it from where the text before the box ended, on
its first line, to where the box's own ends, on its last, until these agree. A word
that is half in the box can go to and fro between two lines; after eight rounds the
area then holds along the whole of each line that may have some of the box.

*Regions.* "Exclusions ... potentially impact the content laid out in region chains, just
as for non-regions" (CSS Regions 1). A named flow is laid out apart from the document, so
the fragment of a region's box says what was round it (`GLAY_RegionAround`), and where the
line grid is from there, and the flow is laid out with that. Where a region has moved when
all is in place, the flows are laid out again for where the regions are now, at most eight
times; a region that does not come to rest is refused by name. A region without an end of
its own lays its part out itself wherever it is asked with something else round it
(`region_there()`), so that the boxes round it settle as they do round any block container.

*Refused by name.* For 7.Z9: a box or a region that takes more rounds than the bound; a region with a height of
its own that a fragmentainer may divide, or that is not the last of its chain there, as where it ends was
found with nothing round it. And in a broken containing block, an in-flow
exclusion that a break divides, a positioned one that the size of that box,
once text goes round it, puts elsewhere, a column spanner in that box, and an
exclusion that a table row or row group contains where a break may divide the
table.

*In columns and pages.* css-exclusions-1 says nothing of fragmentation, and no
browser has the property. Read here: the places of exclusions are those of the
containing block laid out unbroken, its fragments put end to end, which is where
CSS Positioned Layout puts positioned boxes and where an exclusion, out of the
flow, stands. So a containing block in a fragmentainer is laid first in none, for
the places and areas; and each fragment's content wraps around the areas moved up
by what of the box is before it. A positioned exclusion is laid out in the
fragments as any positioned box, and divided as they are. One in the flow is
placed whole in the fragment in which it starts. The initial containing block
does the same: in pages the document is laid out once without pages for the
places, and a fixed exclusion is on every page. A page that finds an exclusion it
did not know of is laid out again from there. A positioned box, and a cell of a
table that breaks, is told what is round it in the fragment it is laid out in. That is a laying of the whole box
for each of its fragments, whose children come from the cache.

**Vertical rhythm** (`rhythm.c`; CSS Rhythmic Sizing 1). No browser has any of
it, so the text alone decides, and `test_rhythm.cpp` holds values worked by
hand. `line-height-step` is layout-inline's `line_height_step`: the breaker
rounds each line box. The rest is block layout's.

A block-level box with a `block-step-size` has an outer block size, its border
box and its *own* margins, whichever margins those collapse with. That is
rounded to a multiple of the step; rounded up, a box of no size takes one step.
The box begins a formatting context of its own. The step is in its containing
block's block axis, so an orthogonal box is stepped in its own inline axis. It
does not apply to floats, absolutely positioned boxes, atomic inlines or the
items of a flex or grid container.

- *`margin-box`*: the parent adds the space to the child's margins, which then
  collapse as any do and are its used ones. What goes before the box decides
  where it starts, and so which floats are beside it; their room can decide its
  height, and that what goes before it (csswg-drafts 1901). So the parent lays
  the box out first as if no float were beside it, and what that puts before the
  box stays. Whatever height the box then has, the rest goes after it, and the
  outer size is a multiple. Where no float is beside it the second layout is the
  first, from the cache.
- *`padding-box`*: the box adds the space to its own padding once its content is
  placed, and moves the content. Rounded down it takes from the padding, and
  from the content box what the padding has not.
- *`content-box`*: the content box is as much larger or smaller, and the content
  is placed in the added part by `block-step-align`, or in the whole by
  `align-content` where that is not `normal` (csswg-drafts 11206). A flex or grid
  container is laid out once more in the size found, which its items are aligned
  in and stretch to. A replaced element's object fills the content box as
  `object-fit` has it, and its aspect ratio sizes neither axis again.

A rendered legend is stepped by its own margins, which the border of its fieldset
is then as wide as.

*In a fragmentainer* "step sizing is applied per fragment". One that goes on fills
its fragmentainer and has nothing added; the last, or the only one, is stepped as
in none. Where its start is behind it, or its block-start margin is truncated by
the break it begins after, all of the space is after it. What the space would
make taller than a whole fragmentainer that it starts stays as it is.

*A table's* wrapper finds the space, its captions counted, and lays its grid out once
more with it (`GLAY_TableStep`): around the rows as padding, or more for the rows to
share, as they share a `height`. Where borders collapse a table has no padding, and
the rows get all of it. Rounded down, the rows keep what they need.

Of a table that goes on from the fragmentainer before, the rows were shared out before
the first break, so what its last fragment has added goes after them, whatever the
insert, and rounded down nothing is taken.

A formula that puts the space inside is refused by name.

**Line grids** (`line_grid.c`; CSS Line Grid 1). No browser has any of it, so the
text alone decides, and `test_line_grid.cpp` holds values worked by hand.

A *grid* (`GLAY_LineGrid`) is where one line of text is, its pitch, which is that
line's height, and where in it each kind of dominant baseline and the two edges of
the text are. A box makes one from one line of its own first available font,
`line-height-step` in it, that starts at its content box: with `line-grid: create`,
or because its writing mode is not its parent's. The initial containing block has
one of the root's style. Any other box is in its parent's, and is told by
`GLAY_ConstraintSpace::line_grid` where that is: in the coordinates of the block
formatting context where it shares one, from its own border box where it begins
one. A box whose answer depends on it says so (`GLAY_FIELD_LINE_GRID`), and every
other keeps its answer wherever it is. Nothing is made or told before some style
of the document has a `line-snap` or a `box-snap`.

- *`line-snap`*: a line that is broken and measured is moved on, by less than a
  pitch, to where its dominant baseline is on the grid's of the same kind
  (`baseline`), or its central one is in the middle between a text-over edge and
  a text-under edge after it (`contain`); it is then broken again in the room
  there (layout-inline's `snap`).
- *`box-snap`*: a block-level box has the place its margins and clearance give it;
  then it is moved on until an edge of its border box, its middle, or the
  dominant baseline of its first or last line is on the grid of its parent. It
  is laid out again there, as a box with clearance is: its margins join none
  before it, its parent stays where they put it, and floats beside it are those
  of the new place. It does not apply to floats, positioned boxes, atomic
  inlines or the items of a flex or grid container, which are in no block
  formatting context's flow, nor to a box that margins collapse through.

*An initial letter beside lines on the grid* is sized for lines as far apart as the
grid has them, "the baseline-to-baseline spacing required by the baseline grid" (CSS
Inline 3, "Font Sizing of Initial Letters"): the height of a line, rounded up to a
pitch, or under `contain` to half of one, as such lines are on a line or between two.
`glay__line_grid_spacing()` finds the grid from the boxes round the letter's block, so
that the letter is as wide where the block is measured as where it is laid out. The
letter goes with its first line, and the lines of a letter that wraps are a multiple of
that spacing apart, so that all go down by what its last does.

A nest of boxes that move is laid out at a few places and not at two for each
box: one that has gone to the grid is whole lines from any other place it goes
to, and its answer is kept for all of them (`glay_deps_whole_lines()`).
*A box on the grid whose lines are on it too* is where two rules meet: its lines
decide its height, and its height decides its place. The text says how
("Interacting with other alignments"), and `one_adjustment()` does that from one
laying: the lines are snapped as if the box had no constraint; the constraint is
applied; and then exactly one thing gives, the shift of the first line or space
at the beginning or the end of the box, whichever is the least that puts all of
it on the grid without overflow.

- `block-end`: the lines stay, and the space is at the box's end. Where that is more
  than its `max-height` leaves, the box goes down to where its first line needs no
  shift, and takes the space there.
- `center`: the box is taken at the place where its first line needs no shift.
  Twice what is missing from there to the next middle goes to the end, or the
  rest of a line of the grid to the first line, whichever is less. Of two equal
  ones the first line's is taken, for which the text has no rule.
- `block-start`, `baseline`, `last-baseline`: the box is moved, and its lines keep
  their places in it or find theirs; nothing needs to give.
- A box that does not grow with its lines (a `height`, or a `min-height` over what
  they need) has its middle moved twice as far by a shift of its first line, so half
  of it is enough. One that would pass its `max-height` by the space at its end does
  not get it, as that would overflow; where its line would overflow it too, it does.

What is laid out reports its first line's shift, and how far that may go before the
box is taller and until its `max-height` (`GLAY_SnapReport`); a box in it that is on
the grid counts as its line does. The space at the end is told to the box in
`GLAY_LineGrid::end`. So a box is laid out twice, where its margins put it and where
it belongs, and one with *n* boxes round it that move at no more than a few places
for each of them.

It is laid out more often in one case: what is in it is of another size at the place
it goes to, because of floats or exclusions beside its lines. Then the same is asked
of what it is there, up to a bound and held to `max_float_steps`. In a fragmentainer
it is looked for as if there were none, and laid out in the fragmentainer where it is
found: a place that is only tried may be further down than the page goes, and a break
there says nothing of the box. Where two baselines are asked for that are never on the
grid together no place settles it: `box-snap: baseline` over a line that `line-snap:
contain` holds by its middle, or `last-baseline` where the last line is itself not
on the grid and one before it is. What is done with it is said below.

*An item of a flex or grid container, a positioned box, a float and an atomic
inline* are placed by their size, so each is laid out first as if it began where its container's content does, or its
containing block. Where it reads the grid and is elsewhere, it is laid out again as
from its place, by the rounds that tell such a box what exclusions are round it. A `position: relative` that moves it, or an inline box it
is in, moves it off the grid, as it does a block. One whose place its lines change each
time, an item in the middle or at the end of its line, say, has the same two rules as a
box on the grid by its `box-snap`, and `adjust()` the same answer: from two layings it is
known how far its start goes up as it grows, half of that or all, and so which shift of
its first line, or which space at its end, puts it right, and the smaller is taken. Content
that `align-content` or a cell's `vertical-align` moves is found so as well. An item that
others move, in a column say, goes otherwise than its own growing explains. Then all are
told where they are and nothing more, by which one more settles each time where each
follows from those before it; and if that does not end, they are told one at a time, the
lowest first, so that what each does is its own doing. What does not settle by that is
refused by name (7.Z9): it may not be higher, say. Such boxes in one
another multiply what each takes, so each time counts against `max_float_steps`.
*A table's cells* are told of it from their rows. A row's place is guessed from the
heights of the rows before it as its cells are first laid out, which is right where
nothing else makes a row taller or takes it away; else all is found again, with those
rows as far apart as they were.

*An item of a flex or grid container in a fragmentainer* is told where the line grid is
from its place there, in each fragment. One that is not laid out again there, though a
break has moved it to where the grid is elsewhere, is refused by name.

*The rows and row groups of a table* have only their edges on the grid, `block-start`
or `block-end`, and none that is the table's. The row before the edge is made taller,
once the heights of all are found, and the table with it. Where an edge of each of two
rows that follow one another is to be on the grid, the later one is. No other value has
an edge to snap, and the grid has no lines across columns.

*In a fragmentainer* the grid "is restarted": the box that makes it is laid out from
where its content begins in each of its fragments, and so is the grid. One from outside
the fragmented flow is where the space of each fragment says. A box that begins in an
earlier fragmentainer is not moved by `box-snap`, and one that goes on only by an edge
or a baseline that is there. A box that would be moved past the end of a fragmentainer
that it starts stays at the start, as it would go on for ever. A line that is moved
leaves a gap over it, at which its box may break (CSS Fragmentation 3, 4.1, class C).
The cells of a table that breaks are laid out again where a row is elsewhere in the
grid than in the table whole, and its rows are as tall as they need to be there. A
row whose block-start edge has no place in what is left begins the next fragment. A
header or footer that is repeated is as it was.

*Refused by name*, for 7.Z9: a line or a box that would be snapped where the place
of its grid is not known when it is laid out, which is in an inter-character
annotation, and in a positioned box whose containing block
is not in the grid, where no box between them makes a grid; lines beside an initial
letter; and a box that is not on the grid after as
many moves as the bound. A box that `box-snap` moves to the same place in a line of the
grid twice, with the same space at its end, would be moved for ever, since all that is in
it is the same whole lines lower. That one is where the text puts it: "take the unsnapped
result of layout", "then shift the block downward", by what it is short of the grid there,
once. No box round it is moved more than once for it either. Boxes that alignment moves
are refused also where they come back: the text has a single adjustment for them, and that
these rounds do not find it does not show that there is none.

**Line clamping** (step 3.7; CSS Overflow 4, 5 and 6). A *line-clamp
container* is a block container whose `continue` is `collapse`, or
`-webkit-legacy` on a box whose specified `display` is `-webkit-box` or
`-webkit-inline-box` with `-webkit-box-orient: vertical` (markup's
`gmark_css_computed_is_vertical_webkit_box()`). `line-clamp` and
`-webkit-line-clamp` are shorthands markup expands; layout reads the longhands.
A line-clamp container establishes an independent formatting context.
`continue: discard` makes it a fragmentation container instead (§17, "Discarded
content"), and `fragments` gives the element another box for what does not fit (§21,
"Fragment boxes"). A `textarea` element's box is never a line-clamp
container, whatever its `continue`: it keeps its own lines, as in both pinned
browsers, though the text excepts no such box. Refused by name and laid out as `auto`, on flex and grid containers
too, is `paginate`, of which CSS Overflow 5 says no more than that it is a paginated
view inside the element: the section that is to define it is empty ("Issue: Write
this section").

*The clamp point.* The container's content is walked in layout order, counting
its descendant in-flow line boxes through the block containers in its own
block formatting context; an independent formatting context (a flow root, an
orthogonal flow, a replaced element, a scroll container) is skipped, its lines
not counted. A *clamp opportunity* is at the container's start, between two
consecutive in-flow line boxes, and between two in-flow siblings (5.1). With
`max-lines: N` the clamp point is the first opportunity after the Nth line.
The spec's own example, an empty block before the Nth line's paragraph, draws
the clamp point where the normative text does not put it; layout follows the
normative text, "the first clamp opportunity". With exactly N lines and
nothing after, there is no clamp point and nothing is clamped. The count is
passed down in the child's constraint space (`GLAY_LineClamp`, `space.h`:
lines and opportunities still to pass, and whether a sibling follows) and back
up in its result (`GLAY_ClampReport`, `fragment.h`), so a child laid out in a
clamp records it as a dependency like any other input.

*Suppression.* Everything after the clamp point is laid out and then visually
suppressed: its line boxes and boxes are in the fragment tree, each marked
(`glay_fragment_child_suppressed()`), and add nothing to the container's
automatic block size, its baselines or its scrollable overflow (CSS Overflow
4: visually suppressed content "does not affect layout or otherwise extend the
scrollable overflow area"; both pinned browsers count it, and the corpus
rules the length the text gives).
The
automatic block size ends at the clamp point. When that is between two
siblings the box before it is the last child that counts, and its block-end
margin is a last child's: inside the container (CSS 2 §10.6.7), or collapsed
with the margin of a nested box they are in (§8.3.1). The text excepts only the
suppressed boxes ("its automatic block size will not take into account any
visually suppressed boxes"), and Firefox 162 counts that margin; Chromium 159
does not (`#t` of `line-clamp-webkit-blocks`). The next box's block-start margin
is suppressed with it. When it is between two lines it ends at
the bottom of the line before, and a box the clamp point is inside ends there
too, less what `text-box-trim` takes off that line.

*Floats.* A float in a line-clamp container shortens the lines beside it as
any float does, but the container does not grow to hold it ("They do not
introduce any clearance that would make the line-clamp container increase its
height"), with a clamp point or without one. A block that clears it still
moves below it. The float is no part of any scrollable overflow area, and it is
painted "clipped to the unshaped block-end content edge of the line-clamp
container": the container's fragment holds that edge, the float's fragment is
marked, and its chain in the paint list has a clip of the container's in the
block axis, outside any transform between the two. A float after the clamp
point, between siblings or anchored on a suppressed line, is suppressed. All
of it holds for the floats of the container's own block formatting context
only. Of `-webkit-line-clamp` Chromium 159 has the same heights; Firefox 162
grows a container that has no clamp point.

The ellipsis's line does not go below a float it fits beside once content is
displaced ("must keep it at its original position"). The paragraph is laid out
again with that line held beside the floats, the content cut there, and only
where not even the ellipsis fits is the line placed as any other.

*The automatic clamp point.* With `max-lines: auto` (alone or beside a
number) the clamp point is the last opportunity such that at it and at every
earlier one the automatic block size is not greater than the size the box
would have with an infinite automatic size: its definite block size, else its
`max-height` clamped by its `min-height`; with neither, or under size
containment or an intrinsic size keyword, there is no automatic clamp point.
Content that fits whole has none either. Layout finds it by laying the box out
again: the first layout counts the opportunities, and each further one clamps
at a chosen opportunity and reports whether it fits, halving the range; a
negative margin can bring a later opportunity back inside, and so can a nested
box's `max-height`, which drops its last child's margin, so with either the
search goes forward one opportunity at a time and stops at the first that does
not fit. With both, the earlier clamp point is taken.

*The block overflow ellipsis.* `block-ellipsis: auto` (and `ellipsis`) is
U+2026, a `<string>` is itself with its forced line breaks collapsed as
segment breaks are, and `no-ellipsis` or an empty string is none. It goes on
the last line box before the clamp point, and it is content of that line: an
anonymous inline box whose parent is the root inline box, in the root inline
box's style (never the `::first-line` style, even on the first line), its
line-height 0, isolated for bidi in the paragraph's direction. Layout lays the
paragraph out as `text-wrap-style: stable` without it (laying it out again so
where its style is `pretty` or `avoid-short-last-line`), measures the
ellipsis as a paragraph of its own in the paragraph's direction, and asks
layout-inline (`glayinline_layout_block_ellipsis_cut()`) for the last soft
wrap opportunity on the line at which the content and the ellipsis fit (the
opportunities `overflow-wrap` adds, and those `nowrap` takes away, are not
used). It then puts the ellipsis's text into the paragraph's text at that
byte, as an inline box of its own (an inline box it falls inside is split in
two around it, the edges on the split sides dropped unless the box is cloned),
and lays the paragraph out again with `block_ellipsis_box` and
`block_ellipsis_line_start`: the lines before are unchanged, the line ends
after the ellipsis, and what it displaced and the rest are wrapped on lines
after it, which follow the clamp point and are suppressed. With the ellipsis on
a `::first-line` line, the first line's paragraph ends after it and the
ordinary paragraph's lines are all suppressed.

The spec measures the content "applying [[css-text-4#white-space-rules]]
including [[css-text-4#white-space-phase-2]] before insertion": the
collapsible spaces at the end of the kept content are removed as at a line's
end. layout-inline's cut leaves them out of what it measures and gives the
byte before them; in the layout with the ellipsis they follow it and hang at
the line's end, which removes them, so the ellipsis directly follows the kept
content and the next line does not begin with them. An inline box they are in
has a piece after the ellipsis on that line that measures nothing. A space that does not
hang (`break-spaces`) is content, and stays before the ellipsis. The ellipsis
displaces content only as necessary: where the line's whole content fits with
it, it goes before a forced break that ends the line, which its inline box
takes in (the break's text keeps its own style, and a box it is in starts, or
is empty, after it), so that the break still ends its line rather than
starting the next; on a `::first-line` line, the first line stops after it and
the ordinary paragraph goes on from there. Preserved white space
before it stays. Alignment,
justification, `hanging-punctuation`, `text-fit` and an initial letter take
the ellipsis as the content it is: a justified line is justified with it in
it, punctuation before it is not at the line's end and does not hang, and a
line `text-fit` scales is scaled with it. Where no opportunity leaves room,
the line holds the ellipsis alone with its strut. The ellipsis's line's block
size as it was without the ellipsis is what the clamp measures ("must not
cause a reevaluation"). Its bytes in the line's text are
`glay__inline_fragment_mark()`'s, for painting; the byte offsets around it are
the paragraph's with it, and no element's text is reported in it. A paragraph
with ruby takes the ellipsis as any other: its annotations are laid out
without it, and a ruby breaks inside only where a forced line break divides a
base. An ellipsis on a line such a base crosses goes inside the base, which
layout-inline lays the annotation out without. For bidi it is an isolate in the paragraph's direction, its
content kept apart from the text beside it as UAX #9 orders an isolate. Both
pinned browsers align the line without the ellipsis and leave displaced boxes
in place, so the corpus rules against both there. `text-wrap-style: balance`
in a paragraph a clamp truncates is laid out as the spec says, as `stable`, and
the lines kept are rebalanced "after any necessary block overflow ellipsis has
been inserted": layout-inline breaks the paragraph with the mark in as
`stable` and rebalances what it keeps, ending with the mark's line. With no
ellipsis (`block-ellipsis: no-ellipsis`, or an empty string) layout-inline
takes the byte the clamp cuts at (`clamp_end`) and rebalances the lines before
it.

*`text-overflow`.* It applies where a box clips: its owner is the nearest box
(itself, or its nearest non-anonymous ancestor) whose computed `overflow-x` or
`overflow-y` is not `visible`. `clip` clips at the edge, which is painting's,
and needs nothing of layout. `ellipsis` or a `<string>` on an edge a line's
content overflows replaces the content at that edge. The mark's text is made
as the block overflow ellipsis's is (U+2026, or the string with its forced
breaks collapsed as segment breaks), laid out once per block as a paragraph
of its own in the block's style and the paragraph's direction, with the
block's line height. layout-inline then decides each line
(`glayinline_layout_text_overflow`): which clusters the mark hides, never the
line's first character or atomic inline, which is clipped instead, and where
the mark stands, beside what is left. The edges are the line box's: the
content box's inline extent less an initial letter's exclusion, with the
line's `text-indent` inside it, so an indented line that overflows is marked
against the box and not against the indented band. Nothing moves ("ellipsing
only affects rendering and must not affect layout"); a line fragment carries
its marks, their place along the line, and the hidden clusters (runs and
glyphs, and the bytes they stand for) for painting, which leaves the hidden
ones out, draws the marks and clips. The two-value form gives the line-left
and line-right edges, so in a right-to-left line the end is the first value,
and in sideways-lr the line-left edge is the bottom. A line that fits, a
suppressed line, or a box that does not clip has nothing to mark. CSS
Overflow 4 ellipses "after relative positioning and other graphical
transformations": an atomic inline that is transformed, or on an offset path,
is judged by where it is seen. layout-inline takes its cluster's extent along
the line (`GLAYINLINE_TextOverflowOptions::extents`): the bounds of its border
box as drawn, with its margins about them as about the box itself, so a
transform that moves nothing changes nothing. Every cluster relative
positioning moves along the line, of text and of atomic inlines, is given to
it where it was moved to, in the same way. The line is judged as it is
made, and again when the block container that holds it is finished, which is
when its perspective (for the atomics that are its box's children, CSS
Transforms 2, 6; an anonymous block's lines are judged by the box it is in)
and its offset paths are known. A transformed initial letter is judged where
the line put it.

**Container queries** (step 3.8; CSS Conditional 5). `container-type: size`
and `inline-size` give the box size or inline-size containment and style
containment, and it establishes an independent formatting context (5.1); the
containment is 3.6's, so a size container is sized as if empty and an
inline-size one in its inline axis only. `scroll-state` gives no containment.
`container-name` only names. A query container is an element and a box of it
(markup's `GMARK_CSS_Container_Pseudo`): the element's own, or the
`::details-content` of a `details`.

*The answers.* Markup evaluates the queries; layout gives it the answers
through the styled tree's `containers` callback (`GLAY_ContainerSource`,
`styled.h`). A size container's answer is the content box of its box, inside
its border, padding and scrollbar gutters, which the block layout keeps on the
fragment (a table, a cell and the other table boxes but a caption answer none:
size containment has no effect on them, Containment 2 §3.1, so their sizes
follow their contents); an inline-size container answers its inline axis only, which is all
markup asks of it (6.1). The same content box answers the `cq*` units: markup
takes a unit's container from the style and its length from the content box,
so a query and a unit never disagree. A scroll-state container's answer is the
state at the offsets the caller gives (the environment's view source,
`GLAY_ViewSource`: `state`, per scroll container, in its own logical axes from
its initial scroll position, with the direction of its last relative scroll;
without one, the initial position and no scroll). `scrollable` names the edges
past which its scrollable overflow reaches beyond its scrollport from there,
in an axis whose `overflow` is `auto` or `scroll`: the end edge until the
offset reaches the room there is, the start edge once it is past 0. Nothing
for `hidden` ("'@container/scrollable' does not match for a
''overflow/hidden'' container", 6.3.4), nor for a box that is no scroll
container. `scrolled` is the caller's last relative scroll. `snapped` is the
caller's snap choice (`snapped`, the axes in which it has snapped to the
element; CSS Scroll Snap 2: a snap target is one "which the user-agent has
chosen to snap a given snap container to"), and an element it names in none is
no snap target. A box is placed the same at any offset. `stuck` names the edges
its scroll container's sticky shifts at that offset keep it inside
("Positioning", below; 6.3.1). The root element is no
scroll container: its `overflow` goes to the viewport, and "the element from
which the value is propagated must have a used value for overflow of visible"
(CSS Overflow 3, 3.3), so none of `scrollable`'s or `scrolled`'s values match
for it, `none` included (6.3.4, "None of the values match if the container is
not a scroll container"). `anchored(fallback)` is answered from the position
option the container is laid out with ("Positioning", below). A style query reads computed styles, and needs nothing
of layout.

*A context that is destroyed.* The tree holds the last context's source, so
destroying a context tells the tree (`GLAY_CONTAINERS_GONE`): if the source it
holds is that one, it stops reading it, and what was computed from its answers
is computed again, answered as before the first layout until another context
lays out.

*Laying out again.* The styles inside a container are computed before its box
is laid out. So a layout lays the tree out, collects every query container's
answer from the fragments, and asks the tree which styles read an answer that
changed (`container_reads`, markup's report). While one did, it tells the tree
(`GLAY_CONTAINERS_CHANGED`, markup's `gmark_cssom_document_containers_changed()`),
generates the boxes again and lays out again; `GLAY_ContextStats` counts these
layouts. The first layout has no boxes to answer from and its queries are
unknown. Because containment keeps a container's size independent of its
contents, a chain of nested containers settles in as many layouts as it is
deep. A scroll-state answer can change the styles that change it back: CSS
Conditional 5, 6.3.1, "Scroll state may cause layout cycles", which a browser
breaks by answering from the state it snapshotted at the last frame, so that
the answer flips from frame to frame. A single layout has no frames: when the
answers return to those of the layout before last, the loop stops and each
container whose answer flips is refused (step `-`). `max_restarts` (§8) bounds
the loop and fails the layout past it. The answers are kept for the next call.
A style read before its containers were laid out may be refused and then not
be in the boxes the loop ends with, so a strict context fails on a refusal
only in the final box tree. A query answered with a font metric markup had to
assume (its `assumed` bits) is refused by the metric's name (step `-`, as for a
style).

*What is refused.* A `cq*` unit is in the
element's own axes (CSS Conditional 5, 7, evaluates the units "using the same
rules as container size queries on the relevant axis"): markup turns `cqi` and
`cqb` into a physical axis by the element's writing mode and asks the nearest
container that answers that axis. A `::details-content` is a query container
as an element's box is: its content box answers its contents' queries, and the
view source is asked its scroll state with its pseudo-element. A tree without
the container callbacks refuses any query container (step `-`).

**Block alignment** (step 3.9b; CSS Box Alignment 3). `align-content` on a
block container aligns its content, "the entire contents of the block, as a
unit", in its content box along its block axis once its block size is known:
the content moves, with its baselines, and the box's size does not. The subject
is the content as laid out, the margins inside it included, whatever size
containment sizes the box as. Any value other than `normal` makes the box an
independent formatting context. The content is one alignment subject, so a
distributed value takes its fallback alignment (space-between and stretch
flow-start; space-around and space-evenly safe center), and
a block box is in no shared alignment context, so `first baseline` is start and
`last baseline` safe end. With no overflow position the alignment is safe,
except in a block-axis scroll container, where it is unsafe and the scrolling
area reaches before the scrollport by as much as the alignment moved an
overflowing subject toward the block start (5.3; `block_start_reach` in
`GLAY_FragmentScroll`), and an `auto` scrollbar shows for it. The fragments are
at the initial scroll position, which is the scroll origin position (CSS
Overflow 3, 2.2), so end-aligned overflowing content shows its end. Both pinned
browsers start-align overflowing content in a scroll container
(`align-content-scroll`, ruled against both). Chromium start-aligns `last
baseline` (`align-content-block`, ruled for Firefox).

`justify-self` on a block-level box aligns its margin box in its containing
block's inline axis (6.1, block-level boxes); `auto` is the parent's
`justify-items` without its `legacy` keyword (normal for the root, which is
aligned in the initial containing block), and an anonymous block box is always
normal. A value other than normal makes an automatic width fit-content and
ignores the over-constrained rule of CSS 2 §10.3.3, so the used margins are as
specified; auto margins absorb positive free space first. `stretch` fills
where it applies (an automatic width, no auto margin), and otherwise falls back
to flow-start. `left` and `right` are the containing block's line-left and
line-right sides, `self-start` and `self-end` the box's own start and end
there (for an orthogonal box, its block start), and a baseline value takes its
fallback (`safe self-start`, `safe self-end`). With no overflow position the
alignment is unsafe: the "smart" default of 4.4.3 is not built, and "UAs that
have not implemented the smart default behavior must behave as safe for
align-content on block containers and unsafe otherwise". An orthogonal box is
aligned by its extent there, its block size. A `stretch` that applies to a
block-level replaced element sizes its automatic width as `width: stretch` does,
within its min and max, and its natural ratio then gives its height, which the
parent passes to the box's own layout as a fixed size (Chromium does;
`justify-self-stretch-replaced`, where Chromium also stretches a box with an
auto margin, which the text excludes, ruled for Firefox there). One that
applies to an orthogonal box fills this axis with the box's block size: the
parent gives its space a fixed size in its own inline axis, the box's block
axis, and the box's layout then takes its automatic block size as stretch-fit
sizing, within its min and max (`justify-self-stretch-orthogonal`). Chromium aligns block-level boxes as the text says;
Firefox lays them out as normal (`justify-self-block`, `justify-items-block`,
ruled for Chromium), and both start-align `last baseline`, ruled against both.
`align-self` and `align-items` do not apply to block-level boxes, nor
`justify-content` to block containers. An absolutely positioned box takes its
self-alignment as "Positioning" describes; flex, grid and multi-column boxes,
where the others apply, are refused for their own steps.

**Margin trimming** applies to block and multi-column containers only (CSS
Box 4), so a flex or grid container trims nothing; both pinned browsers leave its
items' margins.

**Margin trimming** (step 3.9b; CSS Box 4, 4.1). `margin-trim` on a block
container discards the block-start margin of its first in-flow block-level
child and the block-end margin of its last, with every margin collapsed with
them: the child's descendants' that collapse with it, and the margins of empty
boxes collapsing through beside it (until something that does not collapse
through is placed, at the start; after the last that does not, at the end).
The container's own margins, its other children's, and inline-level boxes'
are kept. An empty box after the last child sits where its now-zero margins put
it, at that child's border box end. Which margin areas a scroll container's
scrollable overflow holds is left to the UA by CSS Overflow 3, 2.2: layout
keeps the in-flow children's margin boxes as specified, trimmed or not, as
Chromium does. Chromium implements margin-trim and Firefox does not
(`margin-trim-block`, ruled for Chromium). A multi-column
container trims in its columns ("Multi-column layout").

**Compressed contributions** (step 3.9b; CSS Sizing 4, min-intrinsic-sizing).
A non-replaced box's min-content contribution is "compressed" under
`zero-if-scroll` when it is a scroll container (one is in both axes: beside a
scrolling axis, `visible` is used as `auto`), and under `zero-if-extrinsic`
when its preferred or maximum size in that axis is extrinsic (a
length-percentage or stretch-fit sizing). It is computed "by pretending the box
were empty": an automatic size contributes the padding and border alone, while
its min and max sizes, and an explicit `min-content`, `max-content` or
`fit-content` size, apply as they would. The max-content contribution is never
compressed, and a replaced element's contribution is its own. Neither pinned
browser implements the property, so `min-intrinsic-sizing` is ruled against
both. An orthogonal flow contributes its block size from its layout; compressed, its
min-content contribution is the block size of the box laid out empty, its
padding and border within a min and max that are lengths, unless a block size of
its own (a length, or an explicit intrinsic keyword) sizes it as its content
does.

**A root in a fixed containing block** (`glay_context_layout_embedded()`; SVG 2,
12.2 and 12.4). The content of an SVG `foreignObject` is laid out in the
element's positioning rectangle, and the caller, which owns the SVG, gives the
rectangle: the context's styled tree is the element's subtree, and the call
lays its root out as a block container of the rectangle's size. Rulings, on the
pinned text and both pinned browsers (the corpus's `foreign-object-*`):

- The rectangle is the containing block of every box inside. Percentages
  resolve against it. `position: absolute` and `fixed` boxes belong to it too:
  the search for their containing block ends at the rectangle, and no fragment
  there is fixed to the viewport.
- The root is a block container whatever its computed `display` (`none` makes
  no box, and `contents` computes to `none` on it, CSS Display 3, Appendix B),
  and establishes an independent formatting context.
- Its own `margin`, `border`, `padding`, sizes and minimum and maximum sizes,
  `aspect-ratio`, `position`, insets, `float`, `clear` and transforms place
  nothing: the rectangle does, and the caller applies the element's transform
  after layout. Chromium takes a `padding` and a `border` inside the
  rectangle; ruled for the containing block (`foreign-object-padding`). A
  geometry property (`width`, `height`) on the element is the caller's when it
  computes the rectangle.
- `overflow` is the element's own, `visible` by default: SVG 2's user agent
  style sheet gives `foreignObject` none, where both browsers give it `hidden`.
  A scrollbar is inside the rectangle, and no viewport takes the value.
- Viewport units, media queries and the fallback available space of an
  orthogonal flow are the environment's viewport, not the rectangle.
- A property of SVG only, inherited into the content, changes no geometry.

The rectangle's position is not read: the result's coordinates start at its
origin. The box tree of a context is the viewport's or a rectangle's; a call of
the other kind generates the boxes again, and another size of the rectangle
lays the same boxes out.

**Positioning** (step 4; CSS Positioned Layout 3). *Relative* positioning
(3.3) is applied where a fragment is placed in its parent: the flow is laid out
as if nothing were moved, so no sibling, margin, baseline or intrinsic size
changes, and the fragment's offset is then moved by its insets. A block-level
box, the root (whose containing block is the initial one) and an atomic inline
move by their own insets; a fragment on a line by its box's and those of the
inline boxes it is in, which add, and so does a block that breaks a relative
inline box (CSS 2 §9.4.3), though it is the block container's child. Percentages
are of the containing block's content box, which for content in an anonymous
block box is its container's (CSS 2 §9.2.1.1), and one of an indefinite height
behaves as `auto`. With both insets of an axis given, the containing block's
start side wins. Scrollable overflow takes a box where it is moved to; the
in-flow content a scroll container's end padding goes past is where the flow put
it. An inset's `anchor()` on a box that is not absolutely positioned computes to
its fallback (CSS Anchor Positioning 1).

*Absolute* and *fixed* positioning (2.1, 3 to 5) take a box out of flow. It is
no part of its parent's formatting context: it moves no sibling, adds nothing to
an intrinsic size, and its `float` computes to `none`. Box generation keeps it
where it would have been, blockified, remembering what it would have been in
flow (markup's static display: an inline-level box's static position differs
from a block-level one's).

- *Containing block.* The padding box of the nearest ancestor that is one,
  inside its scrollbar gutters. An absolutely positioned box's is made by a
  `position` other than `static`; its and a fixed box's by a transform,
  translate, rotate, scale or offset path, a `perspective`, a computed
  `transform-style: preserve-3d`, a hidden back face in a 3D rendering context,
  a filter or backdrop filter (not on the root element), layout or paint
  containment (`contain`, `content-visibility`; a `container-type` gives
  neither), and `will-change` naming a property that would make it one, except
  `content-visibility`, whose name does nothing in both pinned browsers. An
  inline box is one by `position`, a filter or those names alone. With none, the
  initial containing block. A fixed box with none of those
  above it has the viewport's, and its fragment is marked
  fixed (`glay_fragment_child_fixed()`), so a scroll of the document leaves it
  and sticky geometry does not shift it. In an embedded layout the rectangle
  ends both searches.
  A positioned root is the initial containing block's (a fixed one the
  viewport's), its static position that block's start; the html element's quirks
  fill has no condition on it, the body's does.
- *Offset paths.* A box on one is placed on it by its containing block, the
  initial containing block and the viewport included.
- *How it gets there.* The box passes up as a layout output (§5), with its
  static-position rectangle in the coordinates of each box it passes through,
  until a box that is its containing block lays it out, once that box's size is
  known. A layout result answered from the cache carries the same output.
- *Static position* (3.1). For a box that was block-level, in a block container:
  the content box's width, and no height, where the box would have begun: after
  the margins placed before it, which it does not join. It moves with its
  containing block's `align-content` and `margin-trim`. One that was
  inline-level there would have been on a line of its own: no width, at the place
  `text-align` (and, the line being its paragraph's last, `text-align-last`) and
  the first formatted line's `text-indent` give it.
- *Static position in inline content.* The box is no part of the text: it does
  not end a collapsible space, a ligature or a word. Where it would have stood
  is asked of layout-inline (`glayinline_layout_anchor()`) on the lines as laid
  out, so alignment, justification, bidi order and vertical writing are those of
  the text around it. An inline-level one: no width, across its line box (no
  height on a line with nothing on it), after what precedes it, its start edge
  there by the direction of the block container. A block-level one would have
  broken the line: the content box's width at the line's top where nothing
  precedes it there, and at its bottom where something does. The relative
  insets of the inline boxes it is in move it. In an atomic inline that is not
  its containing block, it is where it would have been in the atomic inline, on
  the line that holds that. In a ruby base it is as in any inline box, and
  between a ruby's boxes it stands where the next base begins, or where the
  last ends.
- *An inline containing block* (2.1). The box of a positioned inline box, or of
  one a filter makes a containing block, is from the start edges of its first
  fragment to the end edges of its last, start and end by that box's own
  direction, and never less than nothing wide or high; where lines hold several
  fragments of it, the start-most of the first line and the end-most of the
  last. An inline box a block breaks is one box. The edges are of the padding
  box, as CSS 2 §10.1 and both pinned browsers have it, where css-position-3
  says content edges. Where every line holding it follows a line clamp's clamp
  point, what it contains is suppressed with it.
- *Sizes and placement.* Both insets of an axis `auto`: the box sits on its
  static position, aligned on it by its `justify-self` or `align-self` (`auto`:
  its parent's `justify-items` or `align-items`). One `auto`: it is against the
  other. The insets reduce the containing block to the inset-modified one; a
  negative size is made zero by moving the `auto` inset, or with neither the
  containing block's end side. An automatic size stretches to fill it where the
  alignment is `stretch` with no `auto` margin, or `normal` with both insets
  given on a box that is not replaced; otherwise it is fit-content. With a
  preferred aspect ratio, `normal` stretches one axis and the ratio gives the
  other. `auto` margins share what is left when both insets are given (in the
  inline axis never a negative share for both, where the start one is zero), and
  are zero otherwise. With both insets given and no `auto` margin, the box is
  aligned in the inset-modified containing block; where it overflows and the
  alignment says neither `safe` nor `unsafe`, it is kept within that block
  together with the containing block, open past the end where that can be
  scrolled to (CSS Box Alignment 3, 4.4).
- *Overflow.* An absolutely positioned box adds to its containing block's
  scrollable overflow and to what is between them; a fixed one whose containing
  block is the viewport adds nothing to it.

Where a box would have stood among empty inline boxes is counted in boxes: the
line is told how many of the paragraph's boxes begin before the out-of-flow box
in document order, so it stands after the margin, border and padding of an empty
one that comes first and before those of one that follows. In a ruby annotation
it is asked of the annotation's own text, and the box stands where the
annotation's track has it on the line, its block position that of the track's
block-start side (a block-level box's too, since ruby inlinifies what an
annotation holds); one that no line shows keeps the place
the rules above give it. A box in a ruby text container but in none of its
annotations stands as one in the base level does.

In an initial letter the box stands where it would in the letter's own
formatting, on the line box the letter has it on. A run-in box's would-be place
is that of an inline-level box, on a line of its own where it would run into the
block after it, and a table part's that of the block its anonymous table would
be: CSS 2 §10.3.7 and §10.6.4 leave the place to a guess, and these are the
pinned browsers'. An absolutely positioned box whose containing block is a
sticky inline box, or that is in one, is shifted with it.

*Sticky* positioning (3.4) is not part of layout's offsets: the box is laid out
where the flow puts it, and `glay_fragment_sticky_shifts()` answers, for a scroll
container's fragment (the initial containing block's for the viewport) at given
scroll offsets, how far each sticky box below it is moved. A scroll is then a
query, with no layout. Each axis is resolved by the nearest scroll container
with a scrollport in that axis, against that scrollport inset by the box's insets
(the sticky view rectangle). The text's scrollport is the scroll container's
padding box; both pinned browsers take the insets, and their percentages, from
inside its padding, and so does layout (csswg-drafts 3352 and 7891, open;
web-platform-tests ask for it): the scrollport here is less the container's
padding, whichever its display and writing mode, while `scroll-padding` changes
nothing and the viewport's has none. The box is moved only inward and its margin
box never leaves its containing block; where that is the scroll container
itself, it is all that scrolls in it, less the padding. A sticky box inside another is
resolved after it, and its containing block moves with the outer one only if it
is inside it: a sticky row in a sticky row group stays in the grid, which the
group does not move. A sticky inline box is one box however many lines it is on: it is
constrained where all its fragments are and they move as one, carrying what it
holds, the absolutely positioned boxes it is the containing block of among
them. One that a block breaks is still one box: its pieces and the block move
together. A box that columns divide moves as one too. It is
as high as its pieces put end to end, from where the first one is, and its containing block goes on past the first
piece's column by as much as the later fragments of the block hold after the box: Chromium's answer, but for a box in a
later column, which Chromium lets out of its containing block by the height of what is before it there. Toward the start
the block ends where its fragment in the first piece's column does, though there may be more of it in the columns before:
both pinned browsers stop there. So they do toward the end where the blocks run to the left (`vertical-rl`), and so does
layout. A repeated header or footer is as high as it is once, wherever it is over again. `sticky_stitch()` does this at the scroll
container, where all the fragments are there; what no column divides costs nothing. A `scroll-state(stuck)` container query is
answered from the same shifts.

*On pages* nothing is the viewport's scroll container, and the text says nothing of a sticky box that no other one holds. Firefox shifts none on
pages. Chromium does, and is followed where its answer is the page's: the insets across the pages are from the page area, and so are all four in
a box that is `fixed` to the page. Along the pages it has the document as one strip under the screen's window, unscrolled: an inset at the start
holds a box in the flow at that distance from the start of the document, which is done, and where the window ends depends on the screen, which a
layout in pages does not have: an inset at the end moves nothing there, as in Firefox, and percentages are of the page area. A box stays in the part of its containing block that is on its
page, where Chromium lets it go on to the next. Nothing scrolls a page, so the shifts are the page's own
(`glay_page_sticky_shifts()`), and are in its paint list. A sticky box in a page-margin box or a footnote is shifted by nothing.

*Anchor positioning* (CSS Anchor Positioning 1). An absolutely positioned box
names other boxes (`anchor-name`, scoped by `anchor-scope` and by the tree of
the declaration) in `anchor()` and `anchor-size()`, or takes one as its default
anchor (`position-anchor`). The implicit anchor element, a popover's invoker,
is the caller's (`GLAY_StyledTree::implicit_anchor`); a pseudo-element's is its
originating element. The containing block that solves a box finds its anchors
among what it has placed so far, and lays its out-of-flow boxes out in the
order that makes an anchor be placed before what is anchored to it: top layer
order, then tree order, the viewport's fixed boxes last. A box is an acceptable
anchor only where it is laid out strictly before the positioned box. The initial
fixed containing block being the parent of the initial containing block, every
absolute box of the document is before the viewport's fixed boxes and none of
those is before it. A block that splits an inline box is one of that box's
fragments, as wide as the block around it. The anchor
rectangle is the bounding rectangle of the anchor's fragments where they are
drawn: relative offsets and transforms included. Markup resolves each value,
asking layout for each function (`GMARK_CSS_Math_Env::anchor`); a property
whose function has no anchor and no fallback is invalid at computed-value time
and behaves as its initial value. What the functions came to is kept on the
box, so that an anchor that moves or changes size lays the box out again, and a
box laid out after an edit is what a first layout would give.

A box with a default anchor whose containing block is a scroll container has the
scrollable containing block (the padding box grown to the in-flow content and
the end padding; for the document, the initial containing block and the root's
margin box). *Scrolling.* Layout places every box as at the initial scroll
positions (AL-15), so what an anchor has scrolled by is added to where it is
found: its *remembered scroll offset*, the sum of the scroll offsets above it up
to the positioned box's containing block, less its sticky shifts. It is taken
from the fragments of a finished layout; the context compares it with what each
box was placed with and, where they differ, lays the box out once more. The
caller keeps the offsets (`glay_context_remembered_scrolls()`) and gives them
back (`GLAY_ViewSource::anchor_scroll`), so that they stay what they were when
the element began to generate boxes. Each layout starts from what the caller
keeps then, not from what an earlier one worked out on the way (the offsets and
the default scroll shifts), so a relayout answers what a layout from nothing
does. A box *compensates for scroll* in an axis
where an inset refers to an anchor scrolling with its default anchor: a paint
list then draws it through a `GLAY_PAINT_NODE_ANCHOR`, which moves it by what
the default anchor has moved since, with no new layout
(`glay_box_anchor_scroll()` says the same to a caller that walks fragments).
`anchor-size()` is a length in either argument of `calc-size()` (CSS Sizing 4).
One in a calculation is asked for when the containing block solves the box and
kept with the rest, so the box's own layout resolves the calculation from the
same answers.

*`position-area` and `anchor-center`* need no anchor function, only a default
anchor box; without one `position-area` does nothing and `anchor-center` is
`center`, which it also is on a box that is not absolutely positioned.
`position-area` takes one, two or three of the tracks that the default anchor
box's edges cut the containing block into, the outer lines of that grid moving
out to the anchor box where it is past the containing block. The area is then
the box's containing block: percentages and `anchor()` resolve against it, auto
insets and margins are zero, and `normal` self-alignment is toward the anchor
(with one inset of an axis auto, toward that side and `unsafe`). Flow-relative
keywords are read in the containing block's writing mode, and the `self-` ones
in the box's own; two keywords that each could name either axis are the block
axis and the inline axis, in the box's own flow if either is a `self-`
keyword (both pinned browsers). `anchor-center` zeroes the auto insets and
margins of its axis and centers the margin box on the default anchor box,
within the containing block as the other alignments are. A fixed box whose
default anchor box scrolls with the document may be shifted within what the
document scrolls rather than within the viewport.

*Position options.* A box with `position-try-fallbacks` or `position-try-order`
is laid out with one of several styles: its own, or its own with one entry of
the list applied (`GLAY_StyledTree`'s `position_option_style`; markup applies
the `@position-try` rule, the try tactics and the `position-area`). The
containing block lays the box out with the current ones, which are the option
the caller recorded (`position_option`) or else the base styles, and where the
margin box is not in the inset-modified containing block it tries the list in
order, passing over an entry that is no option or whose inset-modified
containing block is negative; the first that fits is taken, and where none does
the current styles stay. `position-try-order` sorts the base styles and the
entries by the size of the inset-modified containing block each gives, the
larger first, and applies whether or not anything overflows. A change of the
base styles forgets the recorded option. An accepted property is not inherited,
so a descendant's style is made again under an option only for what says
`inherit`. The caller records what a layout chose
(`glay_context_position_choices()`) when it delivers resize observations, as the
specification says, which gives the next layout its current styles; it is what
keeps a box from flipping back and forth as the page scrolls. While an option is
judged the remembered scroll offsets stand and the box's default scroll shift is
added to it; taking another option remembers them again. A list is bounded by
`GLAY_Limits::max_position_options`, and each entry is one more layout of the
box and what is in it (AL-12); boxes with options nested in one another are
bounded together by `GLAY_Limits::max_position_layouts`, without which a few
dozen elements would take hours.

*`position-visibility`* hides a box, as `visibility: force-hidden` does:
`anchor-valid` where it refers to a default anchor box it has not,
`no-overflow` where no option fits, and `anchor-visible`, the initial value,
where its default anchor box is invisible or wholly clipped by boxes between it
and the positioned box's containing block. A hidden box is laid out as any
other; `glay_box_force_hidden()` tells a painter to paint nothing of it and a
hit test to pass it by. A box hidden this way is an invisible
anchor to what anchors to it, so the boxes are judged until no more are hidden,
the passes after the first held to `GLAY_Limits::max_restarts`.

*`anchored()` container queries* (CSS Anchor Positioning 2) are answered like
the size queries of §12's "Container queries": from the option the container's
box took in the last layout, and a layout whose answer differs from the one the
styles read is done again. `container-type: anchored` gives style containment.

*Scroll markers and scroll buttons* (CSS Overflow 5). A scroll container whose
`scroll-marker-group` is not `none` has a `::scroll-marker-group` box, the sibling
before or after its own, and a `::scroll-button()` with a `content` is a box
before it, the buttons after a group that precedes, in the order block-start,
inline-start, inline-end, block-end. For the root they are its own children: the
group first or last, the buttons before its content. An element whose
`::scroll-marker` has a `content` has that box in the group of its nearest scroll
container along its containing blocks, in tree order, and none where that
container has no group. The `::column::scroll-marker` of a multi-column container
is a box for each of its columns, of every row, in the group of the nearest scroll
container from the container itself outwards, after the markers of what is in the
columns; an empty container has one column, and a `::column` of `display: none` none.
The columns are counted in the layout, so where their number is not the one the
boxes were made for, the boxes are made and laid out again; past four such layouts
no container loses a marker, and `GLAY_Limits::max_restarts` bounds them. One
selector stands for all the columns' markers, so the tree is asked the style of each
in its state (`state_style`).
A container in an element with fragment boxes has the columns of each of them. One
divided between pages has those of every page, so the markers in the group on its
first page are of columns of pages not yet laid out (Chromium's print has them all
there): the columns are counted page by page, and where the last page finds another
number than the markers were made for, the document is not settled
(`glay_context_pages_settled()`).
A group of an inline-level display is block-level, and
one of `display: contents` has no box and so no markers. What a marker or a button
does when activated is the host's.

*Scroll state* (CSS Overflow 5, "Calculating the Active Scroll Marker" and "Scroll
Buttons"; `scroll_state.c`). `:target-current`, `:target-before`, `:target-after`
and a button's `:enabled` and `:disabled` follow from where a layout put things and
where the view source says each container is scrolled. A style engine cannot know
that, so layout tells it: after a layout the tree's `scroll_states` is given every
marker and every button of every scroll container with its states, and says whether
a style may differ now; while one may, the boxes are made and laid out again, at most
four times in a call. States that never settle (a button whose size decides whether
its container overflows) keep the last layout: a browser answers each frame from the
one before, and a single call has one frame to show. They are not refused, unlike a
cycle of container queries, whose answers decide what exists and not only what it
looks like. The interface is three callbacks of the styled tree, so a host with its
own style engine needs no more; the markup adapter answers them, and its host
forwards markup's `state` and `pseudo_state` to glay_markup_tree_state() and
glay_markup_tree_pseudo_state(). The adapter lays out again only where an answer
that some style asked for changed, so a document with no such selector pays one walk
of the fragments.

The active marker of a group (a `::scroll-marker-group`, or an element with
`scroll-target-group: auto`, whose markers are the elements under it that
`scroll_target` gives a target) is found as the draft's example algorithm does,
from the nearest common ancestor scroll container of the targets inwards. The
position of a target is the bounding box of its border box, its transforms applied
(CSSOM View), aligned as its `scroll-snap-align` says (a column's, as its
`::column`'s), with its `scroll-margin` and the container's `scroll-padding`; the
draft passes no alignment, and Chromium takes the target's own. Of targets at one
position the first in tree order is taken. Activating a marker is the host's, and so
is the current scroll target that sets: the view source's `current_target` tells it,
and it is the active one where it is among the group's targets. A `::scroll-marker` whose
`content` only one of these states sets has no box before the state is known, so is
in no group and keeps having none; a button's appears with the state. In pages
nothing scrolls, and no state holds.

*The top layer* (step 4; CSS Positioned Layout 4) is the caller's ordered list
of elements (`GLAY_StyledTree`'s `top_layer`): what `showModal()`,
`showPopover()` and fullscreen put there. An element of it is *rendered* in the
top layer while its computed `overlay` is `auto`. Its box, and before it its
`::backdrop`'s, are children of the initial containing block after the root
element's, whatever box the element's parent makes. What the specification says
of their `position` and `display` markup computes: `position` is `absolute`
unless it is `fixed`, `contents` is `block`, `float` is `none` and the display is
blockified. The static position is the initial containing block's start; the
containing block is the initial containing block, or the viewport for `fixed`. An element with a
`display: none` ancestor, or in skipped contents, has no box. The `::backdrop`
has a box unless its `content` is `none`, and the box is empty: it is no
tree-abiding pseudo-element, so no content or counter property applies to it,
and both pinned browsers render none. Each is a stacking context of its
own, painted after the root element's, in list order (below). The list is read
at every layout, and the boxes are generated again when it differs, or when an
element of it is restyled, since the element's box leaves one box's children
for another's.

*Paint order* (CSS Positioned Layout 4, "Painting order", which replaces CSS 2
Appendix E) is not in the fragment tree either:
`glay_context_paint_list()` answers it, from the fragments of the context's
last layout and its boxes' styles, as a list that painting draws from the start
and hit testing walks from the end. It holds, nested between a begin and an end
item, each *stacking context* and each box that is painted as one without
being one (a positioned box with `z-index: auto`, whose positioned descendants
belong to the context round it, an atomic inline, and a float). Within a context the
order is the specification's: the canvas, for the root; the context's own
background and border; its contexts of negative `z-index`, by `z-index` then
tree order; the backgrounds and borders of its in-flow block-level boxes, in
tree order; its floats that are not positioned and make no context, in tree
order, each painted as one and at its place in the box it is painted with (an
inline block, a positioned box, another float); its lines and replaced
content, in tree order, each line's inline boxes and text in their order, a ruby
annotation's text (`GLAY_PAINT_ANNOTATION`) at its own box's place, so over its base
and under the text after it, or in its box's own group where that has one and a list item's
outside marker first of what the item holds, so under its content (both browsers; CSS Lists 3 does not say);
its outlines; its positioned boxes and contexts of `z-index` `auto` or zero, in
tree order; those of positive `z-index`. The outlines' place is a departure: CSS 2
(Appendix E, step 10) recommends the end of the context, and leaves it open. Both
pinned browsers draw a positioned box, and what `opacity` or a `filter` makes a
context of, over the outline of an earlier block. A box makes a stacking context when
it is the root element; is `fixed` or `sticky`; is positioned with a `z-index`
other than `auto`; has `opacity` below 1, or a `filter`, `backdrop-filter`,
`clip-path`, mask image, mask border, `mix-blend-mode` other than `normal`,
`isolation: isolate` or a `view-transition-name`; is a flex or grid item with a
`z-index` other than `auto`; is transformable and has a transform of any kind,
`perspective`, `transform-style: preserve-3d`, layout or paint containment
(`content-visibility` included), or `backface-visibility: hidden` in a 3D
rendering context; or names any of those in `will-change`, except
`content-visibility` (as both pinned browsers). A non-atomic inline
box takes only those that apply to it. `container-type` alone makes none, since
it applies no layout containment. After the root element's context comes each box of
the top layer, in its order, its `::backdrop`'s first ("paint a document").

*A box in several fragmentainers.* "Graphical effects ... are applied per fragment" (CSS Fragmentation 3,
5.5). So a box with one, whose fragments are in several columns, is not one group but one for each
fragment, in their order, and what it holds is painted in the group of the fragment it is in: a box of
several fragments itself is painted once in each group that has some of it. A positioned box that a
box outside the group contains goes with the group's fragment in the same fragmentainer, and with
the first where there is none. The effects are those the painter applies to the whole of a group:
`opacity`, the filters, `mix-blend-mode`, `clip-path`, masks, `clip`, transforms, `perspective` and
`transform-style`. What is a stacking context for another reason (a `z-index`, `isolation`, `will-change`,
containment) is one group for all of its fragments, painted step by step in one order, as columns are "in
the same stacking context" (CSS Multi-column Layout 1, 3.5). The two pinned browsers disagree, each in
all cases alike: Chromium paints one order over all fragments, with an effect too, and Firefox paints
fragment by fragment, without one too, positioned boxes with `z-index: auto` included. So the text decides both.

A departure, over pages: a list of several pages shows of a box its fragment on this page and what of the fragment before reaches this far.
Where the box's only effect is `mix-blend-mode` and no page holds two of its fragments, the two are one group, painted in the one order, so
that they are not blended with each other. Both pinned browsers draw one group there (Chromium paints the spill above this page's content,
Firefox under it). With `opacity` or a `filter` they differ, one of them compositing the two once and the other twice, so the text stands, as
it does for what is made for a fragment's shape: `clip-path`, masks, `clip`, transforms.

*An inline box that is cut.* A mask, a clip path and a backdrop filter are of the shape of a fragment, so an inline box
with one of these is a group for each of its fragments too: for each stretch of it on a line, with what is on the line in that stretch, and
for each block that broke it. A float or a positioned box goes with the line it stands in. The two browsers have one group for all
of the box, and each cuts it in a way of its own. An inline box whose effects are others (an `opacity`, a `filter`) is one group, as in both. A
box with a filter that has a style of its own on a first line is cut too: `currentcolor` in the filter is another color there (Firefox draws it so).

*A first line with an opacity.* Its group is made as a box's in several fragmentainers is, since it has
a part of each inline box that goes on after the line: what is of the line is painted in the group's own order,
the line's background first and then what has a negative `z-index`, and the rest where it would be without the group. The group stands among
the lines, at its line's place. A box out of the flow is in it if its place in the text is on the line, whatever its containing
block is.

Each item has its rectangle before anything moves it, and a *chain* of nodes
from the viewport: the scrollports it scrolls in, the `overflow` clips it is
cut by, the perspective and transforms it is drawn through, and the sticky
boxes whose shifts it takes. A fixed box whose containing block is the viewport
starts from the viewport. The `clip` property is a node of its own kind, since it cuts the box
too and every descendant: a fixed box has a node for each such ancestor, placed as that
ancestor is. The scroll offsets are the caller's, applied to the
scroll nodes, with `glay_fragment_sticky_shifts()` for the sticky ones, so a
scroll needs no new list. Layout says that a box makes a context, not what an
effect looks like: the painter reads that from the item's box's style. The list
names the context's boxes, so it lasts as long as they do, until the next
layout or change. A list of more fragments than `max_fragments` is refused.

**The result cache.** Each box keeps its last layout result and up to 63 of the
ones before it, the most recently used first. A request to lay out a box is
answered from one of them when its dependency report admits the new space (§4),
and every result a mode computes is kept. A flex container lays an item out
again at each size its stretch or flexing gives, so a nest of containers asks a
box at as many sizes as it has containers round it; keeping them holds such a
nest to the square of its depth in layouts, where keeping one made it two to the
depth. The caller reports
changes through `glay_context_changed()`, which checks every change before it
applies any. A style change drops the cached results of the element and of its
ancestors, and keeps the box in place when the element still makes a block box
of the same mode, with the same flow, the same `white-space-collapse` and the
same values of every inherited property the property ledger lists for layout or
inline layout, because those are what its parent's and its descendants' box
generation read and what its descendants' boxes keep. Otherwise, and on a text,
child list, replaced content or size change, the box tree is generated again at
the next layout, and so at every layout while the boxes hold a style made from
given parents (`style_with_parents`, §10), which has no version. A style a kept
box holds stays valid when markup makes the document's compute context again
(an `@property` rule changed): the style holds the context it was made with.
**Generating only what an edit reaches.** A caller that can say what an edit
restyles promises it (`GLAY_ContextOptions::restyles_reported`: every element
whose computed style changed, or one above it, and every change of the tree,
those to a node while it is out of the document among them). A change of text or
of a child list then generates again the content of one block container alone
(`gen_list.c`): the text's parent, or the element whose child list changed, or
the nearest element above that is a block container with a box of its own that
may be walked from. So does a restyle that cannot be taken in place (of inline
content, of an element that changes what box it makes, of an element with an
element below it, since what is below a kept box is not read again): it names
the element's parent. What is below the box goes, with its cached results, and
the walk that makes the whole tree makes it again from the box. The boxes
outside stay, and those not above the box keep their layout results, each of
which is taken again only where its constraint space admits it (§4).

**Children kept.** A child element's box of a node no edit was reported in,
which is a block box, a float, a positioned box, an atomic inline or an inline
box that no block has broken (in the anonymous block boxes of mixed content
too), or a row of a row group that is walked from, is not walked again: it is
taken out before the rest goes and put back where the walk meets its element,
with its results. So a paragraph added to `body` makes its own boxes and no
other paragraph's, and a row added to a `tbody` no other row's. The element may
be in the box walked from through inline boxes and elements with no box, so that
a block in the flow that has broken an inline box is kept while the inline box's
parts are made again. No child is kept of an element reported restyled, or below
one, nor a form control or fieldset whose `display` is a part of a table, which
is a block or, in a ruby or a run-in, an atomic inline, with the same style.

**Run-ins.** A run-in sequence moves only within the content of the block
container it is a child of, into a later sibling or a box further in. Each box
from the one that takes a sequence in up to that container is marked: its
content holds what is not its element's, so it is not generated again alone and
not kept, and the walk goes further up. A box met while a sequence waits is
made, not put back, since the sequence may be going into it. For the same reason
a restyle of an element is not taken in place where a sequence ran into one of
its child boxes: the element's styles decide what ran.

**Kept boxes that count.** A kept box must leave the counters as a walk of it
would. It does so where it does nothing to counters or quotes at all. Where it
does, the walk runs the element's own counter properties and passes over its
content, which is possible in two cases. In the first the content does nothing:
a list item, whose marker is written from its number alone, is kept where the
number before it is what it was (an item appended to a list makes no other item
again). Where the number is another (an item put first of an ordered list changes
every one) and the item does nothing to counters and has no marker but an
outside one, the item is still kept and that marker is written again. A marker
whose content is the sheet's own counter() is not such a one. In the second the content counts only with counters made in it or
by its own element (a list beside an edit): what it would have left in the
element's own counters is then unknown, and any read of one of them makes all
the boxes again. Content with `counters()` in it is in neither case, since it
reads whatever counters of the name are round it. A `list-item` counter made
because none was in scope (a list without a `counter-reset`) counts as made in
it, for as long as none is in scope where it is met.

A `reversed()` counter without a starting value takes one that counts what is
done to it in its element's following siblings too, so an element with such a
counter of its own is not one whose content counts with its own alone.

**What the content may not reach.** The walk notes on each element's box
(`frame_alone()`) whether its content reaches a counter or a quote outside it:
it does not where it touches none, or where no counter was in scope as it began
and it has no quotes, so that all it reads and changes is made in it. A box
whose element has a `counter-reset` and whose content counts with that and its
own alone (an ordered list with a `start`) is one too, unless one of them is
read after it. The box walked from is the nearest of which that holds, both
before and after, a row group of a table among them; its content is counted with
counters of its own, and the record of the whole walk stays. A list item with an
outside marker may be walked from: its marker box stays as it is, being made
from counters its content does nothing to, and what the marker reads is not
counted as the content's.

**What stands elsewhere.** A `::first-line` or `::first-letter` takes the first
formatted line or letter there is below its element, which a walk of one
element's content inside it cannot tell: the content made is that of the nearest
box above every such element over the edit. Those the edit is not in stay, and
the line twins of the blocks made are made after them. A box of the top layer is
made where its element is walked and goes into the initial containing block, so
content that holds one of those elements is not made alone; content beside it or
within it is. A query container needs nothing of its own: the styles made in a
content are asked with the answers in force, their reads are added to the
report, and the layout that follows compares what the containers answer with
what was read, and makes all the boxes again where they differ, as after any
layout (§10).

All boxes are made, as without the promise, where the document holds anything
else that reaches from one element's content to another's: a layout in pages, a
refusal, a scroll marker, group or button, named flows,
cross-references (one that leads nowhere too, since an id may come), questions asked of the view source, a counter style definition
or a second walk that only the new content needs; and where a scroll marker
group, a formula or an alignment of the HTML rendering rules is round the
content, the walk goes further up. That is asked before and again after the
content is generated, so an edit that brings one in makes everything.
(A layout in pages makes everything because keeping boxes there has not been
shown equal to a fresh layout: with boxes kept, random documents came out with
fragments of other sizes than from scratch. With all made they match. Named
flows likewise: with boxes beside them kept, a random document came out with a
region of another height than from scratch. Cross-references likewise: with
boxes kept for a change of text that no reference shows, random documents came
out with a reference showing other text than from scratch.)
`GLAY_ContextStats::list_builds` counts the contents generated alone.

`check_restyles` asks the style version of every element box after an edit and
fails the layout on one that moved unreported; a `br`, a `wbr` or a text box
that shares its parent's style has no version of its own, and an element with no
box none at all.

Without the promise inline content is generated again whole: a restyle of an
inline box, of a box in an anonymous block, or of a block container with inline
content rebuilds, because an inline box's style decides boxes that are not its
own (its parts, and its text's checks). An environment change drops nothing: a
cached result that read the environment is tested against the new one when it
is next asked. `glay_context_stats()` counts the box trees generated and
the boxes in them all, the layouts computed and the answers taken from the
cache, and the measures computed and the measures taken from the cache.

The gate is the unit test that lays out generated edit sequences both
incrementally and from scratch. It runs 60 seeded sequences of 12 random edits
(40 in no-quirks mode, 20 in quirks mode), which is 720 comparisons of the two
fragment trees. The edits are a class changed (a style change, which sometimes
changes the boxes generated; among the classes, inline boxes with edges, a
shift, a clone and another font size, and block containers with `text-align`,
`text-indent` and `white-space: pre`, and the intrinsic size keywords in
`width`, `min-width`, `max-width` and `min-height`, with an orthogonal flow
sized from its content), an element appended (a child list), a
text node's data (white space, and text that wraps in the narrower widths, in a
block and in an inline box), and the viewport's size. A layout either side
refuses must be refused alike, naming the same feature, and fewer than a
quarter may be. A refusal is `GLAY_ERR_UNSUPPORTED` and nothing else: any other
failure on either side, `GLAY_ERR_INTERNAL` above all, fails the gate even when
both sides fail alike, because an internal error is a defect and two layouts
that share a defect agree on it. It requires that the cache answered at least half as many
layouts as were compared (a rebuild answers none, and inline content's edits
rebuild), so a cache that never hits cannot pass, and that some measures were
answered from the cache. Its controls are an edit made without telling the
context, which must produce a different result, and the same inside a box
whose width is `min-content`, which must leave that box its old width.

A second test program, `testEdits`, asks the same of where an edit is made:
120 seeded documents of random elements, among them parts of tables, ruby,
lists, run-ins, counters, floats and flex and grid items, with 20 edits each
of the text, the child lists and the classes at every depth down to six. After
each edit it compares the boxes, the fragments, the paint list and the refusals
with those of a new context, and holds the count of the boxes generated.
Two lists name what an edit in one element changes in boxes outside it (a
counter, a quote, a run-in, a `::first-letter`) and what it does not. As
above, a document that fails to lay out fails the gate.

## 13. The CSSOM's used values and timelines

markup computes `getComputedStyle()` and runs scroll-driven animations, and
asks its consumer for what only a layout knows through
`GMARK_CSSOM_Layout_Interface`. `cssom.h` is layout's answer to it. A
`GLAY_CSSOM` is made before the CSSOM document, which copies its interface,
and is given each layout with `glay_cssom_set_layout()`.

**A snapshot, not a layout on demand.** markup asks while it computes a style,
and layout computes styles while it lays out, so a callback never lays out and
never computes a style of the element asked about. `set_layout` walks the
fragment tree, the box tree and the flat tree once and keeps, for each element
and pseudo-element, what its principal box was placed with: its border box,
its used margins, padding and insets, its style, and the scroll container
above it. A host that must see a change lays out and gives the result again
before reading, which is where a browser flushes layout. The first layout is
computed with no snapshot, so every timeline is inactive in it, and the one
after sees the first's: a timeline is measured a frame behind the layout it
is in, as Scroll-driven Animations 1 ("Frame Calculation Details") has it.

**A box in several fragments has one answer.** No specification says which
(csswg-drafts 6513, open). `width` and `height` are of the whole box, which in
its block axis is as large as its fragments together, with the room its breaks
leave empty: "its content box extends to fill any remaining fragmentainer
extent" (CSS Fragmentation 4, 5.3). So a length given as its height is the
answer again, also where `box-decoration-break: clone` repeats its edges. Its
margin and padding at the block end are its last fragment's, the others its
first's, and a margin that a break truncates keeps its own value, as a
collapsed one does. A transform is of a fragment (the same, 6), so what
`transform` and `transform-origin` are of is the first one's box. A repeated
fragment has no part in any of it.

**What the other callbacks are.** `is_rendered`, `animation_time`,
`transitions` and their versions are the caller's (`GLAY_CSSOMOptions::host`):
layout has no clock and runs no transition. A host with a clock and no version
of it gets no version of layout's either, so that markup keeps no style.

### Used values

Every length is in unscaled px: divided by the element's effective zoom. The
text is written by layout and parsed by markup's own parser of the property,
so that markup serializes it as it does any other value.

| Property | The value | Where it does not apply, so that the computed value stands |
| --- | --- | --- |
| `width`, `height`, `inline-size`, `block-size` | the box `box-sizing` names; the content box excludes a scrollbar's gutter | a non-replaced inline box, a forced break, no box |
| margins | the margin's own value, percentages resolved, wherever alignment or an over-constrained equation put the box; an `auto` one is what layout solved it to; 0 for one `margin-trim` discarded, with those at the same edge inside it; `auto` on an inline box is 0 | a forced break, no box |
| padding | percentages resolved | the same |
| insets of an absolutely or fixed positioned box | the specified value where it is not `auto`; for `auto` the distance from the containing block's edge to the margin box under `justify-self` and `align-self` `normal`, and the inset-modified containing block's edge under an alignment; 0 under `position-area` and `anchor-center` | a static box |
| insets of a relatively positioned box | how far it moved: the opposite side's value negated for `auto` | |
| insets of a sticky box | the specified value, a percentage of the scrollport less the container's padding | `auto` |
| `transform` | `matrix()` or `matrix3d()` of the reference box, `transform-box` applied; percentages of nothing where there is no box; on an inline box too | `none` |
| `transform-origin`, `perspective-origin` | the offsets from the reference box's corner | anything but a block-level or atomic box |
| `line-height` | a number times the font size, with a box or without | any other computed value |

Where the pinned texts leave a choice or contradict each other: the specified
value of a non-`auto` inset even where the equation is over-constrained, as
both pinned browsers answer, and a content box without the scrollbar gutter, as
CSS Overflow 3 and Chromium have it.

**A departure from CSS 2 §10.3.3, chosen.** Where the equation of a block-level
box is over-constrained, §10.3.3 ignores the specified end margin (the right
one under `ltr`, the left under `rtl`) and calculates it, and CSSOM makes the
used value the resolved one. A 100px box with `margin: 0 10px` in a 200px
block would answer `margin-right: 90px`. Layout places the box as §10.3.3 says
and answers 10px, which is what both browser engines answer: a script that
adds a box's width and margins to measure it would otherwise conclude that it
takes the whole containing block. The same holds in the vertical writing modes
and under every `justify-self` and `align` alignment, none of which changes
what a margin that is not `auto` answers. A percentage answers the length it
resolves to, as Chromium does; Firefox calculates that one margin. An `auto`
margin is solved, and where the box is wider than its containing block the end
one is the negative remainder, as in Chromium (Firefox answers 0).

A grid container's `grid-template-rows` and `grid-template-columns` are its used
tracks (CSS Grid 2, `#resolved-track-list-standalone`): every one in px and
unzoomed, implicit and collapsed ones too, with the names its track list gives
its lines and neither those of areas nor of implicit lines; `none` where it has
no tracks. They are kept with its fragment. A box that is no grid container
answers the computed list. `GMARK_CSS_E_UNSUPPORTED` is every used
value of an element layout did not build: one the reporting form refused or
under one, and one in contents a box skips (`content-visibility`, a closed
`details`). CSSOM's resolved values are of elements "being rendered", which
skipped contents are, so a context made with
`GLAY_ContextOptions::lay_out_skipped_contents` lays them out, visually
suppressed and with nothing to scroll to, and they are answered. Before the
first layout every used value is unsupported. A refusal is of one property:
markup fails a read of it, of its origin or of a shorthand that holds it,
leaves it out of `cssText`, and answers every other property of the element.

### Timelines

`animation_progress` finds the scroll container and the subject of a timeline
and measures them along its axis in the container's writing mode; markup does
the arithmetic over them. The scroll position is read from the view source at
the call, so a scroll needs no layout: the caller says
`glay_cssom_scrolled()`, which moves the timeline version.

- `scroll()`: the nearest scroll container above the element (through
  `display: contents`), the viewport, or the element itself; one that is not a
  scroll container makes an inactive timeline.
- `view()` and a named view timeline: the subject's border box, the union of
  its fragments', transforms ignored, in the nearest scroll container above
  it; `auto` insets are that container's `scroll-padding` (for the viewport,
  the root element's), `auto` there 0.
- A name is looked up with markup's "Named Timeline Scoping and Lookup" over
  the flat tree, pseudo-elements and a `details` element's content slot among
  it. Of one element's `scroll-timeline-name` and `view-timeline-name` the
  scroll timeline wins, and of a list the later name.

A **sticky** subject, or one a sticky box of its scroll container holds, has no
one place in the scrolled content. The subject's start is its place in the flow,
as though nothing stuck, and markup is given the stretches of scroll offsets over
which sticking holds it in the scrollport
(`gmark_anim_view_geometry_set_sticky()`). The stretches are measured from the
same function that answers `glay_fragment_sticky_shifts()`, so a box in several
sticky boxes, or one that only follows a sticky inline box, is measured where it
is painted.

## 14. Flex and grid

This section holds the decisions flex and grid are built to. **Grid is built in
part** (see "Grid: what is built" below). Flex is built for a `display: flex` container with in-flow
children, in one line or several (`flex-wrap`, `flex-flow`, `align-content`,
`row-gap` and `column-gap`, `order`, `wrap-before` and `wrap-after`, collapsed
items; see "Several lines" below), in every `flex-direction`, writing mode and direction, with
`flex-grow`, `flex-shrink`, `flex-basis`, the min and max sizes of the main
axis, auto margins on the items, the default stretch, and a block size that is
automatic, definite, or clamped by `min-height` and `max-height`. It is a block
container whose content is laid out by `src/flow/flex.c`; its items are
independent block boxes. Anonymous items, `::before` and `::after`,
`display: contents` and the properties that do not apply (`float`, `clear`,
`vertical-align`, `::first-line`, margin collapsing) are built. Every other value
of a flex property is
refused by name where the box is made. A scroll container that lays an axis
out in reverse (`row-reverse` and `column-reverse` the main axis, `wrap-reverse`
the cross one) has its scroll origin at that axis's end (CSS Overflow 3, 2.3):
its scrolling area reaches toward the start by what overflows there
(`inline_start_reach` and `block_start_reach`), the end padding past it, and ends
at the scrollport's end; a box wholly past that end adds nothing. A scroll
container's content that is centered or end-aligned and overflows it lies partly before the
start edge and cannot be scrolled to there, as both pinned browsers have it. `justify-content`, `align-items` and `align-self` (with `safe` and
`unsafe`, and `first baseline` and `last baseline`) and `align-content: baseline`
on the container or an item are built (see "Alignment" below), and so is
`inline-flex`, an atomic inline whose box is a flex container.

**Orthogonal items.** An item whose inline axis is its container's block axis
(CSS Writing Modes 4, 7.3) is sized in the same algorithm with its two axes
swapped. In a row its cross size is its fit-content inline size, fitted into the
container's block size (or, where that is indefinite, the orthogonal flow's
fallback), and its main size is its block size, laid out at that; a stretched one
is laid out again at the line's size. In a column it is sized as a row's item is,
along its own inline axis. In a row it has no baseline along the cross axis, so
one is synthesized from its border box; in a column its own baseline lies along
the cross axis and aligns it there, one without a baseline having one
synthesized from its border box (the central one in upright vertical text). In
the space a box is laid out in, which is in
the containing block's flow, an orthogonal box's own inline size is the block
axis's and the block size a flex container imposes on it the inline axis's.

**Fieldsets** (HTML, "The fieldset and legend elements"). A fieldset
establishes a formatting context, an inline block when its display is
inline-level, and `display: flex` or `inline-flex` makes its anonymous content
box the flex container; a grid fieldset's content box is the grid container. Its
rendered legend (the first `legend` child box that is neither floated nor
absolutely positioned) is laid out first, shrunk to fit unless it has a width,
and takes its inline position as a block does. The block-start border is widened
to the larger of the border and the legend's margin box, and what that adds is
taken from the content box's height, minimum and maximum. The legend is centered
in the drawn border when it is no taller than the border. The fieldset box is
itself laid out as the content box: no separate box is made. So a `min-height`
is the fieldset's alone (the content box stays of automatic height), a
`max-height` holds the content box too, `overflow` scrolls the content below the
legend and not the legend (the fragment marks the legend unscrolled,
`glay_fragment_child_unscrolled()`), and the baselines are the content's. A
positioned fieldset's containing block is its padding box from below the legend, and
for a box in the legend the whole padding box, since nothing of the content box is round
that (Chromium; Firefox has it below the legend too). Such a box does not scroll with the
content.
Size containment sizes a fieldset as if it had no legend, under an automatic
height and a definite one (both pinned browsers).
`glay_fragment_fieldset()` says how far the drawn border is below the border box
and where the legend is, for a painter. Line clamping is not passed to the
content box.

Where the pinned browsers differ: the legend's block-start margin is counted
(Chromium drops it when the margin box is taller than the border), the CSSOM
client values are the content box's (Firefox), the fieldset is hit on its whole
border box (Chromium), and `text-align` does not move the legend (Firefox).
`justify-self` positions the legend, as the text says; neither engine does.

**Alignment.** `justify-content` packs the items of a line, in the main axis,
after the auto margins have taken the free space: `start`, `end`, `center`,
`flex-start`, `flex-end`, `left` and `right` (which are the start or end of the
axis's physical sides, `start` where the axis is not horizontal) and the three
distributing values `space-between`, `space-around` and `space-evenly`. With
negative free space `space-between` falls back to `flex-start` and the other two
to a safe `center`; `safe` makes any value fall back to the start edge and
`unsafe` keeps it. `align-content: baseline` packs the lines as `flex-start` does,
which under `wrap-reverse` is the other edge than the text's `safe start`, and
lets them overflow (both pinned browsers); `last baseline` is the text's `safe
end`, where the browsers differ (csswg-drafts 13421 has it unshipped). The positions are floored to a unit in the axis's own direction, which is
not the logical one in a reversed container: a reversed row's, and a
`wrap-reverse` container's lines', centered and distributed offsets are rounded
up in the logical coordinate, so that the position measured from the edge the
items grow from is the floor.

`align-items` and `align-self` place an item in its line's cross size the same
way, with `normal` and `stretch` as `stretch` for an item with an automatic cross
size and no auto cross margin. An item whose value is `baseline` or `last
baseline` in a row takes part in a baseline-sharing group of the line: the group
is flush with the cross-start edge (the cross-end edge, for last baselines), the
line is as tall as the largest distance from a baseline to the cross-start edge
plus the largest to the cross-end edge, and an item with an auto cross margin,
and every item of a column, is left out and aligned as `safe self-start` (`safe
self-end`). An item's baseline is its own first or last baseline, clamped to its
border box where it is a scroll container, else one synthesized from its border
box.

A flex container's own baselines follow css-flexbox-1: in a row, those of the
startmost (endmost) line, taken from the items that are aligned by baseline, else
from the line's first (last) item, synthesized from its border box where it has
none; in a column those of the startmost (endmost) item. The text goes on to an
item that has a baseline before it synthesizes one; both pinned browsers do not,
and csswg-drafts 7641 is resolved that way.
`baseline-source` chooses whether an item's first or last baseline is the one
reported. A baseline-aligned item whose block direction is the opposite of its
container's is measured from the other edge of its border box, and forms a group
of its own (its baseline and the others' are not shared); one whose block axis is
orthogonal has no baseline in this axis and takes a synthesized one.
`align-content: baseline` on a flex item is the fallback alignment of a box that is
in no shared alignment context: `start` (`end` for last), as for a block box.

A `safe` `align-content` of a multi-line container falls back to `flex-start`
when the lines overflow, in `wrap-reverse` as well. A collapsed item still
contributes the strut of its baseline to its line, so the line, and a container of
automatic size, are as tall as the baseline group needs.

An `inline-flex` container is an atomic inline: it sits on a line like an
`inline-block`, with its first baseline (unless `baseline-source` says last)
as the baseline of the line. Its intrinsic size is the sum of its items'
contributions in a row (the largest min-content where it wraps) and the largest in
a column, with the gaps (CSS Flexbox 1, 9.9's second, web-compatible way). An
item's contribution is capped by its flex base size where it cannot grow, floored
by it where it cannot shrink, and then clamped by its min and max main sizes, and a
collapsed item adds neither its size nor a gap. Three things differ from the text, as
both browsers do them and as csswg-drafts issues 14652 and 8884 ask: an item with a
preferred size gives that, though its content be larger; a flex base size that comes
of the content (`content`, a keyword, a percentage of the width being found) neither
caps nor floors; and none does for the min-content width of a row that wraps. The
max-content cross size of a column container that wraps is the sum of the line cross
sizes found with the largest max-content contribution as its width. A replaced item
and one with `aspect-ratio` take their main size through the ratio from a definite
cross size (their own, or the stretched one of a single line of definite size), and
their automatic minimum is the content-based one of CSS Flexbox 1, 4.5: the smaller of
the content size suggestion and the transferred size suggestion for a replaced
item, the larger for the rest, capped by a definite main size and max. An
automatic cross size follows the used main size through the ratio (9.4 step 7). A column
item's fit-content width is measured again at its used main size where that is definite and its content reads it through
a percentage (`flex-column-fit-used-main`). A grid container of definite height measures itself with its rows sized,
where a percentage or a ratio of an item makes a width of a height the rows give (`grid-fit-definite-height`).

The static position of an absolutely positioned box takes its `auto` `justify-self`
and `align-self` from its parent's `justify-items` and `align-items`: a flex
container passes both, a block container only `justify-items`, and an inline box
neither.

**Axes.** Everything in `flex.c` is kept in the container's logical axes: the
main axis of a row is its inline axis and of a column its block axis, the
main-start edge is the logical start edge unless the direction is a reverse one,
and cross-start is the block-start (row) or inline-start (column) edge, so a
right-to-left container, `vertical-rl`, `vertical-lr` and `sideways-*` need no
cases of their own. The four margins are kept logical and say which lie at the
main and cross edges. A reversed container's items are placed from the main-end
side of the logical box, and overflow past the logical start.

**A column's sizes.** The cross (inline) size of an item is found first: its
width, else the container's inline size less its margins when it stretches, else
its fit-content size (measured), held to its min and max width. Its flex base
size is then its basis, its height, or its content laid out at that width (the
item's `flex_block` mode `CONTENT` of the constraint space: its own height, min
and max are ignored, as 9.2 has it). A container of automatic height takes the
sum of the items' outer hypothetical sizes, held to its min and max, as its main
size, and the items flex within that; so a `min-height` is grown into and a
`max-height` shrunk into.

**What is definite to an item's content (9.8).** The flexed block size of a
column item is imposed as a fixed block size, and is definite to its content
(percentage heights) when the container's block size is definite or the item's
flex basis is; otherwise the item is laid out at the size with `flex_block`
`INDEFINITE`, and a percentage height inside it is automatic. A row's stretched
items are definite. Both pinned browsers agree.

**Auto margins** share the positive free space of the main axis equally, in
order, before any alignment; the running total of the shares is rounded to the
nearest unit (the text leaves a unit that does not divide open, and Chromium
does this; Firefox keeps fractions of its own unit, which the corpus rules). An
item that overflows ignores them. In the cross axis they take the line's free
space and the item is not stretched.

**Baselines.** A baseline-sharing group holds the first-baseline items of one
block flow direction with the last-baseline items of the opposite one (CSS Box
Alignment 3, 9.2). A column's orthogonal item takes part by its own baselines,
and its parallel items, which have none along the cross axis, by their physical
left or top edge, or their middle in a vertical container. A scroll container
item's last baseline is its content's last one, clamped to its border box. The
baselines of a column container are those of an item of its startmost
(endmost) line, its last (first) for `column-reverse`.

**Percentages while contributions are measured.** A stretched item of a single
line of definite height is that height, definite, when its contributions are
measured, so that a percentage inside it can carry through a ratio; in the
trial that finds a wrapping column's max-content width a percentage width,
padding or margin is cyclic (the paddings and margins zero). A content `max-height` on a wrapping row of definite height holds its
lines to their content, not to the height (Chromium).

The authority is CSS Flexible Box Layout 1 (and, from level 2, only
`flex-wrap: balance` and `flex-line-count`), CSS Grid Layout 2, CSS Box
Alignment 3, CSS Gap Decorations 1, CSS Grid Layout 3 (grid lanes) and, for
`-webkit-box`, the Compatibility Standard, at the hashes in `tools/specs/`.

**Two modes (§7).** Flex and grid are modes of the mode table: resumable, with
every question to a child a request and no recursion on the C stack. One module
generates their items (anonymous items, out-of-flow children, `order`), and
`resume`, their fragmentation, is §16's.

**Measures are cached and the work is bounded.** Both modes ask one child
several times. Each answer is cached on the key of §4, and nesting must not make
the work grow exponentially: tests count the layouts of nests of flex
containers, linear in the depth where a stretch gives each item the size it has,
and no more than quadratic where every level lays its item out again (§12, the
result cache). Nests of grids are held the same way.

**Exact arithmetic, and who gets the odd unit.** Free space, flexible lengths,
`fr` sizes and the increases for spanning items are computed in layout units
with 64-bit intermediates and a named rounding (§2). No sum may exceed the space
shared out. Measured in both browsers:

* **Flexible lengths** are shared out in item order, each item taking its share
  of what remains: `remaining * factor / remaining factors`. When growing, the
  share is rounded to the nearest unit, halves up; when shrinking, the amount
  removed is truncated toward zero. Three equal items growing in 100px get
  2133, 2134 and 2133 units of 1/64 px; shrinking to 100px they are 2134, 2133
  and 2133. Both are Chromium's figures. The text leaves the last unit open and
  no one integer rule gives Chromium's everywhere: for some unequal shares (80px
  and 70px items shrinking into 100px: 3413 and 2987) it removes the nearest
  unit, a unit from what truncating removes. Such a unit is not held to it.
* **Grid tracks** (`fr`, and a spanning item's increase shared among tracks) are
  the differences of the floors of the exact running totals, so the last track
  of three equal ones takes the odd unit and the tracks fill the space. Chromium
  agrees except where its floating point drops that unit (three `1fr` tracks in
  100px: 2133 each).
* **Distributed alignment** (`space-between`, `space-around`, `space-evenly`,
  `center`) places each item at the floor of its exact position. Neither browser
  follows one rule here; they differ from this by at most one of their units.

**Several lines.** `flex.c` collects the items into lines (CSS Flexbox 1, 9.3)
after their hypothetical main sizes are known: an item joins the line while the
outer sizes and the `gap` between them fit the inner main size, and an item
alone in a line may overflow. Each line resolves its flexible lengths, places
its auto margins and takes the cross size of its tallest item, held to a
definite container's cross size when there is one line and no wrapping. The
lines are placed by `align-content` (initial `stretch`); `start` and `end` are
the container's own edges, and so the far ones in a `wrap-reverse` container.
Where the free space is negative, `stretch` and `space-between` fall back to
`flex-start`, `space-around` and `space-evenly` to a safe center, and a safe
alignment of any kind to `start`, which in a `wrap-reverse` container is the
cross-end edge (both browsers do so). The extra size `stretch` gives each line
is the difference of the running totals rounded to the nearest unit, halves up,
as Chromium rounds it; the other distributions are the floors of the exact
positions. A percentage `gap` is of the content box in its axis and is 0 where
that is indefinite, so the `row-gap` of a row container of automatic height is
0 (the corpus case `flex-gaps`). An item that does not stretch lies at its
line's cross-start edge, which is the cross-end edge in `wrap-reverse` (both
browsers).

**Absolutely positioned children** are not items and take no part in the
layout. The static position of one is that of a sole item (CSS Flexbox 1, 4.1):
the static-position rectangle is the container's content box, and the child sits
on it by the container's `justify-content` in the main axis (a distributed value
as its sole-item fallback) and by its `align-self` in the cross axis, so
`wrap-reverse` and a reversed direction move it to the other end. Where the
container is its containing block and it has an inset, the containing block is
the container's padding box, as for any box. `justify-content`'s safety is not
applied, `safe` and the distributions' safe fallback included: both pinned
browsers center an overflowing child. A `safe` `align-self` of one that overflows the content box
in the cross axis starts it at that box's start (Flexbox 4.1's static-position
rectangle and CSS Box Alignment 4.4; Chromium uses the padding box's start,
ruled).

**`order` and painting.** Items are laid out in ascending `order`, ties in
document order, and the paint list orders a flex container's items, and the
stacking contexts of its descendants of equal `z-index`, the same way
(CSS Flexbox 1, 4.2). An anonymous item, a `::before` and a `::after` are at 0.
An item that is not positioned is painted as an inline block is, as one, and
with a `z-index` other than `auto` it is a stacking context at that level
(4.3). Relative and sticky items are offset from where the layout put them, as
any box is.

**`wrap-before` and `wrap-after`** (CSS Text 4) are read for flex items: `flex`
forces a line break there in a multi-line container (and never an empty line),
and `avoid` and `avoid-flex` suppress a break there unless no other place in the
line can break. The pinned browsers do not implement them, so the corpus case
`flex-wrap-break` is written from the text.

**Collapsed items.** `visibility: collapse` on a flex item is done as CSS
Flexbox 1, 9.4 step 10 says: layout runs once with the item, its line's cross
size is noted as its strut, and it runs again with the item at zero main size,
without its margins, taking no part in line breaking or the gaps, and a line at
least as tall as its struts. Chromium 156 does not collapse the item; Firefox
158 does as the text says, and layout follows the text. The collapsed item's own
rectangle is not given by the text (it "is removed from rendering"): layout
lays it out at zero main size, as tall as its line is where it stretches.

**Balancing** (`flex-wrap: balance`, CSS Flexbox 2). The line count is that of
filling each line in turn (each item's size floored at zero), or
`flex-line-count` where that is more, held to the number of items; the items are
then divided to minimise the sum of the squared differences between each line
and the container's main size, the fuller lines first among equals. The fixed
line count makes that the sum of the squared line lengths, whatever the main
size, which also gives the division of a container with none. The division is
found in O(n log n log L) time and O(n) memory (n items, L the mean line length
in units): each line is priced, and the price sought at which the cheapest
division has the wanted number of lines (`src/flow/balance.c`). Only
Chromium implements it, and layout matches it, with these readings:

* `flex-line-count` divides the cross space items are sized in (the space less
  N-1 gaps, by N) in every multi-line container, as the text says; Chromium does
  so only where it balances. An indefinite size, and the one a column is
  measured at to find its cross size, is not divided (as Chromium).
* A balancing row with a `flex-line-count` above 1 is, at max-content, as wide as
  its longest balanced line, not the sum of its items' contributions (the pinned
  tests and Chromium).
* `wrap-before` and `wrap-after`, which no browser has: a forced break stays, and
  an avoided one is made only where the lines cannot be had without it.
* A collapsed item is no item of the balanced lines.

**The line's cross size sizes its items** (CSS Flexbox 1, 9.4 step 11): an item
of a multi-line column whose width is its fit-content one is fitted again to its
line's width, its height standing (Chromium; Firefox 158 keeps the first width).
A preferred, min or max cross size of `stretch` or `fit-content` is found again
the same way, in a row and in a column, where the line's cross size is not the
container's: "recalculate its cross size using the flex line's cross size
(rather than the flex container's) as the available space".

**Baseline fallback follows the specification.** CSS Box Alignment 3 gives
`baseline` self-alignment the fallback `safe self-start`, and `last baseline`
`safe self-end`. For an absolutely positioned box both pinned browsers use the
container's `start` and `end`, and so does layout, in every container (web-platform-tests'
css-align/abspos ask for it): safe against its inset-modified containing block,
and unsafe at the static position.

**Subgrid extends the contract of §3.** A subgrid takes its parent's tracks
(sizes, gaps, line names and areas) in its constraint space: an immutable,
counted record that is part of the cache key and of the dependency report. Its
items take part in the parent's track sizing, so a measure of a subgrid answers
a list of contributions (span, axis, contribution, and the extra margin of the
subgrid's edges and gaps) instead of one pair of sizes.

**One alignment module** serves flex and grid, reading the same keywords block
layout and absolute positioning read, and code they share moves into it.

**Gap geometry is layout's; drawing is the painter's.** The fragment records the
gap rectangles and their junctions, and the paint list has an item for them
(built for flex, grid and multi-column containers; see "Gap decorations" below).

**`-webkit-box` is the flex mode with a mapped input** (built). A box of
`display: -webkit-box` or `-webkit-inline-box` is a flex container that reads
`-webkit-box-orient`, `-direction`, `-pack` and `-align`, and its items
`-webkit-box-flex` and `-webkit-box-ordinal-group` (initial 1), by the
Compatibility Standard's mapping and, where it is silent, by the browsers:

* `flex-grow`, `flex-shrink`, `order`, `align-self`, `align-items`,
  `justify-content`, `flex-direction`, `flex-wrap` and `align-content` have no
  effect; `gap` has, and so has `flex-basis` (Chromium).
* An item grows and shrinks by `-webkit-box-flex`, so it does not shrink unless
  that is set, and has no automatic minimum size. Free space is shared as CSS
  Flexbox 1, 9.7 does (Chromium).
* A row item whose `width` and `flex-basis` are `auto` has its shrink-to-fit
  width in the box as its base size, not its max-content one (both browsers).
* `horizontal` and `vertical` are the box's inline and block axes, in every
  writing mode (Chromium; Firefox takes them physically).
* `visibility: collapse` collapses no item (Chromium).
* Inline-level children are not blockified. Each run of them, an inline box with
  everything in it, is one anonymous item, which an absolutely positioned child
  does not end; that child's static position is the container's, by `-pack` and
  `-align`, as in flex (Chromium).
* A fieldset of such a display lays its content out as a block container (HTML,
  15.3.13, and both browsers).

The legacy line clamp (`-webkit-line-clamp` with a vertical box) computes to
`flow-root` and is block layout's. A block-level box inside an inline box of a
legacy box's run ends no item: the item is the whole run, and holds the block
between the anonymous blocks of what is before and after it, as a block
container does (both browsers).

White space in a flex container is rendered with the child text sequence it is
part of, and is not where the sequence is nothing else (4), so what follows
decides. Text that is only white space, in a value that preserves it, is
therefore kept until text goes on after it, past a comment or a box that is not
there, or something else ends the sequence. Chromium leaves out every text node
of white space alone; Firefox follows the text.

**Grid: what is built.** A `display: grid` or `inline-grid` box defines and places its grid:
`grid-template-columns`, `-rows` and `-areas` with line names, `repeat()` with a
count, `auto-fill` or `auto-fit`, the implicit line names of areas, every form of
the placement properties, `grid-auto-flow` and `grid-auto-rows` and `-columns`,
`order`, and gaps. Placement is data over data (`src/flow/grid_place.c`): it
reads line names and each item's lines and writes each item's tracks. Track
sizing is CSS Grid 2's algorithm (12.3 to 12.7) over data too
(`src/flow/grid_size.c`): one axis's tracks, and for each item the columns or
rows it lies in and what it asks of them (its minimum, min-content and
max-content contributions), so a subgrid's items are further entries of the
same list. `src/flow/grid.c` runs 12.1's order, asking each item for a measure
(columns) or a layout at its width (rows), measuring it again once the rows are
known and sizing columns and rows once more where that changes a column
contribution. A percentage track or gap of an indefinite size is `auto` or zero
while the size is found and then of it; a `repeat()` counted while the grid is
measured reads a percentage `min-width` or `max-width` where the containing
block's size is known. The container's min-content and max-content widths are
its columns under each constraint.

The baselines of a grid are those of CSS Grid 2, `#grid-baselines`: a
baseline-aligned item of the first row gives the first, else the first item of
that row in grid order with a baseline (both pinned browsers synthesize the
first baseline from the first item even where a later item of its row has one;
the text is followed).

**Six places the text is not followed**, because every browser does otherwise:

* Flexible rows of an automatic height are sized as CSS Grid 2, 12.7 says, which
  gives the height, and then once more with that height as the available space.
  The rows differ only where their factors sum to less than one:
  `minmax(0, 0.4fr)` twice around a 100px item gives a height of 80px and rows
  of 32px, where the text leaves them at 40px.
* `normal` never stretches a replaced item. The text (`#grid-item-sizing`) has it
  stretch one in an axis where it has no natural size and no ratio, so that an
  `<svg>` with no dimensions would fill its area; it keeps its default 300px by
  150px.
* An item with an `auto` margin that is larger than its area in that axis lies at
  the area's start. By the text (`#auto-margins`) the margins are zero and its
  self-alignment applies.
* `align-content: last baseline` on a grid container leaves the tracks at the
  start. Its fallback alignment is `safe end`.
* An item whose size along an axis depends on a track sized from its items (a
  percentage, a calculation, `stretch`, or percentage padding along the columns)
  is aligned by its baseline there where it has one of its own. By the text
  (`#row-align`, `#column-align`) it takes no part and has its fallback alignment,
  which holds here where the baseline would be synthesized from its box (a
  replaced or an empty item, or one whose lines run along that axis) and for
  baseline alignment of its content along the rows. A flexible track is such a
  track in a container of definite size too, where the text asks for an indefinite
  one.
* An item alone in its baseline-sharing group along the columns is at the group's
  edge of its area, also where it overflows it. The text gives it a safe
  self-alignment, on its own start side.

In how items that span several tracks size them (12.5) the text is followed where
browsers have not caught up: under a max-content constraint `auto` minimums are
raised by limited max-content contributions, and space left when the affected
tracks reach their limits goes into the other spanned tracks before it goes beyond
any limit (12.5.1, step 2.3, added by csswg-drafts issue 3648). As the text has
it, only the affected tracks are then raised, so that space is not given to the
others: the current web-platform-tests page `grid-gutters-and-flex-content-001`
expects it to be, in one of its two grids of content-sized tracks.

Where a growable row lies in a grid held by `max-height`, the text shrinks the
row and both browsers overflow; there the text is followed.

**Items in their areas.** `justify-content` and `align-content` place the
tracks in the content box, a distributing value's share truncated to a unit per
gutter, and only `normal` and `stretch` stretch `auto` tracks. `justify-self`,
`align-self` and the container's `*-items` place each item in its area; `auto`
margins take positive free space first, and an item that overflows with one lies
at the start. An item that is not stretched is sized to its
content (`fit-content`), and is measured for that wherever it lies. A replaced
item is sized as a block-level box unless explicitly stretched.

Baseline alignment is per row: items aligned on their first baseline share their
first row's, those on their last their last row's, and what aligning adds to an
item is part of what it asks of the rows. Items that share a column under `justify-self: baseline`
align synthesized baselines, and the column is sized to hold the shifts: the
line-left edge in a horizontal container, the center in a vertical one, and
under sideways text the edge at the inline end (in `sideways-lr` Firefox takes
the other edge). A vertical item has baselines of its own along that axis and
is aligned by them, in the group of the side its own block start is on. One
alone in its column's group is at the group's edge.

`align-content: baseline` on items that share a row (CSS Box Alignment 3, 9.3)
aligns their content, with that of items aligned themselves: what an item's
baseline lacks is found from the rows' first layouts and added to its block
padding through the constraint space (`baseline_shim`), and the items it moves
are laid out once more before the rows are sized. An item takes part where its
self-alignment, by whichever keyword, leaves the edge it aligns from at its
area's; one with `align-self: baseline` is moved whole instead. Firefox does this;
Chromium parses the value and does nothing. Orthogonal items that share a column do the
same along it, their baselines read from their layouts in the columns as sized and
those that move laid out once more; neither pinned browser aligns those.

A stretched item whose `min-height` or `max-height` is a content keyword,
`fit-content()` or a `calc-size()` is laid out with the area as its available
block size and the `flex_block` mode `STRETCH` of the constraint space: its
automatic height is then `stretch`, and its own layout, which alone knows its
content's height, holds that to the limits. A content keyword is the content's
height (Firefox reads it as the initial value), and so is `fit-content()`,
whose two bounds are both that in the block axis (neither browser implements
it). With a preferred aspect ratio a content keyword is what the ratio gives
from the other axis where that is definite, never below the content.

An item with a preferred aspect ratio is stretched in the block axis only by an
explicit `stretch`, and its width is then what that height gives through the
ratio; so is the width of one with a definite `height`. Such a width is never
below the content's where `min-width` is `auto`. `normal` otherwise fills the
area's width and the ratio gives the height; `min-height` and `max-height`
carry through the ratio to the width. An explicit `justify-self: stretch` fills
the area whatever the ratio. Items are not stretched by `normal` for their
contributions either, as the text says (Chromium does, Firefox does not).

An orthogonal item (CSS Writing Modes 4, 7.3) is as tall as its content makes
it at the height its rows give: its own inline size is found by a measure in its
own flow, against its rows where they are fixed or sized and else against the
initial containing block, and what it asks of the columns is read from a layout
at that size. Of rows that are not fixed it asks its own min-content and
max-content sizes, for which a percentage or `stretch` size is automatic; that
size is of the area once the rows are known. Its preferred aspect ratio gives
its width from its height. Aligned along a row by its baseline it has a
synthesized one. Measuring a grid with such an item runs the rows too, under
each constraint in turn, since its width depends on them.
Items are measured for the columns against their rows where every one of those
has a fixed size, so percentages of the area resolve then (CSS Grid 2, 12.1).
A percentage part of a gutter is zero while the size is found, a container whose
height comes through `aspect-ratio` is never shorter than its tracks, and a
content size counts automatic repetitions from `min-width` and `max-width` and
not from the container's own `width`, which a content size does not read.

A grid fieldset's anonymous content box is the grid container; the rendered
legend is no item and takes no `justify-items`.

*Absolutely positioned boxes.* A box whose containing block a grid container
makes is placed in the area its `grid-*` properties name (CSS Grid 2,
`#abspos-items`): lines of the implicit grid can be named and none are made, an
`auto` line is the padding edge (in a scroll container too, of the scrollport and
not the scrolled content, as both pinned browsers and CSS Positioned Layout have
it), and a line that does not exist is `auto`. Lines in conflict are put in order
before the ones that do not exist are dropped, which the text leaves open and the
browsers do. The two edges of a gutter are different lines' edges, so each line
has one place as an area's start and one as its end. The static position of the
container's own child is that area; where another box is the containing block it
is the content box, whatever lines the child names (`#static-position`). Both
align the box by the grid's axes. The grid is kept until the container's
absolutely positioned boxes are done.

*Overflow.* The scrollable overflow holds the tracks, with the padding after them
in a scroll container, and the items' margin areas, without it.

*Containment.* A size-contained grid container is the size of its tracks with no
items in them (CSS Containment 2, `#containment-size`), found by a run of the
grid without its items; the items are then laid out in tracks they do size.

*Baselines across the columns.* Vertical items that share a column by
`justify-self: baseline` stay aligned where they are wider than it, over its start
edge if that is where their baselines put them, as both pinned browsers have it;
the text does not say whether the safe fallback alignment is of the group.

*Sticky items* move through the container's content box, as both pinned browsers
have it, a subgrid's item through the subgrid's. The text holds them in their
grid area, which is their containing block and what a relative item's
percentages are of.

A line's number may be a calculation: the cascade resolves it, and layout reads
an integer.

Placement allocates one bit a cell of the implicit grid and is held to
`max_grid_tracks`, `max_grid_cells` and a work budget of four times the cell
limit, past which the layout fails by the limit. Dense packing resumes each
search where the last one for the same span ended. On an x86-64 desktop,
60,000 items are placed in under 10 ms where their spans are alike, and
16,000 items of mixed spans densely packed in about 110 ms.

Track sizing counts items that lie in the same tracks once, and fails by the
limit where the spans of the distinct areas of an axis, summed, pass a quarter
of the cell limit (some two or three seconds of sizing on such a desktop). Its
passes ask each item at most two measures and two layouts (one more of an item
whose content is moved to a baseline) before the grid's own layout of it (or two,
where its content is moved along a column), which the result cache holds to a
count linear in the depth of a nest of grids, and at most quadratic where every level lays its items out
at a size they did not have.

**The implicit grid is clamped** as CSS Grid 2 allows (`#overlarge-grids`),
at Chromium's limit of 10,000,000 tracks each way from the explicit grid
(Firefox clamps at 10,000), and the layout result names the container of a clamped
grid (::GLAY_DIAG_GRID_CLAMPED). The limits `max_grid_tracks` and
`max_grid_cells` (§8) still apply to the clamped grid, so with their defaults such
a layout fails by the limit first. Where the explicit grid
has no tracks and every item lies before its one line, the implicit grid runs
to that line, as the specification has it (and Firefox does); Chromium keeps
only the tracks the items cover.

**Subgrid** (CSS Grid 2, `#subgrids`; `src/flow/subgrid.h`). A grid tells each item
that is a subgrid what it needs of the shared axes in the item's constraint space:
the line names and areas (one shared record), and the tracks, first without sizes
and then with them, in the root grid's own terms, so that a nest of subgrids
shares one record of the tracks. The item answers with what its own items ask of
those tracks (`GLAY_SubgridAsks`: a span, the contributions, the edges and
gutter differences on the way, a baseline group), on its measure for its inline
axis and on its fragment for its block axis. The parent sizes its tracks with
these as further items. A layout that is only asked for that stops once its rows
are known.

* A subgrid's lines are numbered from its own first line, carry its parent's names
  beside its own, and make no implicit tracks: an item outside is clamped into it.
  A parent's area that lies partly in the subgrid is cut to it.
* Its own gutter is centered in the root's as that was laid out, the space
  `justify-content` added included; `normal` keeps the root's. The items beside a
  wider gutter are narrower, and beside a narrower one wider.
* Its margins, borders and padding move the edges of its outer items. It fills its
  area whatever its sizes and its self-alignment say.
* Its items share the baseline groups of the tracks with those of the parent and
  of its other subgrids.
* An axis is not subgridded where the box has no parent grid, or is absolutely
  positioned, or has layout or paint containment (`#subgrid-listing`); the axis is
  then sized as if its track list were `none`. Under size containment the items
  of a subgrid still size the parent's tracks, as both pinned browsers have it.
* CSSOM reads a subgridded axis as `subgrid` and the names its own list gives each
  line; an axis that is not subgridded resolves to its used tracks (Firefox;
  Chromium says `none` where there is no parent grid).

With no span of its own a subgrid spans as many tracks as its line names make
(`#subgrid-span`); both pinned browsers give it one, and the text is followed.

**A subgrid's edges are counted as browsers do, not as the text says.** Its margin,
border, padding and scrollbar gutter at each edge ask for that much of the outer
track there, whether or not an item is in it; those of a subgrid of one track are
one ask. It is the track's least size that they raise: a track whose minimum is not
intrinsic, `minmax(0, auto)`, takes nothing from them. The working group resolved
to simplify the text to what browsers do (csswg-drafts issue 7465, 2022-11-02), and
the text is not edited yet: it adds an edge to the items nearest it, over any empty
tracks between (`#subgrid-size-contribution`, `#subgrid-edge-placeholders`), which
leaves an outer track without items too narrow for the padding, so that the item
beside it lies on that padding. The gutter difference is not part of an edge, but
the edge of a subgrid inside another counts the outer one's edge or half its gutter
difference on that side, as an item there would (Chromium; Firefox leaves the
gutter difference out).

A nest costs a count of layouts and measures linear in its depth: a measure of a
subgrid of columns answers both constraints in one round. The answers of all
subgrids of an axis are held to a share of `max_grid_cells`, past which the layout
fails by that limit.

### Gap decorations

A flex or grid container whose `column-rule-style` or `row-rule-style` holds a
style that draws records its gaps in its fragment (`gaps.h`,
`glay_fragment_gaps()`), and its paint list has a `GLAY_PAINT_GAPS` item right
after the container's own decorations, in the chain its content scrolls through.
Any other container records nothing and pays nothing. Layout reads no other
property of the rules: widths, colors, breaks, insets, visibility and order are
the painter's (CSS Gap Decorations 1), which places every rule from the record.

**The record.** For each axis, the gaps in the order the lists of values are
handed out in. A gap has its gutter's rectangle, in the border box and flow of
the fragment; the *junctions* where gaps of the other axis meet it; and *runs*
of the segments between them, each with whether an item lies before it, after it
or across it.

**Grid.** A gap runs from the first track to the last, not over the content box,
and holds the space `justify-content` or `align-content` added to its gutter.
Gutters that collapsed together (`auto-fit`) are one gap, and one that collapsed
at an end of the grid is none. What is beside a segment is decided by the items'
grid areas, not by where their boxes lie: a small item that spans two tracks
lies across the gap between them, and one that overflows its area does not
(Chromium's reading; the text speaks of items without saying which of the two).
The runs are made by sweeping the items' edges, so the record is linear in the
tracks, the items and the tracks they span, never the cells. Past
`max_grid_cells` the layout fails by that limit.

**Flex.** The gaps between the items of a line run over the line's cross size,
line after line; a gap between lines runs over the content box, and its
junctions are the unions of the gaps the two lines' items leave where these
overlap, with no one crossing gap to name. An item's gap names the line gaps
that touch its ends in `before` and `after`. In a reversed container the gaps
are numbered from the side its items are placed from.

**Subgrids.** A subgrid's gaps are its own gutters, centered in its parent's, and
its record is made as any grid's is: from its own content edges, cut by its own
gaps of the other axis.

**Columns.** A multi-column container has one gap between each two columns that
exist, those that overflow it too, as high as the columns. A column's content that
overflows it does not make the gap longer: the rule's length "is equal to the
column height" (CSS Multi-column 1, 4), where Firefox follows the content. Boxes
that span the columns divide them into rows, and a gap goes through all the rows of
the fragment, with a run for each row and one for each spanning box, which lies
across it. The gaps of columns that overflow a row, and of rows that are aligned
otherwise than the first, are of that row alone.

**Grid lanes.** In the grid axis the gaps are a grid's, between the tracks, as
long as the stacking range, or as the content box where `align-content` (or its
twin) is `normal` or `stretch` and where there are no items. In the stacking axis
each track has its own: one before each item but the first there, ending where the
item's margin box was placed before it was aligned, and an item over several
tracks has one in each (css-grid-3, "Gutters"). Their values are a list per track.
A gap of the grid axis is junctioned where the gutters of the two tracks beside it
are, and by a gutter's size before and after each item that lies across it, once
that item is aligned (css-gaps-1, "segment endpoints"). Where a gap of each of
the two tracks meets it at one place, the junction names both (`crossing` and
`beside`). `rule-visibility-items`
does nothing in the stacking axis. In the grid axis `around` reads a segment's flags,
as in a grid, and `between` is by position, for the tracks' items lie at their own
places: the record says where both sides have one (`both`), by the items' border
boxes, a gutter between two parting nothing.

A grid lanes container that is broken decorates each of its parts ("Grid lanes",
below).

### Grid lanes

A `display: grid-lanes` or `inline-grid-lanes` box (CSS Grid 3) is a grid
container that has tracks in one axis, the grid axis, and stacks its items in the
other (`grid.c`, with what differs in `grid_lanes.c`). `grid-lanes-direction`
names the lanes `row` or `column`; with `normal` they are rows where
`grid-template-columns` is `none` and `grid-template-rows` is not, and columns
otherwise. The templates and implicit tracks of the stacking axis are ignored.

**Tracks.** The grid axis is sized as a grid's, except that an item with no
definite place asks of every place it could take. Items of one span ask alike, so
they are one virtual item with the most of each contribution. A `repeat(auto-fit)`
collapses the lanes that no definite item takes, past as many as the spans of the
others add up to.

**Placement.** Each item in `order`-modified document order takes the lanes whose
largest running position is least; those within `fit-tolerance` (`normal`: one em)
of the least tie, and the first of them at or after the auto-placement cursor is
taken (`track-reverse`: the lanes are searched from the end). The item is laid out there, its containing block the lanes in the grid axis
and the content box in the other, before the next is placed. With
`grid-lanes-pack: dense` an item goes back to the highest space skipped before it
that it fits, in lanes as large as its own, higher than where it would lie or as
high in lanes nearer the start; an item with a definite place only in
the lanes it has, as Chromium does. A space is skipped where something placed
lies after it in one of those lanes: the open end of a lane is none. An item
moves its lanes on by its outer size and the gap together, and by nothing where
those are less than nothing. That is a departure: the text floors the outer size
at zero and then adds the gap (css-grid-3, "Grid Lanes Layout and Placement
Algorithm"); Chromium and Firefox agree with each other down to an outer size of
minus the gap, and below it Firefox moves the lane back, Chromium not. In the
stacking axis an automatic size is the content's and an `auto` margin
is zero; the stacking range as a whole is aligned by the axis's content
distribution. The min-content and max-content sizes of row lanes are the stacking
range with every item at that size.

**Direction and packing.** The pinned draft has no property that turns the lanes
or packs them: it leaves the first to be named (csswg-drafts 12803) and packs by
`grid-auto-flow: dense`. Chromium (behind its grid lanes feature) and
web-platform-tests have `grid-lanes-direction: normal | [ row | column ]
[ fill-reverse || track-reverse ]?` and `grid-lanes-pack: normal | dense`, the
names proposed in that issue, and layout follows them: `grid-auto-flow` says
nothing to grid lanes, which Firefox does too.

*`track-reverse`* turns automatic placement about only: lines, tracks and
`justify-content: start` are where they were. In the grid axis `flow-start` and
`flex-start` name the end, as the values that follow the placement direction do.
In a scroll container the grid axis's scroll origin is then at its end: tracks
that do not fit hang off the start, whatever their alignment, and are scrolled to
(Chromium; in a container that does not scroll they hang off the end as ever). So
is the stacking axis's with `fill-reverse`.

*`fill-reverse`* places the items as without it, then turns each margin box about
the middle of the stacking range. In the stacking axis `normal`, `stretch`,
`flow-start` and `flex-start` are the filling end, `flow-end` and `flex-end` the
other, a distributed value falls back to `safe flow-start`, and `start`, `end`,
`self-start` and `self-end` name the writing mode's edges as ever; a `safe`
value that overflows is at the filling end (Chromium). This follows the
text where Chromium does not (it puts a `stretch` or `space-between` range, and a
baseline-aligned item, at the start). Nor are these of its ways followed: an item
whose `align-self` is `normal` moving because another item has an `align-self`;
a range mirrored within its content's extent where `min-height` makes the box
larger; `safe` ignored.

*Gap decorations* count the gaps in the order the lanes are filled and searched:
from the end of the stacking axis with `fill-reverse`, and from the last track
with `track-reverse` (as Chromium).

*Absolutely positioned children* keep the areas their lines name. Their static
position, as Chromium's: with `fill-reverse` at the filling end of the content box
in the stacking axis, whatever their alignment; with `track-reverse` at the far
side of the grid axis where their alignment says nothing.

**Alignment.** In the stacking axis the self-alignment of an item has the gap
after it: up to the next item of one of its lanes, or the end of the stacking
range; `stretch`, not `normal`, lays it out again over that. A column lanes
container's first baseline is the highest among the items placed first in their
lanes, its last the lowest among those placed last, one without a baseline
counting with what its border box gives; of two at one place in a lane the later
placed is the later. A fragment of a broken container takes them from the items
that are first and last in their lanes there. No item takes part in
baseline alignment in the stacking axis.
In row lanes an item's width is found before it has a row, so one whose width
follows its rows, a subgrid of them or a box with a ratio, is measured again in
the row it is given, for the container's own width too where those rows have
definite heights. It is not where a row's height follows its items, nor for an
orthogonal item.

Along row lanes the items of one row align their baselines, as a grid's. Along
column lanes those of one lane share the baseline along that axis, each group at
its edge of the lane; they are aligned once placed, and for the sizes of the
tracks those with no definite place share among those of their span. Along row
lanes, for the sizes of the rows, an item with no definite row shares in every
row it could take, with the items placed there, and asks of that row what its
baseline adds there (Chromium; css-grid-3's optimized sizing, which shares
within a group alone, says it must give what the plain one does and does not).
The items of a subgrid share with them: they add to what the column is sized for as the container's own do, and a
subgrid that was laid out before the items of its columns were placed is laid out once more with where their baselines
are.

**Subgrids.** A grid lanes container may subgrid its grid axis, of a grid or of
another grid lanes container, and its items may be subgrids of its grid axis. A
subgrid with no definite place asks for every one of its items in every track it
could take them to (css-grid-3, #track-sizing-subgrid), and inherits no line
names; so does an item with no definite place in a grid lanes subgrid, in every
track the subgrid spans. What the subgrid's own margins, borders and padding take
is asked in every track too, also one that the edge cannot reach: Chromium and
web-platform-tests read "the largest contribution of each edge" so. An item
under such a subgrid, one that is itself in a grid lanes subgrid, takes what both
edges of that one do wherever it goes, for the same reason. A grid lanes container never subgrids its stacking
axis: its track list there is ignored like any other. Nor does a grid subgrid it:
`subgrid` in that axis is as `none` (Chromium; the text's "acts as a stacking
axis" says nothing a grid can do, csswg-drafts 13529).

**Across fragmentainers** the items are placed once, in no fragmentainer, as a
grid's are. Row lanes are then broken as the rows of a grid, but that an item
over a row that is pushed whole to the next fragment stays as long as it was where
it ends in this one (Chromium and web-platform-tests; a grid's goes on to where
its rows end). Column lanes are
broken each by itself (css-grid-3, #stacking-axis-pagination): an item that is
broken, pushed or forced goes on in its lane and holds back only what is after it
there, as the columns of a flex container do. A pushed item keeps its lane,
where the text has it placed again by the next fragment (`grid_break.c`). With
`fill-reverse` the items of a column are taken as they lie down the page, the last
placed first.

*An item in several column lanes* begins after what is before it in each of its lanes, as that is in the fragment,
the gap and its margin after the furthest of them; what a shorter lane or alignment left free before it is not
kept (web-platform-tests). What is after it in any of its lanes is after it: where it is pushed or broken, so is
every one of them. An item whose box a negative margin lifts into the fragment stays, though its margin box was
placed past the end. In a later part every lane goes on at the top, however low in the whole `fill-reverse` began
it. A break before it that is avoided goes back to the best point passed in any of its lanes, and
the lanes are walked again to stop there. The items are taken in the order of their places in the whole, each
once, so the lanes are walked together. Where a break before an item is avoided, the points inside the item before it
in one of its lanes are wanted too, so that item is laid out in the fragment although it has room; the lanes then go
back to the point in it, and every lane it is in goes on from there (web-platform-tests column-early-breaks-008).

*Gap decorations of a broken one* are of what of its items is in the fragment: between the columns over all of the
part, between the items of a lane where both are here, before the first item of a lane here where what it follows
is in an earlier part and there is room for the gap, and in row lanes between the rows that are. A gap that a break
takes still counts in the lists of rules (css-gaps-1, "fragmentation"), as a grid's does.


## 15. Tables

A table's parts are boxes, and each has its fragment. Two things belong to no one
of them, and are recorded for the painter (`table.h`, `glay_fragment_table()`):

- a row, a row group, a column and a column group each hold the rectangles of the
  cells that originate in them, because their backgrounds show through those cells
  and nowhere else. A rectangle is where relative positioning has moved the cell
  (and the row and the row group it is in, within the part), so the background of a
  row goes with a cell that moves (Chromium, and the text). A transform does not
  take it along, in either browser. Beside each rectangle is its cell, whether it
  is empty, and its halves of the collapsed borders;
- the grid holds the pieces of its collapsed borders, each naming the box and the
  side it won with. The painter takes the color and the style there. A border for
  each cell instead would draw a shared edge twice and could not join corners.

The outline of a table goes round its captions as well. CSS Tables 3 ("Drawing
backgrounds and borders") has outlines round the grid, as backgrounds and
borders are; the browsers have it round the wrapper, and csswg-drafts 3184,
which asks for the text to say so, is open. So a table with captions has a
`GLAY_PAINT_TABLE_OUTLINE` for each fragment of its wrapper, and the
`GLAY_PAINT_DECORATIONS` of its grid says `captioned`: that box draws no outline.

The paint list has an item for the collapsed borders
(`GLAY_PAINT_TABLE_BORDERS`), over the backgrounds of every part and over the
blocks in the table's cells, floats and text being above both. The text does not
say where they go among the blocks. All browsers have them there (csswg-drafts
11570), but for Firefox where the table is a stacking context. A row, a column or a group of either has a `GLAY_PAINT_TABLE_PART`
item and no `GLAY_PAINT_DECORATIONS`, so that a painter cannot draw its
background as a box's or give it a border. All parts of a table come before the
blocks in its cells: the columns first, then the rows with the cells of each after
it. CSS 2 (17.5.1) has six layers instead, in which the rows are under every cell;
it differs where a cell reaches into a row after its own, and both browsers draw
the row over the cell there. A column has nothing in it, so no property makes a
stacking context of one: `opacity`, `position`, `transform` and the like have no
effect on its background (both browsers). The table's own background and borders
are the grid's item; what its style makes of it as a whole (a stacking context, a
transform, an opacity) is the wrapper's.

### The boxes of a table

Box generation makes them (`gen_table.c`).

Each part's box says what it is (`GLAY_BoxTable`), with a cell's columns and
rows and a column's or column group's columns. A table's element has two boxes of
its style: the wrapper, an anonymous table's too, and in it the grid, then the
captions in the order of the tree. The grid holds the row groups, rows, column
groups and columns as the tree has them; `glay__table_boxes()` lists them in the
order they are laid out, the header group first and the footer group last, with
the row groups that have no rows, and `glay__table_boxes_grid()` gives their slots
(`table_grid.h`), in memory that follows the number of cells and not their spans.

**The fix-up** (CSS Tables 3, "Fixup") is written as passes over a finished tree.
Here each child settles, as the walk meets it, which anonymous boxes are open:

- among the children of a part, what may not be there goes into an anonymous
  cell, in an anonymous row where the part is not a row, up to the next child that
  may be there or is a cell;
- elsewhere a part goes into an anonymous table, an inline-table in an inline box,
  and a cell into an anonymous row of that, up to the next child that is no part;
- white space of a text node waits for the box after it. Between two parts, or
  between a part and either end of a part's children, it makes no box, whatever
  `white-space` is;
- `display: contents` is looked through, and a column group's children that are no
  columns, and all of a column's, make no box.

A part with children has two frames in the walk, its own and a slot whose box is
the anonymous cell that is open, so that all else in the walk sees a block
container. An anonymous cell looks ahead over its own run only, for whether it
holds block-level boxes.

The rules were taken from the text and checked in both pinned browsers on 4,000
generated trees, each beside the same tree with its anonymous boxes written as
elements. Firefox lays the two out alike in all but 14, where writing the boxes
out joined two text nodes into one. Chromium differs in 67 more: it drops preserved white space at the start of a part's children beside
inline content, and white space at the end of an inline box after an anonymous
table. 600 of the trees are the unit test's (`tests/data/tables/fixup.txt`).

What the text leaves open or the browsers do otherwise:

- **Generated content.** White space in `content` is content: it makes a row and a
  cell, as in both browsers, where the text drops an "anonymous inline box" of
  white space. An empty string makes neither (the text and Firefox; Chromium makes
  a cell).
- **A pseudo-element whose content is one image** is a replaced element, and a
  replaced element is never a part. Both browsers make the table's boxes with the
  image in a cell; the text stands (csswg-drafts 2889, resolved for it in October
  2026, `::before` and `::after` included; corpus `table-pseudo-image`).
- **Replaced elements:** a part is `inline`, `table` is a block and `inline-table`
  is inline (the text, Firefox).
- **`br` and `wbr`** are breaks whatever part they are given (Chromium).
- **Form controls.** With its native appearance a `button` is a replaced element
  (CSS UI 4, 7.1), so a part is an inline-block, as in both browsers. With
  `appearance: none` a `button`, `input`, `select` or `textarea` is an inline-block for
  `inline-table` and a block for the rest (the HTML Standard's rendering, Chromium).
  A checkbox or a radio button is then a table or its part as any element is, as in both
  browsers and against the Standard, whose inner display type for an `input` is always
  `flow-root`. That rule leaves out an image button, which is one with any appearance
  where it has no image. The automatic inline size of a block-level `button` is its
  fit-content size ("Button layout"), as in both. The same rule makes an `inline` control
  an inline-block and a `block` one a block formatting context, in a table or not. A rendered legend is a block for a
  part and a table for the other two.
- **MathML:** an element of its namespace that is a table or a part, `mtable` or by an
  author's `display`, has these boxes. An `mtd` that is a cell has an anonymous row in it,
  and the wrapper box of an `mtable` stands on the math axis (§20, "Tables").
- **Items:** a table in a flex or grid container is one, a part is a block; in a
  `-webkit-box` a part is wrapped in an anonymous table (both browsers).
- **Spans** count where the box is what the element is: `colspan` and `rowspan` of
  a `td` or `th` on a cell, `span` of a `col` or `colgroup` on a column or a column
  group (both browsers).
- **Containment** has no effect on a table or its parts but for a cell's and a
  caption's; `content-visibility: hidden` skips what is in a caption and not what
  is in a cell (the text, Firefox).

A box with a part is made again with its parent when the display of an element
changes; there is no cheaper path yet.

### The widths of a table

The arithmetic sees no box (`table_width.c`, `table_grid.c`); `table_columns.c`
reads the boxes for it and the grid's mode (`table.c`) measures the cells.

A table is measured as any box is, but what it answers is not enough for its
parent: its automatic width counts what the percentages of its columns ask for,
its `max-content` width does not. The measure carries both
(`GLAY_TableIntrinsic`), and a parent that holds a table sizes it with
`glay__table_inline_size()`. The wrapper and the grid get the same width; the
margins are the wrapper's and the padding and border the grid's.

In automatic mode every cell is measured once, spans in the order of how many
columns they were written to span. Fixed mode measures none. A cell whose writing
mode crosses the table's is laid out at its own inline size to know its block
size, which is what it asks of the columns; laid out for good, it is as wide as
its columns whatever its own width and padding are.

Rules that were taken from both pinned browsers against the text, or where the
text has nothing. Each was found by changing one property at a time
(`tests/data/tables/rules.txt`), then checked on tables made at random
(`widths.txt`):

- **Keywords.** `max-content`, `fit-content`, `stretch` and `calc-size()` as the
  width of a cell or a column are `auto` in automatic mode, and `min-width:
  max-content` is nothing. A `calc()` with a length and a percentage is `auto`; one
  whose length is zero is the percentage.
- **A column with a `min-width` of its own** takes neither the `min-width` nor the
  percentage of its column group, where the text takes the larger.
- **A cell that spans columns no cell begins in** still counts as spanning where
  those are merged: it does not make the column a constrained one.
- **A percentage of a spanning cell** beyond that of its columns is shared by all
  the max-content widths found so far, not by those of cells that span one.
- **A spanning cell** wider than its columns, none of them `auto` and some
  percentages, gives the rest to the percentage columns.
- **Fixed mode** is any `width` but `auto` and `max-content`. It ignores the
  `max-width` of a column. With a percentage width the table takes any width that
  is offered: its max-content contribution has no bound, which is a million pixels
  here as in Chromium.
- **Percentage padding of a cell** is 0 while the columns are found, then that of
  the row, which is the table's content width less the spacing at its two edges.

Where the browsers disagree the text decides, or Chromium where it is silent:

- the width of a column group counts for its columns as `min-width` and
  percentage too (Firefox);
- a column that has a width and no cell is there, with its spacing (Chromium);
- `width: min-content` and `max-width: min-content` of a cell hold its max-content
  width to its min-content width (Firefox);
- `width: 0%` of a cell is nothing (Firefox); on a column it leaves the width of
  the group;
- a percentage `min-width` of a cell or column is nothing (Chromium);
- `justify-self` moves a table, and `stretch` stretches it (Chromium);
- **the content of fixed mode counts for nothing**, in the table's max-content width
  too. A table with `table-layout: fixed; width: fit-content` whose first row and
  columns have no lengths is as wide as its spacing and borders. Chromium sums what
  the first row holds, Firefox fills the width available;
- in fixed mode a keyword on a cell is `auto` (Chromium; Firefox takes
  `min-content` and `max-content`; the text says nothing of keywords there);
- the percentage padding of a cell whose writing mode crosses the table's counts in
  its own inline size (the text, Firefox).

### Characters aligned in a column

`text-align: "."` puts the first `.` of each cell of a column on one axis (CSS Text
4, "Character-based Alignment in a Table Column"). No browser has it and
web-platform-tests has no page on it, so every value in its tests is worked by hand.
Each cell answers its measure with what its lines have to the two sides of the
character's center (`inline_character.c`, `GLAY_CharacterSides`): its max-content
size, split. `table_character.c` finds each column's axis from them and has the cells
ask for the most to the left beside the most to the right; the cell is told how far
the axis lies from its line-right edge (`GLAY_ConstraintSpace::character_axis`), lays
its lines to the right, and lays them again with what each is to stand off from it
taken from its line box. Fixed mode measures the cells that have a string, for the
axis alone.

The text leaves most of the details open, in issues of its own. What was read into it:

- **The keyword is `right`.** A keyword "may be specified in conjunction with the
  string", but the grammar has none. So a wide column has the aligned contents at its
  right edge together, a spanning cell aligns in the rightmost of its columns, and
  text in other boxes than cells is set to the right.
- **What is searched** is the cell's own inline formatting context. A block in the cell
  is a box that is no cell.
- **A line** is the text between two forced breaks, each aligned by itself, by the first
  instance in it. One that wraps is set to the right, and the cell's others still align.
- **Without the character** a line is aligned as if it stood at the end in the cell's
  own font, and its room is left empty at the right.
- **The min-content width** knows nothing of the axis. In a column narrower than its
  max-content width a line goes to the axis as far as its cell has room.
- **A spanning cell** asks for its own part to the left and the column's to the right.
- **An `mtd`** has no text of its own: its content is one anonymous row, and the point of
  a number is in an `mn` in that. MathML Core does not say whether the row continues the
  cell's block formatting context; it is taken not to, since it is laid out as an `mrow`
  and not as a block. So the cell is one without the character, and its row ends where the
  character would begin (`math_table.c`): numbers are in line at their ends and not at
  their points.
- **A cell whose lines run across the table's**, or up beside lines that run down, has no
  place on the axis.

### The rows of a table

The grid (`table.c`) knows the columns' widths and lays its cells out, in at most
three passes; the arithmetic between them sees no box (`table_height.c`).

1. **Each cell for its content**, with no height given. Its height, its baseline
   and whether it is empty give the rows their baselines and heights, and the
   table's own height is shared among them (`glay__table_row_heights()`).
2. **Each cell at the baseline whose percentages now resolve**, because they move the
   baseline. The rows' baselines are found again (`glay__table_level_rows()`), their
   heights are not (both browsers).
3. **Each cell at its row's height**, where that changes anything: what it holds is
   moved as its `vertical-align` says, it is stretched, and its percentages resolve. A
   cell that would come out the same keeps the layout it has.

A **percentage height in a cell** resolves in the later passes when the cell has a
`height`, or the table's is a length, a percentage that resolves, or `stretch`. In
the first it is `auto`, but 0 for a scroll container that is a block child of the
cell. Both browsers do this. Of a percentage height of the cell itself the
content's percentages are taken too (the text, Firefox).

A cell across the table (its writing mode orthogonal) is laid out at its columns'
width, and its height is its inline size; it is aligned to no baseline of the row.

Beyond the text (CSS Tables 3, "Row layout" and "Distribution algorithm"), found by
changing one property at a time (`tests/data/tables/heights.txt`) and checked on
tables made at random (`rows.txt`, `rows_vertical.txt`). Both browsers:

- **What a spanning cell lacks** goes first, in equal parts, to those of its rows
  after the first that hold nothing but cells that span more rows and that have no
  length but 0.
- **A `calc()` with a length and a percentage** is `auto` on a cell, a row and a row
  group, and works on the table. `calc(20% + 0px)` is 20%.
- **A table is never shorter than its rows**, whatever its `height` and
  `max-height`; `aspect-ratio` gives it a least height.
- **A table with no columns** has no spacing in its own size, and its rows are as wide as
  its content box.
- **A stretch height** counts as zero the margins of the table that could collapse with
  its parent's, as another block's does (Chromium; Firefox has no such keyword).
- **A row group with no rows** lies where the next row begins.
- **A floated child is content** and an absolutely positioned one is not, when it is
  asked whether a cell is empty (`empty-cells`, and the rows a table's own height is
  shared among first).
- **A scroll container with no line box** gives a line of cells no first baseline.
- **`overflow` of a table** is `hidden` or `clip`, or else `visible`. It cuts the cells at the
  grid's padding box, and at the wrapper's edges the captions and the positioned boxes the
  wrapper contains, since the property is "used on the table-wrapper box" (CSS Tables 3).
  Chromium cuts those too, at the grid's borders; Firefox does not.
- **Replaced elements** in a cell with a length for its `height` take percentages of
  that length in every pass, however tall the row is. The space of an anonymous block
  in the cell carries the length to them (`GLAY_ConstraintSpace::cell_length`).
- **Percentage offsets** of a relatively positioned part are of the part around it: its
  width, and its `height` where that is a length, else they are `auto`. A row group's are
  of the table's own height.

Where they disagree, the text, or Chromium where it says nothing:

- a cell at the baseline that spans rows makes its first row as tall as the row's
  baseline is deep (Chromium);
- `align-content` of a cell is what CSS Align 3 says of a table cell (Chromium);
- percentage rows of a table with only a `min-height` are taken of the height that
  gives it (the text; Chromium within one group). The browsers agree on some such
  tables, by different ways;
- `position: relative` moves a cell, a row and a row group, and no column;
- a cell's block offset as a percentage is of its row's `height` (Chromium; Firefox takes
  the row group's);
- rows of a table with no columns lie one at the other, but share its height less the
  spacing they would have (Chromium, and the web-platform-tests; Firefox places them with
  the spacing);
- a row group with no rows has no height, though the table has one (Firefox);
- a column in which no cell begins is where the first cell of the table is, with no
  width (Chromium).

The baseline of a table is that of its first row, or where its cells give none, one
synthesized from the highest and the lowest edge of their contents (CSS Box Alignment 3,
9.1): the lowest, or in a vertical table the middle between them, and with
`text-orientation: sideways` in `vertical-lr` the highest. For the last baseline of an inline block it is the same first
one (CSS 2, 10.8.1), so a table's fragment says that it is one
(`GLAY_BaselineSource`).

**Used values** (`cssom_values.c`). A table answers with the size of its grid. Margins do
not apply to the parts of a table, nor padding to rows, row groups and columns: a length
is answered as it is, and a percentage or `auto` as 0. A column's width is less its
padding, as both browsers have it.

**Work.** A cell that spans rows costs one step for each of its rows and each other
distinct run of rows, which a hostile page makes cubic; `max_table_steps` bounds
the sum and past it the layout fails with that limit. Cells are laid out a fixed
number of times at each depth of nesting, and the cache answers the repeats, so
nested tables stay linear (`tests/unit/test_table_rows.cpp` counts the steps).

### The wrapper and its captions

The wrapper is a block container whose children are the grid and the captions, and the
block mode lays it out (`block.c`; `table_wrap.c` says what is a table's own). It has none
of the table's box properties but its margins and offsets. The captions of the `top` side
come first, then the grid, then those of the `bottom` side, each in the order of the tree;
the sides are the block-start and block-end ones of the table's writing mode. Found by
changing one property at a time (`tests/data/tables/captions.txt`). Both browsers:

- **A caption's own writing mode** does not change which side it is on.
- **A caption's width** is that of a block in the wrapper: `auto` fills it, and auto
  margins center it. `justify-self`, the table's `justify-items` and the `align` attribute
  of an element around the table do nothing to it.
- **Its margins** collapse neither with the wrapper's, nor with the grid, nor with those of
  its children.
- **The table's `height`** is the grid's, and so is its `aspect-ratio`; a percentage height
  of a caption is `auto`.

Where they disagree, the text, or Chromium where it says nothing:

- the grid is at least as wide as the widest min-content contribution of a caption (the
  text's CAPMIN; Chromium);
- the margins of captions that follow each other collapse (the text; Chromium adds them
  up, and Firefox has no second caption);
- percentage offsets of a relatively positioned caption are of the wrapper, whose height is
  `auto` (the text, Firefox);
- a stretch height of the table is what its captions leave of the room (Chromium);
- a caption whose writing mode is across the table's is sized as any such block
  (the text; each browser differs from it in its own way).

### Positioned tables and parts

Found by changing one property at a time (`tests/data/tables/positioned.txt`).

- **What contains positioned boxes.** The table's containing block is its wrapper, captions
  and all (the text, Firefox; Chromium leaves the grid's borders out). A row, a row group
  and a cell are containing blocks as any box is, a row by its border box, at the size it
  has. A column or a column group contains nothing, and `contain` does nothing on an
  internal table box but a cell. The positioned boxes of a part are laid out when the part
  has its cells, so the grid's step can wait there (`PART_SOLVED` in `table.c`).
- **An absolutely positioned table** is sized as a table in flow is, with the room its
  insets leave. Under `normal` alignment two insets do not stretch it, as they do another
  box; an explicit `stretch` does (css-position-3, "Automatic Sizes"). The room may be more
  than the containing block, and is used (the text, Firefox; Chromium stops at the
  containing block, for tables alone). `fit-content` alone stops there, in any of the three
  width properties, with the margins taken from that (both browsers where the room is the
  larger, Chromium where it is not: `glay__table_inline_size()`'s `fitted`).
- **A sticky part** stays in the content box of the grid; a sticky table or caption stays
  where any block does, a caption in the wrapper.
- **The static position** of a box among the parts of a table is where the anonymous cell
  made for it puts it.

### Collapsed rows and columns

`visibility: collapse` on a row or a column, or on its group, takes the track out of the
table once every size is known (`collapse()` in `table.c`): widths and heights are found as
if it were there. What is left is placed as the text says of its visible tracks, so that a
collapsed track has no size and no spacing, and starts where the next visible one does. The
table is as much smaller. (`tests/data/tables/tracks.txt`.)

- **A cell that spans collapsed tracks** is laid out again in what is left of it, and its
  content is aligned there, never before its start; the rows keep their heights. The text
  has the content clipped instead, which no browser does. The working group has resolved on
  the layout (csswg-drafts issue 11799).
- **A cell that begins in a collapsed row** is gone with it, however many rows it spans
  (both browsers).
- **Nothing is drawn** of such a cell, or of one all of whose columns are collapsed: no
  background, border or content, whatever its own `visibility` is, and it adds nothing to
  what can be scrolled to (both browsers). Its row suppresses it
  (`glay_fragment_child_suppressed()`). Any other cell is drawn whole, and clipped nowhere.
- **Collapsed borders** are resolved as if every track were there. Each piece then goes
  where its line is, so the lines on both sides of a collapsed track are in one place and the
  later is over the earlier (Chromium; Firefox does so for rows alone).
- **The wrapper** is as wide as the grid (CSS 2, 17.4; Chromium): the captions are laid out
  again in that width, and auto margins and alignment find the table's place with it. Its
  contributions to the sizes of what is around it are those of the whole table (both
  browsers). An absolutely positioned table keeps the width it was positioned with, wrapper
  and grid (both browsers for the wrapper, Chromium for the grid).
- **A caption that needs more than what is left** holds the table as wide (css-tables-3, a
  table is at least CAPMIN wide; Chromium, and the wrapper alone in Firefox). The columns stay
  where they are, and the rows fill the content box. The wrapper's measure finds what the
  captions need, and the parent that read it tells the table
  (`GLAY_ConstraintSpace::table_captions`).
- **Positioned boxes** in a collapsed part have a containing block of no size (both
  browsers, against the text, which counts every track as visible).
- **The boxes of columns** are as high as the rows, a collapsed one too (the text; in
  Chromium it has no height, and in Firefox its former width).

**Where a table stands** changes only who asks for the wrapper: a float, an inline table
and a root element that is a table are sized by the same functions as a block in flow
(`glay__block_fit_table()`), from a measure of the wrapper that says what the grid and the
captions need. `auto` is fit-content in each of them. A replaced element whose display is
a table's inner one, and an anonymous inline table, has no style of its own: what a line
reads of an atom is initial for it (`glay__inline_atom_unstyled()`). The `auto` baseline of
an inline table is its first (`baseline-source`, css-inline-3). A root table that collapsed
columns make narrower is placed once more by the width it has.

Beside floats, a table takes the first place its used width fits in, captions counted, and
its `auto` width is what is left there, never less than its cells need
(`glay__block_ask_child()`). A table with collapsed columns has its place found for its width
before the collapse and is then set against the edge it is aligned to by the width it has.

A flex item that is a table is its wrapper, whose captions and borders count as the item's
border and padding do (css-flexbox-1, 4), so a `height`, `min-height`, `flex-basis` or
`aspect-ratio` is the grid's. It is never narrower than its cells need, whatever its basis
or minimum says. Its flex base size is its `max-content` width, without what the percentages
of its columns ask for (both browsers). Collapsed rows make it lower than its container stretched it to, where that
is the cross axis; the main size it was flexed to stays (`cross_block()` in block.c).

A grid item that is a table is measured wherever it lies, since it is never narrower than its
cells need. Along the grid's rows it finds its own size in the area (`GLAY_FLEX_BLOCK_STRETCH`),
as its captions are outside of what its sizes say, and what it asks of the rows holds them.
It is aligned by the size it was laid out at, which collapsed tracks make smaller.

**In quirks mode** (Quirks Mode Standard, 3.5 and 3.8 to 3.13; not in limited-quirks mode):

- An `img` in a cell whose `width` is `auto` has no soft wrap opportunity before or after it
  while the cell's min-content width is measured, and only then (layout-inline's
  `break_glue`). An inline-block before it keeps its own; what follows it has none, as in
  Chromium. The property is `width` in a vertical table too (the text and Firefox).
- A cell with a `nowrap` attribute and a `width` that is a length is never narrower than that
  width, its padding added (both browsers; the text compares it with the outer size). Any
  box that is a cell takes it, not only a `td` or `th` (both browsers).
- A table without rows, row groups or cells is 0 high whatever its sizes, a caption or a
  column box in it or not (both browsers, against the text for those two), and its borders
  above and below are gone (the text and Firefox). Those at its sides stay (both browsers),
  and so does its padding (the text and Chromium).
- A cell's `height` is its border box's whatever `box-sizing` says (the text and both
  browsers). So is the `width` of a cell that lies along a vertical table (both browsers).
  Percentages in the cell are of the length it was given (both browsers).
- The walk of the percentage height quirk ends in a cell: only a child of the cell resolves
  its percentage against it (both browsers; the text leaves it to them).
- A decoration of an inline box reaches the blocks that split it, which are not in it in the box tree (glay_box_split_inline()).
- A decoration keeps to the baseline of the box that decorates where it crosses a raised or lowered one (glay_text_box_shift(); the text
  and both browsers).
- No decoration propagates into a `table` element, whatever its display is (the text and
  Firefox).

That a `table` takes its color from the body is the user-agent style's, which is markup's.

A root element that is a table takes its scroll buttons and marker group into anonymous
cells, as it takes anything that is no part of a table; a group that follows is in the cell
that ends the table (CSS Overflow 5, "the last child of the originating element"; §12).

### Collapsed borders

In the collapsed model (`border-collapse: collapse`) an edge of the grid has one
border, which up to eleven boxes ask for. The arithmetic sees no box
(`table_border.c`: who wins along each line, the halves, the pieces);
`table_border_boxes.c` reads the borders for it, hands each cell its halves and
makes the record a painter reads. All of it is known before anything is
measured, since it depends on styles and slots alone.

A cell is told its borders by its parent (`GLAY_ConstraintSpace::cell_borders`),
an anonymous one too, measured or laid out, and they stand in the place of its
style's in every use: its content box, `box-sizing`, what its columns and rows
are asked for. The table's own borders are halves too, it has no padding and no
spacing, and its parent learns of the sum from the measure
(`GLAY_TableEdges`), because `width` counts from there. A half is exact: the
border is a whole number of pixels, half of an odd one is not, and the edges are
rounded where they are painted, not here. `getComputedStyle()` gives a table and its
cells the size of a content box inside the halves, and the borders and the padding
that were computed (both browsers; Chromium takes a table's padding off its size).

Where a rule is not the text's, or the text leaves it open:

- **The table's own half** is that of the widest border at that edge of the table
  over all rows, as CSS Tables 3 has it and not CSS 2, which looks at the first
  row. Chromium also counts the end of a row's last cell where the row is short
  and the cell is not at the edge.
- **Styles** of one width are taken in the order the text lists. Chromium has
  `inset` win over `groove` and `outset`.
- **Origins that tie** go to the earlier box in the order of the grid.
- **Cells that overlap** and have a side at one edge all have their say, and each
  is laid out with the width of the winner (Chromium; Firefox leaves out one of
  two on the same side; the text says nothing of an overlap).
- **Where a row has no cell**, the borders of everything else are there still, at
  each line, also between two columns that have no cell in that row (both
  browsers).
- **A column that is merged** into the one before it, because no cell begins in
  it, is 0 wide and its borders count and are painted all the same (both
  browsers). One after the last column that is kept is gone with its borders
  (Chromium).
- **A table without a row or without a column** has no borders, not its own either
  (both browsers).
- **Crossings.** The text leaves undefined what is painted where borders meet. The
  border that would win a conflict among those that meet has the whole crossing, as
  far before its line as after it if the tracks have room; over a merged column,
  which has none, all the same. That is what both browsers show nearly always; they
  differ, from each other too, where a tie or a row of no height is there.
- **A break between two rows.** Each fragment draws the half of the border along the
  break that is on its side. A crossing there is given anew in each, among the
  borders that are in it: a column border on the other side of the break has no part
  in it. A column border reaches the break in any case, over or under the half that
  has the crossing, and no border goes past it (Chromium).
- `border-image` is ignored on every part, and so is `border-radius` (both
  browsers), although CSS Tables 3 would have a cell with a `border-image-source`
  keep its own borders.
- **Pieces.** A border is one piece from crossing to crossing: another border cuts
  it also where it wins, which shows in the bands of a groove, in the ends of
  dashes and through a color that is not opaque. A dashed or dotted one is cut at
  every line, and its pattern begins anew there. Where neither side of one box wins
  a crossing, being as wide and of one style, one has it, and the other says how far
  it would reach (`start_lap`, `end_lap`): Chromium draws both, so a translucent
  border is darker there. The pieces are in the order it draws them in, from row to
  row and in each from column to column.

The tables both browsers were asked about are in `tests/data/tables/collapsed.txt`
and `collapsed_vertical.txt`: geometry, and samples of the picture.

## 16. Breaking boxes across fragmentainers

What a mode is told of its fragmentainer is in the constraint space (§3), and how
a box broke is in its token and its result (§5). A box is laid out up to the
break and resumed after it from the token; nothing is laid out whole and cut
afterwards, which would give a wrong answer as soon as two fragmentainers differ
in size. The parts every mode shares are in `fragment_break.c`, and so is the
block box's. Block containers break, of block-level boxes and of lines, and so do
tables, flex containers, grids and grid lanes containers. Other content stays whole and is refused by name where it would cross a break,
until it is built (§9): what is named with each kind of container below. It is refused too where it fits, but
what overflows it does not or a break is forced in it: divided, it would be another box.
What a box clips after its end needs no other fragmentainer: in the one that such a box ends in, nothing in it is divided and no break is
forced, as in both pinned browsers where the box has a `height`. One that is as high as its content, or that `max-height` ends, is so in
Chromium alone; the text says nothing of it. The first is laid out twice, as its end is found by its content (`BlockBreak::uncut`).
Multi-column containers (§17) and pages (§18) make fragmentainers.

**Who breaks.** A box that does not begin in a fragmentainer answers with a token
that has `before` and an empty fragment. Its parent breaks before it if a sibling
precedes it there, since that is a possible break point (CSS Fragmentation 3,
4.1), and otherwise answers the same itself, so that the break moves out to the
best place without any box being laid out twice. A box with nothing before it in
the fragmentainer cannot move. It then breaks inside, after its start edges, and
a monolithic child that finds an empty fragmentainer overflows it. Every
fragmentainer thus makes progress, start edges placed being progress too.

A box that cuts off or scrolls what is in it is monolithic in columns of a continuous
document, and breaks on a page, in the columns of a page too, whether it is a block, a table cell, a float or a positioned box. A float in the other
writing mode with no room left stays where it is: a page's end cuts it there, and a
column's end it overflows. Any other monolithic float moves to the next fragmentainer.
CSS Fragmentation 3 leaves both to the UA, and these are what browsers do.

A box on a page asks much of what it holds outside any fragmentainer: the height
of a table's row from its cells, of a flex or grid item, of a box that is shrunk
to fit. The columns in those are on the page all the same, and are to come out as
high as where they are then placed, so the space says that the box is laid out
for pages (`GLAY_Fragmentainer::paged`). A run sets it in everything a box laid
out for pages asks of its children, so no mode passes it on; what layout lays out
for a page outside any (a margin box, a float of a page) sets it itself.

**Held boxes.** A box whose own block size ends in the fragmentainer (a `height`,
a `max-height`) stays there, and what begins it stays with it and overflows.
Its content learns that from the space (`fragmentainer_held`), as how much lower
it may start with that still true, because its start is settled only by the
margins inside it.

**The best break.** Every box keeps the best break point it passed, by the rules
of 4.4 that a break there violates (`GLAY_BreakAppeal`), and of equals the last.
It weighs that against the breaks it takes as each is *in that box*, and answers
with the better one in `best_break`; its own `break-inside: avoid` then makes that
no better than avoided for the boxes around it. So a break that violates a rule in
an inner box too loses to one that does not. A box that moves to the next fragmentainer
rather than break against `orphans` answers with that point as well, for a parent in
which a break before the box is avoided: 4.4 gives up `orphans` and `widows` first.
The root, which hears whether a better
one was passed anywhere, lays out the fragmentainer once more with that point as
`stop_at`, which goes down one box at a time (`glay__fragmentainer_better()`).
Children before it answer from the cache. No box goes back by itself, so the work
is at most twice that of taking the first break. The end edges of a box are such a
case: with no room for them the break before them is a last resort, and any point
in the box or before it is better. A break in what overflows a box that has ended
is no answer to what follows the box, and does not count there.

**What balancing is told.** A box reports the tallest piece in it that no break may
divide (a monolithic box, one with `break-inside: avoid`, the lines `orphans` or `widows` keep together, start or end edges) and
the least room more that would have let something further in. A box divided anywhere
is short of all that is left of it.

**Forced breaks.** Between two siblings the `break-after` values down the last
children of the one and the `break-before` values down the first children of the
other are read before the second is asked for: no layout is thrown away for a
forced break. All the values are satisfied, `always` means the nearest context,
and a value counts only for a context the box is in, which is its own or one of
`enclosing`. The wish goes out through the tokens to the flow's root, so that a
column's page break reaches the page. Where sides differ, the latest counts.
Nothing propagates out of a box with layout containment (CSS Containment 2, 3.3).
A forced break at the edge of one has no effect, as in both browsers, though a note
in that text has it between the box and its container.

**What is not there.** An inline box divided by a block in it leaves an anonymous block
before and after that block. One whose line boxes are all phantom ones "must be treated
as not existing" (CSS Inline 3): no break is beside it, and break values are read past it.

**Form controls.** A form control, a `meter` or a `progress` is one picture, and no break
divides it. The text leaves that to the user agent. The browsers agree for `input`, `textarea` and
`select`; Firefox divides a `button`, and Chromium the other two.

**Outside markers.** One stands beside the first line of its list item, so where that line is
in a later fragment the token says that the marker is still to come.

**Parallel flows.** Where a box's own size has ended and its content goes on, the
token has `ended`. The parent then goes on past the box in the same fragmentainer
and keeps that token beside its own flow's. In the next one, parallel flows are
resumed first, each from the fragmentainer's start, and then the box's own.

**Sizes.** Progress in a `height`, `min-height` or `max-height` is a fraction of
it (5.1 of the text), kept as an exact pair: the length done, and the size that
was measured against. With an unchanged size the pieces add up to it exactly; with
another, what is left is that fraction of it. End borders and padding are not
divided: where they have no room and no better break is before them, they go on
alone. A box that breaks fills the fragmentainer, unless its height ends.

**Margins at a break.** Margins that reach an unforced break are cut there, and those
after one are dropped; those after a forced break are kept. `margin-break` (CSS
Fragmentation 4, 5.2) changes that for the box it is on: `keep` keeps its start margin
after any break, and `discard` drops it after a forced one and at the start of the
context too. Neither pinned browser has it. What goes on of a grid container and is of no height
is nothing between the break and the margins after it, so they are dropped. Only margins that adjoin the break are
meant: one inside a box with a start border or padding, or with a formatting context of
its own, is kept though the box starts where the fragmentainer does
(`GLAY_FRAGMENTAINER_AFTER_EDGES`).

**Slices.** What no break may divide and is taller than its fragmentainer overflows a
column. On a page it would be lost, so there it is sliced, which 4.4 allows and both
pinned browsers do: the fragment is whole on each page it reaches, as much higher as was
shown before, and what follows goes on under its last slice. Margins that end with that
slice are dropped. A scroll container is such a box in a column and breaks as any block
does on a page, as in both browsers. Its scrollbar at the block end is an end edge there,
as Chromium has it (Firefox prints no scrollbars). Which of its `auto` scrollbars show is
found by laying it out whole first, since what overflows on a later page takes room on the
first; the token keeps the answer.

**Overflow of a low line.** An atomic inline is monolithic too, and may run far past the line
it is in: one of a given height whose content overflows it (an `inline-block`, or an
`inline-flex` at the line's top). Where such a line ends on its page and what overflows the atom
does not, the block's break token holds the atom's fragment (`BlockOverhangs`), which each page it
reaches has again, as much higher as was shown, beside the lines and boxes that follow. Both
pinned browsers begin the pages.

**Flex and grid containers beside floats.** Such a container that goes on keeps the inline size it
had beside the floats, and goes to the content edge where they are no longer beside it; the token
of the block that holds it carries the size. CSS Fragmentation 3, "Breaking into Varying-size
Fragmentainers", says a box of stretch-fit size "may change" its inline size; both pinned browsers keep a flex or grid
container's, as Flexbox's fragmentation algorithm lays it out once, and widen a block that makes
a formatting context, which is what we do.
Either kind of box, in which all that is in flow has ended and positioned boxes alone go on, keeps
its place along the line too, so that each of them is at one place on every page: CSS Positioned
Layout 3 places them as if nothing broke, and both pinned browsers do.

**Edges in every fragment.** By `box-decoration-break: clone` each fragment has the start and
the end edges (`glay__fragment_edges()`), and the content's fragmentainer is what is between
them (`glay__fragmentainer_within()`). They are no progress: a `height` is of the content, and
of a `border-box` one the edges are taken off once, which is the text's reading and Firefox's;
Chromium takes them off in each fragment. Where what no break divides needs the room of
the end edges, they are cut (CSS Fragmentation 4, 4.4). What overflows a box that
ends here may lie on them. Next the text would cut the start
edges, which neither browser does, and neither is it done here. Balanced columns are not made so low
that the end edges would be cut: the height holds both edges beside what is not divided, as in
both pinned browsers.

Beside a break that a slice of monolithic content goes through, none is repeated
(`glay_fragment_edge_unrepeated()`). Where the slice ends in a box that holds it
as its child, has cloned edges and goes on, the box ends with its block-end edges
and begins again below, so it has two fragments on that page: its token says
`GLAY_BREAK_CAUSE_SLICE_END`, and the block container that holds it lays it out
again from that token below the first. Both pinned browsers do this; the text is
silent.

**Aligned content.** `align-content` moves content that begins and ends in one fragment, in
the part of the box that is there, and does not move content that is divided. CSS Box
Alignment 3 does not speak of it; that is Chromium's way, and Firefox moves neither.

**Sizes of the content's.** `height: min-content` and its like are `auto` in a box that
breaks, in both browsers. A `calc-size()` of them is of what the content took in all
fragments, and is made once the content has ended; the token carries that amount. Chromium
counts it again in each fragment, and Firefox has no `calc-size()`.

**Fieldsets.** The rendered legend is among the start edges. No break divides it, and
there is one between it and the content only where nothing else is possible. One that is
taller than a column overflows it, and on a page it is sliced.

**Clamped boxes.** A clamp point is one for the whole box, whatever breaks before it. No
browser does this, so it is by the text of CSS Overflow 4 alone. The token carries how many
lines were counted, or that the point was passed, after which nothing is shown and no
break is taken. An automatic point is found by what is left of the box's height. One that is
where the break is, is found before it, by how high what follows the break is, so that the
last line shown can have the ellipsis; after a forced break nothing is known of what
follows, and that line gets none. `widows` counts only lines before the clamp point.

**Trimmed lines.** `text-box-trim` trims the first line of the box and the last, and by
`box-decoration-break: clone` also the lines on both sides of a break in its lines (CSS
Inline 3, 6.1), as both browsers do. A line that fits only when it is trimmed stays.
Where the break is between two blocks, the first line after it and the last line before it
are trimmed so too. For the last line that is against both browsers, by the text and by the
Working Group's resolution that `box-decoration-break` decides at breaks. That a break
follows a block is known only once what comes after it is found to have no room, so the box
that breaks is laid out once more, told where: `stop_at` gives the block before the break
`GLAY_BREAK_AFTER_BOX`, and it hands that on to what it ends with. The break stays where it
was, also where the trimmed line leaves room for more; and a last line that would fit only
trimmed goes on after a break in its own block.
What a multi-column container asks for is of the first or last line of every one of its columns, whatever its
`box-decoration-break`, since they do not break it. Where boxes span the columns, that is every column of the first row at the start and of
the last at the end, as in Firefox: the text leaves it open (issue 11363). A box in it that asks for the same side is asked first ("the metric used is that of
the innermost block container that requests trimming on that side").

Which line is next to a break is asked as it is where nothing breaks: the first formatted
line of a box is that of its first block-level child, and where that has none, there is none
(CSS Pseudo-Elements 4, 2.1.1). So a box without a line between the line and the break ends
the search, and only an anonymous box round phantom lines is passed over. A box that is not
divided is in the search like any other. It is told of no fragmentainer, so its parent
says by `after_break` and `stop_at` that a break is next to it, and only where a line of it is
trimmed for that.

**A shape inside.** `shape-inside` is of the whole box, as large as it is where nothing breaks
it, and each fragment has the part of it that begins where the ones before it end.

**Lines** (`inline_break.c`). The token of a box that holds lines says where in
the paragraph's text they go on: a byte, how many lines came before, how many of
the last were hyphenated one after another, and whether a forced break ended the
last. That is all layout-inline needs to lay the rest as it would lay it in the
whole, so nothing of the paragraph is kept in the token. A byte is enough, since
what has none of its own, the edge of an inline box or a float, is on one side of
a break by the text alone.

*Which lines stay.* The lines are laid until one does not fit, and as many further
as `widows` has to see, at most a fragmentainer of them. Of the breaks at which `orphans` and `widows` hold, the
last one is taken. Where there is none the box begins in the next fragmentainer
if it can. If it cannot, `orphans` is kept as far as there is room, then `widows`
as nearly as may be: CSS Fragmentation 3 (4.5) drops the two together and leaves
the rest to the implementation. A box counts `orphans` in each of its fragments. Where a block in an inline box
divides the lines into two anonymous blocks, `orphans` counts those before it as well, with the block as one of them
(`GLAY_Fragmentainer::lines_before`), as both browsers leave them; `widows` is of each part, as the text has it. `widows` is dropped too where those
lines would have no room together in a fragmentainer of the same size: it could
only make the fragments before the last one shorter.
So three lines of which two are asked for on either side are not divided, as the
text says, where Chromium leaves two and one. The lines beside an initial letter
stay with the first (CSS Inline 3, 7.9.2), and so does the letter, which is monolithic:
one that is lower than its lines moves the box if it can (Chromium leaves it), and
otherwise overflows, or is sliced on a page. Then the lines that stay are laid once
more, to end there: what is after the break must place nothing, and the last line
may be another one, for `hyphenate-limit-last`.

*Cost.* A fragment lays at most two fragmentainers' lines, twice. The paragraph itself,
its text shaped, is kept from one fragment to the next while one layout goes on, and
made again where it is not at hand.

*Lines chosen together.* Under `text-wrap: balance` and `pretty` the whole of what is
left is laid, and the token says from where. A fragment of the same width follows
those lines; in one of another width the lines that are left are chosen anew,
from their first.

*Lines fitted to the box.* `text-fit: consistent` has one factor for all the lines of
the box. The first fragment finds it on the whole text and the token keeps it. A line's
factor by `per-line` is its own. Lines are fitted before a break is chosen, because it changes their heights.

A positioned box in a child that no break divides (a scroll container, an atomic inline) goes up to its containing
block from the fragment that has that child or, of an atomic inline, its line. One in an atomic inline of a ruby
annotation is no different. The lines say which atomic inlines are in an annotation that is hidden
(CSS Ruby 1, 2.4): no line of any fragment shows those, and the first fragment has what is in
them, at the start of its content box, as where nothing breaks.

*Spreads.* For `hyphenate-limit-last: spread` the end of a recto page ends a spread,
that of a verso page only a page (§18).

**Floats** (`block_float.c`, `inline_float.c`). A float is a flow of its own beside its
parent's: it breaks where the fragmentainer ends, and its token is one of the parent's,
before the one the parent's own flow goes on from. What is left of it is placed first in the
next fragment, by the rules for any float ("fragments are processed following the same rules
that apply to continuous media", CSS Fragmentation 3, 5.1), with no margin above it.

*One that begins later.* A break before a float is better than one in it that is not perfect,
unless it is at the start of the fragmentainer. From then on no float may begin there, since
none is above one before it (CSS 2, 9.5.1, rule 5, also across fragments: 5.1), and
the flow itself uses the room. The exclusion space carries that, and the sides on which a float
goes on. What clears such a side begins in the next fragmentainer too, a line after a `br` that
clears among it. All floats of one parent that wait are one token, with the first of
them and how many are at each side, so that N of them over M fragmentainers cost N + M.

*After a forced break.* A float whose nearest box in flow above it has a break forced after it is after
that break, as what is in flow is (Chromium; Firefox forces none in columns, and the text speaks of
boxes in flow alone). It waits like the others, and its token says that the break was forced, and the
side of the page it asked for. The break is taken once: a flow root that goes on for such a float only
has none after it for the same box. Where that box is sliced, the break is after its last slice. A
`break-before` or `break-after` of a float itself does nothing.

*In lines.* Where the text puts a float is known only when its lines are laid. It is laid out
as if nothing broke it first. If it has no room where the lines put it, or a forced break is in
it, it is asked again in the fragmentainer from there, and the lines are laid again round the
answer; a float is asked again only where its place has changed, and at most `max_restarts` times.
A float left over when the lines have ended goes on beside what follows the paragraph.
One that goes on moves with the relative inline boxes it is in, as it did before the break.
Where no line has room, the floats above the first line stay, and one that is on that line goes with it.

*Margins and shapes.* A float's end margin needs room as the float does, as Chromium has it: 5.2
truncates the margins of blocks at a break and does not say whether floats are meant
(csswg-drafts 9191). Where it has none even at the start of a fragmentainer it stays all the same, and a flow root that
holds the float reaches over the end with it (both browsers). A negative one makes a float that no break divides less high,
so that it stays with what is under its margin box's end hanging over, and leaves one that may be divided as high as its
border box (both browsers). A float that has begun is not put off for its end margin. A start margin that takes a whole fragmentainer leaves a fragment of no
height there and is not repeated. `shape-outside` is of each fragment's own box, its margins cut
at the break.

*Cleared boxes.* The way down past floats to a box that clears is a gap between it and the start edge of what holds
it, so a break may be there (4.1's class C) and is perfect. Where the floats go on past the end of the fragmentainer, a
cleared box, and a flow root that is kept down by them, takes no height in it and begins where they have ended. After a last
line whose break clears, no line is left but the flow goes on, with nothing in it until those floats have ended
(both browsers).

*Beside floats.* A box that is placed beside floats and breaks reaches the end of the
fragmentainer wherever it starts, so the next start to try is where the room at its top changes.
A float wider than what holds it leaves a formatting context root no room at the root's own top. One that goes on
has that behind it, and goes on beside such a float (both browsers).

**Positioned boxes** (`positioned_break.c`). The containing block of one is all the fragments of the box that has it, their
padding boxes put end to end (CSS Fragmentation 3, 5), the blank
ends of the fragmentainers with them. Each fragment asks `absolute.c` with that whole in its own coordinates. The box begins in the
fragment its start falls in, a place right at the end of one being in the next unless the box has no height, and from there it is a flow of its own: it
breaks where the fragmentainers end and goes on past the end of its containing block, which has fragments of no height
beside it. Such a fragment is no break of the containing block's own flow (`glay_break_token_positioned()`).

- *A place in the whole of the containing block* is found in its parts by how much of their fragmentainers they go down, not by how high they
  are: one that something undivided makes higher than its column has room for passes that room, and one that has ended all that is under it.
  Under a legend higher than the column, which is its fieldset's border, the padding box starts further down than the part does.
- *Edges that `box-decoration-break: clone` repeats* are under a positioned box and not beside it, those of its containing block and of the boxes round
  that: it has the whole fragmentainer (`GLAY_Fragmentainer::cloned_start` and `cloned_end` say what they take). The height of the whole is that of the
  fragments' border boxes end to end, less the first start edge and the last end edge (both browsers for the containing block's own edges, Chromium for
  those round it and for the height).
- *Above a box that spans the columns* the part of the containing block goes on to the end of the row for a positioned box that comes before the
  spanning one, as it does anywhere. For one that comes after it the part ends where it does, and the blank under it is none of the whole's
  height: what begins past that end is under the spanning box, and what is placed from the end of the whole goes on right above that box
  (Chromium). Only a box that comes before the spanning one makes the row above that higher (both browsers).
- *It never moves.* A whole box stays where it is and overflows a column, or is sliced by the pages. The start edges of one that may be divided
  stay too, and what is in it may begin in the next fragmentainer, as in Chromium; Firefox lets that overflow
  (`GLAY_FRAGMENTAINER_FIXED`). Where the containing block has a given height and ends in this fragmentainer, what begins the box stays with it,
  as what begins a block of such a height does (both browsers).
- *What waits.* A box that goes on, or begins in a later fragment, is kept in its containing block's token. Those still to begin are one list in the order
  they do, which all the tokens share, so that a fragment meets only its own.
- *The second layout.* Where `bottom`, a percentage, an automatic margin or an alignment needs the block size of the whole, and that is the
  content's, the box is kept until the containing block has ended. If it then turns out to begin in an earlier fragment, as one also does that has
  a `top` and comes late in the tree, the last one answers it with its place (`GLAY_LayoutOutputs::placed`). Whoever lays out the fragmented flow
  asks `glay__fragmentainer_placed()` at the end of it and lays it out again from the fragment where the containing block begins, told of the
  boxes and of the size of the whole (`GLAY_ConstraintSpace::placed`). Only a containing block reads that, so what has none is taken from the cache.
  No positioned box moves the flow, so the second layout breaks as the first did. A box that is itself such a containing block needs one more.
- *Above the first fragment.* No text says where a box goes whose start is there. In the first fragmentainer it is above it. In a later one it begins
  in an earlier fragmentainer, as far up the flow as it says, and goes on from there, as in Chromium; Firefox leaves it above. Its containing block
  has no fragment to put it in, so the fragmented flow does (the columns' box, or the pages): the entry goes up to that with what is to be known of
  the containing block and of the boxes round it (`positioned_ahead.c`, `GLAY_OutOfFlow::ahead`), and is then as one that an inline box contains.
  Relative positioning of any of them moves the pieces and not the breaks. In a fragmentainer that the containing block is not in, a piece is in
  empty fragments of those boxes (`GLAY_FRAGMENT_AHEAD`), so that their opacity and transforms are on it, these about where it begins, but not their
  clips; where it is in one, the piece is painted as if it were inside. A cell with such a box is laid out as one that a break divides. Where no break is known to divide its row, its content is aligned by `vertical-align` as in an unbroken row (`GLAY_Fragmentainer::whole_row`; css-break/table/oof-in-cell-with-alignment-004). In regions,
  whose sizes differ, it is *refused by name*.
- *What clips* its overflow and ends in a fragmentainer has all that is left of the box there, undivided (both browsers, and Chromium where its
  height is its content's).
- *Rows of a grid* that bound its containing block may be moved by breaks, so it waits until the grid's last row is over. The tokens keep where the
  rows of their fragments are in the whole (`glay__grid_rows_note()`), and its area is between those (`GLAY_OofSolve::grid_rows`).
- *Aligned in a flex or grid container* that breaks, a static position is in the whole of that container. What contains the box from inside the
  same columns finds it there. What is around the columns places it in the column that has the edge or the point it is aligned by, from which it hangs
  (Chromium, but for one that is no further into the container than a column is high, which it leaves in the first; Firefox aligns it in the first
  fragment alone). Inside the same columns, in a grid whose height a later fragment finds, a child that is not aligned at the start is noted in
  the grid's last fragment, as a flex container's child is, where the height is known.
- *Contained by an inline box that is moved* by relative positioning, a box breaks where it would be without that, and each piece is moved
  (`GLAY_Oof::cb_moved`): the offset is applied after the breaks, as for blocks (both browsers).
- *In a repeated header or footer* a box is in each copy if the header contains it, and in the first alone if a box around the table does (Chromium).
- *An endless column's fragment* is as high as the flow in it. How far a positioned box reaches is read of it by the
  columns (§17), and only a break that is forced in the box divides it there.

*Anchors.* "If the absolutely positioned box is inside the fragmentation context, it sees the anchor box as unfragmented" (CSS Anchor
Positioning 1); one whose containing block is outside the columns takes the bounding rectangle of the fragments, as of any anchor. So
where a tree has a box that an anchor places, a containing block's token keeps where the boxes of its fragments are in the whole of it
(`glay__anchors_note()`), and `anchor.c` reads those beside the ones of its own fragment. A box that an anchor places waits until the
containing block's content has ended, what overflows it too, and the positioned boxes before it are laid out, since any of them may be its anchor. It is placed
then, or in the second layout, which is told of the anchors with the boxes. One whose anchor is itself placed there is found again
in that layout and takes one more, so a chain takes as many as it has links. So is one that would take another anchor meanwhile,
where a box that goes back to an earlier fragment is, or has in it, one with a name.

*An inline box as the containing block* goes from the start of its first piece to the end of its last, in the whole
block container, and is known when the lines have ended or the box has: until then its positioned boxes wait, and the
token keeps the pieces so far, also where only positioned boxes go on, which may hold others that the inline box contains. The first
fragment finds out whether any inline box needs that.

*In a table* the cell, a box in it, the table's wrapper or a box around it contains what it does anywhere. A row or a row
group that contains a box (`glay__table_part_contains()`) leaves it, in a fragmentainer, to the table's wrapper,
which takes the part's pieces end to end as it takes those of an inline box, and so divides the box and places one that begins before the row
does (Chromium; Firefox does not divide such a table). What is done to the part, a transform
among it, is done to the box, from the part's fragment beside it. So do the rows and groups of
a header or a footer, but for those that are repeated (`break-inside: avoid`, and at most a
quarter of the fragmentainer): a repeated one keeps what it contains, and each copy has all of
it, however far that reaches, which no break divides (Chromium).

**Tables** (`table.c`). A table is first laid out as if nothing broke it. That gives its
columns, how tall its rows are and where its baselines are, and decides no break. If the
table has no room, its rows are then placed one by one. One that fits is placed from what
was found. The cells of one that does not are asked to break, each in the fragmentainer
from the row's place on. So a cell is laid out twice at most in a fragmentainer, or three
times where its row turns out taller there than it is. What was found is kept in the
break token as its record, which all of the table's fragments share: n rows cost n, and
each fragmentainer costs what is in it. A cell that breaks against a rule and has a better
point before that is asked once more, to break there: flows beside each other break apart
from each other (CSS Fragmentation 3, 3).

*A row that breaks* takes all the room there is, in each of its cells, and what is left of
it is the larger of what is left of its height and what its cells still need. A cell whose
content is all laid out goes on empty beside the others (its token is `finished`). The
content of a cell that breaks is at the cell's top whatever `vertical-align` says, as in
both pinned browsers, but the height its row has from moving it to a baseline stays. A row
whose cells were asked to break and none did, as under a break forced at the very start of
one, does not break: its cells are aligned.
Percentages in it are of the cell's height in all its fragments. A cell whose child is a
percentage of it and taller, which makes no unbroken cell taller, is not made taller where it
breaks: its fragments end with its height and the rest overflows them (Chromium;
css-break/table/table-cell-expansion-002).

*A row that moves.* Where one of its cells can place nothing in the room there is, the row
begins in the next fragmentainer, if anything precedes it. So does one with a cell that no
break divides: one that cuts or scrolls its overflow in a column, or has another writing
mode. With nothing before it, such a cell overflows the row's first fragment and is in no
other; on a page it is sliced, and has the whole page, without what is repeated. The points a table offers for going back are those before its rows. One in a cell is
not offered, since it would have to name a place in every cell of the row.

*Cells that go on beside the rows.* A cell that spans rows is asked with the row it ends in,
which grows if the cell needs more than its rows have. If the break comes before that, the
cell goes on in the next fragmentainer beside the rows that are left. Where the break is
between two rows, the fragmentainer ends for the cell with the first of them (css-break-4,
5.3), and where it is in a row, with the room. If the cell can place nothing in its rows
there, the break moves back to before the row it begins in. One that avoids breaks makes
those between its rows avoided. Content that overflows its cell goes on too, and the rows
after it do not wait for it. The token lists these cells. In the fragments after, the row
they begin in, all of which is behind, has one more fragment, of no height, to hold them.

*Edges.* `border-spacing` before a break stays, and is not repeated after it. After the last
row it ends where the fragmentainer does. The table's end border and padding are not
divided: the last row moves with them if it can, and otherwise they go on alone.

*Forced breaks* are read before a row is placed: from the row and the one before it, from
their groups where one ends, and from every cell's first or last blocks, which pass theirs
on to the row. Those at the ends of a table are its parent's to read, in the order of
display. A row in which a break is forced is asked to break though it has room.

*Repeated headers and footers.* The first header and the first footer are repeated, on
screen and in columns too, where `break-inside` avoids a break in them of the
fragmentation's kind, they are at most a quarter of the fragmentainer, and rows have room
between them. On pages each page is asked how high it is, which is what the text speaks of ("page
height"). Columns can differ in height too, where a container begins below the top of an outer one; there
the column the table begins in decides for all of them, as in Chromium. The rows' fragmentainer is what is between the two. They are not laid out
again: what the first pass found is placed again, marked as repeated. No break is offered
after a header, since it would leave it alone. The footer comes right after the last row
that is here. A break right before the footer leaves it to the next fragmentainer.
What is placed again is the same fragments, so an item of the paint list says which
copy it is of (`GLAY_PaintItem::copy`): the line of a repeated header is drawn in each
place, and a box in one is whole in each and not a piece of one that was cut.

*Collapsed borders.* Of the line between two rows that a break parts, each fragment has the
half on its side. In a row that breaks there is no line. With a repeated header or footer
the table's own half beyond it is repeated too, all as in Chromium.

*Another width.* A fragmentainer of another width has the columns and rows found anew, and
what is done of a row counts as a part of its height there (css-break-4, 5.1). What was found
for two widths is kept, so left and right pages do not lay the table out again in turn.

*Cells aligned by a character* keep the axis of their column, which is that of all the
fragments. Lines that are laid again to end at a break are moved to it again.

*Cloned edges.* With `box-decoration-break: clone` the table's border and padding are in every
fragment, around what is repeated, and its rows have the room between them. A cell's edges are
in each of its fragments and make its row longer. On a row the property does nothing. With
collapsed borders the room of the table's half is kept at both sides of a break, and nothing is
drawn in it, as in Chromium.

*What a row or a row group contains* by its position, its transform, its `z-index` or its stickiness is laid out by the table's
wrapper where a break may divide the table, and is painted as the part's: in its group, at its place in the stacking order and
through its chain. Where such a box goes on past the part's last fragment, as no block's can, it is still drawn through the
part's first, as Chromium transforms it. On a page that has no fragment of the part,
`glay_context_paint_list_page()` takes the earlier page with the part's first into the one picture the pages are, and draws it through that; the list of one page
alone, `glay_context_paint_list()`, draws it without the part's transform.

**Flex containers** (`flex_break.c`). The algorithm of `flex.c` runs once, in no fragmentainer,
with the container's whole size: "grid, flex, and table fragmentation align globally before
fragments are created" (csswg-drafts 6812, resolved). What it finds is the record that all the
container's tokens share, and a second pass cuts it. That pass changes two things only: a gap
at a break goes, and what a break makes longer moves what comes after it. An item is asked
again only where it has no room, a break in it is forced, or a break after it may be avoided.

*Rows and flows.* A container whose main axis is the inline axis is one flow, and its rows are
its lines. One whose main axis is the block axis has a flow for each line, side by side, and
each item is a row. Rows are taken from top to bottom as they lie, also in a reversed
container, and the break values of an item are above and below it there, as in both pinned
browsers. The token says for each flow which row it goes on with, how much of that is laid
out, and what is still to come before it.

*What is between rows.* `row-gap` or `column-gap` that a break touches goes, with the space
that `space-between` and its like add to it (CSS Gap Decorations 1). Margins are no gap: they
go on over the break, automatic ones too, and only `margin-break: discard` cuts them. The space
that alignment leaves before the first row goes on as well.

*What overflows in one line.* Where what no break divides reaches past the fragmentainer in one
line of a column, the container's part is that long, and in each other line that goes on, what
is after its divided item begins that much higher, above the fragment if need be. Both pinned
browsers do; no text says what such overflow is to the other lines. In a row the rules between a
line's items reach as far as that does, and what of the line the next fragment has, down to
there, has none (web-platform-tests `flex-gap-decorations-fragmentation-012`, which only
Chromium draws).

*A row that breaks.* Its items go on apart from each other, each from where it lies in the row.
One that can place nothing here begins later alone if alignment leaves space above it, and
otherwise its row goes, if anything precedes it. The row is as long as the longest of its items,
and a stretched item as long as its row, unless the height of the one line is given. A collapsed
item is in the first fragment of its line, whose height it keeps. Where something in an item
that goes on overflows the fragmentainer, the row is laid out as far as that, as a block is. So it
is for an item that its margin puts further down, which uses up as much of the margin (both
pinned browsers).

*An item that breaks* in a column is longer by what the break adds if it is as high as its
content: because its height is not given or is an intrinsic keyword, or because its basis is indefinite,
as `content` and the intrinsic keywords are, in a container of indefinite height (both pinned
browsers). One that is made less high than
its content keeps its height. Chromium lets that grow too, even without a break in it and past
`max-height`, against "UAs should attempt to minimize distortion of the flex container with
respect to unfragmented flow" (CSS Flexbox 1, 10); Firefox does not.

*A container that moves.* One of lines goes to the next fragmentainer whole if nothing of its
first line has room, also where `align-content` puts that lower. A column stays if only
`justify-content` does that. A column of several lines goes if the first item of any one of
them has no room, whatever the others could place. Both are as in both pinned browsers. The start
margin of a column's first item keeps the container in the fragmentainer that margin begins in, and the item
goes on alone, as both browsers have it.

*Paddings at a break.* A start padding with no room moves its container: the break before that is
allowed, and between a padding and the content there is none without a gap (§4.1, class C). Chromium
divides it in a grid, though not in its other containers. One longer than a whole column overflows
it, and the first row begins the next; in a grid it is divided (both Chromium). An end padding with
no room goes to the next column, and the fragment before it fills its own (§5.3).

*End margins at a break.* The end margin of the last row overflows the fragmentainer, and what
follows the container begins the next one, in both browsers (a grid's row goes on in Chromium).
Before a forced break "adjoining margins before the break are truncated" (§5.2), so the next row
begins at the top. At any other break the margin goes on, as csswg-drafts 6812 resolved.

*Break values at its start.* "The `break-before` values on the first line" are "propagated to the
flex container" (CSS Flexbox 1), as those on the first row are to a grid container (CSS Grid 2), an
avoided break as well as a forced one. Which items are in the first line is known only once it is
laid out, so the container says it with its answer (`GLAY_LayoutOutputs::break_before`), and the
box around it reads it there before it judges the break before the container. Chromium does the
same; Firefox does not count an avoided one. Text in that row then breaks against
`orphans`, since a start padding is no gap and leaves no break point before the row (4.1, class C;
Chromium breaks there). Space that alignment leaves is a gap: a grid's row goes on without its
text broken, and in a flex container the text breaks, as in both pinned browsers.
In a column of several lines the first item of each line has its values passed on like this, and
one that forces a break makes one in its line too if a margin or alignment leaves a gap above it.
Chromium does so; the text can be read both ways, since it has other items' forced breaks "applied
to the item itself" and forced breaks only at class A points.

*Going back.* The points a container of one flow offers are those before its rows and, where a
row is one item, those in the item. Flows side by side each go back to their own, and so do the
items of one row, which are asked again with it. An avoided break between two lines is taken
where the container has no better one before it, though one before the container would be
better, if something in the second line that no break divides crosses the end, as in both pinned browsers;
if that line begins right at the end, or can be divided, the container moves, as a block does (Chromium; it takes the
break between the rows of a grid). An item that would rather begin in the
next fragmentainer than break against `orphans` or `widows` breaks here if a break before its row
is avoided, unless a better break is further up: §4.4 gives up `orphans` and `widows` only where
the other rules leave too few break points. (Chromium does not look further up in a grid.) An item
in which a container would then hold none of what no break divides has no point to break at, and
begins the next fragmentainer, as in both pinned browsers. Where a
break after a container is avoided, a grid moves whole though a break between its rows is allowed
as well, and a column of flex items breaks between them: the text leaves that choice to us
(§4.5), and both are as in Chromium. If the break before the grid is avoided too, the one after it
is taken, as in both pinned browsers and against rule 1 of §4.4.

*Repeated edges* of a container are in every fragment, with the rows between them. Those of an
item make it longer. In a line that moves what follows; in a column the next item begins as if
nothing had been repeated, over the last fragment or above it, as in both pinned browsers, and
the container holds both. A token says how much was repeated (`glay__break_repeated()`).

*Another width.* The algorithm runs again. Lines that have begun keep their items, and the
others are collected again.

*Gaps.* A fragment records the gaps that are in it, and each says which of the container's it is
(`GLAY_Gap::number`), since one that a break takes out "still consumes a gap decoration value",
and how many the container has (`GLAY_FragmentGaps::total`).

**Grid containers** (`grid_break.c`). The second pass is the one that cuts flex containers. It
asks what it cuts through a table of functions (`GLAY_RowKind`), of which flex and grid have one
each, and all that is said of flex containers holds but for this. CSS Grid 2 does not define how
a grid breaks, and Firefox breaks one between its rows only, so for a break in a row Chromium is
the one witness.

*Rows.* A grid is one flow, and its rows are its tracks in the block axis. One whose block axis
is not the fragmentainer's is not divided.

*Another width.* The algorithm runs again, but `repeat(auto-fill)` and `repeat(auto-fit)` have as
many tracks as in the first fragment. With more or fewer columns the items would be in other rows,
and one that is over would come again or one that is to come be left out. No text says it; "UAs
should attempt to minimize distortion of the grid container" (CSS Grid 2, 13).

*A row that moves.* The row goes to the next fragmentainer if an item that begins in it can place
nothing here, also where only alignment puts the item lower, as in both pinned browsers. If
nothing is before the row it stays, and that item begins later alone, as far down as it was.

*A row that a break makes longer* moves what comes after it only if its track can grow: one of
its two sizing functions reads the content, or it is a flexible track in a container whose
height is not given. In any other row the item overflows, as in Chromium. Where what overflows
such a row passes the end of the fragmentainer and reaches the end of the row, the row ends
there, and the next one begins in the next fragmentainer, as in both browsers.

*A forced break in an item* "effectively increases the size of its contents" (CSS Grid 2, 13), so
its row grows by it and the rows after it come after that. Chromium has an item of a later row begin
beside it where a break is in that item as well, but not where the item is whole
(css/css-break/grid/grid-item-resumed-below-fragmentainer expects the first).

*Items over several rows* go on beside the rows, from the first that they are in to the last, and
make none longer. In each fragment such an item is as high as the part of its rows that is there.
A gap that a break takes goes even where an item is over it, and the next row is then longer by
the part of the gap that was past the end of the fragmentainer, as in Chromium and as the working
group resolved (csswg-drafts 13362); Firefox has the item shorter. The other items of that row
keep their places in it. An item that no break may divide and that has no room moves the row it
begins in. Its `break-before` is at its first row and its `break-after` at its last. A break before
a row that an item with `break-inside: avoid` goes on over is an avoided one.

*Gaps between columns* are as long as the fragment where the grid goes on.

*Subgrids of rows.* A row that a subgrid shares has one break, whichever of the two has the item
that breaks or makes it longer, as in Firefox; Chromium breaks a subgrid on its own, so its rows
and the parent's stand apart after a break. A break that is forced in a subgrid is the subgrid's
alone, in both: the parent's rows stay where they are. The break values of an item are
"propagated to their grid row" (CSS Grid 2), and whether that is also the parent's the text does
not say. So a subgrid that a break is forced in breaks by itself, as any item over those rows
does. Any other subgrid runs the same pass over the rows it was given. It is asked at the first
of them that is here, and says in its fragment which it placed and where they end
(`GLAY_SubgridRows`). The parent places its rows by that. Where a row is longer in the parent
than in the subgrid, it says so in the constraint space and asks again. Rows grow at a break
only, so that is seldom, and a nest of subgrids multiplies nothing.

A row that is longer for a gap that a break took is so in the parent if any item is over the gap,
the subgrid among them, and in the subgrid only if one of its own items is. Where the two differ,
the subgrid breaks by itself from the next row on, as one with a forced break in it does, and
ends where its own rows do. A subgrid's own gap goes whole at a break, wider or narrower: the row
after it begins at the top of the fragment with the height it had, and the rows after that are
as far from it as the subgrid's gaps are. Where its gap has a row of it begin or end on the
other side of the break than the parent's row does, it breaks by itself from that row on.
Chromium and web-platform-tests have it so, and no text says; Firefox has no row longer.

**Dependencies.** A box that met no break holds wherever as much room is left as it
needed (§4), its start margins counted, and one that met a break holds for that
fragmentainer, place and token only. Of a box's answers to a resume the last few
are kept, for the same question only: the very same token, and a space that is the
same in every field. A cell or a flex item may be asked twice in a fragmentainer,
and without them a nest of tables or flex containers would be laid out twice as
often for each level. Tokens are otherwise compared once for each fragmentainer,
by the context, so the work is linear in the content and the number of
fragmentainers, and a level of nesting adds to it. Nothing here recurses: chains of
children are walked, and tokens are compared and freed without the stack.

**A series of fragmentainers** (`fragment_feed.c`). Laying one flow through one
fragmentainer after another is the same whoever has them: hold the fragments, go on
from the last one's token, and ask once more, in the same space, where an answer
says that an earlier break was better. The caller makes each space, lays the flow
out, and says how high a fragmentainer is and which is endless.
When the flow has ended it says which fragments are to be laid out again for a positioned box that begins
in an earlier one than could say where (`glay__feed_placed()`); columns and regions both do so.

## 17. Multi-column containers

Built in `multicol.c` and `multicol_balance.c` (CSS Multi-column 1). A block container
whose `column-count` or `column-width` is not `auto` is one, table cells and a
fieldset's content below its legend included; Firefox leaves a cell one column.

**Two boxes.** The container is the block box it would be without columns: its
edges, sizes, scrollbars, containment and markers are `block.c`'s. In it is one
box more, the *column flow*, which holds all its content and has the container's
own style, as a table's wrapper and grid share theirs. The flow has no edges or
sizes of its own. Its fragments are the column boxes. So the content reads its
`::first-line`, `text-indent` and `orphans` where any block's does, and the
container and its columns are never one box with two kinds of fragment. An outside
marker and a rendered legend are the container's, everything else is the flow's.

**Count and width** follow the pseudo-algorithm of 3.4. Column `k` starts at
`k (U + gap) / N`, to the nearest unit, and is `W` rounded down, so that many
columns do not drift. Where the gaps leave no room `W` is 0 and the columns are a
gap apart. With a `column-width`, a `justify-content` other than `normal` and
`stretch` keeps the columns at that width and shares what is left as a grid does
among its tracks (CSS Box Alignment 3, 5.1.2). Both pinned browsers stretch them
whatever the value; the working group has upheld the text twice (csswg-drafts 1420
and 9614).

**The columns' height** under `column-fill: auto` is the definite height of the content box, or a definite
`max-height`. `min-height` alone makes the container higher and not its columns.
With neither, all the content is in one column, unless a break is forced: then it
is laid out twice, first in columns without an end (`GLAY_Fragmentainer::endless`),
where only forced breaks are taken and a divided box is as high as what it holds,
to find the tallest; and then in columns of that height. Size containment gives an
automatic height no limit, as in both browsers.

In a fragmentainer of a context around (a page, a column), such columns are not measured first: they are
as high as what is left of it, or as a smaller `max-height`. Content that stays in one column makes the
container as high as it is; with a second column it is as high as the columns, also where a forced break
began that one. The text has their height "constrained by the page" (2) and says no more; both browsers do
this.

**Balanced columns** (every other value of `column-fill`; `balance` is the initial one) are as low as the
content lets them be in the used count. The content is laid out once in columns
without an end, which gives how long each piece between two forced breaks is and
the tallest thing no break divides. A margin before a forced break is truncated and adds
nothing; one at the end of the content does. The first height tried is the least at which
so much content has room, wherever it breaks. (A fragmentainer without an end has no room left to fill:
a box that a forced break ends there, a table and its rows among them, ends after what it holds, not
with the fragmentainer.) The columns are then laid out at
one height after another. A height fails where content is left over, where a break
is one that something avoids, or where a column holds an undivided thing taller than itself
(a row of a table or a flex container says so only when it is divided). After a
failure the least shortage any column reports is added. Below that sum every
break would be where it was, so no height that would do is passed over, unless a box was
cut where any room more would have let more of it in: then the search halves the
interval down to the unit. So it does after 16 heights too, and at `max_restarts`
it is an error. The height found is the least that will do, in one more layout
for each bit at the most. Where `text-box-trim` takes something off the lines beside a break the parts are lower
together than the whole, so if the first height does, the search goes on from the height of the tallest
undivided piece. A cap (a definite height or `max-height`, by
`min-height` where that is larger) ends the search: content left over goes on in overflow columns, and
avoided breaks are taken.

*Avoided breaks.* Where a height failed by a break between two boxes that something avoids,
the search goes up by the whole shortage and takes the first height that does. In between
it would find columns that cut the second box where nothing in it comes before the cut: the
break the author avoided, a sliver later. The columns get as high as lets a piece of
that box in, a line or a child, or all of it where it holds nothing. Boxes 25, 50, 25 and
50 high, with a break avoided before the third, are 100 high in two columns, not 75 and a unit. Nor is a height looked
for that would only cut a box right after the start padding of the one it is in, where no break point is. Where the
content shared out among the columns already cuts such a box it stays cut, as in both
browsers. The text has columns balanced "while honoring" what
affects breaks, and does not say this. It is Chromium's result; Firefox breaks at the avoided place.

What the text does not say is done as both browsers do it: a margin or a gap that
a break takes away does not make the columns lower again, for the first height counts
it; and `widows` that cannot be had beside `orphans` makes no column higher. Nor does it
where the first column ends in lines of which `widows` has no room in a column so low; at the end
of a later column that does, as the text and Chromium have it. Chromium stops at the first height that will do. Layout
goes on to the least, as Firefox does to within a pixel.

*Positioned boxes* whose containing block is in the columns "do affect column balancing": how far
one reaches counts as the length of the flow does, and it is to end in the used count of columns too.
What it has after a forced break in it is beside the flow, so that is no piece to share out. A break that something
avoids in it, and its `widows`, make no column higher, in neither browser. One that no break divides stays where its
insets have it, so where it crosses the end of a column, the column is made high enough to hold it there; and what no break
divides inside a positioned box is asked for with the rest, in the columns without an end. Of heights that would do, the one
reached so is taken, as in Chromium; where it is in a later column a lower one might do too, which Firefox looks for. One that begins in an
earlier column than knew of it is laid out before the heights are looked for (`placed_again()`).
Columns that are filled in turn and have no definite height are as high as what is in them reaches: such a box does
affect "the block-size of the multi-column container" (section 3), and so does what overflows a box in the flow, in both
browsers. A break forced in a positioned box counts there as in balanced columns; Chromium measures the
box undivided and Firefox does not divide it, so in both the columns are higher than what ends up in them.
In a row that a box spanning the columns ends (below), a positioned box counts whole, also past the end of its containing
block's part there; what it reads of that one's height is the height so far; and what is left of it under the spanning box
makes the next row no higher. Both browsers do so.

**The driver** asks for one fragment of the flow after another (§16), and once more
where a better break was passed. Content or forced breaks make as many columns as
they need, past `N` too, and those overflow in the inline direction. The work is
linear in the content and the columns. At `max_columns` the last column has no end:
it takes the rest, and what forced breaks divide there is one under another. A
container of no height with long content costs a bounded number of boxes, and
nothing is lost.

**Intrinsic widths.** The draft gives none (csswg-drafts 4952 and 5535 are open).
The min-content width is the smaller of the `column-width` and the content's, or
without one the count times the content's and the gaps, as in both browsers. The
max-content width is the count (1 where it is `auto`) times the larger of the
`column-width` and the content's, and the gaps: Chromium's, and the only one in
which no soft wrap opportunity is taken. A percentage gap counts as 0.

**Baselines.** The first is the highest first baseline of the columns, the last
their lowest last one.

**What spans the columns.** `column-span: all` ends a *row* of columns. The flow stops
before such a box with a break token whose cause is `GLAY_BREAK_CAUSE_SPANNER`, at every
box around it. The container then lays the box out as a child of its own, under the
columns, and asks the flow to go on from the token in a new row under that. In the
constraint space `spanners` says that `column-span` has effect where the box is, and
`spanned` that the box the flow stopped at is laid out, so what comes after it is next.

- A box spans the columns if it is block-level, in flow, and in the container's own
  block formatting context, with no box between the two that contains fixed boxes or that
  no break divides. Elsewhere the property does nothing. It always establishes an independent
  formatting context.
- The row above it is balanced, whatever `column-fill` is, and the last row is as
  `column-fill` says. A row in a container of a definite height, or with a `max-height`,
  has what is left of that.
- Its margins collapse with those of a box beside it that spans too, and with nothing in the
  columns. A row that holds nothing is left out, and a box around two such neighbors
  has no fragment between them. A row in which such a box starts or ends is not empty.
- A flow beside the one that stopped (a float, or what overflows a box that has
  ended) ends in the columns above first, so it adds columns there.
- What an inline box around it adds, a relative offset or a piece of its own, is not for it: it is
  laid out where the container is, as in both browsers.
- It is no part of a column's intrinsic widths: the container is at least as wide as it asks, unless
  its inline size is contained.
- An inline box it was split out of keeps it from spanning too, where that contains fixed boxes.
- Its `break-before` and `break-after` are for the columns around the container, as it is in none of the
  container's own (CSS Fragmentation 4, `break-between`). Chromium does so before such a box only.
- What overflows one that has ended goes on in the next outer fragmentainers, beside all that follows it;
  the box itself has a fragment of no height there. Both browsers do so.
- What follows it is after it even where the box that holds it ended above it: the constraint space names
  the box the row ends before, and a flow stops after a box whose overflow holds that one.
- Each row starts from the token of the last, and reads the box tree no further than to the
  next box that spans, so the work is linear in the content.

**Rows of a set height** (CSS Multi-column 2). Where columns wrap (`column-wrap`, which `column-height` turns on), those past
the used count go on in another row, a `row-gap` under the one that is full. A row that is full is filled in order,
and only the last one is balanced: its flow is asked for again from the token it began with. Rows with a
`column-height`, or with the definite height of a container that wraps, are on a grid from the content's start: the last is
as high as the others with little in it, and with nothing. One that a `max-height` alone limits, or nothing, is as high as
what is in it; without a limit only forced breaks fill it.
- A box that spans the columns takes its height of the row it is in, and what follows it has the rest. One that
  does not fit under what is above it in the row begins the next row, but for one at a row's start, which overflows across the gap. What
  comes after it in a gap begins at the next row (Chromium; it places the columns of a container that does not wrap in the gap, a
  pixel high, which no text has). The container ends at the end of the row that its last box is in.
- With `nowrap` the columns past the count overflow to the side, each as high as the row.
- In a fragmentainer of a context around, the first row, and one that is under a spanning box, are divided where they do not
  fit. A row right under another goes to the next fragmentainer whole, the gap between them ends with this one, and the grid
  begins again at the top of the next. How much of a divided row has been is in the break token, with how high it is.

`align-content` moves the rows and what spans them together (CSS Box Alignment 3, 5.1.2) by what the content leaves of the content
box, also where `column-fill` is `auto` (Chromium). `margin-trim` takes the margins at the two edges off what is in the first
and the last column, or spans them there. `line-clamp` has no effect on such a container (Chromium).

**A container in a fragmentainer** of a context around it (a column, a page). "The
multi-column line" ends where the fragmentainer does, and the flow goes on in the
next in another row. A row is laid out first at the height that is left; if it ends the content it is then
balanced, no higher than that. Content past the used count then goes to the next
fragmentainer and not into overflow columns, which there are only where the
container's own height ends the row. What a column would break against a rule, or an undivided
box taller than the column, is not in this row if the next fragmentainer has more room. In the first
column there is no break before it in the row, so the container moves. In a later one it goes on after the row by itself,
and what is beside it (a float, another item of its flex line, the empty rest of a box around it) goes on in the row, up to the used
count of columns: flows beside each other break apart from each other (Chromium; Firefox moves the container).
That is so of what begins a box in the flow, of lines, and of the items of a flex line that nothing is before. Before a table
row that has no room the row of columns ends. A float, or a later row of a grid, that has none takes the row along, or the
container where nothing is above the row (both browsers). A break that leaves too few `widows` and breaks no other rule is borne (both
browsers), as in balanced columns. Once a row has a break against a rule, for want of a
better one, another that is no worse does not end it. A row of an automatic height is as high as what is in it, what
overflows a box that ended there or earlier with it, and no higher than the outer column for a box that no break
divides (Chromium; the text has neither). Between a row and a box that spans, and between two of
those, there is a break point as between any blocks. A break of an outer kind that is
forced in a column ends the container's fragment; a forced column break is the
inner container's. Where the outer columns are balanced and have no end yet, the
inner ones are balanced too, for that is the height there is to share out.

A positioned box in the columns whose place only a later column knows has the columns
laid out again from where it begins (§16): those of its row, or the container where its
containing block began in an earlier row, or what the context around does.

*Refused by name:* `column-span` of an integer or `auto`; `column-span: all`, `column-height` and `column-wrap` in a region
with columns; and in the columns what §16 refuses.

**Discarded content** (`continue: discard`; CSS Overflow 4). A block container with
it is a fragmentation container of one fragmentainer, and what comes after the
first region break in it is not rendered. It is laid out as a container of one
column is, but in a region: its content is in a column flow, of which one fragment
is asked for. Whatever breaks a flow ends it so, by the rules of §16: a height or a
`max-height` that its content overflows, with `orphans`, `widows` and `break-inside`
as anywhere, or a forced break of a region or of the nearest context. There are no
fragments of what is discarded; its text counts in the intrinsic widths, and its
height does not where the break is forced. A multi-column container has its columns
up to the used count, and none after; balanced ones are as high as all of the content
needs, or as the pieces of it that have a column where forced breaks make more. No pinned browser has any of this, so the
text decides, and `test_discard.cpp` holds values worked by hand.

- *`max-lines`* forces the break after the Nth line, whatever `orphans`, `widows` and
  `break-inside` say. The lines are counted as a clamp's are (`GLAY_LineClamp`, with
  `breaks`), and the flow stops after the Nth where a line, a box or a float follows
  it. Where nothing does, there is no break: the text says that fewer than N lines
  make none and does not speak of exactly N, of which its note on clamp points says
  that there is none. A multi-column container has no lines of its own to count.
- *`block-ellipsis`* goes on the last line before the break, however that came about,
  where nothing in flow and no float is between the two and no other formatting context
  has the line. Which line that is is known when the flow has been laid out, so the
  last fragment is laid out once more, told how many lines it has: the ellipsis goes
  on the last, and the break stays after it, also where a line that is lower now would
  leave room for more. The line's block goes on after it, so `text-box-trim` does not
  trim it as a last line.
- *A box the break is in* has no end edges and reaches to the end of the region, as
  at any break; a box that a clamp point is in ends there.
  A margin before the break is truncated, and is no part of an automatic height, as
  in columns.
- *Positioned boxes* are there where their static position is before the break
  (csswg-drafts 2971 is open; `discard-multicol-017` of web-platform-tests has it so).
  A containing block that the break is in ends there, so `bottom` is from there, and no
  break divides what is in the last region: nothing of it would be rendered after that.

- *In a column or on a page* the box is divided as a multi-column container is, and nothing is discarded
  there: "breaks applying to other fragmentation contexts (such as pagination of this
  box itself) do not cause any content to be discarded". The lines left of `max-lines`
  are in its break token. Its own end discards, wherever that falls: its height, a
  forced break of a region or, in a multi-column container, of a column past the used
  count. When that is known the last fragment is laid out once more, as the end of what the box contains.

*Refused by name:* one that is a region; and a break beside an initial letter that is several lines high.

## 18. Pages

`glay_context_layout_page()` lays out one page and gives the token the next one
starts from, so a caller may stop after any page (`page.c`). A page is a box
(`GLAY_PSEUDO_PAGE`) whose fragment is the whole page and holds the page area, a
fragment of the document, and the margin boxes. Its style comes from the tree's
`page_style` and `page_descriptor` (§10): it is no element's. The boxes of pages
are in a tree of their own, one for each page number, so that a page laid out
again is the same box.

**The page area** is the initial containing block of what is on the page
(`viewport.c`), so percentages and automatic widths in the flow are of the page a box is on,
and a box that goes on is as wide as each page makes it (CSS Fragmentation 4,
5.1). It is laid out with a fragmentainer of kind page: from nothing on page 1,
from the token after that, and once more when a better break was passed (§16).
In pages it has no scrollbars and takes no `overflow` from the root. Its token
holds the root's.

**Viewport units** are of the initial containing block (CSS Values 4), and in pages
that is the page area of the first page (CSS Paged Media 3, 3): one size for the
whole document, whatever the later pages are. Chromium does so; Firefox takes the
printer's page and ignores the `@page` rules. Units in the `@page` rules themselves, and in
what these inherit from the root element, are of the page the caller gives, whole, as in
Chromium, since the text says nothing of them. So nothing turns in a circle: the
page context is computed for the caller's page, page 1's area follows from it,
and the content is computed for that area. The boxes are needed for the name
of page 1 and its side alone, which no length decides, so they are made for the area found the time
before and made again only if it turns out to be another. The tree computes the
styles (`viewport`, §10), and the size is a state of the tree: two contexts over one
tree may take turns but not run at once.

Media queries are the caller's (§12). CSS Paged Media has them ignore the `@page` rules, and
both pinned browsers take `width` and `height` to be the area inside the default
margins, where the text has the whole page.

**The size.** `size` is resolved first, to the nearest unit where other lengths are
cut down to one, as in both pinned browsers (each to its own unit); then margins, padding, borders, `width`
and `height` as those of a block in normal flow, the vertical axis as the
horizontal one, percentages against the page in their own axis. Where they are
all given and do not add up, the page becomes as large as they are. A page whose
area would be empty could hold nothing, and the document would never end: it gets
the caller's size and no edges. A `size` with a side of 0 is as `auto`, as in both
pinned browsers. The logical margins, padding, borders and sizes of a page map by the
flow it inherits from the root element.

**What no page holds** is cut into slices, one on each page (CSS Fragmentation 3, 4.4,
allows it): a box that is not divided, a line of text, and what overflows
either. Each page has the whole box or line, moved up by as much as earlier pages
have shown, and its contents are clipped at the page area. The token holds that length and not a place
in the box. A slice also takes the room at the page's end that a box around it keeps for the edges it
repeats there (`GLAY_Fragmentainer::cloned_end`), because it cannot be divided to leave it free.
The box or line is marked in the fragment that holds it, so that the paint list tells it and what is in it from
further fragments of their boxes (`GLAY_PaintItem::again`).
Where the box itself has ended and only its overflow goes on, what follows the box begins at the page's
start, beside that overflow.

**Names.** `page` applies to boxes at class A break points: block-level boxes in a
block container, tables, their row groups and rows, and not to flex and grid
items, cells, floats or inline-level boxes. Where the names of two boxes that meet
differ, a break is forced, and no `avoid` prevents it. A box has the name of its
first or last such child at that end, those of a box that may not be divided
too. The next page's name is not kept in the token but read from it: the name of
the box that begins there, or of the innermost one that goes on.

**Sides.** Page 1 is a right page where the principal writing mode progresses from
left to right and a left one otherwise, unless a `break-before` that reaches the
root names a side; no page comes before it for that. Where a token was made by a
break to a side and the page asked for is on the other, that page is blank: a
page box with no page area, `:blank` and without a name, whose next token is the
one it was given. So the number and the token say it all, and no state is kept.

**Laying out again.** After a change the caller gives each page it had with the page it
asks for again (`GLAY_PageInput::was`). It is given back, marked `stands`, when it is asked for
alike (size, side, style, environment), begins at the same place, and nothing that is still to be laid
out from that place has changed. Then what follows it is as it was too, so the caller may keep all the pages after it. The
place is compared token by token without reading the old boxes, which may be gone. Of
each box that goes on, either nothing in it has a serial newer than the page, or
what changed in it is before the place and can reach what follows only through where the
page began: a block container in flow whose width comes from outside. The columns of a table, the lines of a flex
container and the lines of a paragraph can depend on what came before, so a change in one of these is laid out to its
end. The token that a page hands on is made again of the boxes as they are. A page that a positioned box goes on
from or to is laid out again in any case, since what that box's token holds is of the layout it was made in.

**Margin boxes** (`page_margin.c`). Each that `content` generates (its initial `normal` "computes to `none`" there) is a box of its own
tree, made for that page because its text is, with one anonymous block container for its content. Its sizes are of physical axes, so they are computed
there and not by block layout: along the side the three boxes share the room by their contents, the middle one against twice the
larger of the two at the ends; across it, the margin at the sheet's edge gives way. A maximum is applied by the text's
rule, laying the side out again with it, where Chromium leaves most of them out. `vertical-align` moves the content always along
the vertical axis. A CSS 2 property that the specification does not list for margin boxes (Appendix A) has no effect: no position, float or `display`.
"Behavior for properties not included in CSS 2.1 is undefined": markup keeps those that Chromium applies, such as `writing-mode`, `box-sizing` and
`border-radius`, and drops the others, such as transforms and opacity. `overflow` is listed, and clips at the padding box; Chromium does not clip. A blank page has its margin boxes. The defaults
for each box (`text-align`, `vertical-align`) are declarations of the user agent's origin, so any `@page` rule for that box
comes before them and one for the page context does not.

Firefox makes no margin boxes, so Chromium is the only browser there is to compare with.

**`page-margin-safety`** keeps margins off what a printer leaves blank, which is the caller's to say (`GLAY_PageInput::safe_inset`), as nothing else
knows it. It acts on the margins at the edges of the sheet: all of a page's and one or two of a margin box's. A page's `auto` margins are
resolved first, and the page grows if they then have to. In a margin box that has a size the text's steps decide, and in the one case they leave a
margin smaller than the inset, a single `auto` margin that "follows from the equality", it stays so.

**Counters of pages** (`page_counters.c`). A page context's counters go on from page to page and are kept with the page. `page` is
incremented by 1 on each unless `counter-increment` names it. `counter-reset` makes an inner counter, for that page. What a margin box
does to a counter is for that box alone. A counter that neither touches is read as the document has it at the start of the page, inside the
deepest element that goes on over the break: the walk that counts leaves its clock with every box (`glay__box_point()`), so
the values at the point the page's token names are looked up and nothing is walked again. The document's own `counter(page)` is an ordinary
counter of that name, and its operations do not change the page's. `pages` is the number of pages the last pass had: a page that read another
number makes `glay_context_pages_settled()` false. A margin box's quotes begin at depth 0.

**Named strings and running elements** (`page_strings.c`). The walk that makes the boxes notes each `string-set` and each element that is
`position: running()`, in tree order, with the point of the counters there and the block container it is in. Elements with no box are walked for this
too: a string is assigned "at the point when the content box of the element is first created (or would have been created if the element's display
value is none)". When a page is laid out, the boxes that show something on it say which of them are on it: one whose element has a box is on the first
page that shows any of it, and one without is where an empty box would be: in a line where what follows it is, and among blocks right after the box before it, though the next begins a
page. `first`, `start`, `last` and `first-except` choose among those on the page and the last one before it. `start` takes the first of the page where
nothing on the page is before its element.

The text of a string is made when a margin box asks. `content()` is the element's text "as if `white-space: normal` had been set": what makes no box is left out
of it, and a line break or the edge of a block in it is a space, since no line has the words on either side together. The counters in it are the document's at the element,
and the page's where the document has none of the name. A name has one string at a time and not one for each level of nesting: the values the specification
defines by page ("the value of the first assignment on the page") leave no room for others.

A running element makes no box where it is, but its counters count there, as the text has a footnote's do. `element()` makes its boxes in the margin box, for
each page, with the counters as they were at the element and those of the page in them: a header can show `counter(page)`. In a layout that is not in
pages it stays in the flow, since there is nowhere else to show it. A `::before`, an `::after` or a `::footnote-call` is a running element as an element is,
and so is the root, which leaves the page area empty. A `::marker` has no `position`. `running()` on a `::backdrop`, a part of a `details` element or a scroll control is refused.

**`string()` in the document** (`page_uses.c`). In the content of a pseudo-element of the document `string()` is what the name is on the page the pseudo-element
begins on; in a running element, on the page that shows it; in a footnote, on the page of its call. Which page that is depends on the text in it. So each use has an answer, empty
at first, which the boxes are made with. When its page is laid out the answer is found again, and another one makes `glay_context_pages_settled()` false and is in the
boxes of the next pass. Where no string is made of others two passes are enough. A document can be written that never settles, as with `target-counter()`: a use whose text has changed eight times
in passes that did not settle keeps what it has, so its boxes no longer change, and `glay_context_pages_settled()` stays false to say that what it shows is not so. The count begins again with a change of a style or of the size of the pages, and
after a pass in which no text changed.

`copy-into` is refused (7.Z10). Its draft (CSS Generated Content for Paged Media 4, "Not Ready") has `content` take the bare name of a copy without saying so in
the grammar of `content`, and without its page selectors (`:first-of-page`), which style an element by the page it is on, a name holds the copies of the whole
document.

**Cross-references** (`page_refs.c`). A link may lead to what the walk has not met, and to a page that is not laid out. So the context keeps an answer for each target and
counter name, or part of its text. The walk uses the answers there are. When it is over they are found again, from the counters at the target's point, and if one that
is in a box has changed, the boxes are made again. The page of a target is found as a string's is. After the last page an answer that a box or a margin box
showed otherwise makes `glay_context_pages_settled()` false, and the pages laid out next have the new one. A document can be written that never settles (the
number that puts a chapter on page 2 is so long that it does so), so the caller stops after a few passes and has a reference that is wrong by then. A link that leads nowhere is an
error whose handling the specification leaves open, and shows nothing.

`target-text()` of a `::before` or an `::after` can lead round to the pseudo-element it is in, on which the specification has no word. What shows what is of the
styles and the links alone, so the circles are found from the first build that has them (the strongly connected parts of that graph), and the references on a circle show nothing, as a link that leads nowhere does. The rest
of each text stands, whoever asks for it. References on no circle end after as many builds as they are deep. The text of a pseudo-element is read from its box. Where its element
has none, because it is a running element, a footnote or `display: contents`, or where the box is elsewhere, the walk keeps the text. What is in `display: none` has no pseudo-elements, and their text is empty.

**Footnotes** (`page_notes.c`; CSS Generated Content for Paged Media 3, "Footnotes"). No browser has them, and the text says of its own algorithm that it is missing, so
what follows names what was chosen. An element of `float: footnote` makes no box where it is. Its `::footnote-call` does, and what is in it counts there, as in a
running element. Its own boxes are in a tree of the page its call is on, under a block container with the style of `@footnote`, `::footnote-marker` first in it.
In a layout that is not in pages, on a flex or grid item, on a positioned element and on a pseudo-element `float` makes no footnote, and the box is where it was.

A page is laid out until its footnotes have room. The document's part gets the height of the page area without what the page before left over. The footnotes whose calls are
on the page are found as a string's place is, and their boxes made. If they have room below that part the page stands. Otherwise the part gets less: as much as leaves
room for the footnotes of the most lines that can have them all below, and then of the next line if one of its footnotes can begin there and go on at the next page.
`footnote-policy: line` and `block` rule out the last: the line, or the paragraph, goes to the next page. A line that is the first on its page stays, whatever its footnotes'
policy. A break before a line is made by giving the part less room, so `orphans`, `widows` and `break-inside` hold as at any page's end. The part only gets smaller, so this ends,
and `GLAY_Limits::max_restarts` bounds it.

What is left over is first in the next page's area. A footnote whose turn does not come because one before it is not at its end waits too ("may place the footnote body on
a later page"). Where the document has no room beside what is left over, the page has footnotes alone, and so do the pages after the document's end. The area
is at most 80% of the page area unless `@footnote` has a `max-height` ("user agents may set a default max-height"), which does not hold on a page of footnotes alone. Percentages of
the page area's height, and the initial containing block's, are of the document's part.

The `footnote` counter is made on the root element and incremented by each footnote unless `counter-increment` names it, as `list-item` is. A page context that resets or
sets it has the first footnote called on it, or on a later page, begin from there. Which page that is on is known after the last page, so the numbers settle as cross-references do.
`footnote-display: compact` puts footnotes on one line where two neighbors of inline content alone fit on it together.

A page with footnotes is always laid out again. An area whose `float` is `top` or `block-start` is at the top of the page area, and the document is under it, with the same room. An area whose `width`, `min-width` or
`max-width` is `min-content`, `max-content` or `fit-content` is as wide as that says of the footnotes in it, placed by its margins. An area that is positioned or floated to a side, or of vertical text, and footnotes in a document of vertical text are refused.

**At the foot of a column** (`float-reference: column`; no browser has it, and the text does not say how a column is shared). The call's innermost multi-column
container has the footnote at the foot of the column the call is in; a call in no column, or in what spans them, is the page's. The column's area is that of
`@footnote`, as wide as the column, at its foot, or at its top where the area's `float` says so. A column is laid out, the footnotes whose calls are in it are
found, and where they have no room under it, it is laid out again with less: its line goes to the next column with it. The first line of a column stays,
whatever is under it, and what of its footnotes has no room in the column is divided as a footnote of a page is, by lines, and goes on at the foot of the next
column, ahead of that column's own, which waits if it has no room after it. Where the text has ended and columns of the used count are left, they hold
footnotes alone; from the last column of a row it goes to the next row, and from the last of a page to the foot of the next page, in the page's footnote area
(the next page's columns have their own). Where the column's content leaves not one line of room under it, or the first thing there is higher than that
and nothing divides it, all of it goes on so. A balanced row is as high as the text and the footnotes need, and divides none unless the container lets it be no
higher. `max-height` of the area holds but for the footnotes of a column's first line. One with no call box (`::footnote-call { content: none }`) is where its call would be.

**Page floats** (`page_float.c`; CSS Page Floats 3). No browser has them. Where the float reference of a box is a line, as it is by default, and wherever there is
no page, `block-start` and `top` float it as `inline-start` does, `block-end` and `bottom` as `inline-end`, and the snap values do nothing. With `float-reference: page`
in a layout in pages, an element, or a `::before`, `::after` or `::first-letter` (whose text goes on without the letter), of `float: block-start`, `block-end`, `top` or `bottom` makes no box where it is. Its anchor is placed as a running element is, and its box
floats in a block container of its own as wide as the page area, so that an automatic width shrinks to fit and `block-start` is at the line's start and `block-end` at its
end. It takes its whole height and its `float-offset` from the page area, at the top or above the footnote area, and the document is laid out in what is between.

The floats of a page are taken one at a time, in document order, what the page before left first: the page is laid out, the first one with its anchor on it gets room,
and the page is laid out again. One that has room stays, though that sends its anchor to the next page. One with no room beside what the page has goes to the next page,
and a smaller one after it may not have to; `clear` closes the page to later ones of a direction; `float-defer` leaves one so many pages on, or to the last there is.
From the last page, it counts the pages of the pass before, so that such pages settle in passes. A float
as high as the page or higher has a page without any of the document, and is not divided.

The floats of one direction are one under the other in document order. Content does not go beside a float at the top or foot, however narrow it is.

At an inline side (`inline-start`, `inline-end`, and `left` and `right`, which are one of them by the root's direction) a float is in a corner: `inline-start` at
the line's start under the floats at the top, `inline-end` at its end over those at the foot, as "the line-start and block-start outer edges" and "the line-end and
block-end" ones; the text has no syntax for the other two corners. Those of one corner are side by side, and `float-offset` moves along the line alone. The document
wraps around their margin boxes as around an exclusion with `wrap-flow: both` (§12, "Exclusions"), which keeps lines out and no other boxes. For the room, "page
floats in the inline direction fill the entire block size": all of them together have the page's width, and each is no higher than what the floats at the top and
foot leave. `clear` closes a side as it closes the top or foot. Refused: a page float
on any other pseudo-element, and a page float whose float reference is a region.

**Snap** (`snap-block`, `snap-inline`; with a float reference of the page or a column, in pages). The box is laid out in the flow. When its page has been
laid out, its distance from the start and the end of its float reference is measured (the page area, or the column): within the length, it floats to that
edge (the end where both are near, and `start` and `end` or `left` and `right` take one alone; `2em` where no length is given), and the pages are laid out
again, not settled until then. One box is found in a pass, in document order, since what follows it moves; a box once found stays a float until a style or the
size of the pages changes. `snap-inline` floats to the inline-start or inline-end corner, as those values of `float` do with this reference. The length is the
computed one, which `markup` makes absolute (a unit of the font, the viewport or a container, or a calculation), times the box's effective zoom. The distances are
along the line and along the blocks of the document's writing mode, and `left` and `right` of `snap-inline` are the line's start and its end.

**Vertical text.** The sides are those of the document's writing mode: `block-start` and `block-end` are the right and left of the page area in `vertical-rl`, the
inline ones its top and foot, and `top`, `bottom`, `left` and `right` whichever of the four they are there. The document is laid out in the width between the
floats at the sides. Footnotes in vertical text are still refused.

**Of a column** (`float-reference: column`, in pages; `multicol.c` with `page_float.c`). A float whose anchor is in a column of a multi-column container, or
where it is in none, the line's ("If the float anchor is not inside a column, the float reference of the float anchor is the line box"). Each column, when it has
been laid out, is asked for the floats anchored in it, one at a time: the float is made as wide as the column says, given room at the column's top, foot
or a side, and the column is laid out again in what is left (wrapped round, at a side). One that has no room is left for the next column, or for the first of
the next page; the last column there may be takes all that are left, and columns past the flow's end hold floats alone, as footnotes do. A float given room
stays, though the anchor then moves. Balancing counts a column's floats with its content. `clear` closes a side of the column, `float-defer` counts columns,
and one that puts a float past the columns of a page goes on counting them on the pages after, as long as the flow goes on:
where it ends first, its last column takes the float. The anchor is where the box's place in the flow is, as for the page's floats. Refused: a float of
a column in a layout that is not in pages.

**Nesting.** An element that is a page float in another, or in a footnote, has its anchor in that one's content, so it is on the page that shows the outer one (the
page of a footnote's call), and is taken after it as any float is. So is a `::before` or an `::after` of an element in one. A footnote in a page float is in that
page's footnote area. A `::first-letter` page float in a page float or a footnote is refused: the letter is found only when the outer box is made.

**Painting.** The list of a page's result (§12, "Paint order") has the document's items for the fragments on that
page, and up to three of the page box: its background, first of all and over the whole page and its bleed area; its borders, over the canvas,
which covers the border box; and last its marks, where the sheet has room for them. "The document canvas background is drawn as the page
box's background", so the canvas and the borders come before the root element's group, whose opacity or filter does nothing to them (both
pinned browsers); on a screen the canvas is in that group. The list is made from
the boxes of the whole document, so its cost grows with their number, whatever is on the page.
What is on the page is under a clip at the page area.
A margin box is a stacking context and `z-index` applies to it: those below 0 are between the page's background and the canvas, the others
over the whole document, its top layer too, in the order from the top left corner clockwise where they have the same one.

**Positioned boxes** (`icb_page.c`). A box is placed "ignoring any fragmentation breaks (as if the flow were continuous)" (CSS
Positioned Layout 3), so the page areas are put end to end and the initial containing block, as large as the first of them, is at
their start. It is then a containing block that breaks, like any (§16): a box begins on the page its place is on and goes on from there, and
pages are added for it after the document's content has ended. Its token has the root's, if the root goes on, and the boxes that
wait. A page has the names of the root's content, and a positioned box gives it none.

A box may turn out to begin on an earlier page than the one it is found on, which the caller has already. The context then remembers
the box and its place (`GLAY_Context::page_found`), `glay_context_pages_settled()` is false, and the pages laid out next from page 1 are
told of it as columns are in their second layout. A box in such a box may need one more. What was found is forgotten when the document, the
first page's size or its style changes, and pages that were told of something are laid out again after any change. With no change reported, what was
told stays told, so that pages laid out again once they have settled are the same pages: a caller that draws in a second pass relies on it.

*Fixed boxes* are "replicated on every page", each time "with respect to the page area" of that page, and never broken (CSS Positioned Layout 3,
2.1). So each is laid out whole on each page, blank ones too, in that page's area; the token of a page lists them for the next, and they add no page.
What is outside the area "will not print": the page area's clip holds for them. Firefox does this, and Chromium takes the first page's
area for all of them and shows what is past its end on the next page. No text says where the static position of one is on the other pages. On those after the
page it is found on it is where it was on its own (Chromium). On those before it is past the end of their areas, so the box is not there (both
browsers). One with an inset in the block axis is on those too, by a second layout.

**Container queries** (`cq_page()`). A container answers from the first page it is on, as it does from the first column: a box has one style, so it cannot be
styled for the width of each of its pages. No text says which counts; Chromium does this, and Firefox answers no size query and no container unit when it prints.
A size container is monolithic, so its height is whole. Page 1 is laid out again until its containers' answers stand, since
nothing has been handed out. After that the tokens the caller has are of the boxes there are, so an answer of a later page that a style reads and that is not the one it
was computed with makes the pages unsettled (`glay_context_pages_settled()`): page 1 begins with new styles the next time. A container that is not on the pages
laid out so far keeps the answer it had. A query can move its container to a page that answers otherwise and moves it back; the pages find that by
coming to the same answers a second time, and it is refused, as the cycles of scroll states are.

**What goes past its page** (`page_reach.c`; `read_sheets()` in `paint.c`). "In order to reduce dataloss when printing, the separation and transfer of page boxes
should occur last; thus a transformed fragment that spans pages should be sliced at the page breaks and print in its entirety rather than being clipped by its
originating page" (CSS Fragmentation 4, 5.4). So the page areas are one picture, each after the one before along the block axis with their left (in
vertical text, top) edges in line, and it is cut last. A page's paint list (`glay_context_paint_list_page()`) takes in the page areas of those that reach it, as further
fragments of their boxes: they are painted in the order of the whole document, as the columns of one stacking context are, under the clip of the page listed. What is not divided and is on several
pages has a whole copy on each, of which the list takes one. Each result says how far its page reaches (`GLAY_PageReach`), with the lengths of shadows, outlines, border images and filters
as if they all went one way, so that a page nothing reaches costs nothing.

The document has as many pages as what a transform or a relative offset moves needs: the last page is laid out again as one that is `followed`, and its token begins a page with
nothing in flow. That page has no name, is not blank, counts, and has what is fixed to the pages. An effect makes no page, nor does a box without a size. Both browsers do all this for what moves down.
Firefox drops what a relative offset or a negative margin moves up, and cuts effects at the page; Chromium shows them, as the text has it. Chromium adds no page for what the root element's own transform
or offset moves; Firefox does, and the text makes no exception. What goes before the first page is lost.

**The sheet.** Crop and registration marks "are only visible if the page box is smaller than the printable area" (CSS Paged Media 3), so a caller that prints
on a larger sheet says how much larger (`GLAY_PageInput::sheet_room`), and the page's result has the marks asked for and the bleed area
(`GLAY_PageSheet`). `bleed` is "the extent beyond the page box at which the page rendering is clipped", which the painter does; the page's
background covers it. Neither pinned browser has the two descriptors.

**Letting finished pages go.** A context keeps, on each box, the layout result it
made last and the paragraph shaped for it, so that a layout after a change can
reuse them. In pages most of that is of no further use. Under
`GLAY_ContextOptions::release_pages` (off by default) `glay_context_layout_page()`
drops it from the document's boxes and from that page's margin, footnote and float
boxes before it returns; measure results go when the layout ends, as without the
option. A page's result then lives as long as the caller holds it and no longer.
Nothing is read from what was dropped: every query takes the results its caller
passes. Pages are the same with the option and without it. So "page n of m" and a
`target-counter()` of a later page cost what they cost without it: the caller lays
all the pages again while `glay_context_pages_settled()` is false, and a caller
that lets go of each result as it goes holds one page's at a time through every
pass. What a page laid again after an edit costs is more, since nothing of the
pages is left to reuse, and `GLAY_Page::stands` is reported as without the option.

A grid container that goes on over pages has a break token that keeps its picture:
where each item is, how large, and what a break may do to it. With the option the
items' layouts are not kept with it, or a grid over the whole document would hold
every paragraph of it while the first page is drawn. Each item is laid out again,
in the constraint space the picture kept for it, when the walk reaches its page,
and a layout of another size is refused as an internal error. A flex container's
picture keeps its items' layouts.
A caller that draws a box which pages divide needs more than the page's own
fragments: how long the box is on all pages, what its first and last fragments
are like, and which other pages have something on this one. It can keep every
result, or lay the pages twice with a **page ledger** (`GLAY_PageLedger`,
`fragment_index.h`).

In the first pass each page is added to the ledger and released. For each
fragment the ledger keeps its element, pseudo-element, size, part, break and the
places of its children, and, of a fragment that may be the first or the last of a
divided box, a copy without children (`glay_fragment_edge_copy()`); of each page,
its page area, how far what is on it reaches, and the earlier pages that have a
table part it draws through. In the second pass each page is laid out again, from
the first, and compared with its record (`glay_page_ledger_check()`): a page that
differs is refused, never painted from a record of another. To paint a page the
caller gives it and every page `glay_page_ledger_needs()` names;
`glay_context_paint_list_recorded()` and
`glay_fragment_index_create_recorded()` answer as their counterparts over all the
pages do, and refuse where a needed page was not given. Boxes of the first pass
and of the second are matched by their place in the walk of the page, so a page's
own boxes (its margin boxes), which each layout makes anew, do not matter. What
the ledger holds grows with the number of fragments, at some tens of bytes each,
and with the number of divided boxes, at two fragment copies each.

**Not built yet.**
Edges that `box-decoration-break: clone` repeats are repeated beside a slice too, where both pinned browsers
repeat none until the slice ends.
References to later pages need
pages that are not laid out yet, as `counter(pages)` does. How often to lay a document out again is
the caller's choice, because one can be written that never settles.

## 19. Framesets

A `frameset` divides its box into a grid from its `cols` and `rows`
(`frameset.c`; HTML, Rendering, "Frames and framesets"), which the tree reports
with the other HTML rendering rules.

**Boxes.** An element named `frameset` is one wherever it is and whatever its
`display`, since every value but the element's own meaning would put its frames
one under the other. Its `frame` and `frameset` children take the cells row by
row, whatever their `display` too; any other child, and one past the last cell,
has no box. Box generation makes the boxes of a whole frameset at once and keeps
on each what its attributes say (`GLAY_BoxFrameset`), so that layout reads no
attribute. A `frame` outside a frameset is the box its `display` says.

**Where it is.** A frameset in no other is as large as the viewport, and of the
properties that place or size a box only its margins apply, as in both pinned
browsers; `position`, `float`, `width`, `padding`, `border`, `overflow` and
`writing-mode` do not. So that no code that lays blocks out has to except it, an
anonymous block box, the *holder*, is in the flow in its place. It gives the
frameset the viewport's size, reads its margins, and hands the block ones to its
container as its own margin struts, so that they collapse as a block's do. The
frameset adds nothing but its margins to an intrinsic size.

**Sizes.** The Standard's two algorithms, over exact fractions: a list is parsed
once (`tracks_of()`), and absolute lengths, percentages of the whole space and
relative lengths are dealt from what is left in that order (`convert()`). The
Standard says nothing of rounding. A track ends at the layout unit under its
exact end, so that tracks meet; Chromium rounds to whole px (`deal()` is the one
place that decides it). Where nothing is relative and the entries ask for less
than the space, the text leaves the rest empty and both pinned browsers fill it:
the percentages are widened in proportion or, where there are none, the absolute
lengths, and `convert()` does the same. Beside percentages that are all zero
(`100,0%`) the browsers widen different tracks, and there the text is kept.

The text's step for a fraction never moves past the ".", so that followed to the
letter it finds neither digits nor a unit after one. The digits are passed over
and the unit is read, as in both pinned browsers; a percentage keeps its
fraction, as in Chromium.

**Borders.** The text gives a border to an element whose `frameborder` begins with
"1", "y" or "Y", and none to one with any other value. Both pinned browsers know
only `0`, `1`, `no` and `yes` on a frameset and take any other value for none at
all, so that the frameset around decides; so does the styled tree
(`frame_bordered()`). On a frame, where they differ for most values, the text is
kept, but for a number other than 0, for which both draw one. How wide borders are
the text does not say. As in both pinned browsers it is the `border` attribute's
number, else the *used* width of the frameset around, else 6px, and the space is
between tracks, not round them. A `border` that is no number is 0; a negative one 1,
as in Chromium. Borders wider than the frameset leave its tracks nothing and put them
past its end; a cell with no area adds nothing to the scrollable overflow, as in both
pinned browsers. The fragment keeps the tracks and that width
(`glay_fragment_frameset()`), and the paint list has an item for the borders of a
frameset with such a space, over its background and under its frames. A frame has
CSS backgrounds and borders; a frameset has backgrounds, which Firefox alone
draws, but no CSS border. A frame's document fits the whole cell, whatever its CSS
borders and padding, as the text says and Firefox does.

**Bounds.** `max_grid_tracks` holds for either list, `max_depth` for framesets in
one another and `max_boxes` for their boxes. Every list is read a fixed number of
times, and nothing recurses.

In a ruby box, where only a script can put one, a frameset is inlinified as anything else there is (CSS Ruby 1, 2.2): an
atomic inline as large as the viewport. Both pinned browsers do so in a base and an annotation, and break the ruby around one that is
in the ruby itself.

**Elsewhere than in the body's place** only script or XML puts a frameset, and the
text says nothing of it but that it is a box. As the root element it is the
initial containing block's child, of the viewport's size, with its margins and
transform (Chromium; Firefox draws no such frameset). In a sticky inline box the
holder moves with the box's other pieces. In the top layer it has no holder: it is
absolutely positioned whatever its `position` says, keeps the viewport's size and
is placed by its insets and margins, as in both pinned browsers, which differ on
where the user agent's popover rules alone would put it; ours is what the rules
give a box of that size, as Firefox. A frameset and a frame go along an offset
path as other boxes do, in both. No fragmentainer divides a frameset (Chromium).

## 20. MathML

The arithmetic is in `src/math/`, functions over numbers that see no box. The
modes that call it are in `src/flow/math*.c`, one file for each kind of element,
and box generation is in `gen_math.c`. Rows, tokens, operators, fractions, radicals, spaces,
padding, scripts, limits, tables, enclosures, elementary math and lines are built, the last three where the caller asks. Any other
element is a row, as MathML Core has it. A box of a formula keeps what it is there
(`box_math.h`): its element, and whether it is an embellished operator and of
which core. Attributes and their lengths come from the styled tree (§10).

A formula is laid out by modes of its own, and is told and tells what a CSS box
does not: how far an operator is to be stretched (§3, `GLAY_MathStretch`), and the
ink and italic correction of what was laid out (`GLAY_LayoutOutputs::math`).

**The modes are block modes** (`GLAY_BlockModeData::math`): the size, edges, overflow,
transforms and out-of-flow boxes of a math box are any block container's, and only
its content is its own. `math.c` asks each child for its size or its fragment, and
hands their margin boxes to the *arrange function* of the element, which places them
and gives the content box its size. One function answers for the min-content and
max-content sizes and for the layout, so these cannot differ.

**Rows** (`math`, `mrow`, `mstyle`, `mphantom`, `merror`, `semantics`, `maction` and
every unknown element). Each child of a row that makes a box makes one box in it: an
element of HTML and a `::before` or `::after` too, whose inline-level `display` is
taken as the block-level one. The text says "in-flow child boxes", Firefox does so,
and Chromium gives them none. Text that stands directly in a row makes no box, and
neither does a `br`: the text does not say, and Chromium gives none (Firefox shows the
text). Nothing floats. A formula as a block has its content centered, from the start
edge where it is wider than the box.

**`maction`** shows its first child: the user-agent sheet gives the others
`display: none`, and layout reads no attribute of it. MathML 4's `selection`, which
names another child, is a matter of the cascade as well. A page asks markup for it
(`gmark_cssom_document_set_mathml_extensions()`, with
`GMARK_CSS_STYLE_MATHML_ACTION_SELECTION`), and the computed `display` of each child
is then what is laid out. A changed `selection` is a style change of the children.
MathML 4 adds nothing for spans: `rowspan` and `columnspan` are `mtd`'s, and on an
`mtr` they do nothing, in either browser too.

**Tokens** (`mi`, `mn`, `mtext`, `ms`, and `annotation` and `annotation-xml`, whose
layout is "the same as `mtext`") are block containers whose text does not wrap.
A line break that `white-space` preserves still breaks. When a token holds only
text, its ascent and descent are those of the ink of its glyphs, each rounded out
to a whole device px, where ink that passes a device px by less than 1/64 of one
does not pass it; otherwise it is as high as its lines. An empty token has no
height. The ink is the unhinted outline's, and a painter draws the same outline:
`glay_box_math_text()` says which text it is: all of a formula's, so that an
`annotation` or an HTML element in a token does not stand beside it in another
weight. A browser rounds the ink it draws, which hinting changes where the
platform's font setup asks for it; with hinting off, Chromium agrees with this in
every token and operator measured at ratios of 1, 1.5 and 2, and Firefox in every
stretched bracket.

**Operators** (`mo`, `math_operator.c`). An operator is a token: its text is laid out as any token's.
What it has besides, `glay__math_operator_read()` answers from the dictionary and
the attributes: its form, the space about it, whether it stretches and how far.

- *Space.* A row puts the space about each child that is an embellished operator, by the
  properties of its core and in the core's font, outside the child's margin box. A row that is not
  the `math` itself and is an embellished operator adds none: what holds it does. A negative space is
  taken as it is; Chromium takes it as none and Firefox as not given.
- *Stretching along the block axis.* The target is made of the ink above and below the
  baseline of the row's children that do not stretch; where all do, of their
  unstretched ink. Margins and padding are not ink here; a border is. The row tells the
  child its target in the constraint space (`GLAY_MathStretch`), and an embellished
  operator hands it to its embellished child, down to the core.
- *Large operators.* One that is not stretched and is `largeop` in a formula of normal
  `math-style` is the first variant as tall as DisplayOperatorMinHeight.
- *What is drawn* in either case is one glyph of the font, or an assembly of parts, kept as a
  graphical item in place of the text. The box is as tall as the ink of that
  glyph, rounded out to device px on each side of its baseline before it is centered, as a token's is; an
  assembly of parts is not rounded along its axis, where it is a sum of advances, and is across it. Both browsers do so in every one of 828 stretched brackets measured at ratios of 1, 1.5
  and 2, with hinting off. That box is also what is held against the target, for the glyph as it stands and
  for a variant, where the text has the variant's AdvanceMeasurement: the target is made of such boxes, and an operator
  would else outgrow its like, or itself. Chromium does the same, Firefox takes the nearest variant. It is as wide as its
  advance: `glay__math_resize()` makes a box of `width: auto` that had
  room for its widest variant, and each around it, as narrow as what is
  drawn, within `min-width` and `max-width`. Firefox does so; Chromium keeps the
  preferred width. One that nothing stretches, as in a script, is as wide as its text.
- *Stretching along the inline axis* is what `munder`, `mover` and `munderover` do to
  their children (below). The target there is a width, and neither `symmetric` nor
  `minsize` and `maxsize` has a part in it. No measure knows how wide such a glyph comes
  out: the box is measured as its text, and `glay__math_resize()` makes it, and each around
  it, as wide as the glyph. The text places what is around it by that width too. Firefox does
  so; Chromium draws the stretched glyph in a box as wide as the text.
- *Text it stays* where its text is not one character, or the font has nothing to
  draw it larger with. White space at the edges counts as text, as `white-space` leaves it.
- *Lengths* that this tree cannot compute refuse the element while boxes are made, so
  that layout meets none.

*Cost.* A child is laid out at most twice by its row, once to be measured and
once to be stretched. A child told a target does not measure its own children again, and hands the target to the one child
that leads to its core, not to another operator in it. A fraction hands it to nothing: the text
has its numerator stretched, and neither browser does. An
operator down to which a target is handed through any number of rows is laid
out twice in all (`AnOperatorIsStretchedTwiceAtMost` counts them). Glyph constructions of a
font at a size are kept for the layout, in a table of fixed size.

**Fractions** (`mfrac`) put their two children above each other, around a bar that is as
wide as the content box. The two and the bar are centered in it, over both edges where
they are the wider. `linethickness` is a length, or a percentage of the font's own
thickness; a negative one is zero, and zero is a stack without a bar.

**Radicals** (`msqrt`, `mroot`). The radical sign is a stretched glyph and its bar a
second item, which meet at the sign's top right (at its top left right-to-left, where the
sign is the font's `rtlm` form). A font whose sign cannot grow draws it as it is, and a
font without the sign draws the bar alone; right-to-left a font without a mirrored form
draws the unmirrored sign. The text leaves all three to the user agent. The min-content
and max-content sizes count the widest form of the sign, as the text says, and the box is
as narrow as the one drawn (`glay__math_resize()`, above).

**Scripts** (`msub`, `msup`, `msubsup`, `mmultiscripts`, `math_scripts.c`) stand by the ink of their
base, which for a stretched operator is that of its glyph. An italic correction moves the
subscript of a large operator back and the superscript of any other base on. `math-shift` picks the
lower of the two shifts of a superscript.

*Finer spacing of scripts*, which Core does not have, is what a caller asks for in `GLAY_ContextOptions::math_extensions`:

- `GLAY_MATH_EXTENSION_SSTY` sets the text of a token at `math-depth` 1 with OpenType's feature `ssty` at 1 and from depth 2
  on at 2, whose glyphs are drawn for that size. It comes before `font-feature-settings`, which can take it away. Firefox does so
  always and Chromium never. A stretched operator is made from its character's own glyph.
- `GLAY_MATH_EXTENSION_KERN` cuts scripts into their base by the font's `MathKernInfo`, which neither browser reads.
  The rises are Core's. Then the kerning of the two glyphs is added at the near edge of the script and at that of the base, and
  the lesser sum moves the script (`glay__math_cut_in()`). A base or script that is not one glyph is a box, which has none, as
  OpenType allows; so is one that does not stand on its own baseline (contained, scrolling or in another writing mode). The
  larger form of an operator is one glyph, one made of parts is not, and the heights are above the baseline of the glyph,
  which is not its box's where the operator is centered on the axis. Only the pair right after the base has it, for the chapter has no rule for scripts before one; right-to-left, the left
  corners of the base meet the right ones of the script. The element is as wide as the pair where it stands. No measure
  knows that, and `glay__math_resize()` makes the box so.

**Limits** (`munder`, `mover`, `munderover`) are centered on their base. The text moves those of a
large operator by half its italic correction; neither browser does, and none is moved
here. `accent` and `accentunder` are true where they say so in ASCII letters of any case, and take the
gap away. Under `math-style: compact`, limits of an operator with `movablelimits` are its scripts. The three
stretch their operators: those that are `stretchy` along the inline axis are laid out after the
other children, as wide as the widest margin box of those; where there is no other, first for a width of 0. One that is told a
target itself hands that to its base and stretches the rest.
Over and under a stretched base, StretchStackGapAboveMin is the gap to what is above it and
StretchStackGapBelowMin the gap to what is below, as OpenType's `MATH` table defines them.
MathML Core refers to those constants and names them the other way round; Chromium and the
web platform tests (`underover-parameters-2`) use them as OpenType does, and Firefox neither.

*Which layout.* An element is a row when it has not as many in-flow children as its layout asks for.
`mmultiscripts` asks for a base, pairs of scripts, and at most one `mprescripts` with pairs after
it. That is an element known by its name, whatever its `display`. `glay__math_kids_find()` settles it once for a layout
(`GLAY_MathShape`), so that the children of a row are not gone through again for each of them.

**Tables** (`mtable`, `mtr`, `mtd`; `math_table.c`). "The mtable element is as a CSS table", so its boxes are those
of §15, laid out by its files, and to the row it is in the table is a box like any other: operators beside it
are stretched to its border box, and nothing of its content is seen from outside. A formula adds three things.

- The baseline of an `mtable` is where "the center of the table is aligned with the math axis": half its border
  box, captions included, below the axis of the table's own font. Its margins do not move the center, nor does `vertical-align`.
  With layout containment it has no baseline, and stands on its bottom margin edge (Chromium; Firefox keeps the axis).
  Another element whose `display` is a table's has the baseline of its first row, as in CSS.
- An `mtd` "generates an anonymous mrow box", which holds all of the cell's content and is as wide as the cell. An
  operator is then one of its own cell's row: it is stretched to what is beside it there alone, and where it is alone it
  has no space. A cell made by the fix-up, or of another element, has none.
- The user agent sheet's `text-align: center` places the content of that row, and an author's value places it otherwise, as
  CSS Text says of a line that ends the block (`text-align-last` with it). Firefox does the same; Chromium centers
  by a value of its own and takes every other as `start`. A row wider than its cell is at the start.

An `mtr` or an `mtd` outside an `mtable` is given an anonymous table by the fix-up of §15, which stands on its first row's
baseline (Chromium; Firefox hides such an element). An `mtable` whose `display` is none of a table's is a row.

**Enclosures** (`menclose`, `math_enclose.c`). MathML Core has no such element, and what it does not know is a row:
Chromium lays it out so, Firefox draws its notations. It is one here, unless the caller asks for MathML 4's element
with `GLAY_MATH_EXTENSION_MENCLOSE`. With that, its contents are an anonymous row, whose baseline it has, and
its `notation` names strokes (`src/math/enclosure_internal.h`), each made as if the others were not there. The element
is as large as holds them all. MathML 4 leaves the measures to the renderer. They are:

- the padding between the contents and a stroke is 0.4em along the line and 0.5ex across it, which the text says
  "seem to work well", and a stroke is as thick as the font's fraction bar (FractionRuleThickness);
- `left`, `right`, `top` and `bottom` are the sides of `box`, each as long as that side, so `actuarial` is `top right`
  and `madruwb` is `right bottom`. Where two meet, the corner is drawn once; `roundedbox` has the paddings as the radii of
  its inner corners;
- `circle` is the ellipse whose inside goes through the corners of the contents, their size times the root of 2, or is at
  the padding from their sides where that is further;
- `phasorangle` has a line under the contents and one from its corner, 0.4em before them, to their top. It alone
  follows the direction, as the text says: `left` is left in a formula right-to-left;
- the strikes and the arrows go from side to side or from corner to corner of the contents and take no room. The two strokes of
  an arrow's head are at 30 degrees to it and 0.4em long, or half as long as a shorter arrow;
- `radical` is laid out as `msqrt`, and `longdiv` as a bar over the contents with U+27CC before them, stretched to their
  height and the bar's, or U+0029 where a font has no form of the first that reaches so far and one of the second that comes
  nearer. The text deprecates both.

Without a notation it knows, the element is its contents and draws nothing. It is no embellished operator, and an
operator in it is stretched in its own row.

**Elementary math** (`mstack`, `math_stack.c`, over `src/math/stack_internal.h`). These elements of MathML 4 are rows in MathML Core,
and in Chromium and Firefox. With `GLAY_MATH_EXTENSION_ELEMENTARY` a stack is laid out in columns of digits. It is one mode, which
lays out the *cells* of all its rows, and builds the fragments of what groups them, as a table does for its rows.

- The *parts* are `msgroup`, `msrow`, `mscarries`, `mscarry` and `msline`, and an `mstyle` or an `mn` in a row. Each has a box and a
  fragment, so that its background, transform and relative position show, and the positioned boxes in it that it contains. An exclusion that a
  part contains is refused (7.Z9), as in a part of a table. Its padding,
  border, margins and sizes do nothing, as those of a table's row. Outside a stack such an element is a row, as in Core.
- A *cell* is laid out as it is anywhere: any other child of a row, the content of an `mscarry`, and each digit of an `mn`, which is an
  anonymous token with one grapheme cluster of the text. White space in an `mn` is no digit.
- Columns are numbered from the one that aligns the rows, 0 for that of the decimal point. A row has so many empty columns besides its
  cells as its position is, on the right for a positive one. A position, and its sum with those of the groups, is held to 1000 either way.
  The decimal point is the `decimalpoint` of the nearest `mstyle`; a row without one has it after its first `mn`.
- A column is as wide as its widest cell that is no carry, or as the font's "0" where it has none. MathML 4 leaves the space between columns
  to the renderer: nothing for `tight`, 2/18em for `medium` and 4/18em for `loose`, and what two carries beside each other need so
  as not to be drawn over one another. A length is the space, whatever the carries.
- A row is no lower than the font's "0". The text says nothing of the space between rows: it is the font's StackGapMin, and beside a line
  the gaps of a fraction (FractionNumeratorGapMin and FractionDenominatorGapMin), each by `math-style`. A line is as thick as a fraction's bar,
  `thin` half as thick and `thick` twice.
- Carries at `n` and `s` are over and under the row after them, UpperLimitGapMin and LowerLimitGapMin from it; those at a corner are beside
  their column, raised by SuperscriptShiftUp or lowered by SubscriptShiftDown; `w` and `e` are on the baseline. A row of carries before another
  is over that one, each of its cells at `n`, and the other is as high as a "0" of its own at least. Before a line, or as the last, which the
  text has as an error, carries are a row of their own. A `crossout` is `menclose`'s strike over the cell the carry annotates.
- `align` is as `mtable`'s in MathML 4: the middle of the stack on the baseline, or its axis, or a row's own by number.
- Columns go from left to right in either direction, as the text has it.

That carries are smaller is their style, and so markup's: a page asks it for `GMARK_CSS_STYLE_MATHML_CARRIES`.

**Long division** (`mlongdiv`, over `src/math/longdiv_internal.h`) is a stack, whose first child is the divisor and whose second is the result. Under
`lefttop`, `righttop` and `stackedleftlinetop` the result is the first row, with a line between it and the dividend; an empty `mrow` makes no row.
Elsewhere it is a box of its own, as the divisor always is, on the baseline of the dividend or under the divisor. The names say where they
are, on the page's left or right whatever the direction. An unknown `longdivstyle` is `lefttop`. What the text shows in pictures only:

- the sign of `lefttop` is that of `menclose`'s `longdiv`, from the line down to the end of the dividend;
- an upright rule has 0.4em on each side. The rule under the divisor has the gaps of a fraction's bar, and is as wide as the divisor or the
  result with the 0.4em. The upright one is as high as the stack under `stackedrightright` and `stackedleftleft`; else it goes down to the
  rule under the divisor, or under `mediumstackedrightright` to the end of the result;
- `left/\right`, `left)(right` and `:right=right` are drawn with those characters, spaced as the operator dictionary has them.

**Lines of a formula** (`math_lines.c`, over `src/math/lines_internal.h`). MathML Core breaks no formula, and nor does Chromium. Firefox
breaks between any two children of the `math` element and reads none of MathML 4's attributes. With `GLAY_MATH_EXTENSION_LINEBREAK` a formula is
broken as MathML 4 has it, at its operators and spaces.

- What is broken is a `math` element and the row of an `mtd`, each in its own width, and the rows in them. A row that has a box of its
  own (margins, padding, a border, a size, a position, `overflow`, containment, another direction), that holds a positioned box, or that is an embellished
  operator stays whole. So does every other element: the text does not require breaks in a fraction, a radical, scripts or `menclose`.
- The formula is laid out on one line first, and the line is taken apart. So an operator is stretched to all of its row, on whichever line
  it is. A line starts and ends at boxes, and the space beside an operator at a break goes.
- A line ends at the last break that fits, one that is `goodbreak` before any other, and one that is `badbreak` where no other fits. An operator that
  does not say is a place to break at where its form is infix. At U+2061 and U+2064 it is none, since nothing would show there, and at
  U+2062 a poor one. An `mspace` is one only where its `linebreak` says so. An indent that leaves no room for the first piece of its line is dropped.
- `auto`, which the text leaves to the renderer, sets lines flush with one another, the widest where the whole formula would be.
  `left` and `right` are the page's, whatever the direction. `indentshift` is along the direction of the formula.
- `indenttarget` names a leaf or a row on a line before; `id` is `auto` for one that is elsewhere, also in another formula.
- `lineleading` is a part of the font's MathLeading, or a length. Without one it is 100%, so nothing where the font has no `MATH` table.
- The min-content size of a formula is that of the widest piece that cannot be broken, and its max-content size that of its lines when only the
  forced breaks are taken.
- A row on several lines has one fragment, around all of them, and an operator that is `duplicate` has two.
- In columns a block-level formula is divided between its lines (CSS Fragmentation 3, 3.1), and a row has a fragment in each column that has
  something of it. `orphans` and `widows` are of a block container of line boxes, so they ask nothing here, and nor does a break value on what
  is in a formula. A line higher than its column overflows it. Each fragment breaks the whole formula again: in columns of one width the lines are
  those of the formula laid whole, flush with one another as there; in one of another width the lines that are left are chosen anew. The
  space between two lines goes at a break. An `mtd`, a formula in a line, and one with the bit off stay whole. Firefox divides a
  formula so; Chromium, which breaks none into lines, moves it as a whole.
  A positioned box of the formula has its static position in the first fragment, and a row that holds one stays whole.
- `linebreakmultchar` is the text of an invisible times at a break that operator makes, and only there: at the start of its line, the end, or
  both, as `linebreakstyle` says. It is taken as it is written, in the style of the `mo`, by the formula's fonts or a fallback. An operator that may
  be broken at is laid out both ways before the lines are made, so that a line has room for what it shows. In a measure the
  formula reckons with the difference of the two texts. That is more than an embellished operator needs whose script is wider than the character.

**Spaces and padding** (`mspace`, `mpadded`). `width`, and `height` of `mspace`, are hints
for the CSS properties; `height`, `depth`, `lspace` and `voffset` besides are read in the
layout and change no inline size. A percentage counts as absent. What is in an `mspace`
makes no box, as in both browsers, unless its `display` is not a math one.

`msqrt` and `mpadded` hold their children in an anonymous row, which has no margins.
`mfrac` and `mroot` are a row when they have not exactly two in-flow children.

**A length of an attribute** is a CSS length without a function: `calc()` and its like
make the attribute invalid, as both browsers and the web platform tests have it. The font
of a fraction, a radical, scripts, limits or an operator is the first available one as the element's text is
set in it: at the size `font-size-adjust` gives it, and at the location of
`font-variation-settings` and the optical size (`glay__math_font_of()`). The location is
made for one arrangement; an item that is drawn keeps its own copy.

**In a column** a formula is the row it is, turned. No page asks for one, since the user-agent
sheet makes formulas horizontal with `!important`; a document without that sheet can. The
arithmetic measures from the line-over side, which in `vertical-lr` is not where the block
starts: `math.c` turns the metrics of children, places, rectangles and baselines about
there, and no arrange function knows of it. Text in a column stands by its line, not its ink.

**In a line** a `math` is an atomic inline on its own baseline.

**Out of flow.** A box of a formula that is positioned has its static position at the start
corner of the content box it would be in, and "`align-self`, `justify-self` have no effects on
MathML elements": no box in a formula moves by them there, nor does a `math` in a block
container. In a flex or a grid container, and where its insets are set, a `math` is aligned:
the text has them without effect there too, and both browsers align it.

**A scroll container** in a formula has its baseline in its border box, as CSS Box Alignment
(9.1) has it, and no ink outside that. Firefox applies `overflow` to no box of a formula.

**Containment** is CSS Containment's: each kind of box of a formula is laid out as if empty
on each axis that is contained, or as `contain-intrinsic-size` says. MathML Core does not say
what containment does to a formula. Chromium contains the inline size of some kinds of
elements and no block size, and Firefox contains none.

**Intrinsic sizes and the italic correction.** No size and no place in a row counts an
italic correction, though the text adds one: neither browser does.

**Graphical items** (`math.h`, `glay_fragment_math()`). What a math box draws
besides text is recorded on its fragment in one list: bars, glyphs an operator or
a radical was stretched to, lines and ellipses. They are in the box's logical
axes, as gaps are, and the painter never works out a stretch again. A stretched
glyph is kept as the parts it is made of and how often they repeat, not as a
position for each glyph; `glay_math_glyphs()` walks the positions, turned with
the writing mode. No part of a fraction or a radical is a border or a box, because
author CSS could then move or hide it.

They are painted after the text and the backgrounds of the box and of what is in
it (MathML Core, "Stacking contexts"), as items of the paint list of the kind
`GLAY_PAINT_MODE`, each with its index in the fragment's list.

A box of a formula is painted as a block, or in a line as an atomic inline, and is
no stacking context. The text contradicts itself here: each element "generates a new
stacking context", and yet "the painting order of in-flow children" is "exactly the
same as block elements". Where two children overlap, Chromium and the web platform
tests have every background under every text; Firefox paints each child whole. In
both, a child with a negative `z-index` goes behind the formula, which no stacking
context would let it.

## 21. Named flows and regions

An element with `flow-into` is laid out in the boxes of other elements, those with `flow-from`
(CSS Regions 1). No browser has them, so what the tests expect is worked out by hand.

**Which elements** is found before a box is made (`gen_region.c`): a flow's content may come
before its first region, and a flow without one makes no box. One walk of the styled tree in
document order reads both properties. A name is scoped to the nearest element with style
containment, as counters are. A document in which box generation meets neither property is
walked once and never comes here; the first element that has one makes the boxes again.

**A region** is a block container that is not replaced, with its own content and no `content`
instead. A flex or a grid container is none, nor is a part of a table but a cell or a caption;
items, floats, positioned boxes and inline blocks are, and a fieldset, whose rendered legend is a
child like any other. A pseudo-element with a `flow-from` is a region where it has no content
(`none`, and `normal` on `::before` and `::after`) and is a block container; only then has it a
box at all. Regions take their places in document order, an element's `::before` before what is
in it and its `::after` after. Its children make no boxes. It is an
independent formatting context and holds one anonymous box, of the mode `region`, for its part
of the flow, between its `::before` and its `::after`.

**Cycles** (`region_graph.c`). A flow leads to the elements in it that have `flow-from`, and
these to the flows they name. An element whose edge is inside a strongly connected component is
no region, and is laid out as the block it is. What is left has an order, each flow before those
that are shown inside it. A flow is shown when it has a region that has a box: one that is
inside a flow without regions, or among the children of a region, has none.

**The flow root** is an anonymous block with the initial containing block for its parent, which
does not have it among its children. The walk that makes the boxes stays in document order, so
that counters do; where it meets an element of a flow it goes on in the flow's root, with what
waits between two items (white space between parts of tables, run-ins, a `::first-letter`)
put aside and taken up again after. So the anonymous boxes are those of the flow: parts of a
table from two places in the document that are next to each other in it are in one table. An
element of a flow that is inside another of the same flow comes after that one. Where that one
is an inline box, what comes after it must not divide it: what the inner element makes is put
aside, in a box of its own (`Frame::held`), and goes into the root when the inline box is left.
What is inline-level needs no putting aside, since the rest of the inline box goes into that box,
which stands before it in the line.

**The layout** (`region.c`) is of several trees: the document's, and one for each flow root, a
fragmentainer of the kind `region` for each region of its chain, fed as the columns of a
container are (section 16). A region's anonymous box is as wide as block layout makes it, and as
high as a record says; its content is the flow's fragment. There are four steps, each with what
the one before it found:

1. The document, and in it the flows that have regions, outer ones first, with nothing in any
   region. That says how wide each region is, and whether its height is limited: a definite
   `height`, or a definite `max-height`, less what `::before` and `::after` take.
2. The flows, inner ones first. A region without a limit has no end, so only a forced break
   divides there. What a fragment takes is the height of its region's box from now on.
3. The document and the flows once more, outer ones first, with the regions that high. It says
   what each region has room for, flex and grid items stretched, grown or shrunk. Where a region
   is as wide and has the same room as in step 2 its fragment is kept, up to the first one of the
   chain that differs.
4. The flows that have regions, inner ones first, and the document, with the fragments in their
   regions. No box changes its size here, and neither do baselines.

So a flow is laid out four times at most however deep regions are nested, and one that has no
region in it twice. If a region came out at another height than its content asked for, the
content is "overset or underset", as the text allows. A second layout in the same environment
with nothing changed is answered whole.

**The last region** is the last of the chain that has a fragment, or the first one with layout
containment. With `region-fragment: auto` it takes all that is left, and breaks that regions
would force there are none (`GLAY_Fragmentainer::unforced`); with `break` it breaks as if a
region followed, and the rest is nowhere. Its automatic height is the same for both. Where the
flow has positioned boxes the rest is laid out too, as one fragment that is not shown: a
containing block that goes on into it ends there, and a box of it may begin in a region.

**A region too small for anything** stays empty: "the named flow fragment may be empty (for
example if the region is too small to accommodate any content)". A column always takes
something, since the next one is no larger; the next region may be. So a fragment that goes past
its region with something no break divides is asked for once more as if something stood before
it, and that answer is taken if nothing goes past then. The last region takes what is left. What
cannot be divided and has begun is not held back.

**Positioned boxes.** A region contains the `absolute` boxes of its flow. The flow root has the
first region round it, and a box that no box in the flow contains is placed there. `fixed` ones
go to the viewport. Percentage heights at the top of a flow are of the first region's content
box, where that is definite.

**Painting** (`paint.c`). Each region is a stacking context, and "each fragment of these elements
is separately contained" in its region's: an element with `opacity` that two regions show is two
groups. So the boxes of a flow are read once, as a pattern, and what a region shows has copies of
them that belong to the region's context.

**What a script asks.** `glay_context_regions()` lists the regions with their flows and states,
from which a binding answers `NamedFlow` and `regionOverset`.

**A region that a break divides** (`region_break.c`): one in columns, on pages, or in a region
of another flow. It "should break as if it were a simple div containing the fragment contents",
so what it holds is what it held undivided: from where the region before it ended to where it
ended itself. Its box takes part in the fragmentation around it as any block does, and lays its
part of the flow out in the fragmentainers it meets; its token has the flow's token in it. Once
the flow comes to the place where the region ended or past it, it is laid out again and told to
break there (`GLAY_ConstraintSpace::stop_at`), with no more of the fragmentainer than the region
has left or that content needs. Such a point cannot be in a row whose items each go on: there
the end is found by height, as much of the region being left after a break as there was in the
undivided one after the same place. (In such a row the first item that goes on says where that
is, and between two rows the first box after them; in a row with nothing in it the box has the
rest of its height.) The row, or the line of a formula, that a container goes on with is in its
token's own data and not among its children (`GLAY_RowPlace`), so it is compared too. Whether
the flow then ends where it did is looked at, and where it does not, the region is refused by
name. `widows` holds for the lines that end the region, and the box says where a break could be
in its last part, for what comes after the region. What a positioned box keeps for later
fragments (`glay__positioned_same()`) is part of that place. One that has its place by a row of
a grid or by an anchor, in a containing block that is in several regions, has it as the
undivided regions had that row or anchor, so a region that is divided then is refused too. A
region that shows nothing, since what comes next had no room in it, has the boxes around that
place, asked as the chain asked them. While nothing is in the regions yet (steps 1 and 3) the
box is divided wherever the fragmentainer ends, so that the fragments of a region add up to its
height.

`region` breaks that ended the region count in it, and in the last region they are none.
`always` is a break of the nearest context, which is the one that divides the region.

**A multi-column region** has the box for its part in its column flow, where it is divided as
above. Which part that is, its columns say, each as high as the region lets them be. How high
they come to be when balanced is found by the container itself in step 3, from the content, so
the columns may be lower than those that found the end, which the box looks for as above. The
last region of a chain has all the rest, in overflow columns.

**`continue: discard`** on a region is `region-fragment: break` with an end of the chain:
nothing of the flow is in a later region, and a containing block ends with it. `max-lines` counts the lines of the flow, and the
ellipsis goes on the last of them, since they are in the region's own formatting context.

**Painting a divided region.** What a region shows of a flow is one copy of the flow's boxes, in
however many fragments, so an element with `opacity` in it is one group, as in a div.

*Refused by name:* a divided region whose part would end elsewhere, as where a row has several
items that each go on; a region of another writing mode than the first of its chain; an
`absolute` box that would go to the first region from a later one, and a region in a positioned
box that its flow does not contain; in one named flow, a run-in at its top, and a
`::scroll-marker`.

### Fragment boxes

An element with `continue: fragments` has as many boxes as its content needs, each the next
sibling of the one before (CSS Overflow 5, "Fragmented Overflow"). No browser has them. The
content is one: it is a flow of the element's own, without a name, and each box is laid out as a
region is, showing a part of it. What a CSS Region is besides, a stacking context and the
containing block of what is positioned in it, a fragment box is only where its style says so.

**The boxes** (`context.c`). Box generation meets the element once for each of its boxes and asks
for the style of that number, `GLAY_StyledTree::fragment_style`, which is where
`::nth-fragment()` applies. The first box that is generated is where the content goes into the
flow, with the element's `::before`, `::after` and `::marker`, and where its counters are
counted. The flow's root stands for the element: `::first-line` and `::first-letter` are its. A
box with `display: none` "still counts": the next number has the content. One whose `continue` is
not `fragments` is the last: with `discard` it breaks as if there were another, and with any
other value it takes all that is left. `max-lines` ends a box, as it does a region.

**How many there are** (`gen_fragments.h`) is found by laying out. An element starts with one box,
twice as many while something is left over, and then a number between the last that was too few and
the first that was enough, that being the last box with something in it. The number matters to what
is round the boxes, as where they are items of one flex line. So the search starts from one in
every layout, and what is laid out does not depend on the layout before it. It is bounded by
`max_restarts` and `max_fragmentainers`, which are errors by name. Where no box is generated for
more numbers in a row than `max_restarts` the rest has no box to go into, and is not shown.

**Broken, and with columns.** A box is divided by what is round it as a region is, into
fragments of one box with its number. One with columns holds what those hold, "any content
that would lead to the creation of overflow columns" going into the next box.

**Run-ins.** A run-in does not join a block that establishes a formatting context (CSS
Display 3), which a fragmentation container does: it stays an inline box in a line before
the first box. One that is in the element's content joins the block after it there.

**Styles that differ.** What is in a box inherits from it, and a rule with `::nth-fragment()`
before its subject is for what is in that box (CSS Overflow 5, "Styling inside fragments"). So
the styles of the content may be others in one box than in the next. The content then has boxes
more than once (`GLAY_NamedFlow::trees`), each time all of it, with the styles it has in one
fragment box, and that box shows its part of them. Boxes of the content are shared by the
fragment boxes that give it the same styles: where the same rules are for what is in both
(`fragments_alike`), and the text, the pseudo-elements and the children of the element have
equal styles in both, which is asked of `style_in_fragments`. What makes the content's boxes asks
`glay__gen_style()` for styles, which knows what it is in (`gen_within.h`).

Where the flow goes on in other boxes of the content, its break token is made again of those
(`region_tree.c`). It is the same place in the source: the same child, whatever is before it,
and in lines the same byte of the same text, which a token names by the text's box and the
place in it. So a rule may float a box that is over, and `white-space` and `text-transform`
may make another text of what is before the place. What floats before it in the new boxes is
taken for placed. The counters stand where they stood before the content each time it is
walked, and after it as the first time left them.

**In a table.** The boxes of a cell are cells of its row, each with the cell's spans and in
a column of its own, and those of a caption are captions. The height of a cell is only the
least it has, so nothing overflows it: `max-lines` and forced breaks make the next.

**Fieldsets and legends.** A fieldset's rendered legend is in the first of its boxes: it is
no part of the content that the boxes divide. A legend's own first box is the rendered
one, "the first such child box" (HTML, 15.3.13), and the others are in the fieldset's
content.

**In named flows.** An element that goes into a named flow is divided there. One whose
content alone does has one box, with nothing in it. A region with `continue: fragments`
has as many boxes as what is left of its flow needs, each a region of the chain, and no
region after them has any of it unless a box is the last for its style. What it shows
inherits from its own parent and not from the boxes. One that is in the flow it names is
no region (CSS Regions 1), and its boxes divide what is in it.

**Pseudo-elements.** A `::before`, an `::after`, a `::backdrop` and what is in a `details`
below its summary (`::details-content`) are divided too. Every box has the style of the
pseudo-element, which `::nth-fragment()` does not follow, and its text, its images and
its marker are in a flow as an element's content is.

**Flex and grid containers.** What their boxes divide is one container: the root of the
flow is an anonymous flex or grid container with the element's style, laid out as high as
the first box is, or as its `min-height` and `max-height` let it be, and divided as any
such container is. So items stretch, shrink and are aligned as in an element of one box,
and a later box says only where it begins and ends. Each box is itself a block container.
`max-lines`, which applies to block containers, does nothing there.

**The last box may clamp its lines.** One whose `continue` is `collapse` is a line-clamp
container (§12, "Line clamping") whose content is what is left of the flow. The root of
the flow clamps in its place: the box tells it how many lines, and the height its
automatic clamp point is found for. A flex or grid container clamps none.

**Query containers and position options.** An element has one answer to a query, that of
the first box there is of it, as a box in several fragments has that of its first. Each
positioned box tries its position options for itself, and what is recorded for the element
is the first's, so a later one begins with its base styles in every layout.

**The root element.** Its boxes are siblings in the initial containing block, in an
anonymous box that stands there in place of its one box and is all that is in it. Their
margins do not collapse with one another ("Margins of the root element's box do not
collapse", CSS 2 §8.3.1), all have the principal writing mode, and the viewport scrolls
over the margin boxes of all. What is propagated to the viewport and to the canvas is the
first's, and all of them are painted over the one canvas before what is in any. Its marker group
and scroll buttons are the viewport's and stand in that anonymous box: a group before all the boxes
or after them all, and the buttons before.

**Scroll markers.** What is in fragment boxes is scrolled by what scrolls their element, so its
`::scroll-marker` is in that group. It is made once, with the content of the first box: one marker for
an element, however many styles the content has. A scroll container in the content has its own group
in each, as the content itself is made for each.

*A container that goes on where its contents have other styles.* The token of a flex, grid
or table container has where it goes on by the numbers of its rows and items, and a record of
the whole container as the boxes before found it. In the other tree the record is made anew,
as in a fragmentainer of another width (section 16), and the numbers are good if the items
are the same, of a table the rows and cells. Their order and their rows then are the same
too: `::nth-fragment()` takes the properties of `::first-letter` alone, and none of those
sets either.

*Refused by name:* where the contents have other styles in one fragment box than in
another, a positioned box that goes on from one to the other, content that a break is in and that floats, or is in
an anonymous block, in one of them alone, a named flow, a region, fragment boxes, position options and the top layer in them; `continue: fragments` on the root of a
document laid out in a rectangle, which has no place for a second box, on scroll markers,
their groups and scroll buttons; a `::scroll-marker` in the content of an element whose fragment boxes are themselves
scroll containers, each of which would have a group; a positioned child of a grid container
whose fragment boxes contain it, which its lines would place; and a position option of a
fragment box that sets what its contents say they inherit. `continue: paginate` has no text: its section says only
that it is to be written.
