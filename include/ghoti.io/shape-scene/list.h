/*
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * Copyright (C) 2026 Corey Pennycuff
 *
 * This file is part of Ghoti.io Shape Scene.
 *
 * Ghoti.io Shape Scene is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Lesser General Public License version 3 as
 * published by the Free Software Foundation.
 *
 * Ghoti.io Shape Scene is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
 * or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser General Public
 * License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/**
 * @file list.h
 *
 * The list: a transient, arena-backed sequence of draw items over interned
 * resources, owned and freed in one call by its maker (AD-27, CAP-16).  The
 * record calls are the immediate-mode path: no IDs, no versions, no scene
 * (AD-1, AD-9).  A sink consumes only a closed list and the resources it
 * names.
 *
 * ### Items
 *
 * | Kind | Resource | Map | Fill rule | Paint | Other |
 * | --- | --- | --- | --- | --- | --- |
 * | ::GSHSCENE_ITEM_FILL | path or glyph run | placement | yes | yes | antialias, layer, depth |
 * | ::GSHSCENE_ITEM_CLIP_PUSH | path or glyph run | placement | yes | | layer, depth |
 * | ::GSHSCENE_ITEM_CLIP_POP | | | | | |
 * | ::GSHSCENE_ITEM_GROUP_PUSH | | | | | opacity, blend space, composite, ordering, isolation, knockout, soft mask, layer, depth |
 * | ::GSHSCENE_ITEM_GROUP_POP | | | | | |
 * | ::GSHSCENE_ITEM_INSTANCE | picture | placement | | | layer, depth |
 * | ::GSHSCENE_ITEM_STROKE | path or glyph run (the centerline) | placement | | yes | style, antialias, layer, depth |
 * | ::GSHSCENE_ITEM_PLACEHOLDER | | placement | | | source, code, approximated, box, layer, depth |
 * | ::GSHSCENE_ITEM_PROJECTIVE | picture | homography | | | window, polygon, filters, layer, depth |
 *
 * The **map** places the resource's own coordinates (the model space of its
 * path) in the space of the list; the sink composes the maps of the enclosing
 * instances and the target's last (AD-24, `gshgeom_map_compose_chain`).  A
 * **clip push** intersects the region with the clip in force until its pop; a
 * **group push** composites what follows, until its pop, as a unit (N8); both
 * nest, and an **instance** draws the items of a picture under its map, in order,
 * as if the picture's items stood in the list at that place (a picture's own
 * pushes are balanced, so it leaves the clip and group stacks as it found them).
 * A **stroke** draws the region its centerline covers under its style (a stroke
 * style resource, stroke.h, SK1 to SK14) with its paint, as a fill draws its
 * shape (SK5).
 * A **placeholder** (PH1) is a unit that draws nothing: a front end's record that it could not express a construct,
 * with the front end's registered source and code (report.h) and the box of what it could not express; every sink
 * reports it (PH3 to PH6) and none draws it.
 * `layer` is the declared layer of AD-10, an `int32`, and `depth` its declared
 * distance from the viewer, a finite `double` (`-0` is stored as `+0`); they
 * order units in a group that says so (N11).
 *
 * Each field that does not apply to an item's kind is zero (the identity for a
 * map), so an item has one spelling.
 *
 * ### What a list means (normative; the whole text is in documentation/design.md)
 *
 * All of it in real arithmetic, with no rounding or clamping unless said (a
 * sink's precision is its own; N1's saturation, paint.h, is said).  Values are premultiplied, in a **layer** in a
 * blend space.  **N4**: an operator maps source `S = (Cs, As)` and backdrop
 * `D = (Cd, Ad)` to `(Fa Cs + Fb Cd, Fa As + Fb Ad)` with `(Fa, Fb)` of
 * `CLEAR (0, 0)`, `SRC (1, 0)`, `DEST (0, 1)`, `SRC_OVER (1, 1-As)`,
 * `DEST_OVER (1-Ad, 1)`, `SRC_IN (Ad, 0)`, `DEST_IN (0, As)`, `SRC_OUT (1-Ad, 0)`,
 * `DEST_OUT (0, 1-As)`, `SRC_ATOP (Ad, 1-As)`, `DEST_ATOP (1-Ad, As)`,
 * `XOR (1-Ad, 1-As)`, and `PLUS`: `min(1, Cs + Cd)` per channel and
 * `min(1, As + Ad)`.  **B1 to B14**: a blend mode `X` (values 13 to 27) is
 * `op_X(S, D) = (cs (1 - Ad) + cd (1 - As) + As Ad sat(B_X(Cb, Cs)), As + Ad (1 - As))`
 * with `Cs`, `Cb` the un-premultiplied colors and `B_X` W3C's mixing function applied literally to every real value
 * (documentation/design.md has B1 to B14).  **T1 to T7**: a group may be non-isolated or knockout and may name a soft
 * mask (PDF's transparency groups, with shape and opacity kept apart); N5 to N9 below are the isolated, non-knockout
 * case exactly, and every sink refuses the others until it composites them (documentation/design.md has T1 to T7).
 * **N5**: `apply(D, S, m, op) = sat((1 - m) D + m op(S, D))`
 * for a coverage `m`, saturated at `2^64` (N1).  **N6**: the list's root layer is the target (its blend space is
 * the target's); a group's layer starts at `(0, 0, 0, 0)` in its own blend space
 * (its `blend_space`, or its enclosing group's if zero).  **N7**: a fill is
 * `apply(L, S, k * c, SRC_OVER)` where `S` is the paint's color converted to the
 * layer's space and premultiplied, `k` the coverage of the shape and `c` the
 * product of the clips in force.  **N8**: at a group's pop, `S` is
 * `opacity * convert(G)` and the result is `apply(P, S, m, composite)` with `m`
 * the product of the clips that were in force in the enclosing group at the push.
 * **N9**: the clips in force are those pushed and not popped within the same
 * group (the root counts as one); a group push does not take them into its own
 * layer.  **N10**: a ::GSHSCENE_PAINT_FOREGROUND fill uses the list's foreground
 * (::gshscene_list_set_foreground).  **N14**: a ::GSHSCENE_PAINT_PALETTE fill
 * uses an entry of the list's palette (::gshscene_list_set_palette), and one
 * whose entry is missing is refused.  **G1 to G13** (paint.h): a
 * ::GSHSCENE_PAINT_GRADIENT fill takes its color at each point from a gradient
 * resource.  **SK5**: a stroke is N7 with the region its centerline covers under its
 * style (stroke.h) in place of the shape.  **AA1 to AA6** (below): a fill or stroke may ask for coverage that is whole or
 * nothing, decided at each pixel's center.  **N11, N12**: the order is made by
 * ::gshscene_list_close, as below.
 *
 * ### Antialiasing of an item (AA1 to AA6)
 *
 * **AA1.**  A fill and a stroke carry an `antialias`, a ::GSHSCENE_Antialias, zero by default: ::GSHSCENE_ANTIALIAS_AREA, the
 * coverage `k` of N7 and SK5, the area of the shape inside the pixel.  ::GSHSCENE_ANTIALIAS_NONE and ::GSHSCENE_ANTIALIAS_NONE_TOP_LEFT ask for no antialiasing, the
 * rule below, and differ only in AA3's tie.  Every other item kind has it zero (a clip's edge is a sink's own, ::GSHSCENE_CAP_CLIP_AA), and a group has none: an
 * item says it of its own shape, so that a fill and a stroke of one path may differ and a group is not a second way to say it.
 * A fill painted with a gradient, an image, a pattern or a hatch takes it on the fill; the paint is then drawn through the
 * coverage the rule gives.  The items inside a pattern's tile or a mask's picture carry their own.
 *
 * **AA2 The rule.**  In device space (the target's pixels, with the unit of the sink's geometry, 1/64 of a pixel, so that every
 * coordinate below is an integer) the pixel `(x, y)` has the center `c = (64 x + 32, 64 y + 32)`.  The item's shape is a set of
 * directed contours (a fill's path, flattened; every glyph of a run; a stroke's expanded outline: the contours of the region
 * SK5 covers), each closed by its last point's line to its first, and their windings add.  For each contour edge from `p` to
 * `q`: it **straddles** `c` when exactly one of `p.y <= c.y` and `q.y <= c.y` holds; it then meets the line `y = c.y` at the
 * rational `x_e = p.x + (c.y - p.y)(q.x - p.x)/(q.y - p.y)`, and it **counts** when `x_e > c.x`, as `+1` when `q.y > p.y` and
 * `-1` otherwise.  The winding number `w(c)` is the sum of the counts.  `c` is inside when `w(c) != 0` under the nonzero rule and
 * when `w(c)` is odd under the even-odd rule; the coverage of the pixel is `k = 255/255` (the whole pixel) inside and `0`
 * outside.  The arithmetic is exact: nothing is rounded and no tolerance applies, so a sink that implements the rule
 * agrees with every other bit for bit.  A stroke whose style aligns its outline (stroke.h, SK5) decides each of the three
 * parts of SK5 by this rule and combines the three coverages as SK5 does, which on whole-or-nothing values is the set union of the
 * body with the aligned part met with the clip (or its complement).
 *
 * **AA3 Ties.**  The rule above is the same as asking whether the point `c + (e, e^2)` is inside, for an infinitely small `e > 0`
 * (to the right in `x` first, then below in `y`), which is why no center is ever on an edge, when the mode is
 * ::GSHSCENE_ANTIALIAS_NONE_TOP_LEFT: the **top-left rule**.  A center on a non-horizontal edge is inside when the interior is on
 * the right of that edge (a left edge) and outside when it is on the left (a right edge); a center on a horizontal edge is inside
 * when the interior is below it (a top edge; device y points down) and outside when it is above it (a bottom edge); a center at a
 * vertex is decided by the same point.  The mode ::GSHSCENE_ANTIALIAS_NONE decides the other way, by the point `c - (e, e^2)`
 * (to the left in `x` first, then above in `y`): the **bottom-right rule**, which is the rule of the renderers built on Skia (a
 * browser's `crispEdges`, resvg), where the top-left rule is Cairo's.  Neither is the standards' (SVG's `crispEdges` says nothing
 * about a tie); the default is the bottom-right so that an SVG meets the renderers it is compared with.  In the formulas above the
 * bottom-right rule counts a straddling edge when `p.y < c.y <= q.y` (or the reverse) and counts it when `x_e >= c.x`.  Under
 * either rule two shapes that share an edge neither overlap nor leave a gap at the centers on it, and a shape of whole pixels (a
 * rectangle with corners on the pixel grid) covers exactly its pixels.  The mode is a property of the item, so a list may hold both.
 *
 * **AA4 Then as any coverage.**  The coverage `k` of AA2 goes where an antialiased `k` goes, unchanged in kind: N7's product with
 * the clips in force, the paint, the opacity, the operator, the group's layer, a mask.  Nothing else about the item changes; a
 * stroke's width, caps, joins, dashes and alignment are the style's (stroke.h) and the expansion is as for any stroke.
 *
 * **AA5 What a sink says.**  A sink that draws an item as AA2 says has ::GSHSCENE_CAP_ANTIALIAS_NONE.  One that does not
 * draws it antialiased and the planning pass reports it `APPROXIMATED` with the reason `ANTIALIAS` (report.h); it is not a
 * refusal, so ::GSHSCENE_RENDER_STRICT does not fail it.
 *
 * **AA6 Spelling.**  The default is spelled by nothing: a list of items with the default is hashed, dumped and compared as it was
 * before the field existed.  The hash of an item whose `antialias` is not the default sets bit 7 of its kind byte and writes
 * the mode as a `u8` right after it; its dump line ends with ` aa=N`.
 *
 *
 * ### Tags (TG1 to TG4)
 *
 * **TG1.**  An item carries a `tag`, an opaque `uint32` of the caller's, 0 for untagged: which piece of the caller's own
 * structure it belongs to (a tagged document's structure element, say).  ::gshscene_list_set_tag gives it to any item but a pop,
 * and a scene node carries one (GSHSCENE_Node.tag) that its emitted items take.  The list gives a tag no meaning and no sink
 * draws differently for it.  **TG2.**  A tag is **not content**, as a run text is not (RT4): no hash, equality, dump or pixel
 * depends on it.  **TG3.**  It moves with its item through ::gshscene_list_close, a copy into another store
 * (::gshscene_store_copy_resource), a picture, and the member items of a clip union (which are the clip item's).  **TG4.**  A
 * picture keeps the tags of its items, and two lists that differ only in tags are two pictures: interning never merges them.
 * A scene's versions differ where a node's tag does.
 *
 * ### Order and ties (N11, N12)
 *
 * A **sequence** is the items directly inside the root, a group or a clip
 * block; its **units** are its fills, strokes, placeholders, instances, group blocks and clip blocks
 * (push to matching pop); a unit's key is the layer and depth of its first item.
 * The context of a sequence is the ordering of the group that encloses it (the
 * root's is flat; a clip block has the context of the sequence it is in):
 * **flat** paints in declared order; **overlay** by ascending layer, equal layers
 * in declared order; **depth** by descending depth (far first), equal depths
 * (exactly, as real numbers) broken by ascending layer and then by declared order
 * (a retained scene's emission breaks them by instance path).  ::gshscene_list_close puts the
 * list in paint order, rewriting the items, so a sink never sorts, and records
 * every pair of adjacent tied units as a ::GSHSCENE_Tie.  The ties are an
 * annotation for a report: they are in the dump and in neither the hash nor the
 * equality of a list.
 *
 * ### Lifetime
 *
 * The list holds one reference on each resource it names, and one on its
 * store.  ::gshscene_list_destroy releases them all and frees the arena in one
 * pass; ::gshscene_list_reset does the same and keeps the first chunk of the
 * arena, for a frame loop.  An item pointer from ::gshscene_list_item is valid
 * until the list is reset, destroyed or closed (a close may rewrite the items); a
 * list is used from one thread at a time, and a closed list is immutable and may
 * be read from many.
 *
 * ### The hash of a list (format 1)
 *
 * In the spelling of shape-geometry's hash.h: `u32` 1 (this format; 1 until
 * the suite's first release), `u32`
 * `0x5453494c`, the foreground (four `f64` and a space), `u64` the palette's
 * content hash (0 for none), `u64` the item count; then for each item a `u8`
 * kind (::GSHSCENE_Item_Kind, pinned) and:
 *
 * - **fill**: `u64` the resource's content hash, `u64` the map's hash
 *   (`gshgeom_map_hash`), `u8` the fill rule, the paint (`u8` kind, four `f64`, a
 *   space, `u32` entry, `u64` the gradient's content hash, 0 for another kind),
 *   `i32` layer, `f64` depth.
 * - **clip push**: `u64` resource hash, `u64` map hash, `u8` fill rule, `i32`
 *   layer, `f64` depth.
 * - **group push**: `f64` opacity, a space (the blend space), `u8` composite,
 *   `u32` ordering, `i32` layer, `f64` depth.  A group whose isolation, knockout
 *   or soft mask is not the default (T1) sets bit 7 of the composite byte and
 *   writes, right after it, `u8` flags (1 non-isolated, 2 knockout) and `u64`
 *   the soft mask's content hash (0 for none); a default group's spelling is
 *   the one above, so its hash is what it was before the fields existed.
 * - **instance**: `u64` resource hash, `u64` map hash, `i32` layer, `f64` depth.
 * - **stroke** (SK12): `u64` the centerline's content hash, `u64` the style's
 *   content hash, `u64` the map's hash, the paint as a fill spells it (`u8` kind,
 *   four `f64`, a space, `u32` entry, `u64` the gradient's content hash), `i32`
 *   layer, `f64` depth.
 * - **placeholder** (PH1): `u16` source, `u16` code, `u8` approximated, `u8` 1 if there is a box and then four `f64`
 *   (`x0 y0 x1 y1`), `u64` the map's hash, `i32` layer, `f64` depth.
 * - **clip pop**, **group pop**: nothing.
 *
 * An item whose `antialias` is not the default (AA6) sets bit 7 of its kind byte and writes `u8` the mode right after it,
 * before the fields above; every other item is spelled as above.
 *
 * A **space** is `u8` primaries, `u8` transfer, `f64` gamma.  Handles, ids, the
 * allocator and the ties are not part of it.
 *
 * A run text (resource.h, RT4) is not part of it either, nor of the list's equality or dump.
 *
 * ### The dump
 *
 * `gshscene.list 1 items=N ties=T fg=<r> <g> <b> <a> <space> palette=<hash> hash=<16 hex digits>`
 * (the palette's content hash, 0 for none) and one line per item:
 * `F res=<kind>:<hash> map=<hash> rule=N paint=N <r> <g> <b> <a> space=<space> entry=E resource=<hash> layer=N depth=<hex>`,
 * `C res=<kind>:<hash> map=<hash> rule=N layer=N depth=<hex>`, `c`,
 * `G opacity=<hex> blend=<space> composite=N order=N layer=N depth=<hex>` (with ` isolation=N knockout=N
 * mask=<hash>` after `order=N` when one of them is not the default, T1, then ` filter=<hash>` and, for a filter applied to the backdrop, ` fmode=1`, D-FL13), `g`,
 * `I res=<kind>:<hash> map=<hash> layer=N depth=<hex>`,
 * `K res=<kind>:<hash> style=<hash> map=<hash> paint=N <r> <g> <b> <a> space=<space> entry=E resource=<hash> layer=N depth=<hex>`
 * (a stroke; a fill and a stroke end with ` aa=N` when their `antialias` is not the default, AA6), `P source=N code=N approx=N box=<x0> <y0> <x1> <y1>|- map=<hash> layer=N depth=<hex>` (a placeholder; the
 * box's four numbers as 16 hexadecimal digits each), then one line per tie,
 * `T first=I second=J depth=<hex> reason=N`, with every `double` as the 16
 * hexadecimal digits of its bit pattern, every hash as 16 digits and a `<space>`
 * as `P:T:<gamma hex>` (primaries and transfer in decimal).
 */

