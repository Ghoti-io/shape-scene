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
 * @file projective.h
 *
 * The planar projective item: a picture drawn through a 3 by 3 homography onto a convex polygon.  Rules PJ1 to PJ12.
 * Every map in this library is affine, so a perspective foreshortening (CSS `perspective`, `preserve-3d`) cannot be a map.
 * This item is the one place a projective map exists: the picture is rendered to a grid of texels and the texels are
 * sampled, with the filters of image_paint.h (IP7), at the preimage of each device pixel.  Nothing else in the library
 * gains a projective map: the maps of every other item, instance, group and paint stay affine.
 *
 * ### The item (PJ1)
 *
 * `{picture, window, homography, polygon, magnify, minify}`.  The `picture` is a picture of the list's store (the list
 * retains it).  The `window` is a nonempty integer rectangle `[x0, x1) x [y0, y1)` of the picture's space.  The
 * `homography` `H` is a 3 by 3 matrix, nine finite numbers in row-major order, that takes the **picture's space** to the
 * **local space** of the item (the space an instance's map places a picture in) by `(x, y, 1) -> (X, Y, W)` and the point
 * `(X / W, Y / W)`.  The `polygon` is `3 <= n <= ::GSHSCENE_PROJECTIVE_MAX_VERTICES` vertices in the picture's space, in
 * either winding, convex, simple, inside the window (its closed rectangle), of positive area.  A vertex repeated, or a vertex
 * on the line of its neighbours, is allowed.  `magnify` and `minify` are ::GSHSCENE_Image_Filter values (IP8, PJ6).  The item
 * has no map of its own (`H` is its placement) and no antialiasing mode (PJ5).  It has a layer and a depth as every item does.
 *
 * ### The meaning of the homography (PJ2)
 *
 * The composed map of the item is `P = T I_1 .. I_k H`: the target's map `T` and the enclosing instances' maps, all affine,
 * after `H`; `P` is the 3 by 3 matrix product, a homography of the same kind.  A point `p` of the picture's space is drawn
 * at the device point `P(p)`.  This is CSS Transforms 2's reading: the transformed element's box is mapped by the 4 by 4 matrix
 * of its rendering context with the perspective divide, and for a plane that matrix reduces to this 3 by 3 one (the divide is
 * by the third homogeneous coordinate, `W`, and the viewer is in front of the plane where `W > 0`).  The sign of `H` is part
 * of its meaning, `-H` is the same map but is not valid: **every vertex of the polygon must have `W > 0` under `H`** (PJ3).  `W`
 * is linear, so `W > 0` at the vertices of a convex polygon is `W > 0` on all of it, and the image of the polygon is then a
 * convex polygon with straight edges, bounded, whose vertices are the images of the vertices.  `H` must be invertible.
 * Depth sorting, splitting of intersecting planes, back-face culling and clipping at the plane `W = 0` are the caller's; the
 * item draws one convex piece that is already in front of the viewer.
 *
 * ### The texels (PJ4)
 *
 * The picture is drawn as an isolated group over the window, the picture's own space taken one unit to one texel and the
 * window's corner `(x0, y0)` to the texel grid's origin: texel `(i, j)`, `0 <= i < x1 - x0`, `0 <= j < y1 - y0`, is the pixel
 * the sink's own rules (list.h, N1 to N14) leave there when the picture's items are drawn under the translation by
 * `(-x0, -y0)` alone onto a layer in the **layer's space** (the space of the group or target the item is drawn in), starting
 * at `(0, 0, 0, 0)`.  Neither the enclosing instances' maps nor the target's apply to the picture's items: the picture is the
 * same texels wherever the item is placed.  The texels are premultiplied values in the layer's space, so no conversion is
 * made after sampling.  **This is not resolution independent**: a picture drawn through `H` shows the texels of PJ4, magnified
 * or minified by the filters, and a caller that wants more detail draws its picture at a larger scale into a larger window.
 * A sink draws such a picture where the window fits in its render's extent, in each dimension; a sink states a window it cannot
 * hold as its own resource limit (`RESOURCE_LIMIT`, S6).  Texels outside the window are never read: the edge is `PAD` (IP6), the
 * edge texel repeated, so a tap past the window reads its edge texel and the polygon's edge is the item's only edge.
 *
 * ### The sample point (PJ5)
 *
 * With `P` the composed map and `P^-1` its inverse, a device pixel with center `q` has the picture-space point `p = P^-1(q)`.
 * A pixel is drawn where the image of the polygon covers some of it: the coverage `k` is the area of the pixel inside the image
 * of the polygon, as a fill's (N7, AA1), and the pixel's source is `S = sample(p)` as PJ6 says.  The item is a fill of the
 * image of the polygon whose paint is the texels: `apply(L, S, k * c, SRC_OVER)` with `c` the product of the clips in force,
 * exactly N7.  A texel coordinate is `(u, v) = (p.x - x0, p.y - y0)`, and texel `(i, j)` covers `[i, i + 1) x [j, j + 1)` with its
 * center at `(i + 1/2, j + 1/2)`, as an image's does (IP2).
 *
 * ### The filters (PJ6)
 *
 * `NEAREST`, `LINEAR` and `CUBIC` are IP7's, applied to the texel grid at `(u, v)` with PJ4's edge: functions of a point.
 * `AREA` is IP7's exact mean of the piecewise-constant extended texel grid over the **preimage region**, which here is
 * `P^-1(Q ∩ F)`: the pixel square `Q` cut by the image `F` of the polygon, mapped back (a convex polygon again, because `P^-1`
 * takes lines to lines on `W > 0`), so that the edge of the polygon does not mix texels from outside it into the pixel's mean;
 * a pixel whose square misses `F` is not drawn.  IP8 chooses `magnify` or `minify` and chooses **at each pixel** here, because
 * the scale of a homography is not one number: `magnify` when the Jacobian of `P` at `p` stretches every direction
 * (its smallest singular value exceeds 1), `minify` otherwise, an exactly unit scale included.  For an affine `P` the Jacobian
 * is the linear part everywhere and this is IP8's rule exactly, per item.  The filters act on premultiplied values componentwise
 * (IP5 with `F = L`) and nothing is dithered.  A pixel draws nothing, and the coverage is not consulted, where its center's
 * preimage lies beyond the horizon (`W <= 0`, the viewer's side of the plane) or outside the sampling domain (IP12), where its square misses `F`, and
 * where `P` is not invertible.  A center that is outside the polygon but in front of the viewer (an edge pixel) is sampled at the point it has: a point
 * outside the window reads the edge texel (PAD), so that the polygon's edge, weighed by the coverage, is the item's only edge.
 *
 * ### What draws nothing (PJ7), limits (PJ8)
 *
 * An item whose polygon's image does not meet the render's extent draws nothing, as a fill outside the target does.  The
 * image of a vertex that does not fit in a sink's device coordinates, or a polygon with more cells than the sink's limit,
 * is the sink's resource limit and the item is refused whole (`RESOURCE_LIMIT`), as a fill is.  The sink states every limit
 * it meets in its documentation.
 *
 * ### The capability and the planning pass (PJ9)
 *
 * A sink that draws the item says ::GSHSCENE_CAP_PROJECTIVE and has ::GSHSCENE_ITEM_PROJECTIVE in its `item_kinds`; the
 * planning pass refuses the item on a sink without the flag, `PROJECTIVE`, whatever the kinds say, and on a sink without the
 * kind, `ITEM_KIND`; the block it names is skipped (S6).  A sink whose `image_filters` lack the item's `magnify` or its `minify` is reported `APPROXIMATED`, `IMAGE_FILTER`, as an image paint
 * whose chain cannot be composed is: a pixel may need either (PJ6), so the item is judged on both.  The items of the picture are planned as the texels' own: with the chain of their own placements alone and a
 * target map that is the translation of PJ4, so that a refusal inside the picture is reported with its chain `[.., i, j]` and
 * skips that block, and what refuses a block inside the picture does not refuse the item.  The picture's items are not entered
 * by a render's walk: the sink draws them for the texels.
 *
 * ### Hash and dump (PJ10)
 *
 * The item's hash spelling is, after the kind byte (9): `u64` the picture's content hash, four `i32` of the window, the nine
 * `f64` of `H` in row-major order, `u32` the vertex count and `f64` `x`, `y` of each vertex in order, `u8` magnify, `u8`
 * minify, `i32` layer and `f64` depth.  A `-0` is stored as `+0` in `H` and the polygon, as a depth's is.  The dump line is
 * `J res=picture:<hash> window=x0 y0 x1 y1 h=<hash of the nine> poly=<n>:<hash of the vertices> filter=MAG,MIN layer=N
 * depth=<hex>` with the two hashes `gshgeom_hash` spellings of the doubles' bits, so that two items that differ in any value
 * dump differently.  Two items are equal when every value is bit-equal and the picture is the same handle.
 *
 * ### Counting (PJ11)
 *
 * The item counts 1 toward the expansion, as a masked group does: the sink draws its picture on the texel grid itself, which is
 * no unit of the walk the caller is handed.  Its picture counts toward the nesting exactly as an instance's does (one deeper),
 * since a sink recurses into it; the planning pass enters it, as it enters a mask's, so that a refusal inside it is reported
 * at the chain of the item and the unit inside.
 *
 * ### What this does not do (PJ12)
 *
 * The retained scene has no node for the item (a front end that draws through a list records it with
 * ::gshscene_list_projective); the design-unit calls of fixed.h have no projective form; a group cannot be drawn through a
 * homography (a front end draws the group's content into a picture and names the picture); depth ordering of planes is a
 * front end's; a window larger than a sink's extent is that sink's limit (PJ4).
 */

#ifndef GHOTI_IO_GSHSCENE_PROJECTIVE_H
#define GHOTI_IO_GSHSCENE_PROJECTIVE_H

#include <ghoti.io/shape-scene/core.h>
#include <ghoti.io/shape-scene/image_paint.h>
#include <ghoti.io/shape-scene/list.h>
#include <ghoti.io/shape-scene/macros.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The most vertices of a projective item's polygon (PJ1). */
#define GSHSCENE_PROJECTIVE_MAX_VERTICES 64u

/**
 * @brief Record a projective item (PJ1): @p picture drawn through @p homography onto the convex @p polygon.
 *
 * @param list The list.
 * @param picture A picture of the list's store; the list retains it.
 * @param window `{x0, y0, x1, y1}`, integers with `x0 < x1` and `y0 < y1`, each of magnitude at most `2^24`, and `x1 - x0` and
 *   `y1 - y0` at most `2^24`.
 * @param homography Nine finite numbers, row-major, `H` of PJ2; invertible (its determinant is not 0).
 * @param polygon `2 * vertex_count` doubles, `x0 y0 x1 y1 ...`, finite, in the picture's space, convex and simple, of positive
 *   area, inside the window's closed rectangle, with `W > 0` at every vertex (PJ3); copied into the list.
 * @param vertex_count `3 <= vertex_count <= ::GSHSCENE_PROJECTIVE_MAX_VERTICES`.
 * @param magnify The filter for a pixel whose preimage is stretched in every direction (PJ6): a ::GSHSCENE_Image_Filter.
 * @param minify The filter otherwise.
 * @param layer The declared layer.
 * @param depth The declared depth: finite.
 * @return ::GSHSCENE_OK; ::GSHSCENE_ERR_INVALID for a NULL or closed list, a picture that is not a picture of the list's store,
 *   an argument outside what PJ1 to PJ3 allow, or a filter outside the enum; ::GSHSCENE_ERR_LIMIT when a limit would pass and
 *   ::GSHSCENE_ERR_OOM.  A failing call leaves the list as it was.
 */
GSHSCENE_API GSHSCENE_Result gshscene_list_projective(GSHSCENE_List * list, const GSHSCENE_Resource * picture,
    const int32_t * window, const double * homography, const double * polygon, size_t vertex_count, GSHSCENE_Image_Filter magnify,
    GSHSCENE_Image_Filter minify, int32_t layer, double depth);

/**
 * @brief Compose the 3 by 3 homography of a projective item with the affine maps drawn after it (PJ2): `P = T I_1 .. I_k H`.
 *
 * @param item A ::GSHSCENE_ITEM_PROJECTIVE.
 * @param instance_maps The enclosing instances' maps, outermost first, 2D, or NULL when @p instance_count is 0.
 * @param instance_count How many.
 * @param target_map The target's map.
 * @param out Nine doubles, row-major; written only on success.
 * @return ::GSHSCENE_OK; ::GSHSCENE_ERR_INVALID for an item of another kind or a NULL argument; ::GSHSCENE_ERR_UNSUPPORTED for a
 *   3D map; ::GSHSCENE_ERR_LIMIT for a composition outside the doubles' range.
 */
GSHSCENE_API GSHSCENE_Result gshscene_projective_compose(const GSHSCENE_Item * item, const GSHGEOM_Map * instance_maps,
    size_t instance_count, const GSHGEOM_Map * target_map, double * out);

#ifdef __cplusplus
}
#endif

#endif /* GHOTI_IO_GSHSCENE_PROJECTIVE_H */
