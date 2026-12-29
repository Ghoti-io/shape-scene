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
 * @file mesh.h
 *
 * A mesh paint: a paint whose color at a point comes from a list of colored
 * triangles or curved patches, as ISO 32000-1 8.7.4.5.5 to 8.7.4.5.8 define
 * PDF's shading types 4 to 7.  A ::GSHSCENE_PAINT_MESH paint names a mesh
 * resource of the list's store, on a fill or a stroke.
 *
 * ### ME1 The resource
 *
 * A mesh is `{kind, elements, color line, map, space, premultiplied}`.  Every
 * element is of the one `kind`:
 *
 * | Kind | Points of an element | Corners |
 * | --- | --- | --- |
 * | `TRIANGLES` | 3: `a b c` | 3: at `a b c` |
 * | `COONS` | 12: the four boundary cubics | 4: at points 1, 4, 7, 10 |
 * | `TENSOR` | 16: the control points of a bicubic surface | 4: at points 1, 4, 7, 10 |
 *
 * `COONS` and `TENSOR` points are in the order of the data stream of PDF's
 * type 6 and type 7 patches with edge flag 0 (Tables 85 and 86).  With
 * `p[i][j]` the control point of column `i` (parameter `u`) and row `j`
 * (parameter `v`), points 1 to 16 are
 * `p00 p01 p02 p03 p13 p23 p33 p32 p31 p30 p20 p10 p11 p12 p22 p21`, and the
 * corner colors are at `p00`, `p03`, `p33` and `p30`.  A `COONS` element has
 * points 1 to 12 and its four inner points are those of 8.7.4.5.8's equations.
 * A front end resolves edge flags and a lattice (type 5) into whole elements:
 * a shared edge is shared by giving both elements the same numbers.
 *
 * ### ME2 The geometry
 *
 * A triangle's point at barycentric `(u, v)` is `a + u (b - a) + v (c - a)`
 * with `u, v >= 0` and `u + v <= 1`.  A patch's point at `(u, v)` in the unit
 * square is `sum p[i][j] B_i(u) B_j(v)` (Bernstein cubics).  `map` takes mesh
 * space to the item's local space; a sink composes it with the fill's chain as
 * it does a gradient's (paint.h, G6).
 *
 * ### ME3 The paint at a point
 *
 * A point that no element's surface reaches gets **nothing** (transparent).  A
 * point reached more than once takes the color of the **latest element** that
 * reaches it, and within that element of the largest `v`, and among those of
 * the largest `u` (a folded patch).  Nothing is composited between elements:
 * the mesh is one paint, and an element's alpha does not show the one under it.
 *
 * ### ME4 The color
 *
 * With no color line (`stop_count` 0) each corner has a color, a `SOLID`,
 * `FOREGROUND` or `PALETTE` paint by a gradient stop's rules (paint.h, G3),
 * converted into the interpolation space (`space`, or the target's when zero).
 * The color at `(u, v)` is the weighted sum of the corners' interpolants
 * (premultiplied when `premultiplied` is 1, as G4), with the weights
 * ::gshscene_mesh_weights gives: barycentric for a triangle, bilinear in
 * `(u, v)` for a patch.
 *
 * With a color line each corner has a **parameter** `t` instead, the parameter
 * is what is weighted, and the color is the line's at the result, padded at
 * both ends (G4 and G5 with `PAD`).  This is PDF's `Function` entry: the front
 * end samples the function into stops over the range of its `Decode` pair.
 *
 * ### ME5 Sampling and seams
 *
 * A sink evaluates the paint where its own coverage says (a pixel's center for
 * a raster sink), so the mesh's own outline is not antialiased, as a
 * gradient's unpainted region is not (paint.h, G8).  Two elements that give a
 * shared edge the same numbers leave no point between them unpainted:
 * ::gshscene_mesh_tessellate flattens an edge from that edge's own points
 * alone, in the same bits from either side.
 *
 * ### ME6 Sinks
 *
 * A sink gets the mesh by handle and reads it with ::gshscene_resource_mesh.
 * The caps' `mesh_kinds` name the kinds it draws (sink.h); another kind is
 * `REFUSED`, reason `MESH`, so a sink that draws none never draws one wrong.
 * Without `GRADIENT_SPACES` a stated interpolation space other than the
 * target's is `APPROXIMATED`, reason `INTERPOLATION_SPACE`.  A fill whose
 * chain or mesh map is not invertible draws nothing, with a notice
 * (`MAP_NOT_INVERTIBLE`, G11).
 *
 * ### ME7 Limits
 *
 * `element_count` times the points of an element is at most the store's
 * `max_resource_elements`, and the stops number at most that and 65535.  A
 * point coordinate and a parameter are of magnitude at most
 * ::GSHSCENE_MESH_VALUE_MAX; a map entry and a stop offset are as a gradient's
 * (G14); a corner or stop color is within N1's bound.  Past any of them the
 * intern is ::GSHSCENE_ERR_LIMIT; a value that is not finite is
 * ::GSHSCENE_ERR_INVALID, decided first.
 */

#ifndef GHOTI_IO_GSHSCENE_MESH_H
#define GHOTI_IO_GSHSCENE_MESH_H

#include <ghoti.io/shape-scene/macros.h>
#include <ghoti.io/shape-scene/paint.h>
#include <ghoti.io/shape-scene/types.h>

#include <ghoti.io/shape-geometry/map.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief What the elements of a mesh are (ME1).  The values are pinned (they are hashed). */
typedef enum GSHSCENE_Mesh_Kind {
  GSHSCENE_MESH_TRIANGLES = 1, ///< Gouraud triangles (PDF types 4 and 5).
  GSHSCENE_MESH_COONS = 2,     ///< Coons patches (PDF type 6).
  GSHSCENE_MESH_TENSOR = 3,    ///< Tensor-product patches (PDF type 7).
  GSHSCENE_MESH_KIND_COUNT     ///< Closes the enum.
} GSHSCENE_Mesh_Kind;

/** The most control points an element has. */
#define GSHSCENE_MESH_POINTS_MAX 16
/** The most corners an element has. */
#define GSHSCENE_MESH_CORNERS_MAX 4
/** ME7: the largest magnitude of a point coordinate and of a parameter, `2^64`. */
#define GSHSCENE_MESH_VALUE_MAX 0x1p64
/** The finest tessellation of a patch: `2^8` segments along each parameter. */
#define GSHSCENE_MESH_LEVEL_MAX 8u

/** @brief The content of a mesh (ME1): what ::gshscene_store_intern_mesh takes and ::gshscene_resource_mesh gives back. */
typedef struct GSHSCENE_Mesh {
  uint32_t kind;          ///< A ::GSHSCENE_Mesh_Kind.
  size_t element_count;   ///< The elements, in paint order; 0 paints nothing.
  /** `element_count` elements of ::gshscene_mesh_points points each, `x` then `y`.  NULL only with no elements. */
  const double * points;
  /** With no color line: ::gshscene_mesh_corners colors an element.  NULL with a color line or no elements. */
  const GSHSCENE_Paint * colors;
  /** With a color line: ::gshscene_mesh_corners parameters an element.  NULL without one or with no elements. */
  const double * params;
  size_t stop_count;      ///< The color line's stops; 0 for corner colors.
  /** The color line, as a gradient's (G2, G3): given in any order to intern, sorted when read back. */
  const GSHSCENE_Gradient_Stop * stops;
  GSHGEOM_Map map;        ///< From mesh space to the item's local space: a valid 2D map.
  GSHSCENE_Color_Space space; ///< The interpolation space; zero is the target's.
  uint32_t premultiplied; ///< 1: interpolate premultiplied; 0: straight.
} GSHSCENE_Mesh;

/** @brief The control points of an element of @p kind (3, 12 or 16); 0 for a value that is no kind. */
GSHSCENE_API size_t gshscene_mesh_points(uint32_t kind);

/** @brief The corners of an element of @p kind (3 or 4); 0 for a value that is no kind. */
GSHSCENE_API size_t gshscene_mesh_corners(uint32_t kind);

/**
 * @brief Intern a mesh (ME1 to ME7).  The arrays are copied.
 *
 * @return ::GSHSCENE_OK; ::GSHSCENE_ERR_INVALID (NULL where an array is needed or given where it must not be, an unknown
 *   kind, a value that is not finite, an invalid map, space or color); ::GSHSCENE_ERR_UNSUPPORTED (a 3D map or a reserved
 *   space); ::GSHSCENE_ERR_LIMIT (ME7 and the store's limits); ::GSHSCENE_ERR_OOM.
 */
GSHSCENE_API GSHSCENE_Result gshscene_store_intern_mesh(
    GSHSCENE_Store * store, const GSHSCENE_Mesh * mesh, const GSHSCENE_Resource ** out);

/** @brief Read a mesh resource; the arrays are the resource's.  ::GSHSCENE_ERR_INVALID for anything else. */
GSHSCENE_API GSHSCENE_Result gshscene_resource_mesh(const GSHSCENE_Resource * resource, GSHSCENE_Mesh * out);

/**
 * @brief The corner colors of one element, straight, converted into the interpolation space (ME4, G3).
 *
 * @param mesh A mesh with no color line.
 * @param element Its index.
 * @param foreground The foreground in force.
 * @param palette The palette in force, or NULL.
 * @param target_space The target's resolved space, not zero.
 * @param out_space The interpolation space, or NULL.
 * @param out ::gshscene_mesh_corners rows; a triangle's fourth is left alone.
 * @return ::GSHSCENE_OK; ::GSHSCENE_ERR_REFUSED (a missing palette entry, N14); ::GSHSCENE_ERR_INVALID.
 */
GSHSCENE_API GSHSCENE_Result gshscene_mesh_corner_colors(const GSHSCENE_Resource * mesh, size_t element,
    const GSHSCENE_Color * foreground, const GSHSCENE_Resource * palette, const GSHSCENE_Color_Space * target_space,
    GSHSCENE_Color_Space * out_space, double out[GSHSCENE_MESH_CORNERS_MAX][4]);

/**
 * @brief The stops of a mesh's color line converted into its interpolation space, as ::gshscene_gradient_resolve does.
 *
 * @p capacity is at least the stop count.  A mesh with no color line writes no stop.
 */
GSHSCENE_API GSHSCENE_Result gshscene_mesh_resolve_stops(const GSHSCENE_Resource * mesh,
    const GSHSCENE_Color * foreground, const GSHSCENE_Resource * palette, const GSHSCENE_Color_Space * target_space,
    GSHSCENE_Color_Space * out_space, GSHSCENE_Resolved_Stop * out, size_t capacity);

/**
 * @brief The weight of each corner at `(u, v)` (ME4): `1 - u - v, u, v` for a triangle, and
 *   `(1-u)(1-v), (1-u)v, uv, u(1-v)` for a patch.  The unused fourth weight of a triangle is 0.
 */
GSHSCENE_API void gshscene_mesh_weights(uint32_t kind, double u, double v, double out[GSHSCENE_MESH_CORNERS_MAX]);

/** @brief A vertex of a tessellation: where it is, and the element's parameters there (ME2). */
typedef struct GSHSCENE_Mesh_Vertex {
  double x; ///< In the space @p map of ::gshscene_mesh_tessellate maps to.
  double y; ///< Likewise.
  double u; ///< The element's `u`.
  double v; ///< The element's `v`.
} GSHSCENE_Mesh_Vertex;

/** @brief Receives a triangle of a tessellation; nonzero stops it. */
typedef int (*GSHSCENE_Mesh_Triangle_Fn)(void * ctx, const GSHSCENE_Mesh_Vertex vertex[3]);

/**
 * @brief The box of one element's control points under @p map, which holds its surface: `x0, y0, x1, y1`.
 *
 * @return ::GSHSCENE_OK; ::GSHSCENE_ERR_INVALID; ::GSHSCENE_ERR_LIMIT when a mapped point is not finite.
 */
GSHSCENE_API GSHSCENE_Result gshscene_mesh_element_bounds(
    const GSHSCENE_Resource * mesh, size_t element, const GSHGEOM_Map * map, double box[4]);

/**
 * @brief How finely one element is tessellated: `2^ku` by `2^kv` cells (0 and 0 for a triangle), at which the flat
 *   triangles are within @p tolerance of the surface in the space @p map maps to.
 *
 * @return ::GSHSCENE_OK; ::GSHSCENE_ERR_INVALID; ::GSHSCENE_ERR_LIMIT when the tolerance needs more than
 *   ::GSHSCENE_MESH_LEVEL_MAX, or a mapped point is not finite.
 */
GSHSCENE_API GSHSCENE_Result gshscene_mesh_element_levels(const GSHSCENE_Resource * mesh, size_t element,
    const GSHGEOM_Map * map, double tolerance, uint32_t * ku, uint32_t * kv);

/**
 * @brief The triangles of one element, in paint order: a later triangle covers an earlier one (ME3).
 *
 * The triangles of an element, taken in turn over the elements, painted each over the last with its boundary points
 * included, are the mesh.  A patch's edge is flattened from its own four points and the tolerance alone, so two patches
 * that share it get the same vertices and leave no gap (ME5).  Allocates nothing; uses about 40 KiB of stack.
 *
 * @param mesh A mesh.
 * @param element Its index.
 * @param map A 2D affine map from mesh space to the space the triangles are wanted in: the composed chain, the mesh's
 *   own map included.
 * @param tolerance The most a triangle is from the surface, in that space; finite and above 0.
 * @param fn Receives each triangle.  A triangle may have no area.
 * @param ctx Passed to @p fn.
 * @return ::GSHSCENE_OK (also when @p fn stopped it); as ::gshscene_mesh_element_levels otherwise, with @p fn not called.
 */
GSHSCENE_API GSHSCENE_Result gshscene_mesh_tessellate(const GSHSCENE_Resource * mesh, size_t element,
    const GSHGEOM_Map * map, double tolerance, GSHSCENE_Mesh_Triangle_Fn fn, void * ctx);

#ifdef __cplusplus
}
#endif

#endif /* GHOTI_IO_GSHSCENE_MESH_H */