#ifndef GHOTI_IO_GSHSCENE_LIST_H
#define GHOTI_IO_GSHSCENE_LIST_H

#include <ghoti.io/shape-scene/allocator.h>
#include <ghoti.io/shape-scene/core.h>
#include <ghoti.io/shape-scene/macros.h>
#include <ghoti.io/shape-scene/paint.h>
#include <ghoti.io/shape-scene/resource.h>
#include <ghoti.io/shape-scene/types.h>

#include <ghoti.io/shape-geometry/fill.h>
#include <ghoti.io/shape-geometry/map.h>

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief What an item is.  The values are pinned (they are hashed). */
typedef enum GSHSCENE_Item_Kind {
  GSHSCENE_ITEM_FILL = 1,       ///< Fill a resource under a map with a paint.
  GSHSCENE_ITEM_CLIP_PUSH = 2,  ///< Intersect the clip with a resource's region.
  GSHSCENE_ITEM_CLIP_POP = 3,   ///< End the innermost clip.
  GSHSCENE_ITEM_GROUP_PUSH = 4, ///< Begin an opacity group.
  GSHSCENE_ITEM_GROUP_POP = 5,  ///< End the innermost group and composite it.
  GSHSCENE_ITEM_INSTANCE = 6,   ///< Draw a picture under a map.
  GSHSCENE_ITEM_STROKE = 7,     ///< Stroke a centerline under a map with a style and a paint (stroke.h, SK4).
  GSHSCENE_ITEM_PLACEHOLDER = 8, ///< Draw nothing and say so: a front end's record of what it could not express (PH1).
  GSHSCENE_ITEM_PROJECTIVE = 9, ///< Draw a picture through a 3 by 3 homography onto a convex polygon (projective.h, PJ1).
  GSHSCENE_ITEM_KIND_COUNT      ///< Closes the enum.
} GSHSCENE_Item_Kind;

