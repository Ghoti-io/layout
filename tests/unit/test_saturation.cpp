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

// Both sides of the saturation point of every property the ledger says saturates (design.md §2 and §9). For each:
// a value well inside the range is laid out exactly and nothing is flagged; values past the range (2^25 - 1/64 px)
// give the layout the range's own end gives, with a fragment flagged `clamped`. A property added to the ledger with
// that class and no case here fails the first test. A length layout reads only to measure a timeline has no fragment to
// flag: its case shows the progress of an animation on the timeline, which past the range is what it is at its end.
// The same holds of `scroll-margin`, read only to find the active scroll marker: its case shows whether a target's
// marker is the current one.
// Nor has `clip`, which only a paint list reads: its case shows the rectangle the list clips by.

#include "../cssom_doc.h"

#include <ghoti.io/layout/paint.h>

#include <set>
#include <string>
#include <vector>

namespace {

// What a case shows of a value past the range.
enum Shows {
  GEOMETRY, // the value moves or sizes something: the layout inside the range differs from the one at its end
  TIMELINE_AT_50,  // the progress of a view timeline, read with its container scrolled by 50px
  TIMELINE_AT_350, // the same, scrolled by 350px: past where an inset at the far edge ends the range
  MARKER,   // whether the marker of the target with the value is the current one, of a container scrolled to 2000px
  CLIPPED,  // the rectangles the paint list clips by follow the value, and no fragment does
  NOTHING,  // no geometry of this case follows the value at either end (an upper bound that does not bind, a corner's
            // radius, a point of a transform that is the identity): only that it is laid out, the same past the end
  PAGED,    // as GEOMETRY, of the first page of paged media
};

struct Case {
  const char * property;
  const char * body;
  const char * sheet; // @ is the value
  Shows shows;
};

const char * const kBox = "<div id=a></div><div id=c></div>";
const char * const kFlex = "<div id=f><div id=a></div></div><div id=c></div>";
const char * const kFlex2 = "<div id=f><div id=a></div><div id=b></div></div><div id=c></div>";
const char * const kText = "<div id=a><span id=s>X X</span></div><div id=c></div>";
const char * const kScroll = "<div id=a><div id=b></div></div><div id=c></div>";
const char * const kView = "<div id=s><div id=t></div><div id=f></div></div>";
const char * const kMarked = "<div id=s><div id=far></div><div id=u></div><div id=t></div></div>";

const Case kCases[] = {
    {"float-offset", "<div id=a></div><div id=c></div>",
        "#a{float-reference:page;float:top;width:10px;height:10px;float-offset:@}#c{height:10px}", PAGED},
    {"width", kBox, "#a{width:@;height:10px}", GEOMETRY},
    {"inline-size", kBox, "#a{inline-size:@;height:10px}", GEOMETRY},
    {"flex-basis", kFlex, "#f{display:flex}#a{flex-basis:@;flex-shrink:0;height:10px}", GEOMETRY},
    {"column-width", kFlex, "#f{width:max-content;column-fill:auto;column-width:@}#a{height:10px}", GEOMETRY},
    {"column-height", kFlex, "#f{column-count:2;column-height:@}#a{height:10px}", GEOMETRY},
    {"column-gap", kFlex2, "#f{display:flex;width:100px}#a,#b{width:10px;height:10px}#f{column-gap:@}", GEOMETRY},
    // Inside the range the third item goes to the shorter lane; at its end every lane ties and it follows the second.
    {"fit-tolerance", "<div id=f><div id=a></div><div id=b></div><div id=d></div></div><div id=c></div>",
        "#f{display:grid-lanes;grid-template-columns:10px 10px;fit-tolerance:@}#a{height:5000px}#b,#d{height:10px}", GEOMETRY},
    {"border-spacing", "<table id=a><col></table><div id=c></div>", "#a{border-spacing:@}", GEOMETRY},
    {"row-gap", kFlex2, "#f{display:flex;flex-wrap:wrap;width:100px}#a,#b{width:100px;height:10px}#f{row-gap:@}", GEOMETRY},
    {"grid-template-columns", kFlex, "#f{display:grid;grid-template-columns:@;grid-template-rows:10px}", GEOMETRY},
    {"grid-template-rows", kFlex, "#f{display:grid;grid-template-columns:10px;grid-template-rows:@}", GEOMETRY},
    {"grid-auto-columns", kFlex, "#f{display:grid;grid-auto-rows:10px;grid-auto-columns:@}", GEOMETRY},
    {"grid-auto-rows", kFlex, "#f{display:grid;grid-auto-columns:10px;grid-auto-rows:@}", GEOMETRY},
    {"height", kBox, "#a{height:@;width:10px}", GEOMETRY},
    {"block-size", kBox, "#a{block-size:@;width:10px}", GEOMETRY},
    {"min-width", kBox, "#a{width:10px;height:10px;min-width:@}", GEOMETRY},
    {"min-inline-size", kBox, "#a{width:10px;height:10px;min-inline-size:@}", GEOMETRY},
    {"min-height", kBox, "#a{width:10px;height:10px;min-height:@}", GEOMETRY},
    {"min-block-size", kBox, "#a{width:10px;height:10px;min-block-size:@}", GEOMETRY},
    {"max-width", kBox, "#a{width:5000px;height:10px;max-width:@}", GEOMETRY},
    {"max-inline-size", kBox, "#a{width:5000px;height:10px;max-inline-size:@}", GEOMETRY},
    {"max-height", kBox, "#a{height:5000px;max-height:@}", GEOMETRY},
    {"max-block-size", kBox, "#a{height:5000px;max-block-size:@}", GEOMETRY},
    {"margin-left", kBox, "#a{width:10px;height:10px;margin-left:@}", GEOMETRY},
    {"margin-inline-start", kBox, "#a{width:10px;height:10px;margin-inline-start:@}", GEOMETRY},
    {"margin-right", kBox, "#a{height:10px;margin-right:@}", GEOMETRY},
    {"margin-inline-end", kBox, "#a{height:10px;margin-inline-end:@}", GEOMETRY},
    {"margin-top", kBox, "#a{height:10px;margin-top:@}", GEOMETRY},
    {"margin-block-start", kBox, "#a{height:10px;margin-block-start:@}", GEOMETRY},
    {"margin-bottom", kBox, "#a{height:10px;margin-bottom:@}#c{height:10px}", GEOMETRY},
    {"margin-block-end", kBox, "#a{height:10px;margin-block-end:@}#c{height:10px}", GEOMETRY},
    {"padding-left", kBox, "#a{width:10px;height:10px;padding-left:@}", GEOMETRY},
    {"padding-inline-start", kBox, "#a{width:10px;height:10px;padding-inline-start:@}", GEOMETRY},
    {"padding-right", kBox, "#a{width:10px;height:10px;padding-right:@}", GEOMETRY},
    {"padding-inline-end", kBox, "#a{width:10px;height:10px;padding-inline-end:@}", GEOMETRY},
    {"padding-top", kBox, "#a{width:10px;height:10px;padding-top:@}", GEOMETRY},
    {"padding-block-start", kBox, "#a{width:10px;height:10px;padding-block-start:@}", GEOMETRY},
    {"padding-bottom", kBox, "#a{width:10px;height:10px;padding-bottom:@}", GEOMETRY},
    {"padding-block-end", kBox, "#a{width:10px;height:10px;padding-block-end:@}", GEOMETRY},
    {"border-left-width", kBox, "#a{width:10px;height:10px;border-left-style:solid;border-left-width:@}", GEOMETRY},
    {"border-inline-start-width", kBox, "#a{width:10px;height:10px;border-left-style:solid;border-inline-start-width:@}",
        GEOMETRY},
    {"border-right-width", kBox, "#a{width:10px;height:10px;border-right-style:solid;border-right-width:@}", GEOMETRY},
    {"border-inline-end-width", kBox, "#a{width:10px;height:10px;border-right-style:solid;border-inline-end-width:@}",
        GEOMETRY},
    {"border-top-width", kBox, "#a{width:10px;height:10px;border-top-style:solid;border-top-width:@}", GEOMETRY},
    {"border-block-start-width", kBox, "#a{width:10px;height:10px;border-top-style:solid;border-block-start-width:@}",
        GEOMETRY},
    {"border-bottom-width", kBox, "#a{width:10px;height:10px;border-bottom-style:solid;border-bottom-width:@}", GEOMETRY},
    {"border-block-end-width", kBox, "#a{width:10px;height:10px;border-bottom-style:solid;border-block-end-width:@}",
        GEOMETRY},
    {"border-top-left-radius", kScroll, "#a{width:100px;height:10px;overflow:clip;border-top-left-radius:@}", NOTHING},
    {"border-top-right-radius", kScroll, "#a{width:100px;height:10px;overflow:clip;border-top-right-radius:@}", NOTHING},
    {"border-bottom-left-radius", kScroll, "#a{width:100px;height:10px;overflow:clip;border-bottom-left-radius:@}", NOTHING},
    {"border-bottom-right-radius", kScroll, "#a{width:100px;height:10px;overflow:clip;border-bottom-right-radius:@}",
        NOTHING},
    {"border-start-start-radius", kScroll, "#a{width:100px;height:10px;overflow:clip;border-start-start-radius:@}", NOTHING},
    {"border-start-end-radius", kScroll, "#a{width:100px;height:10px;overflow:clip;border-start-end-radius:@}", NOTHING},
    {"border-end-start-radius", kScroll, "#a{width:100px;height:10px;overflow:clip;border-end-start-radius:@}", NOTHING},
    {"border-end-end-radius", kScroll, "#a{width:100px;height:10px;overflow:clip;border-end-end-radius:@}", NOTHING},
    {"clip", kBox, "#a{position:absolute;width:10px;height:10px;clip:rect(0px,@,10px,0px)}", CLIPPED},
    {"contain-intrinsic-width", kBox, "#a{contain:size;width:max-content;height:10px;contain-intrinsic-width:@}", GEOMETRY},
    {"contain-intrinsic-inline-size", kBox,
        "#a{contain:size;width:max-content;height:10px;contain-intrinsic-inline-size:@}", GEOMETRY},
    {"contain-intrinsic-height", kBox, "#a{contain:size;width:10px;contain-intrinsic-height:@}", GEOMETRY},
    {"contain-intrinsic-block-size", kBox, "#a{contain:size;width:10px;contain-intrinsic-block-size:@}", GEOMETRY},
    {"font-size", kText, "#a{font-size:@;line-height:normal}", GEOMETRY},
    {"line-height", kText, "#a{line-height:@}", GEOMETRY},
    {"line-height-step", kText, "#a{line-height-step:@}", GEOMETRY},
    {"block-step-size", kBox, "#a{width:10px;height:10px;block-step-size:@}", GEOMETRY},
    {"letter-spacing", kText, "#a{letter-spacing:@}", GEOMETRY},
    {"word-spacing", kText, "#a{width:max-content;word-spacing:@}", GEOMETRY},
    {"text-indent", kText, "#a{text-indent:@}", GEOMETRY},
    {"baseline-shift", kText, "#s{vertical-align:@}", GEOMETRY},
    {"tab-size", "<div id=a><span id=s>&#9;X</span></div><div id=c></div>", "#a{white-space:pre;tab-size:@}", GEOMETRY},
    {"line-padding", kText, "#a{line-padding:@}", GEOMETRY},
    {"hyphenate-limit-zone", kText, "#a{width:100px;hyphenate-limit-zone:@}", NOTHING},
    {"initial-letter-wrap", "<div id=a>XXXX XXXX XXXX</div><div id=c></div>",
        "#a{width:600px}#a::first-letter{initial-letter:2;initial-letter-wrap:@}", NOTHING},
    {"object-view-box", kBox, "#a{width:10px;height:10px;object-view-box:inset(0px @ 0px 0px)}", NOTHING},
    {"overflow-clip-margin-top", kScroll, "#a{width:10px;height:10px;overflow:clip;overflow-clip-margin-top:@}#b{height:900px}",
        GEOMETRY},
    {"overflow-clip-margin-block-start", kScroll,
        "#a{width:10px;height:10px;overflow:clip;overflow-clip-margin-block-start:@}#b{height:900px;margin-top:-900px}",
        GEOMETRY},
    {"overflow-clip-margin-bottom", kScroll,
        "#a{width:10px;height:10px;overflow:clip;overflow-clip-margin-bottom:@}#b{height:5000px}", GEOMETRY},
    {"overflow-clip-margin-block-end", kScroll,
        "#a{width:10px;height:10px;overflow:clip;overflow-clip-margin-block-end:@}#b{height:5000px}", GEOMETRY},
    {"overflow-clip-margin-right", kScroll,
        "#a{width:10px;height:10px;overflow:clip;overflow-clip-margin-right:@}#b{width:5000px;height:5px}", GEOMETRY},
    {"overflow-clip-margin-inline-end", kScroll,
        "#a{width:10px;height:10px;overflow:clip;overflow-clip-margin-inline-end:@}#b{width:5000px;height:5px}", GEOMETRY},
    {"overflow-clip-margin-left", kScroll,
        "#a{width:10px;height:10px;overflow:clip;overflow-clip-margin-left:@}#b{width:900px;height:5px;margin-left:-890px}",
        GEOMETRY},
    {"overflow-clip-margin-inline-start", kScroll,
        "#a{width:10px;height:10px;overflow:clip;overflow-clip-margin-inline-start:@}"
        "#b{width:900px;height:5px;margin-left:-890px}",
        GEOMETRY},
    {"translate", kBox, "#a{width:10px;height:10px;translate:@}", GEOMETRY},
    {"top", kBox, "#a{position:relative;width:10px;height:10px;top:@}", GEOMETRY},
    {"right", kBox, "#a{position:relative;width:10px;height:10px;right:@}", GEOMETRY},
    {"bottom", kBox, "#a{position:relative;width:10px;height:10px;bottom:@}", GEOMETRY},
    {"left", kBox, "#a{position:relative;width:10px;height:10px;left:@}", GEOMETRY},
    {"inset-block-start", kBox, "#a{position:relative;width:10px;height:10px;inset-block-start:@}", GEOMETRY},
    {"inset-block-end", kBox, "#a{position:relative;width:10px;height:10px;inset-block-end:@}", GEOMETRY},
    {"inset-inline-start", kBox, "#a{position:relative;width:10px;height:10px;inset-inline-start:@}", GEOMETRY},
    {"inset-inline-end", kBox, "#a{position:relative;width:10px;height:10px;inset-inline-end:@}", GEOMETRY},
    {"transform", kBox, "#a{width:10px;height:10px;transform:translateX(@)}", GEOMETRY},
    {"transform-origin", kBox, "#a{width:10px;height:10px;transform:rotate(90deg);transform-origin:@ 0px}", GEOMETRY},
    {"perspective", kScroll,
        "#a{width:10px;height:10px;perspective:@}#b{width:10px;height:10px;transform:translateZ(5px)}", GEOMETRY},
    {"perspective-origin", kScroll,
        "#a{width:10px;height:10px;perspective:100px;perspective-origin:@ 0px}#b{width:10px;height:10px;transform:translateZ(50px)}",
        GEOMETRY},
    {"offset-distance", kBox, "#a{width:10px;height:10px;offset-path:ray(90deg);offset-distance:@}", GEOMETRY},
    {"offset-position", kBox, "#a{width:10px;height:10px;offset-path:ray(90deg);offset-position:@ 0px}", GEOMETRY},
    {"offset-anchor", kBox, "#a{width:10px;height:10px;offset-path:ray(90deg);offset-anchor:@ 0px}", GEOMETRY},
    {"scroll-padding-top", kView,
        "@keyframes a{from{opacity:0}to{opacity:1}} #s{position:relative;overflow:hidden;width:100px;height:100px;scroll-padding-top:@} #t{position:absolute;left:200px;top:200px;width:100px;height:100px;animation:a linear both;animation-timeline:view()} #f{position:absolute;left:500px;top:500px;width:1px;height:1px}",
        TIMELINE_AT_50},
    {"scroll-padding-block-start", kView,
        "@keyframes a{from{opacity:0}to{opacity:1}} #s{position:relative;overflow:hidden;width:100px;height:100px;scroll-padding-block-start:@} #t{position:absolute;left:200px;top:200px;width:100px;height:100px;animation:a linear both;animation-timeline:view()} #f{position:absolute;left:500px;top:500px;width:1px;height:1px}",
        TIMELINE_AT_50},
    {"scroll-padding-left", kView,
        "@keyframes a{from{opacity:0}to{opacity:1}} #s{position:relative;overflow:hidden;width:100px;height:100px;scroll-padding-left:@} #t{position:absolute;left:200px;top:200px;width:100px;height:100px;animation:a linear both;animation-timeline:view(inline)} #f{position:absolute;left:500px;top:500px;width:1px;height:1px}",
        TIMELINE_AT_50},
    {"scroll-padding-inline-start", kView,
        "@keyframes a{from{opacity:0}to{opacity:1}} #s{position:relative;overflow:hidden;width:100px;height:100px;scroll-padding-inline-start:@} #t{position:absolute;left:200px;top:200px;width:100px;height:100px;animation:a linear both;animation-timeline:view(inline)} #f{position:absolute;left:500px;top:500px;width:1px;height:1px}",
        TIMELINE_AT_50},
    {"scroll-padding-bottom", kView,
        "@keyframes a{from{opacity:0}to{opacity:1}} #s{position:relative;overflow:hidden;width:100px;height:100px;scroll-padding-bottom:@} #t{position:absolute;left:200px;top:200px;width:100px;height:100px;animation:a linear both;animation-timeline:view()} #f{position:absolute;left:500px;top:500px;width:1px;height:1px}",
        TIMELINE_AT_350},
    {"scroll-padding-block-end", kView,
        "@keyframes a{from{opacity:0}to{opacity:1}} #s{position:relative;overflow:hidden;width:100px;height:100px;scroll-padding-block-end:@} #t{position:absolute;left:200px;top:200px;width:100px;height:100px;animation:a linear both;animation-timeline:view()} #f{position:absolute;left:500px;top:500px;width:1px;height:1px}",
        TIMELINE_AT_350},
    {"scroll-padding-right", kView,
        "@keyframes a{from{opacity:0}to{opacity:1}} #s{position:relative;overflow:hidden;width:100px;height:100px;scroll-padding-right:@} #t{position:absolute;left:200px;top:200px;width:100px;height:100px;animation:a linear both;animation-timeline:view(inline)} #f{position:absolute;left:500px;top:500px;width:1px;height:1px}",
        TIMELINE_AT_350},
    {"scroll-padding-inline-end", kView,
        "@keyframes a{from{opacity:0}to{opacity:1}} #s{position:relative;overflow:hidden;width:100px;height:100px;scroll-padding-inline-end:@} #t{position:absolute;left:200px;top:200px;width:100px;height:100px;animation:a linear both;animation-timeline:view(inline)} #f{position:absolute;left:500px;top:500px;width:1px;height:1px}",
        TIMELINE_AT_350},
    {"shape-outside", "<div id=a></div><span id=s>X</span><div id=c></div>",
        "#a{float:left;width:5000px;height:10px;shape-outside:inset(0px @ 0px 0px)}", GEOMETRY},
    {"shape-margin", "<div id=a></div><span id=s>X</span><div id=c></div>",
        "#a{float:left;width:10px;height:10px;margin-right:5000px;shape-outside:border-box;shape-margin:@}", GEOMETRY},
    // What is left of the shape has room for the text inside the range, and none past it: the text is then below the box.
    {"shape-inside", kText, "#a{width:5000px;height:200px;shape-inside:inset(0px 0px 0px @)}", GEOMETRY},
    {"shape-padding", kText, "#a{width:5000px;height:2500px;shape-inside:inset(0px);shape-padding:@}", GEOMETRY},
    {"view-timeline-inset", kView,
        "@keyframes a{from{opacity:0}to{opacity:1}} #s{position:relative;overflow:hidden;width:100px;height:100px} "
        "#t{position:absolute;top:200px;width:100px;height:100px;view-timeline:--x;view-timeline-inset:@;"
        "animation:a linear both;animation-timeline:--x} #f{position:absolute;top:500px;width:1px;height:1px}",
        TIMELINE_AT_50},
    {"scroll-margin-top", kMarked,
        "#s{position:relative;overflow:hidden;width:100px;height:100px;scroll-marker-group:after;writing-mode:horizontal-tb} #far{position:absolute;top:0;width:5000px;height:5000px} #t,#u{position:absolute;width:10px;height:10px} #u{top:100px} #t{top:1500px;scroll-margin-top:@} #t::scroll-marker,#u::scroll-marker{content:'m'} #t::scroll-marker:target-current{z-index:2}",
        MARKER},
    {"scroll-margin-right", kMarked,
        "#s{position:relative;overflow:hidden;width:100px;height:100px;scroll-marker-group:after;writing-mode:vertical-rl} #far{position:absolute;right:0;width:5000px;height:5000px} #t,#u{position:absolute;width:10px;height:10px} #u{right:100px} #t{right:1500px;scroll-margin-right:@} #t::scroll-marker,#u::scroll-marker{content:'m'} #t::scroll-marker:target-current{z-index:2}",
        MARKER},
    {"scroll-margin-left", kMarked,
        "#s{position:relative;overflow:hidden;width:100px;height:100px;scroll-marker-group:after;writing-mode:vertical-lr} #far{position:absolute;left:0;width:5000px;height:5000px} #t,#u{position:absolute;width:10px;height:10px} #u{left:100px} #t{left:1500px;scroll-margin-left:@} #t::scroll-marker,#u::scroll-marker{content:'m'} #t::scroll-marker:target-current{z-index:2}",
        MARKER},
    {"scroll-margin-bottom", kMarked,
        "#s{position:relative;overflow:hidden;width:100px;height:100px;scroll-marker-group:after;writing-mode:vertical-lr;direction:rtl} #far{position:absolute;bottom:0;width:5000px;height:5000px} #t,#u{position:absolute;width:10px;height:10px} #u{bottom:100px} #t{bottom:1500px;scroll-margin-bottom:@} #t::scroll-marker,#u::scroll-marker{content:'m'} #t::scroll-marker:target-current{z-index:2}",
        MARKER},
    {"scroll-margin-block-start", kMarked,
        "#s{position:relative;overflow:hidden;width:100px;height:100px;scroll-marker-group:after;writing-mode:horizontal-tb} #far{position:absolute;top:0;width:5000px;height:5000px} #t,#u{position:absolute;width:10px;height:10px} #u{top:100px} #t{top:1500px;scroll-margin-block-start:@} #t::scroll-marker,#u::scroll-marker{content:'m'} #t::scroll-marker:target-current{z-index:2}",
        MARKER},
    {"scroll-margin-block-end", kMarked,
        "#s{position:relative;overflow:hidden;width:100px;height:100px;scroll-marker-group:after;writing-mode:vertical-rl} #far{position:absolute;right:0;width:5000px;height:5000px} #t,#u{position:absolute;width:10px;height:10px} #u{right:100px} #t{right:1500px;writing-mode:vertical-lr;scroll-margin-block-end:@} #t::scroll-marker,#u::scroll-marker{content:'m'} #t::scroll-marker:target-current{z-index:2}",
        MARKER},
    {"scroll-margin-inline-start", kMarked,
        "#s{position:relative;overflow:hidden;width:100px;height:100px;scroll-marker-group:after;writing-mode:vertical-lr} #far{position:absolute;left:0;width:5000px;height:5000px} #t,#u{position:absolute;width:10px;height:10px} #u{left:100px} #t{left:1500px;writing-mode:horizontal-tb;direction:ltr;scroll-margin-inline-start:@} #t::scroll-marker,#u::scroll-marker{content:'m'} #t::scroll-marker:target-current{z-index:2}",
        MARKER},
    {"scroll-margin-inline-end", kMarked,
        "#s{position:relative;overflow:hidden;width:100px;height:100px;scroll-marker-group:after;writing-mode:vertical-rl} #far{position:absolute;right:0;width:5000px;height:5000px} #t,#u{position:absolute;width:10px;height:10px} #u{right:100px} #t{right:1500px;writing-mode:horizontal-tb;direction:ltr;scroll-margin-inline-end:@} #t::scroll-marker,#u::scroll-marker{content:'m'} #t::scroll-marker:target-current{z-index:2}",
        MARKER},
};

const char * const kMax = "33554431.984375px";
const char * const kPast[] = {"40000000px", "1e30px", "calc(infinity * 1px)"};
const char * const kInside = "1000px";

// The layout of a case with a value: each fragment's geometry and transform, in preorder, and whether any says it was
// clamped.
struct Outcome {
  std::vector<double> boxes;
  bool clamped = false;
  GLAY_Result result = GLAY_OK;
  std::string error;
};

Outcome lay(const Case & k, const char * value);

// The progress of the case's timeline with the value, as the opacity its animation gives.
Outcome measure(const Case & k, const char * value) {
  std::string sheet = k.sheet;
  sheet.replace(sheet.find('@', sheet.find("#s{")), 1, value);
  Doc d(k.body, sheet);
  d.lay();
  double at = k.shows == TIMELINE_AT_50 ? 50 : 350;
  d.scrolls.block[d.page.el("#s")] = at;
  d.scrolls.inline_[d.page.el("#s")] = at;
  glay_cssom_scrolled(d.cssom.c);
  Outcome o;
  o.boxes.push_back(std::stod(d.read("#t", "opacity")));
  return o;
}

// An element interface that answers layout's scroll states (markup_tree.h, "Scroll state").
struct Stated {
  Page * page = nullptr;
  GMARK_CSS_Markup_Options options{};
  static uint64_t state(void * user, const GMARK_Tree_Node * element) {
    Page * p = static_cast<Stated *>(user)->page;
    return p ? glay_markup_tree_state(p->adapter, element) : 0;
  }
  static uint64_t pseudo(void * user, const GMARK_Tree_Node * element, const GMARK_CSS_Selector_List * list, size_t links) {
    Page * p = static_cast<Stated *>(user)->page;
    return p ? glay_markup_tree_pseudo_state(p->adapter, element, list, links) : 0;
  }
  Stated() {
    options.user = this;
    options.state = &state;
    options.pseudo_state = &pseudo;
  }
};

// Where the caller has the case's container, in device px along both axes.
struct ScrolledTo {
  const GMARK_Tree_Node * node = nullptr;
  GLAY_ViewSource source{};
  static bool state(void * user, const void * container, int, GLAY_ScrollState * out) {
    if (container != static_cast<ScrolledTo *>(user)->node) {
      return false;
    }
    bool clamped = false;
    (void)glay_unit_from_px(2000, &out->inline_offset, &clamped);
    (void)glay_unit_from_px(2000, &out->block_offset, &clamped);
    return true;
  }
  ScrolledTo() {
    source.size = sizeof source;
    source.user = this;
    source.state = &state;
  }
};

// Whether the marker of the case's target is the current one with the value.
Outcome marked(const Case & k, const char * value) {
  std::string sheet = k.sheet;
  sheet.replace(sheet.find('@'), 1, value);
  Stated host;
  Page p(k.body, sheet, false, false, nullptr, &host.options);
  host.page = &p;
  Context cx(p);
  ScrolledTo at;
  at.node = p.el("#s");
  GLAY_Environment env = viewport();
  env.view = &at.source;
  GLAY_LayoutResult * res = nullptr;
  GLAY_Error e{};
  Outcome o;
  o.result = glay_context_layout(cx.c, &env, &res, &e);
  if (o.result != GLAY_OK) {
    o.error = std::string(e.message) + " (" + (e.field ? e.field : "") + ")";
    return o;
  }
  glay_layout_result_unref(res);
  GMARK_CSS_Computed_Style * s = nullptr;
  EXPECT_EQ(gmark_cssom_document_computed_style(p.doc, gmark_css_markup_handle(p.el("#t")), "::scroll-marker", 15, &s),
      GMARK_CSS_OK);
  const GMARK_CSS_Value * v = s ? gmark_css_computed_root(s, gmark_css_registry_find_property(registry(), "z-index", 7)) : nullptr;
  char * text = nullptr;
  size_t n = 0;
  if (v && gmark_css_serialize_value_buffer(v, nullptr, &text, &n) == GMARK_CSS_OK) {
    o.boxes.push_back(std::string(text, n) == "2");
    gmark_css_serialize_buffer_free(nullptr, text);
  }
  gmark_css_computed_free(s);
  EXPECT_EQ(o.boxes.size(), 1u) << "the marker has no z-index";
  return o;
}

Outcome lay(const Case & k, const char * value) {
  if (k.shows == MARKER) {
    return marked(k, value);
  }
  if (k.shows == TIMELINE_AT_50 || k.shows == TIMELINE_AT_350) {
    return measure(k, value);
  }
  std::string sheet = k.sheet;
  for (size_t at; (at = sheet.find('@')) != std::string::npos;) {
    sheet.replace(at, 1, value);
  }
  // 125px text: layout-inline's grid holds the range's end at that size (design.md §12).
  Page p(k.body, "body{font:125px/1 Ahem}" + sheet);
  Context cx(p, false);
  GLAY_Environment env = viewport();
  GLAY_LayoutResult * res = nullptr;
  GLAY_Page page{};
  GLAY_Error e{};
  Outcome o;
  if (k.shows == PAGED) {
    GLAY_PageInput in{};
    in.size = sizeof in;
    page.size = sizeof page;
    in.number = 1;
    in.width = U(1000);
    in.height = U(5000);
    o.result = glay_context_layout_page(cx.c, &in, &env, &page, &e);
  } else {
    o.result = glay_context_layout(cx.c, &env, &res, &e);
  }
  if (o.result != GLAY_OK) {
    o.error = std::string(e.message) + " (" + (e.field ? e.field : "") + ")";
    return o;
  }
  for (const std::string & f : cx.refused.features) {
    ADD_FAILURE() << k.property << ": " << f << " is refused, so the case does not reach the property";
  }
  std::vector<const GLAY_Fragment *> todo(1, glay_layout_result_fragment(k.shows == PAGED ? page.result : res));
  while (!todo.empty()) {
    const GLAY_Fragment * f = todo.back();
    todo.pop_back();
    o.clamped = o.clamped || glay_fragment_clamped(f);
    GLAY_LogicalSize s = glay_fragment_size(f);
    GLAY_LogicalRect v = glay_fragment_overflow(f);
    for (GLAY_Unit u : {s.inline_size, s.block_size, v.offset.inline_offset, v.offset.block_offset, v.size.inline_size,
             v.size.block_size}) {
      o.boxes.push_back(glay_unit_to_px(u));
    }
    const GLAY_FragmentTransform * t = glay_fragment_transform(f);
    for (int i = 0; t && i < 16; i++) {
      o.boxes.push_back(t->m[i]);
    }
    for (size_t i = glay_fragment_child_count(f); i-- > 0;) {
      GLAY_LogicalOffset at = glay_fragment_child_offset(f, i);
      o.boxes.push_back(glay_unit_to_px(at.inline_offset));
      o.boxes.push_back(glay_unit_to_px(at.block_offset));
      todo.push_back(glay_fragment_child(f, i));
    }
  }
  EXPECT_EQ(glay_layout_result_clamped(k.shows == PAGED ? page.result : res), o.clamped) << "the result's flag is not the fragments'";
  if (k.shows == CLIPPED) {
    GLAY_PaintList * list = nullptr;
    o.result = glay_context_paint_list(cx.c, res, &list, &e);
    if (o.result != GLAY_OK) {
      o.error = std::string(e.message) + " (" + (e.field ? e.field : "") + ")";
    }
    for (size_t i = 0; list && i < glay_paint_list_node_count(list); i++) {
      const GLAY_PaintNode * n = glay_paint_list_node(list, i);
      if (n->kind == GLAY_PAINT_NODE_CLIP_RECT) {
        for (GLAY_Unit u : {n->rect.x, n->rect.y, n->rect.width, n->rect.height}) {
          o.boxes.push_back(glay_unit_to_px(u));
        }
      }
    }
    glay_paint_list_destroy(list);
  }
  glay_layout_result_unref(res);
  if (k.shows == PAGED) {
    glay_page_release(&page);
  }
  return o;
}

} // namespace

