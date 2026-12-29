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
 * @file resource.h
 *
 * The store and its resources: immutable content, interned by content, held
 * by handle (AD-27, CAP-16).
 *
 * ### The model
 *
 * A **resource** is a path, a glyph run, a picture (a closed list, frozen),
 * a face (glyph_provider.h: a font's face and variation instance, which a run
 * from a font names), a palette (a table of colors, which a palette paint's
 * entry indexes; paint.h, N14), a gradient (a color line over a geometry,
 * which a gradient paint names; paint.h, G1 to G13) or a stroke style (how a
 * centerline is stroked: its width, joins, caps, dashes; stroke.h) or the plane
 * (the shape of a fill that has no outline: every point the clips in force
 * allow) or an image (a raster's samples as imported, with the descriptor that says what they are;
 * image.h) or a mask (a picture read as alpha or luminance, through a transfer; mask.h).  A
 * **store** interns resources: asking it for content it already holds, while a
 * handle to that content is held, returns that handle, so equality of content
 * is equality of pointers within one store.  The store decides by the index
 * hash and then by comparing the content bit for bit.  A hash alone never
 * decides.
 *
 * A handle is a `const GSHSCENE_Resource *`.  It is reference counted
 * (::gshscene_resource_retain, ::gshscene_resource_release), freely shared
 * across threads, and freed when the count reaches zero.  Every intern call
 * returns a reference the caller owns.  A list holds its own reference on every
 * resource it names (list.h).
 *
 * The **id** of a resource is a 64-bit number from a per-store counter that
 * starts at 1 and is never issued twice.  It is the key a sink's cache should
 * use: a pointer can be reused by the allocator the moment a resource dies, an
 * id cannot.  The cache drops an entry from a **release listener**
 * (::gshscene_store_add_release_listener).
 *
 * A **store** is thread-safe.  ::gshscene_store_destroy drops the creator's
 * reference; the memory lives until the last resource of the store has been
 * released.
 *
 * ### The hash of a resource
 *
 * The **content hash**, in the spelling of shape-geometry's hash.h.  Neither
 * the id, nor the pointer, nor the allocator, nor the limits, nor a face's
 * binding are part of it.  Each stream starts with `u32` the format of its
 * kind and `u32` the resource's kind (::GSHSCENE_Resource_Kind, pinned).  The
 * format is per kind, and every kind's is 1 until the suite's first release
 * (a change before it changes format 1 in place).  It goes on:
 *
 * - **path** (1): `u64` the path's own hash (`gshgeom_path_hash`; an arc is in it, geometry's spelling), and, for a path built by
 *   ::gshscene_store_intern_primitive only, `u8` the primitive kind, `u8` the flips and the canonical parameters as `f64` (primitive.h, PR7).
 * - **glyph run** (1): `u32` the source, `u64` the content hash of the face
 *   (0 for a run from outlines), `f64` size, `u32` hint mode, `u32` hint
 *   version, `u64` glyph count; then for each glyph `u32` id, `f64` x, `f64` y
 *   and `u64` the content hash of the outline resource (0 for a glyph with
 *   none).
 * - **picture** (1): `u64` the hash of its list (list.h).
 * - **face** (1): `u64` font key, `u32` face index, `u32` coordinate count and
 *   `u32` each coordinate (its `int16_t` value sign-extended to 32 bits).
 * - **palette** (1): `u64` the entry count, then per entry four `f64` (straight
 *   `r, g, b, a`) and its space (`u8` primaries, `u8` transfer, `f64` gamma, as
 *   list.h spells a space).
 * - **gradient** (1): `u8` kind, `u8` extend (the mode, where `extend_start` and
 *   `extend_end` are one; `4 + 4 * start + end` where they differ), the interpolation space, `u8`
 *   premultiplied, `u64` the map's hash (`gshgeom_map_hash`); the geometry
 *   (linear: six `f64`, `p0`, `p1`, `d`; radial: six `f64`, `c0`, `r0`, `c1`,
 *   `r1`; sweep: two `f64` the center, `u8` the unit, two `f64` `a0`, `a1`);
 *   `u64` the stop count; then per stop, in sorted order, `f64` offset and its
 *   paint as list.h spells a fill's (`u8` kind, four `f64`, a space, `u32`
 *   entry).  The stops are hashed as given: nothing converted is.
 * - **stroke style** (1): its canonical form (stroke.h, SK3) as SK12 spells it:
 *   `f64` width, `u8` width space, `u8` join, `f64` miter limit, `u8` cap, `u8`
 *   degenerate, `u8` alignment, `u8` alignment rule, `u8` dash scope, `f64` dash
 *   offset, `u64` the dash count, `f64` each dash, `u64` the width profile's
 *   content hash (0 for none).
 * - **plane** (1): nothing after the format and the kind: there is one plane.
 * - **image paint** (1): `u64` the image's content hash, the window, the map's hash, the extends, the filters, the filter space and
 *   the tint, as image_paint.h spells it (IP13).
 * - **mask** (1): `u64` the picture's content hash, the mode, coefficients, spaces, backdrop, acts-on and canonical transfer, as mask.h spells them (MK13).
 * - **image** (1): `u32` width, `u32` height, `u8` layout, `u8` sample type, `u8` bits, `u8` alpha form, `u8` alpha-only, the
 *   space (`u8` primaries, `u8` transfer, `f64` gamma), `u32` the tile edge, `u64` the tile count, then `u64` the hash of
 *   each tile in tile order; a tile's hash is of its dimensions and its samples as values (image.h, IM7).
 *
 * The hash is of the content, not of the reference to it: a glyph run hashes
 * its face's and its outlines' content hashes, so two stores that were given
 * the same content print the same hash.
 *
 * ### The dump
 *
 * `gshscene.resource F kind=<name> hash=<16 hex digits>`, F the kind's format,
 * and then the payload as text, every `double` as the 16 hexadecimal digits of
 * its bit pattern and every hash as 16 digits: a path is `gshgeom_path_dump`'s
 * own text, and a tagged path then a line `primitive kind=<name> flip_x=N flip_y=N` and its parameters (primitive.h); a glyph run is a line `run source=S face=<hex> size=<hex> hint=N
 * version=N glyphs=N` and a line `g id=N x=<hex> y=<hex> outline=<hex>` per
 * glyph; a picture is `gshscene_list_dump`'s text; a face is a line `face
 * font=<hex> index=N coords=N` followed, on the same line, by ` C` for each
 * coordinate in signed decimal, and a line `bound=B upem=N flags=N` (B 0 for an
 * unbound face, whose upem and flags are 0); a run text is a line `text bytes=N clusters=N utf8=<two hex digits a byte>`
 * and a line `c <offset>` per glyph; a palette is a line `palette
 * entries=N` and a line `p <r> <g> <b> <a> <space>` per entry, a space spelled
 * `P:T:<gamma hex>` as in list.h; a gradient is a line `gradient kind=K
 * extend=E space=<space> premul=N map=<hash> stops=N` (E is the mode, or `start,end` where the two differ), a line of its geometry
 * (`linear p0=<x> <y> p1=<x> <y> d=<x> <y>`, `radial c0=<x> <y> r0=<r> c1=<x> <y>
 * r1=<r>` or `sweep c=<x> <y> unit=U a0=<a> a1=<a>`) and a line `s <offset>
 * paint=K <r> <g> <b> <a> space=<space> entry=E` per stop; a stroke style is a
 * line `stroke width=<hex> space=N join=N miter=<hex> cap=N degenerate=N align=N
 * rule=N scope=N offset=<hex> dashes=N profile=<hash>` and a line `d <hex>` per
 * dash; a plane is the line and no other; an image is a line `image w=N h=N layout=L type=T bits=B alpha=A alphaonly=N
 * space=<space> tile=N tiles=XxY` and a line `t <row> <hash> ...` per tile row, never the samples (image.h, IM12); a mask is the lines mask.h spells, never its picture's items.
 *
 * ### The text of a run (RT1 to RT6)
 *
 * A glyph run holds glyph ids and positions, not characters.  A writer that keeps text as text (PDF's `ToUnicode` and
 * `ActualText`, SVG's `<text>`) needs the characters too, and a run text carries them **beside** the run.
 *
 * **RT1**  A run text is UTF-8 text in logical order and one **cluster** per glyph of the run it goes with, in the run's
 * glyph order: the byte offset in the text at which the cluster that glyph belongs to starts.  A cluster's characters
 * run from its offset to the next larger offset any glyph has, or to the end of the text.
 *
 * **RT2**  So the clusters divide the text: a ligature is one glyph whose cluster holds several characters, a base and
 * its combining marks are several glyphs with one offset, and right-to-left text is glyphs (in the order the run has
 * them, usually visual) whose offsets fall.  Every offset is on a character boundary and, when the text is not empty,
 * less than its length and some glyph has offset 0, so no character belongs to no glyph.
 *
 * **RT3**  An **empty** text (every offset 0) says the glyphs stand for no characters of their own: a shadow's copy of a
 * run, a stroke over the fill that already carries the characters.  A writer must not recover characters for them.  An
 * item with **no** run text says nothing: a writer may recover characters from the font where that is unambiguous.
 *
 * **RT4**  A run text is **not content**.  A list item names one (::gshscene_list_set_text) as does a scene node
 * (version.h), and no hash, list equality, dump or pixel of a list, item, node, version or picture depends on it; any
 * sink may ignore it.
 *
 * **RT5**  It is kept when a list is interned as a picture: two lists equal but for their run texts have one content
 * hash and are **two** pictures, so that one never takes the other's characters.
 *
 * **RT6**  Bounds: the text's bytes and the glyph count are each at most ::GSHSCENE_Limits.max_resource_elements, and
 * the resource's accounted bytes count against ::GSHSCENE_Limits.max_bytes.
 *
 * ### The plane (color-paint story P4, C2; PL1 to PL10)
 *
 * A fill whose shape is the plane paints, at coverage 1, every point the clips in
 * force allow, inside the target's extent and damage.  The coverage is the clips'
 * alone, so a clip's antialiased edge is weighted once, never twice (the reason a
 * plane is a resource and not a large rectangle).  The plane has no outline and no
 * box: it is *unbounded*, which is not empty (an empty box draws nothing).  The
 * item's map does not move it; it is the item map of the paint, as for a path (a
 * gradient's own map composes behind it, G-rules).  It is the shape of a fill only:
 * a clip push, a stroke's centerline, a glyph run's member or a retained scene's node
 * that names it is ::GSHSCENE_ERR_INVALID.  Where a sink has no native fill of the
 * clip region it fills its own extent (sink.h, PL8).
 */

#ifndef GHOTI_IO_GSHSCENE_RESOURCE_H
#define GHOTI_IO_GSHSCENE_RESOURCE_H

#include <ghoti.io/shape-scene/allocator.h>
#include <ghoti.io/shape-scene/core.h>
#include <ghoti.io/shape-scene/glyph_provider.h>
#include <ghoti.io/shape-scene/macros.h>
#include <ghoti.io/shape-scene/paint.h>
#include <ghoti.io/shape-scene/types.h>

#include <ghoti.io/shape-geometry/path.h>

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief What a resource is.  The values are pinned (they are hashed). */
typedef enum GSHSCENE_Resource_Kind {
  GSHSCENE_RESOURCE_PATH = 1,      ///< A model path.
  GSHSCENE_RESOURCE_GLYPH_RUN = 2, ///< Glyphs, by font and id or as outlines.
  GSHSCENE_RESOURCE_PICTURE = 3,   ///< A closed list, frozen: what an instance draws.
  GSHSCENE_RESOURCE_GRADIENT = 4,  ///< A gradient: a color line over a geometry, which a gradient paint names (paint.h, G1).
  GSHSCENE_RESOURCE_IMAGE = 5,     ///< An image: a raster's samples, interned by content (image.h, IM1 to IM14).
  GSHSCENE_RESOURCE_FACE = 6,      ///< A font's face and variation instance, bound to a glyph path provider (glyph_provider.h).
  GSHSCENE_RESOURCE_PALETTE = 7,   ///< A table of colors, which a palette paint's entry indexes (paint.h, N14).
  GSHSCENE_RESOURCE_STROKE_STYLE = 8, ///< How a centerline is stroked (stroke.h, SK1 to SK3).
  GSHSCENE_RESOURCE_PLANE = 9,     ///< The plane: what a fill covers where no shape bounds it, every point the clips allow (PL1 to PL10).
  GSHSCENE_RESOURCE_IMAGE_PAINT = 10, ///< How a fill samples an image: its window, map, edges, filters, space and tint (image_paint.h, IP1).
  GSHSCENE_RESOURCE_MASK = 11,     ///< A mask: what a group's soft-mask slot names, a picture read as alpha or luminance through a transfer (mask.h, MK1).
  GSHSCENE_RESOURCE_PATTERN = 12,  ///< A pattern: a picture repeated on a lattice, which a pattern paint names (pattern.h, PT1).
  GSHSCENE_RESOURCE_HATCH = 13,    ///< A hatch: line families trimmed to a fill's region and stroked; reserved, not yet interned.
  GSHSCENE_RESOURCE_CLIP_UNION = 14, ///< A clip union: the union of several shapes, which a clip push and a group's clip name (clip_union.h, CU6).
  GSHSCENE_RESOURCE_WIDTH_PROFILE = 15, ///< A width profile: a stroke style's width as a function of the position along each subpath (stroke.h, SW1 to SW9).
  GSHSCENE_RESOURCE_FILTER = 16,   ///< A filter: a region and a graph of primitives that processes a group's result (filter.h, FL1).
  GSHSCENE_RESOURCE_LINETYPE = 17, ///< A linetype: a DXF dash pattern whose elements may carry text or a shape; a stroke style names one (stroke.h, LT1 to LT8).
  GSHSCENE_RESOURCE_RUN_TEXT = 18, ///< The characters a glyph run stands for, and which glyph stands for which (RT1 to RT6).
  GSHSCENE_RESOURCE_MESH = 19,     ///< A mesh: colored triangles or patches, which a mesh paint names (mesh.h, ME1).
  GSHSCENE_RESOURCE_KIND_COUNT     ///< Closes the enum.
} GSHSCENE_Resource_Kind;

/**
 * @brief Name a resource kind.
 *
 * @param kind The kind, including a value outside the enum.
 * @return A static string, never NULL: "path", "glyph-run", "picture",
 *   "gradient", "image", "face", "palette", "stroke-style", "plane", "image-paint", "mask", "pattern", "hatch", "clip-union", "width-profile", "filter", "linetype", "run-text", "mesh", or "unknown resource kind".
 */
GSHSCENE_API const char * gshscene_resource_kind_string(GSHSCENE_Resource_Kind kind);

/** @brief Where a glyph run's glyphs come from.  The values are pinned (they are hashed). */
typedef enum GSHSCENE_Glyph_Source {
  /** The glyph is named by a face resource and an id; the face's glyph path provider gives its outline (glyph.h). */
  GSHSCENE_GLYPHS_FROM_FONT = 0,
  /** The glyph is a path resource, in run space, drawn translated by the glyph's position. */
  GSHSCENE_GLYPHS_FROM_OUTLINES = 1,
  GSHSCENE_GLYPH_SOURCE_COUNT ///< Closes the enum.
} GSHSCENE_Glyph_Source;

/** @brief One glyph of a run. */
typedef struct GSHSCENE_Glyph {
  uint32_t id; ///< The glyph id in the face (for the outline source, the caller's own number; hashed and compared like any field).
  double x;    ///< Where the glyph's origin is, in run space: finite, at most `GSHGEOM_COORD_LIMIT` in magnitude.
  double y;    ///< Likewise.  Down is positive (AD-6).
  /** From outlines: a path resource of the same store.  From font: NULL. */
  const GSHSCENE_Resource * outline;
} GSHSCENE_Glyph;

/**
 * @brief The content of a glyph run.
 *
 * Positions come from shaping (advances, kerning and offsets already applied),
 * so a paragraph layout is a run per style per line, or per glyph where each
 * glyph needs its own map.  The run is drawn under one map and one paint.
 */
typedef struct GSHSCENE_Glyph_Run {
  GSHSCENE_Glyph_Source source; ///< Where the glyphs come from.
  /** From font: a face resource of the same store (glyph_provider.h), retained by the run.  From outlines: NULL. */
  const GSHSCENE_Resource * face;
  /** From font: the em size in model units, finite, greater than zero, at most `GSHGEOM_COORD_LIMIT`.  From outlines: 0. */
  double size;
  /** From font: a ::GSHSCENE_Hint_Mode; 0 (`FONT`) is the font's own request.  From outlines: 0. */
  uint32_t hint_mode;
  /** From font: the hint version, passed to the provider unread; 0 is its default.  From outlines: 0. */
  uint32_t hint_version;
  size_t glyph_count;           ///< How many glyphs; 0 is an empty run.
  const GSHSCENE_Glyph * glyphs; ///< The glyphs; may be NULL only when @p glyph_count is 0.
} GSHSCENE_Glyph_Run;

/**
 * @name Accounted bytes
 *
 * `GSHSCENE_Limits.max_bytes` bounds the **accounted bytes** of the live
 * resources of a store.  The figure is a formula, not a measurement of the
 * allocator's blocks, so that the limit means the same on every target and with
 * every allocator: a resource's base, plus, for a path, the per-element figure
 * for each element (the most a path element, a rational cubic in 3D, can take),
 * for a glyph run the per-glyph figure for each glyph, and for a picture the
 * per-item figure for each item of its list, for a face the per-axis
 * figure for each coordinate, for a palette the per-color figure for each
 * entry, for a gradient the per-stop figure for each stop, for a stroke style the per-dash figure for each dash
 * of its canonical array, and for an image its sample bytes and ::GSHSCENE_BYTES_PER_TILE for each tile (image.h).  What a resource holds by handle (a run's face,
 * a glyph's outline, an instanced picture) is a resource of its own and is
 * counted there.  An intern that would pass the limit is
 * ::GSHSCENE_ERR_LIMIT and builds and keeps nothing; a hit costs nothing; the
 * last release gives the bytes back.
 * @{
 */
#define GSHSCENE_BYTES_BASE ((size_t)128)        ///< Accounted bytes of any resource.
#define GSHSCENE_BYTES_PER_PATH_ELEMENT ((size_t)160) ///< Added for each element of a path (an arc takes 136 in a copy sized to its contents).
#define GSHSCENE_BYTES_PER_GLYPH ((size_t)32)    ///< Added for each glyph of a run.
#define GSHSCENE_BYTES_PER_ITEM ((size_t)256)    ///< Added for each item of a picture's list.
#define GSHSCENE_BYTES_PER_AXIS ((size_t)8)      ///< Added for each variation coordinate of a face.
#define GSHSCENE_BYTES_PER_COLOR ((size_t)48)    ///< Added for each entry of a palette.
#define GSHSCENE_BYTES_PER_STOP ((size_t)96)     ///< Added for each stop of a gradient.
#define GSHSCENE_BYTES_PER_WIDTH_STOP ((size_t)16) ///< Added for each stop of a width profile.
#define GSHSCENE_BYTES_PER_LINETYPE_ELEMENT ((size_t)80) ///< Added for each element of a linetype (its strings are added by their length).
#define GSHSCENE_BYTES_PER_DASH ((size_t)16)     ///< Added for each dash of a stroke style's canonical array (SK12).
#define GSHSCENE_BYTES_PER_TRANSFER_PIECE ((size_t)112) ///< Added for each piece of a mask's stitching transfer (MK4).
#define GSHSCENE_BYTES_PER_TRANSFER_SAMPLE ((size_t)8)  ///< Added for each sample of a mask's tables (MK4).
#define GSHSCENE_BYTES_PER_CLIP_MEMBER ((size_t)160)    ///< Added for each canonical member of a clip union (CU9); at least the member record the store keeps.
#define GSHSCENE_BYTES_PER_CLIP_INNER ((size_t)128)     ///< Added for each canonical inner clip of a clip union's members (CI6); at least the inner record the store keeps.
/** @} */

/** @brief Counters of a store, for tests and diagnostics. */
typedef struct GSHSCENE_Store_Stats {
  uint64_t live;       ///< Resources in the table with a reference held.
  uint64_t bytes;      ///< Accounted bytes of the live resources (see ::GSHSCENE_BYTES_BASE).
  uint64_t created;    ///< Resources ever made (the ids issued).
  uint64_t hits;       ///< Interns answered by an existing resource.
  uint64_t collisions; ///< Candidates with an equal index hash and unequal content that a lookup examined.
  uint64_t buckets;    ///< The table's current size.
} GSHSCENE_Store_Stats;

/**
 * @brief Maps a content hash to the hash the table is indexed by.
 *
 * The default is the identity.  A test supplies one that sends everything to
 * one value to plant a collision; the dump and hash of a resource are never
 * affected.  It may be called from any thread, concurrently, and must not call
 * the store.
 */
typedef uint64_t (*GSHSCENE_Index_Hash_Fn)(uint64_t content_hash, void * ctx);

/**
 * @brief Called once for each resource at its last release.
 *
 * It runs on the releasing thread, after the resource has left the table and
 * before its memory is freed, outside the store's lock, and may call the
 * store (except to retain this resource, which cannot be retained any more).
 * @p resource is readable for the duration of the call only.
 */
typedef void (*GSHSCENE_Release_Fn)(void * ctx, uint64_t id, const GSHSCENE_Resource * resource);

/**
 * @brief Make a store.
 *
 * @param alloc The allocator, or NULL for the default; copied.
 * @param limits The limits, or NULL for the defaults; copied.
 * @param out The store; written only on success.  Release it with
 *   ::gshscene_store_destroy.
 * @return ::GSHSCENE_OK, ::GSHSCENE_ERR_INVALID (NULL @p out) or
 *   ::GSHSCENE_ERR_OOM.
 */
GSHSCENE_API GSHSCENE_Result gshscene_store_create(const GSHSCENE_Allocator * alloc,
    const GSHSCENE_Limits * limits, GSHSCENE_Store ** out);

/**
 * @brief Make a store whose table is indexed by @p index_hash of the content hash.
 *
 * For tests and diagnostics: it is how a collision is planted.  Otherwise as
 * ::gshscene_store_create.
 *
 * @param index_hash The function, or NULL for the identity.
 * @param index_ctx Passed to it.
 */
GSHSCENE_API GSHSCENE_Result gshscene_store_create_with_index_hash(
    const GSHSCENE_Allocator * alloc, const GSHSCENE_Limits * limits,
    GSHSCENE_Index_Hash_Fn index_hash, void * index_ctx, GSHSCENE_Store ** out);

/**
 * @brief Drop the creator's reference to the store.
 *
 * The store and its table are freed when the last resource of it has been
 * released.  NULL is ignored.
 */
GSHSCENE_API void gshscene_store_destroy(GSHSCENE_Store * store);

/** @brief The store's counters.  @return ::GSHSCENE_OK or ::GSHSCENE_ERR_INVALID (NULL). */
GSHSCENE_API GSHSCENE_Result gshscene_store_stats(
    const GSHSCENE_Store * store, GSHSCENE_Store_Stats * out);

/**
 * @brief Register a release listener.
 *
 * @param store The store.
 * @param fn The function (not NULL).
 * @param ctx Passed to it.
 * @param out_token Names the registration for ::gshscene_store_remove_release_listener; never 0.
 * @return ::GSHSCENE_OK, ::GSHSCENE_ERR_INVALID or ::GSHSCENE_ERR_OOM.
 *
 * A listener hears of the resources released after this call returns, whichever
 * thread releases them.  Listeners are called in the order they were added.
 */
GSHSCENE_API GSHSCENE_Result gshscene_store_add_release_listener(GSHSCENE_Store * store,
    GSHSCENE_Release_Fn fn, void * ctx, uint64_t * out_token);

/**
 * @brief Remove a release listener.
 *
 * A call that began on another thread before this one may still finish after it
 * returns; keep the context alive until no release can be in flight.
 *
 * @return ::GSHSCENE_OK, ::GSHSCENE_ERR_INVALID (NULL, unknown token) or
 *   ::GSHSCENE_ERR_OOM.
 */
GSHSCENE_API GSHSCENE_Result gshscene_store_remove_release_listener(
    GSHSCENE_Store * store, uint64_t token);

/**
 * @brief Intern a path.
 *
 * The path is copied (the store holds its own).  If the store already has equal
 * content (bit for bit) with a reference held, that resource is returned and
 * nothing is copied.
 *
 * @param store The store.
 * @param path A path in 2D or 3D; the store never keeps a pointer to it.
 * @param out The handle, with a reference for the caller; written only on success.
 * @return ::GSHSCENE_OK, ::GSHSCENE_ERR_INVALID (NULL), ::GSHSCENE_ERR_LIMIT
 *   (`max_resource_elements`, `max_resources`) or ::GSHSCENE_ERR_OOM.  Likewise
 *   for the two below.
 */
GSHSCENE_API GSHSCENE_Result gshscene_store_intern_path(GSHSCENE_Store * store,
    const GSHGEOM_Path * path, const GSHSCENE_Resource ** out);

/**
 * @brief Intern a glyph run.
 *
 * The glyph array is copied; the face and a glyph's outline are retained.  ::GSHSCENE_ERR_INVALID for any
 * field the rules in ::GSHSCENE_Glyph_Run forbid (a font field on an outline run, a face or an outline that is
 * not a resource of the right kind of this store, a hint mode outside its enum, a non-finite number).
 */
GSHSCENE_API GSHSCENE_Result gshscene_store_intern_glyph_run(GSHSCENE_Store * store,
    const GSHSCENE_Glyph_Run * run, const GSHSCENE_Resource ** out);

/**
 * @brief Freeze a closed list into a picture and intern it.
 *
 * The list is copied (items, ties, and a reference on each resource they name).  A picture has no
 * foreground and no palette of its own (N10, N14): a foreground or palette paint in it resolves against
 * the list that draws it, so a list whose foreground is not the default, or that has a palette, is
 * ::GSHSCENE_ERR_INVALID here.
 * ::GSHSCENE_ERR_INVALID for an open list or one made for another store;
 * ::GSHSCENE_ERR_LIMIT when the picture's depth passes `max_picture_depth` or
 * its expansion passes `max_expansion`.
 */
GSHSCENE_API GSHSCENE_Result gshscene_store_intern_picture(GSHSCENE_Store * store,
    const GSHSCENE_List * list, const GSHSCENE_Resource ** out);

/**
 * @brief Copy a resource into another store (CP1 to CP5).
 *
 * - **CP1 The copy is the resource.**  The result is a resource of @p dst of the same kind whose content hash
 *   (::gshscene_resource_hash) and dump (::gshscene_resource_dump) are the original's: nothing a resource holds is lost,
 *   changed or reinterpreted, and it is interned, so a copy of content the destination already has is the handle it already has.
 * - **CP2 What it names is copied first.**  A glyph run's face and outlines, a picture's items (every resource a fill, a stroke, a
 *   clip, a group's soft mask or an instance names, and the one a paint names), a mask's picture, a pattern's tile, an image paint's
 *   image, a hatch's stroke style and a clip union's members are copied into @p dst before the resource that names them, so the result holds nothing of
 *   the source store.  A picture is recorded again, item by item, in the order it was closed in, and closed again.
 * - **CP3 A resource of @p dst is its own copy.**  The handle is retained and returned.
 * - **CP4 A bound face shares its binding.**  The copy of a face runs the same provider ops on the same context, which the caller
 *   keeps alive as long as either face exists; an unbound face copies as unbound.
 * - **CP5 The destination's limits apply.**  A copy that would pass the destination's `max_bytes`, `max_resources`, picture depth
 *   or expansion is ::GSHSCENE_ERR_LIMIT and keeps nothing; a picture's list is recorded with the default list limits.
 *
 * @param dst The store to copy into.
 * @param src A resource of any store, borrowed (it may be one of @p dst).
 * @param out The handle, with a reference for the caller; written only on success.
 * @return ::GSHSCENE_OK; ::GSHSCENE_ERR_INVALID (NULL); ::GSHSCENE_ERR_LIMIT; ::GSHSCENE_ERR_OOM; what interning the kind says
 *   of a resource that is in the source and not valid in the destination.
 */
GSHSCENE_API GSHSCENE_Result gshscene_store_copy_resource(GSHSCENE_Store * dst, const GSHSCENE_Resource * src,
    const GSHSCENE_Resource ** out);

/** The most entries a palette holds: an entry is in `[0, 0xFFFE]` (paint.h), so 65,535 of them. */
#define GSHSCENE_PALETTE_MAX_ENTRIES 65535u

/**
 * @brief Intern the plane (PL1): the one resource of its kind, which a fill may name where no outline bounds it.
 *
 * It has no content, so every call returns the store's plane while a handle to it is held (AD-27).  Declared in
 * fixed.h too, which is float-free.
 *
 * @param out The handle, with a reference for the caller; written only on success.
 * @return ::GSHSCENE_OK; ::GSHSCENE_ERR_INVALID (NULL); ::GSHSCENE_ERR_LIMIT (the store's limits); ::GSHSCENE_ERR_OOM.
 */
GSHSCENE_API GSHSCENE_Result gshscene_store_intern_plane(GSHSCENE_Store * store, const GSHSCENE_Resource ** out);

/**
 * @brief Intern a palette: @p count colors, copied.
 *
 * Each color is checked as a foreground is (::gshscene_color_check: finite components, `a` in `[0, 1]`, a space
 * this library carries).  A palette of no entries is legal (every palette paint against it is missing).  An 8-bit
 * table (a font's CPAL) is interned without floats by `gshscene_store_intern_palette_rgba8` (fixed.h).
 *
 * @param colors The colors; may be NULL only when @p count is 0.
 * @param out The handle, with a reference for the caller; written only on success.
 * @return ::GSHSCENE_OK; ::GSHSCENE_ERR_INVALID (NULL, an invalid color); ::GSHSCENE_ERR_UNSUPPORTED (a reserved
 *   space); ::GSHSCENE_ERR_LIMIT (more than ::GSHSCENE_PALETTE_MAX_ENTRIES, the store's limits, or an entry with a
 *   component past `2^16`, N1, decided after every entry's validity); ::GSHSCENE_ERR_OOM.
 */
GSHSCENE_API GSHSCENE_Result gshscene_store_intern_palette(GSHSCENE_Store * store, size_t count,
    const GSHSCENE_Color * colors, const GSHSCENE_Resource ** out);

/** @brief How many entries a palette resource has; 0 for NULL and for anything else. */
GSHSCENE_API size_t gshscene_resource_palette_count(const GSHSCENE_Resource * resource);

/**
 * @brief One entry of a palette resource.
 *
 * @return ::GSHSCENE_OK; ::GSHSCENE_ERR_INVALID (NULL, not a palette, @p index at or past the count).
 */
GSHSCENE_API GSHSCENE_Result gshscene_resource_palette_color(
    const GSHSCENE_Resource * resource, size_t index, GSHSCENE_Color * out);

/**
 * @brief Intern a gradient (paint.h, G1 to G3): its content is copied and its stops sorted stably by offset.
 *
 * Nothing is converted (G3): the stops are kept as given, and ::gshscene_gradient_resolve converts them at draw
 * time.  A degenerate gradient (G10) is legal.
 *
 * @param gradient The content.  Each stop's color is checked as a fill's paint is (list.h), and must not be a
 *   gradient; a solid stop in the target's (zero) space needs a gradient whose `space` is zero.
 * @param out The handle, with a reference for the caller; written only on success.
 * @return ::GSHSCENE_OK; ::GSHSCENE_ERR_INVALID (NULL, a kind, extend, unit or flag outside its range, a non-finite
 *   double, a nonzero field of another kind, a map that is not a valid map, an invalid stop); ::GSHSCENE_ERR_UNSUPPORTED (a
 *   valid 3D map, as every 3D map of the waist is, or a reserved space; decided after every validity check and before the bounds); ::GSHSCENE_ERR_LIMIT (more stops than `max_resource_elements`, the store's other limits, G14's
 *   bounds, a solid stop with a component past `2^16` (N1));
 *   ::GSHSCENE_ERR_OOM.
 */
GSHSCENE_API GSHSCENE_Result gshscene_store_intern_gradient(GSHSCENE_Store * store, const GSHSCENE_Gradient * gradient,
    const GSHSCENE_Resource ** out);

/**
 * @brief Read a gradient resource back.
 *
 * @param out The content as stored (G2: the stops sorted); `stops` points into the resource and is valid while a
 *   handle is held.  Written only on success.
 * @return ::GSHSCENE_OK or ::GSHSCENE_ERR_INVALID (NULL, not a gradient).
 */
GSHSCENE_API GSHSCENE_Result gshscene_resource_gradient(const GSHSCENE_Resource * resource, GSHSCENE_Gradient * out);

/**
 * @brief Take another reference.
 *
 * @return @p resource (for chaining); NULL for NULL.  Only a handle with a
 *   reference held may be retained.
 */
GSHSCENE_API const GSHSCENE_Resource * gshscene_resource_retain(const GSHSCENE_Resource * resource);

/**
 * @brief Drop a reference; the last one frees the resource (and releases what it holds).
 *
 * NULL is ignored.  Release listeners are called at the last release.
 */
GSHSCENE_API void gshscene_resource_release(const GSHSCENE_Resource * resource);

/** @brief The resource's kind; ::GSHSCENE_RESOURCE_KIND_COUNT for NULL. */
GSHSCENE_API GSHSCENE_Resource_Kind gshscene_resource_kind(const GSHSCENE_Resource * resource);

/**
 * @brief The resource's id, never issued twice by any store of the process; 0 for NULL.
 *
 * The high half is the store's serial among the stores of the process (from 1) and the low half counts the resources it has made, so
 * a sink that keys a cache on the id cannot confuse the resources of two stores.  A store refuses a resource past 2^32 - 1 of its
 * own, and a process a store past its 2^32 - 2nd.
 */
GSHSCENE_API uint64_t gshscene_resource_id(const GSHSCENE_Resource * resource);

/** @brief The content hash, as the file comment spells it; the offset basis for NULL. */
GSHSCENE_API uint64_t gshscene_resource_hash(const GSHSCENE_Resource * resource);

/** @brief The accounted bytes of the resource (see ::GSHSCENE_BYTES_BASE); 0 for NULL. */
GSHSCENE_API size_t gshscene_resource_bytes(const GSHSCENE_Resource * resource);

/** @brief The current reference count, for tests (a racing thread makes it stale); 0 for NULL. */
GSHSCENE_API size_t gshscene_resource_refcount(const GSHSCENE_Resource * resource);

/**
 * @brief The store's copy of a path resource.
 *
 * @return The path, valid while a handle is held; NULL if @p resource is NULL or not a path.
 */
GSHSCENE_API const GSHGEOM_Path * gshscene_resource_path(const GSHSCENE_Resource * resource);

/**
 * @brief Read a glyph run resource back.
 *
 * @param out The run; `glyphs` points into the resource and is valid while a
 *   handle is held.  Written only on success.
 * @return ::GSHSCENE_OK or ::GSHSCENE_ERR_INVALID (NULL, not a glyph run).
 */
GSHSCENE_API GSHSCENE_Result gshscene_resource_glyph_run(
    const GSHSCENE_Resource * resource, GSHSCENE_Glyph_Run * out);

/** @brief The characters of a glyph run and their clusters (RT1 to RT3). */
typedef struct GSHSCENE_Run_Text {
  const char * text;         ///< UTF-8, @p length bytes (a U+0000 is a character like any other); may be NULL only when @p length is 0.
  size_t length;             ///< The bytes of @p text.
  const uint32_t * clusters; ///< One per glyph: the offset in @p text its cluster starts at; may be NULL only when @p cluster_count is 0.
  size_t cluster_count;      ///< The glyphs.
} GSHSCENE_Run_Text;

/**
 * @brief Intern a run text (RT1 to RT6).  Equal text and clusters are one handle.
 *
 * @param out The handle, with a reference for the caller; written only on success.
 * @return ::GSHSCENE_OK; ::GSHSCENE_ERR_INVALID (NULL, text that is not UTF-8, an offset that is not on a character
 *   boundary or not below the length, a nonzero offset with an empty text, a text no glyph's offset 0 begins);
 *   ::GSHSCENE_ERR_LIMIT (RT6); ::GSHSCENE_ERR_OOM.
 */
GSHSCENE_API GSHSCENE_Result gshscene_store_intern_run_text(
    GSHSCENE_Store * store, const GSHSCENE_Run_Text * desc, const GSHSCENE_Resource ** out);

/**
 * @brief The run text of the glyphs that are left when a run loses some: the characters of the clusters @p glyphs
 *   touch, in the text's order, with their offsets taken anew.
 *
 * A cluster keeps all its characters while any of its glyphs is kept, and a cluster with none kept takes its
 * characters with it.
 *
 * @param text A run text of @p store.
 * @param glyphs The kept glyphs' indices in the old run, in the new run's order; may be NULL only when @p count is 0.
 * @param out The handle, with a reference for the caller; written only on success.
 * @return ::GSHSCENE_OK; ::GSHSCENE_ERR_INVALID (NULL, not a run text of the store, an index past its glyphs);
 *   ::GSHSCENE_ERR_LIMIT (RT6); ::GSHSCENE_ERR_OOM.
 */
GSHSCENE_API GSHSCENE_Result gshscene_store_intern_run_text_subset(GSHSCENE_Store * store, const GSHSCENE_Resource * text,
    const size_t * glyphs, size_t count, const GSHSCENE_Resource ** out);

/**
 * @brief Read a run text back.
 *
 * @param out Written only on success; it points into the resource, valid while a handle is held.  `text` is never NULL
 *   and has a NUL after its @p length bytes.
 * @return ::GSHSCENE_OK or ::GSHSCENE_ERR_INVALID (NULL, not a run text).
 */
GSHSCENE_API GSHSCENE_Result gshscene_resource_run_text(const GSHSCENE_Resource * resource, GSHSCENE_Run_Text * out);

/** @brief The closed list of a picture resource; NULL if @p resource is NULL or not a picture. */
GSHSCENE_API const GSHSCENE_List * gshscene_resource_picture(const GSHSCENE_Resource * resource);

/** @brief A picture's depth (1 for one with no instance); 0 for anything else. */
GSHSCENE_API size_t gshscene_resource_picture_depth(const GSHSCENE_Resource * resource);

/**
 * @brief Write the resource as text (see the file comment).
 *
 * @return ::GSHSCENE_OK, ::GSHSCENE_ERR_INVALID (NULL) or ::GSHSCENE_ERR_IO.
 */
GSHSCENE_API GSHSCENE_Result gshscene_resource_dump(const GSHSCENE_Resource * resource, FILE * out);

#ifdef __cplusplus
}
#endif

#endif /* GHOTI_IO_GSHSCENE_RESOURCE_H */