/**
 * @brief The ordering context of a group (AD-10, N11): how the units of the sequence inside it are painted.
 */
typedef enum GSHSCENE_Ordering {
  GSHSCENE_ORDER_FLAT = 0,    ///< Declared order; layers and depths are ignored.
  GSHSCENE_ORDER_DEPTH = 1,   ///< Descending depth (far first); ties by ascending layer, then instance path or declared order.
  GSHSCENE_ORDER_OVERLAY = 2, ///< Ascending layer; equal layers in declared order.
  GSHSCENE_ORDERING_COUNT     ///< Closes the enum.
} GSHSCENE_Ordering;

/**
 * @brief How a group's result is composited onto what it is drawn over (N4, B1).  The values are pinned (they are
 *   hashed).
 *
 * The twelve Porter-Duff operators and `PLUS` (N4), then the fifteen blend modes of W3C Compositing and Blending
 * Level 1 (B1 to B14), numbered as COLRv1's `CompositeMode` so that a COLRv1 lowering is the identity: the eleven
 * separable modes, then the four non-separable ones.  A blend mode is the mixing function `B(Cb, Cs)` on the
 * un-premultiplied colors, then source-over (B2); it is bounded (B3).  W3C's `normal` is ::GSHSCENE_COMPOSITE_SRC_OVER
 * exactly (B12) and has no value of its own.  A value at or past ::GSHSCENE_COMPOSITE_COUNT is ::GSHSCENE_ERR_INVALID.
 */