TEST(Ledger, EveryPropertyThatSaturatesHasACase) {
  std::set<std::string> have;
  for (const Case & k : kCases) {
    have.insert(k.property);
  }
  size_t wanted = 0;
  for (size_t i = 0; i < glay_property_ledger_count(); i++) {
    const GLAY_PropertyEntry * p = glay_property_ledger_at(i);
    if (p->saturation == GLAY_SATURATION_SATURATE && !p->alias_of) {
      wanted++;
      EXPECT_TRUE(have.count(p->name)) << p->name << " saturates and has no case here";
    }
  }
  EXPECT_GT(wanted, 60u) << "the ledger was not read";
}

TEST(Saturation, EachSideOfEachPropertysRange) {
  for (const Case & k : kCases) {
    SCOPED_TRACE(k.property);
    Outcome inside = lay(k, kInside);
    Outcome end = lay(k, kMax);
    ASSERT_EQ(inside.result, GLAY_OK) << inside.error;
    ASSERT_EQ(end.result, GLAY_OK) << end.error;
    EXPECT_FALSE(inside.clamped) << "a value inside the range is flagged";
    if (k.shows != NOTHING) {
      EXPECT_NE(inside.boxes, end.boxes) << "the case does not show the property's value";
    }
    for (const char * past : kPast) {
      SCOPED_TRACE(past);
      Outcome o = lay(k, past);
      ASSERT_EQ(o.result, GLAY_OK) << o.error;
      EXPECT_EQ(o.boxes, end.boxes) << "not the layout of the range's end";
      if (k.shows == GEOMETRY || k.shows == PAGED) {
        EXPECT_TRUE(o.clamped) << "nothing says the value was clamped";
      }
    }
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