typedef enum GSHSCENE_Composite {
  GSHSCENE_COMPOSITE_SRC_OVER = 0,  ///< `(Fa, Fb) = (1, 1-As)`: the default, and what a fill is.
  GSHSCENE_COMPOSITE_CLEAR = 1,     ///< `(0, 0)`.
  GSHSCENE_COMPOSITE_SRC = 2,       ///< `(1, 0)`.
  GSHSCENE_COMPOSITE_DEST = 3,      ///< `(0, 1)`.
  GSHSCENE_COMPOSITE_DEST_OVER = 4, ///< `(1-Ad, 1)`.
  GSHSCENE_COMPOSITE_SRC_IN = 5,    ///< `(Ad, 0)`.
  GSHSCENE_COMPOSITE_DEST_IN = 6,   ///< `(0, As)`.
  GSHSCENE_COMPOSITE_SRC_OUT = 7,   ///< `(1-Ad, 0)`.
  GSHSCENE_COMPOSITE_DEST_OUT = 8,  ///< `(0, 1-As)`.
  GSHSCENE_COMPOSITE_SRC_ATOP = 9,  ///< `(Ad, 1-As)`.
  GSHSCENE_COMPOSITE_DEST_ATOP = 10,///< `(1-Ad, As)`.
  GSHSCENE_COMPOSITE_XOR = 11,      ///< `(1-Ad, 1-As)`.
  GSHSCENE_COMPOSITE_PLUS = 12,     ///< `min(1, Cs + Cd)` per channel, `min(1, As + Ad)`.
  GSHSCENE_COMPOSITE_SCREEN = 13,      ///< B7: `Cb + Cs - Cb Cs`.
  GSHSCENE_COMPOSITE_OVERLAY = 14,     ///< B7: hard-light with backdrop and source exchanged.
  GSHSCENE_COMPOSITE_DARKEN = 15,      ///< B7: `min(Cb, Cs)`.
  GSHSCENE_COMPOSITE_LIGHTEN = 16,     ///< B7: `max(Cb, Cs)`.
  GSHSCENE_COMPOSITE_COLOR_DODGE = 17, ///< B7: `0` if `Cb = 0`, else `1` if `Cs = 1`, else `min(1, Cb / (1 - Cs))`.
  GSHSCENE_COMPOSITE_COLOR_BURN = 18,  ///< B7: `1` if `Cb = 1`, else `0` if `Cs = 0`, else `1 - min(1, (1 - Cb) / Cs)`.
  GSHSCENE_COMPOSITE_HARD_LIGHT = 19,  ///< B7: multiply by `2 Cs` up to `Cs = 1/2`, else screen by `2 Cs - 1`.
  GSHSCENE_COMPOSITE_SOFT_LIGHT = 20,  ///< B7: W3C's soft-light, its root taken only where `Cb > 1/4`.
  GSHSCENE_COMPOSITE_DIFFERENCE = 21,  ///< B7: `|Cb - Cs|`.
  GSHSCENE_COMPOSITE_EXCLUSION = 22,   ///< B7: `Cb + Cs - 2 Cb Cs`.
  GSHSCENE_COMPOSITE_MULTIPLY = 23,    ///< B7: `Cb Cs` (COLRv1 numbers it last of the separable modes).
  GSHSCENE_COMPOSITE_HUE = 24,         ///< B8: `SetLum(SetSat(Cs, Sat(Cb)), Lum(Cb))`.
  GSHSCENE_COMPOSITE_SATURATION = 25,  ///< B8: `SetLum(SetSat(Cb, Sat(Cs)), Lum(Cb))`.
  GSHSCENE_COMPOSITE_COLOR = 26,       ///< B8: `SetLum(Cs, Lum(Cb))`.
  GSHSCENE_COMPOSITE_LUMINOSITY = 27,  ///< B8: `SetLum(Cb, Lum(Cs))`.
  GSHSCENE_COMPOSITE_COUNT             ///< Closes the enum.
} GSHSCENE_Composite;

/**
 * @brief Name an operator ("src-over", "clear", "src", "dest", "dest-over", "src-in", "dest-in", "src-out", "dest-out",
 *   "src-atop", "dest-atop", "xor", "plus"; a blend mode by W3C's name: "screen", "overlay", "darken", "lighten",
 *   "color-dodge", "color-burn", "hard-light", "soft-light", "difference", "exclusion", "multiply", "hue", "saturation",
 *   "color", "luminosity"), or "unknown composite".
 */
GSHSCENE_API const char * gshscene_composite_string(GSHSCENE_Composite op);

/**
 * @brief Whether the operator changes the backdrop where the source is empty (N4): `CLEAR`, `SRC`, `SRC_IN`,
 *   `DEST_IN`, `SRC_OUT` and `DEST_ATOP`.  0 for the rest (every blend mode is bounded, B3) and for a value outside
 *   the enum.
 */
GSHSCENE_API int gshscene_composite_is_unbounded(GSHSCENE_Composite op);

/**
 * @brief A group's isolation (T1, PDF's transparency groups).  The values are pinned (they are hashed).
 *
 * Zero is the default, so a zero-filled group is isolated: its layer starts at `(0, 0, 0, 0)` (N6).  A non-isolated
 * group's layer starts at the backdrop it is drawn over, and its result has that backdrop taken out (T4, T5).
 */
typedef enum GSHSCENE_Isolation {
  GSHSCENE_ISOLATION_ISOLATED = 0,     ///< The default: N5 to N9.
  GSHSCENE_ISOLATION_NON_ISOLATED = 1, ///< T4: the layer starts at the backdrop; refused by a sink without ::GSHSCENE_CAP_GROUP_NON_ISOLATED.
  GSHSCENE_ISOLATION_COUNT             ///< Closes the enum.
} GSHSCENE_Isolation;

/**
 * @brief How the coverage of a fill or a stroke is decided (AA1 to AA6).  The values are pinned (they are hashed).
 *
 * Zero is the default, so a zero-filled item is antialiased as it always was.  A value at or past
 * ::GSHSCENE_ANTIALIAS_COUNT is ::GSHSCENE_ERR_INVALID.
 */
typedef enum GSHSCENE_Antialias {
  GSHSCENE_ANTIALIAS_AREA = 0, ///< The default: the coverage is the area of the shape inside the pixel (N7, SK5).
  GSHSCENE_ANTIALIAS_NONE = 1, ///< AA2: the pixel is covered whole when its center is inside the shape, else not at all; a tie is the bottom-right rule (AA3).  A sink without ::GSHSCENE_CAP_ANTIALIAS_NONE is approximated, `ANTIALIAS` (AA5).
  GSHSCENE_ANTIALIAS_NONE_TOP_LEFT = 2, ///< AA2 as ::GSHSCENE_ANTIALIAS_NONE but a tie is the top-left rule (AA3).  A sink without ::GSHSCENE_CAP_ANTIALIAS_NONE_TOP_LEFT is approximated, `ANTIALIAS` (AA5).
  GSHSCENE_ANTIALIAS_COUNT     ///< Closes the enum.
} GSHSCENE_Antialias;

/**
 * @brief What a group's filter takes as its source (D-FL13, FL22).  The values are pinned (they are hashed).
 *
 * Zero is the default, so a zero-filled group filters its own content as it always did.  A value at or past
 * ::GSHSCENE_FILTER_MODE_COUNT is ::GSHSCENE_ERR_INVALID, and a nonzero value without a filter is too.
 */
typedef enum GSHSCENE_Filter_Mode {
  GSHSCENE_FILTER_MODE_OWN = 0,      ///< The default: the group's own content is the filter's source, and its result is what the group composites (FL9, FL20).
  GSHSCENE_FILTER_MODE_BACKDROP = 1, ///< FL22, `backdrop-filter`: the backdrop under the group is the source; the group's own content is drawn unfiltered over the result.  A sink without `GSHSCENE_FILTER_NATIVE_BACKDROP` refuses the group.
  GSHSCENE_FILTER_MODE_COUNT         ///< Closes the enum.
} GSHSCENE_Filter_Mode;

/** @brief The properties of a group. */
typedef struct GSHSCENE_Group {
  double opacity;                   ///< Finite, in `[0, 1]`: the group's result is scaled by it before it is composited.
  GSHSCENE_Color_Space blend_space; ///< The space the group composites in; zero inherits the enclosing group's (the root's is the target's).
  uint32_t ordering;                ///< A ::GSHSCENE_Ordering: the context of the sequence inside the group.
  uint32_t composite;               ///< A ::GSHSCENE_Composite: how the result is composited onto the enclosing layer.
  /** A ::GSHSCENE_Isolation: isolated (0, the default) or not (T1, T4). */
  uint32_t isolation;
  /** 0 (the default) or 1, a knockout group: each element composites with the group's initial backdrop (T1, T3). */
  uint32_t knockout;
  /**
   * The soft mask's slot (T1, T7, MK1): NULL (the default, none), or a mask resource of the list's store (mask.h), which
   * the list retains.  A sink that does not claim ::GSHSCENE_CAP_GROUP_SOFT_MASK refuses a group that names one.
   */
  const GSHSCENE_Resource * soft_mask;
  /**
   * The mask's placement (MK6): the map from the mask's space to the space of the group's items, so that one mask is one
   * handle however many places use it.  A zero-filled map (dimension 0) is the identity and is the only value a group with
   * no mask may have; it must be 2D and valid (::GSHSCENE_ERR_INVALID otherwise, ::GSHSCENE_ERR_UNSUPPORTED for a 3D one).
   * A group item reads it back as the identity (dimension 2) when it names a mask, and zero-filled when it does not.
   */
  GSHGEOM_Map soft_mask_map;
  /**
   * The filter's slot (D-FL1, FL1): NULL (the default, none), or a filter resource of the list's store (filter.h), which the list
   * retains.  The group's result is processed by it at the pop, before the soft mask, the opacity and the composite apply (FL20).
   * A filtered group is isolated and not knockout (::GSHSCENE_ERR_INVALID otherwise, FL9).  A sink that does not claim
   * ::GSHSCENE_CAP_GROUP_FILTER refuses a group that names one.  Its space is the group's user space (the items' space): no map is
   * carried.
   */
  const GSHSCENE_Resource * filter;
  /**
   * A ::GSHSCENE_Filter_Mode (D-FL13): what @p filter is applied to.  `OWN` (0, the default) is the group's own result.
   * `BACKDROP` (FL22) is the backdrop: at the group's push, the content of the enclosing context accumulated so far, clipped by the
   * clips in force, is filtered; the result replaces that content wherever the clips, the group's soft mask and its opacity weigh,
   * and the group's own content is then drawn and composited over it unfiltered.  Nonzero needs a filter, an isolated group and no
   * knockout (::GSHSCENE_ERR_INVALID otherwise, as for `OWN`).  A sink that does not claim ::GSHSCENE_FILTER_NATIVE_BACKDROP
   * refuses a backdrop group (`FILTER_PRIMITIVE`); one that claims it refuses (`FILTER_BACKDROP`) a backdrop group whose enclosing
   * group is non-isolated or knockout at the render, where the context is known (D-FL14).
   */
  uint32_t filter_mode;
} GSHSCENE_Group;

/**
 * @brief What a placeholder holds (PH1): the front end's own account of a construct it could not express.
 *
 * The source and the code are the front end's, registered in report.h (`GSHSCENE_PLACEHOLDER_SOURCE_*` and the codes of
 * each); the planning pass reports every placeholder with the pair in the entry's `second` (PH4).  The box is in the
 * item's own space (the placement map, as a fill's, takes it to the list's), for an application that draws its own
 * stand-in; the library draws nothing.
 */
typedef struct GSHSCENE_Placeholder {
  uint16_t source;       ///< The front end: nonzero, registered in report.h.
  uint16_t code;         ///< The front end's reason: nonzero.
  uint32_t approximated; ///< 0: nothing stands in for the construct (reported `REFUSED`); 1: the front end drew a stand-in after it (reported `APPROXIMATED`, PH3).
  uint32_t has_box;      ///< 0 or 1: whether @p box is the box of what could not be expressed.
  double box[4];         ///< `x0 y0 x1 y1`, finite and `x0 <= x1`, `y0 <= y1`; all zero without a box.
} GSHSCENE_Placeholder;

/**
 * @brief What a projective item holds (projective.h, PJ1): the placement of a picture by a homography onto a convex polygon.
 *
 * The picture is the item's `resource`.  The polygon is held by the list (its arena) and valid as long as the item is.
 */
typedef struct GSHSCENE_Projective {
  int32_t window[4];       ///< `x0 y0 x1 y1`, the texels of the picture's space that are drawn (PJ4); all zero for another kind.
  double h[9];             ///< The homography, row-major (PJ2); all zero for another kind.
  const double * polygon;  ///< `2 * vertex_count` doubles `x y` in the picture's space (PJ1); NULL for another kind.
  uint32_t vertex_count;   ///< 3 or more for a projective item, else 0.
  uint32_t magnify;        ///< A ::GSHSCENE_Image_Filter: the filter where the map stretches every direction (PJ6).
  uint32_t minify;         ///< A ::GSHSCENE_Image_Filter: the filter elsewhere (PJ6).
} GSHSCENE_Projective;

/** @brief One entry of a list, as read back. */
typedef struct GSHSCENE_Item {
  GSHSCENE_Item_Kind kind;           ///< Which item.
  const GSHSCENE_Resource * resource; ///< Fill, clip push, instance: the resource; stroke: the centerline (the list holds the reference); else NULL.
  GSHGEOM_Map map;                   ///< Fill, clip push, instance, stroke: the placement; else the 2D identity.
  GSHGEOM_Fill_Rule fill_rule;       ///< Fill, clip push: the rule; else nonzero.
  GSHSCENE_Paint paint;              ///< Fill, stroke: the paint; else solid transparent black.
  GSHSCENE_Group group;              ///< Group push: its properties; else zero.
  int32_t layer;                     ///< Fill, clip push, group push, instance, stroke: the declared layer; else 0.
  double depth;                      ///< The same items: the declared depth, finite; else 0.
  /** Stroke: the stroke style (stroke.h; the list holds the reference); else NULL.  A stroke's `resource` is its
   *  centerline, its `fill_rule` nonzero and its `group` zero. */
  const GSHSCENE_Resource * style;
  /** Fill, stroke: a ::GSHSCENE_Antialias, how its coverage is decided (AA1); else 0. */
  uint32_t antialias;
  /** Placeholder: its content (PH1), with the placement in @p map; else zero. */
  GSHSCENE_Placeholder placeholder;
  /** Projective: its content (PJ1), with the picture in @p resource and the identity in @p map; else zero. */
  GSHSCENE_Projective projective;
  /** Fill, stroke, clip push of a glyph run: the run text (resource.h, RT1 to RT6) ::gshscene_list_set_text gave it, held
   *  by the list; else NULL.  Not content: no hash, equality, dump or pixel depends on it. */
  const GSHSCENE_Resource * text;
  /** Every item but a pop: the caller's tag ::gshscene_list_set_tag gave it (TG1 to TG4); else 0, untagged. */
  uint32_t tag;
} GSHSCENE_Item;

/** @brief What resolved a tie.  The values are pinned (they are dumped). */
typedef enum GSHSCENE_Tie_Reason {
  GSHSCENE_TIE_LAYER = 1,    ///< The units' layers differ: the lower layer is painted first.
  GSHSCENE_TIE_PATH = 2,     ///< The layers are equal and the instance paths differ (a retained scene's emission).
  GSHSCENE_TIE_DECLARED = 3, ///< Nothing but declared order did (a recorded list has no instance paths).
  GSHSCENE_TIE_REASON_COUNT  ///< Closes the enum.
} GSHSCENE_Tie_Reason;

/** @brief A resolved depth tie: two adjacent units of a depth sequence with equal depths (N11). */
typedef struct GSHSCENE_Tie {
  size_t first;              ///< The index of the first item of the unit painted first, in the list as closed.
  size_t second;             ///< The index of the first item of the unit painted after it.
  double depth;              ///< The depth they share.
  GSHSCENE_Tie_Reason reason; ///< What broke the tie.
} GSHSCENE_Tie;

/**
 * @brief Make an empty, open list for @p store.
 *
 * @param alloc The allocator for the list's arena, or NULL for the default;
 *   copied.  The caller owns the list and everything it allocates.
 * @param limits The limits, or NULL for the defaults; copied.
 * @param store The store whose resources the list may name; the list holds a reference.
 * @param out The list; written only on success.  Free it with ::gshscene_list_destroy.
 * @return ::GSHSCENE_OK, ::GSHSCENE_ERR_INVALID (NULL) or ::GSHSCENE_ERR_OOM.
 */
GSHSCENE_API GSHSCENE_Result gshscene_list_create(const GSHSCENE_Allocator * alloc,
    const GSHSCENE_Limits * limits, GSHSCENE_Store * store, GSHSCENE_List ** out);

/** @brief Release every reference, free the arena in one pass and free the list.  NULL is ignored. */
GSHSCENE_API void gshscene_list_destroy(GSHSCENE_List * list);

/**
 * @brief Release every reference and make the list empty and open, keeping its first chunk.
 *
 * @return ::GSHSCENE_OK or ::GSHSCENE_ERR_INVALID (NULL).
 */
GSHSCENE_API GSHSCENE_Result gshscene_list_reset(GSHSCENE_List * list);

/**
 * @brief Record a fill.
 *
 * Every record call returns ::GSHSCENE_ERR_INVALID for a NULL list, a closed list or an
 * argument the item's rules forbid (including a resource of the wrong kind or of another store, an
 * invalid map, a fill rule outside the enum), ::GSHSCENE_ERR_UNSUPPORTED for a reserved
 * value, ::GSHSCENE_ERR_LIMIT when a limit would pass and ::GSHSCENE_ERR_OOM; and a failing call
 * leaves the list as it was and takes no reference.  A fill whose solid paint has a component past `2^16` in
 * magnitude is ::GSHSCENE_ERR_LIMIT (N1, paint.h), decided after every other argument's validity.
 *
 * @param list The list.
 * @param resource A path or glyph run of the list's store, or the plane (resource.h, PL1 to PL3: a fill of the plane
 *   covers every point the clips in force allow; its map is the paint's alone, must be 2D, and is
 *   ::GSHSCENE_ERR_UNSUPPORTED otherwise; its fill rule is checked and has no effect).
 * @param map The placement, or NULL for the 2D identity.
 * @param rule The fill rule.
 * @param paint The paint (solid, foreground, palette, or a gradient of the list's store, which the list retains), or
 *   NULL for opaque black.
 * @param layer The declared layer.
 * @param depth The declared depth: finite (else ::GSHSCENE_ERR_INVALID).
 */
GSHSCENE_API GSHSCENE_Result gshscene_list_fill(GSHSCENE_List * list, const GSHSCENE_Resource * resource,
    const GSHGEOM_Map * map, GSHGEOM_Fill_Rule rule, const GSHSCENE_Paint * paint, int32_t layer, double depth);

/**
 * @brief Record a fill whose coverage is decided as @p antialias says (AA1).
 *
 * ::gshscene_list_fill is this call with ::GSHSCENE_ANTIALIAS_AREA.  Errors as ::gshscene_list_fill's, and
 * ::GSHSCENE_ERR_INVALID for an @p antialias outside ::GSHSCENE_Antialias, decided with the other arguments' validity and
 * before N1's limit.  A fill of the plane has no outline to decide a center against: its coverage is whole wherever the
 * clips allow whatever @p antialias says, and the item records the mode all the same.
 *
 * @param antialias A ::GSHSCENE_Antialias.
 */
GSHSCENE_API GSHSCENE_Result gshscene_list_fill_antialias(GSHSCENE_List * list, const GSHSCENE_Resource * resource,
    const GSHGEOM_Map * map, GSHGEOM_Fill_Rule rule, const GSHSCENE_Paint * paint, GSHSCENE_Antialias antialias, int32_t layer,
    double depth);

/**
 * @brief Say which characters an item's glyph run stands for (resource.h, RT1 to RT6).
 *
 * The annotation of an item already recorded: `gshscene_list_count(list) - 1` is the last one.  It moves with the item
 * when the list is closed, copied or interned as a picture.  A second call replaces the first; the list holds a
 * reference.  A failing call changes nothing.
 *
 * @param list An open list.
 * @param index A fill, stroke or clip push whose resource is a glyph run.
 * @param text A run text of the list's store with one cluster for each of the run's glyphs, or NULL to take the
 *   annotation away.
 * @return ::GSHSCENE_OK; ::GSHSCENE_ERR_INVALID (NULL or closed list, no such item, an item of another kind, a
 *   resource that is not a glyph run, a text that is not a run text of the store or whose cluster count is not the run's
 *   glyph count).
 */
GSHSCENE_API GSHSCENE_Result gshscene_list_set_text(GSHSCENE_List * list, size_t index, const GSHSCENE_Resource * text);

/**
 * @brief Give item @p index of an open list the tag @p tag (TG1); 0 takes it away.
 *
 * @return ::GSHSCENE_OK; ::GSHSCENE_ERR_INVALID (NULL, a closed list, no such item, a clip or group pop).
 */
GSHSCENE_API GSHSCENE_Result gshscene_list_set_tag(GSHSCENE_List * list, size_t index, uint32_t tag);

/**
 * @brief Record a stroke (stroke.h, SK4): the region @p centerline covers under @p style, placed by @p map, painted
 *   with @p paint.
 *
 * Errors as ::gshscene_list_fill's, and ::GSHSCENE_ERR_UNSUPPORTED for a 3D centerline (a 3D path, or a run whose
 * outline is one) or a 3D map: a stroke is planar.  The list holds a reference on the centerline, the style and a
 * gradient paint.
 *
 * @param centerline A path or glyph run of the list's store.
 * @param style A stroke style of the list's store (::gshscene_store_intern_stroke_style).
 * @param map The placement, or NULL for the 2D identity.
 * @param paint The paint, as a fill's (solid, foreground, palette or a gradient of the list's store), or NULL for
 *   opaque black.
 * @param layer The declared layer.
 * @param depth The declared depth: finite.
 */
GSHSCENE_API GSHSCENE_Result gshscene_list_stroke(GSHSCENE_List * list, const GSHSCENE_Resource * centerline,
    const GSHSCENE_Resource * style, const GSHGEOM_Map * map, const GSHSCENE_Paint * paint, int32_t layer, double depth);

/**
 * @brief Record a stroke whose coverage is decided as @p antialias says (AA1).
 *
 * ::gshscene_list_stroke is this call with ::GSHSCENE_ANTIALIAS_AREA.  Errors as ::gshscene_list_stroke's, and
 * ::GSHSCENE_ERR_INVALID for an @p antialias outside ::GSHSCENE_Antialias.
 */
GSHSCENE_API GSHSCENE_Result gshscene_list_stroke_antialias(GSHSCENE_List * list, const GSHSCENE_Resource * centerline,
    const GSHSCENE_Resource * style, const GSHGEOM_Map * map, const GSHSCENE_Paint * paint, GSHSCENE_Antialias antialias,
    int32_t layer, double depth);

/**
 * @brief Record a placeholder (PH1, PH2): a unit that draws nothing and that every sink reports.
 *
 * @param source A front end registered in report.h (nonzero).
 * @param code The front end's reason (nonzero).
 * @param approximated 0, or 1 when the front end recorded a stand-in right after (the planning pass then reports
 *   `APPROXIMATED` instead of `REFUSED`, PH3).
 * @param box `{x0, y0, x1, y1}` in the item's own space, or NULL for none; copied.
 * @param map The placement, or NULL for the 2D identity.
 * @param layer The declared layer.
 * @param depth The declared depth: finite.
 * @return ::GSHSCENE_OK; ::GSHSCENE_ERR_INVALID for a NULL or closed list, a zero source or code, an approximated
 *   other than 0 or 1, a non-finite or inverted box, an invalid map or a depth that is not finite;
 *   ::GSHSCENE_ERR_UNSUPPORTED for a 3D map; ::GSHSCENE_ERR_LIMIT and ::GSHSCENE_ERR_OOM.  A failing call leaves the
 *   list as it was.
 */
GSHSCENE_API GSHSCENE_Result gshscene_list_placeholder(GSHSCENE_List * list, uint16_t source, uint16_t code,
    uint32_t approximated, const double * box, const GSHGEOM_Map * map, int32_t layer, double depth);

/**
 * @brief Begin a clip: the region of a path or glyph run, or of a clip union (clip_union.h), under @p map, by @p rule; its layer and
 *        depth order it as a unit (N11).
 *
 * A union as @p resource is the union of its members' regions, each under the composition of @p map after the member's own map and by
 * the member's own rule: @p rule is checked as any rule is and stored as nonzero, so two spellings of one union are one item. A union of
 * exactly one member is recorded as the single clip push of that member (the composed map, the member's rule), so a list never holds
 * a one-member union and is equal, hash-equal and dump-equal to the list that records the single clip. A union of two or more is an item
 * whose hash is a clip push's (the resource's content hash, the map's hash, the rule, the layer and the depth); its dump line is
 * `C res=clip-union:<hash> map=<hash> rule=0 layer=N depth=<hex>`.  A union counts as one clip for `max_depth`.
 */
GSHSCENE_API GSHSCENE_Result gshscene_list_clip_push(GSHSCENE_List * list,
    const GSHSCENE_Resource * resource, const GSHGEOM_Map * map, GSHGEOM_Fill_Rule rule, int32_t layer, double depth);

/** @brief End the innermost clip; ::GSHSCENE_ERR_INVALID if the innermost open item is not one. */
GSHSCENE_API GSHSCENE_Result gshscene_list_clip_pop(GSHSCENE_List * list);

/**
 * @brief Begin a group.
 *
 * ::GSHSCENE_ERR_INVALID for an opacity outside `[0, 1]`, an ordering, composite or isolation outside its enum, a
 * knockout other than 0 or 1, or a soft mask that is not a picture of the list's store.
 *
 * @param group Its properties, or NULL for opacity 1, the enclosing blend space, flat, source-over, isolated, not
 *   knockout and no soft mask.
 * @param layer The declared layer.
 * @param depth The declared depth: finite.
 */
GSHSCENE_API GSHSCENE_Result gshscene_list_group_push(
    GSHSCENE_List * list, const GSHSCENE_Group * group, int32_t layer, double depth);

/** @brief End the innermost group; ::GSHSCENE_ERR_INVALID if the innermost open item is not one. */
GSHSCENE_API GSHSCENE_Result gshscene_list_group_pop(GSHSCENE_List * list);

/** @brief Draw a picture of the list's store under @p map (NULL: the 2D identity). */
GSHSCENE_API GSHSCENE_Result gshscene_list_instance(GSHSCENE_List * list,
    const GSHSCENE_Resource * picture, const GSHGEOM_Map * map, int32_t layer, double depth);

/**
 * @brief Set the list's foreground (N10), the color a ::GSHSCENE_PAINT_FOREGROUND fill resolves to.
 *
 * @param color The color, or NULL for the default (opaque black in the target's space); copied.
 * @return ::GSHSCENE_OK; ::GSHSCENE_ERR_INVALID (NULL list, a closed list, an invalid color);
 *   ::GSHSCENE_ERR_UNSUPPORTED (a reserved space); ::GSHSCENE_ERR_LIMIT (a component past `2^16`, N1, after the
 *   validity checks).  A failing call changes nothing.
 */
GSHSCENE_API GSHSCENE_Result gshscene_list_set_foreground(GSHSCENE_List * list, const GSHSCENE_Color * color);

/** @brief The list's foreground; ::GSHSCENE_ERR_INVALID for NULL.  Written only on success. */
GSHSCENE_API GSHSCENE_Result gshscene_list_foreground(const GSHSCENE_List * list, GSHSCENE_Color * out);

/**
 * @brief Set the list's palette (N14), whose entries ::GSHSCENE_PAINT_PALETTE fills name.
 *
 * @param palette A palette resource of the list's store, which the list retains (releasing the one it had), or NULL
 *   for none.
 * @return ::GSHSCENE_OK; ::GSHSCENE_ERR_INVALID (NULL list, a closed list, a resource that is not a palette of the
 *   list's store).  A failing call changes nothing.
 */
GSHSCENE_API GSHSCENE_Result gshscene_list_set_palette(GSHSCENE_List * list, const GSHSCENE_Resource * palette);

/** @brief The list's palette, or NULL for none and for a NULL list.  The list holds the reference. */
GSHSCENE_API const GSHSCENE_Resource * gshscene_list_palette(const GSHSCENE_List * list);

/**
 * @brief Seal the list, putting it in paint order (N11, N12).
 *
 * The units of every sequence are permuted as its context says, the items are rewritten and every
 * resolved depth tie is recorded.  The list a sink sees is in paint order.
 *
 * @return ::GSHSCENE_OK; ::GSHSCENE_ERR_INVALID for NULL, a list already
 *   closed, or a clip or group still open (the list stays open); ::GSHSCENE_ERR_OOM (the list stays
 *   open and unchanged, and can be closed again).
 */
GSHSCENE_API GSHSCENE_Result gshscene_list_close(GSHSCENE_List * list);

/** @brief Nonzero if the list is closed; 0 for NULL. */
GSHSCENE_API int gshscene_list_is_closed(const GSHSCENE_List * list);

/** @brief How many items; 0 for NULL. */
GSHSCENE_API size_t gshscene_list_count(const GSHSCENE_List * list);

/** @brief How many depth ties the closed list recorded; 0 for NULL and for an open list. */
GSHSCENE_API size_t gshscene_list_tie_count(const GSHSCENE_List * list);

/**
 * @brief Read tie @p index, in ascending order of its second item.
 *
 * @param out The tie; written only on success; valid until the list is reset or destroyed.
 * @return ::GSHSCENE_OK or ::GSHSCENE_ERR_INVALID (NULL, out of range).
 */
GSHSCENE_API GSHSCENE_Result gshscene_list_tie(const GSHSCENE_List * list, size_t index, const GSHSCENE_Tie ** out);

/**
 * @brief Read item @p index.
 *
 * @param index From 0 to the count minus one.
 * @param out The item; written only on success; valid until the list is reset or destroyed.
 * @return ::GSHSCENE_OK or ::GSHSCENE_ERR_INVALID (NULL, out of range).
 */
GSHSCENE_API GSHSCENE_Result gshscene_list_item(
    const GSHSCENE_List * list, size_t index, const GSHSCENE_Item ** out);

/**
 * @brief The items the list would be with every instance replaced by its picture's items.
 *
 * An instance counts 1 plus its picture's expansion (a projective item, a mask and a pattern's tile count 1: their pictures are the sink's to draw); saturating at the largest `size_t`.
 */
GSHSCENE_API size_t gshscene_list_expansion(const GSHSCENE_List * list);

/** @brief The bytes of arena chunks the list has taken from its allocator; 0 for NULL. */
GSHSCENE_API size_t gshscene_list_bytes(const GSHSCENE_List * list);

/**
 * @brief Whether two lists are the same: foreground, palette (by handle), then item for item, resources (a stroke's style too) by handle, maps and doubles bit for bit (the ties are not compared).
 *
 * @return 1 if equal, 0 if not (or if either is NULL).
 */
GSHSCENE_API int gshscene_list_equal(const GSHSCENE_List * a, const GSHSCENE_List * b);

/** @brief The hash of the list (open or closed), as the file comment spells it; the offset basis for NULL.  The ties are not in it. */
GSHSCENE_API uint64_t gshscene_list_hash(const GSHSCENE_List * list);

/**
 * @brief Write the list as text (see the file comment).
 *
 * @return ::GSHSCENE_OK, ::GSHSCENE_ERR_INVALID (NULL) or ::GSHSCENE_ERR_IO.
 */
GSHSCENE_API GSHSCENE_Result gshscene_list_dump(const GSHSCENE_List * list, FILE * out);

#ifdef __cplusplus
}
#endif

#endif /* GHOTI_IO_GSHSCENE_LIST_H */
