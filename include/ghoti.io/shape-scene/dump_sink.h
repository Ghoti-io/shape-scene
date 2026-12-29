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
 * @file dump_sink.h
 *
 * The test sink (story 13a, AD-11's second backend): a ::GSHSCENE_Sink that
 * composites nothing, writes an AD-21 dump of every unit it goes through, and
 * stamps one marker rectangle per drawn unit into a raster target, so that the
 * contract's statements about a target (strict leaves it untouched, cancel leaves
 * a prefix, damage leaves the outside alone) can be seen to hold or to break.
 * Its capabilities are configurable, so every path of the contract is reachable:
 * refusals and approximations, a sink that cannot block and completes when it is
 * stepped, a sink with thread affinity, a sink that can cancel only before
 * submission, a sink without readback or caller memory, and a writer (`STREAM`)
 * target.  It is independent of shape-cpu: it shares only `shape-geometry`'s maps
 * and bounds.
 *
 * ### What it does
 *
 * Targets: an RGBA 8-bit interleaved raster (either alpha form) and a stream;
 * which of the two it accepts, and its caps for each, are the configuration's.
 * It walks the list's expansion in paint order (sink.h's ::GSHSCENE_Expansion).  For
 * each unit it decides with ::gshscene_caps_disposition (a refused push or
 * instance skips its block, as S6 says), and for a fill or clip it composes the
 * maps of the enclosing instances, the item's and the target's
 * (`gshgeom_map_compose_chain`) and maps the four corners of the resource's
 * model-space box: its **box**, in target units.  The box of a path is its
 * bounds; of a run from outlines, the union of its outlines' bounds moved by each
 * glyph's position; of a run from a font, the union of its glyphs' design boxes
 * (the provider's `glyph_box`) placed by each glyph's position at `size / upem`
 * (a glyph whose box cannot be had adds nothing).  An item whose box is wider or
 * taller than `max_extent` (the sink's one resource limit) is refused while
 * drawing (`RESOURCE_LIMIT`).  A fill of the plane (resource.h, PL1) has no box: its record's
 * box is the literal `*`, `max_extent` does not apply to it (a limit on an item's box, which a plane has none of),
 * and on a pixel target it stamps the clip region in force (the clips met with the area, as every stamp is), inside
 * a group adding that region to what the group gathers.
 *
 * **A run from a font** (story 14a) is decided with glyph.h's route, as the plan
 * decided it: a run the route refuses is skipped (the plan reported it).  Each
 * glyph then goes to its face's provider by its route, `glyph_device_path` on the
 * fast tier and `glyph_outline` on the general route, and the provider's answer
 * makes glyph.h's per-glyph entry; a refused glyph under strict stops the render
 * at the item (S6).  A glyph's provider paths take at most 64 KiB of scratch,
 * carved from the render's memory (so `CALLER_MEMORY` holds); past it the glyph is
 * refused (`RESOURCE_LIMIT`).
 *
 * **A stroke** (S20) is decided by the caps, as the plan decided it, with the maps of the enclosing instances and the
 * target's (a feature it lacks refuses the stroke, `STROKE_STYLE`, unless the caps say `STROKE_EXPAND`); a stroke the
 * notice predicate says draws nothing is an `X class=5` record; a run from an unbound face is refused by the plan
 * (ST5, `FACE_UNBOUND`); a box past `max_extent` is refused as a fill's is.  A stroke of a run takes no route, makes
 * no `Y` record and no hint entry (ST3), and calls the provider's outline only: its `outline=` is the hash of the
 * expansion of ST1's centerline at the canonical map, exactly as for a path, and the notes of its glyphs (ST1) are
 * reported once the expansion is made, as a fill's glyphs' are (a glyph refused under strict stops the render at the
 * item).  Its box is the run's design boxes placed, as a fill's.  A stroke's expansion, of a run as of a path, is made in a scratch of one MiB, and a run's
 * centerline (with the glyphs' outlines it is made from) in another, each carved from the render's memory only when the list
 * holds such a stroke, so one that does not fit is the sink's resource limit, in every mode alike.
 *
 * **Stamps** (pixel targets only).  A fill or stroke outside every group stamps its box,
 * rounded out to whole pixels and clipped by the clips in force, the extent and
 * the damage, with four bytes of its **mark** (the low 32 bits of FNV-1a 64 over
 * `u64` chain length and `u64` each index, little-endian: R, G, B, A).  Inside a
 * group nothing is stamped: the group gathers the union of its fills' clipped
 * boxes and, at its pop, stamps that union (clipped by the clips in force at its
 * push) with its push's mark, or hands it to the group around it.  So a group is
 * one rectangle, and a group still open when a render stops is never stamped (S7).
 *
 * ### The dump (format 1)
 *
 * Written to a stream target, or to `log` for a raster target, one line per
 * record: `gshscene.dump-sink 1 kind=N unit=N units=T list=<16 hex digits>`; then,
 * for each unit, `U <chain> <record>` where the record is
 * `F res=<kind>:<hash> map=<hash> rule=N box=<x0> <y0> <x1> <y1>` (a fill; a
 * gradient fill has ` grad=<id>`, the gradient's resource id, before `box=`, an image fill ` img=<id>` and a pattern fill ` pat=<id>`),
 * `C res=<kind>:<hash> map=<hash> rule=N box=<x0> <y0> <x1> <y1>` (a clip push),
 * `c` (a clip pop), `G opacity=<hex> composite=N` (a group push; with ` isolation=N knockout=N mask=<hash>` when a
 * configuration claims PDF's group fields and the group sets one, T1, and ` maskmap=<hash>`, the hash of the mask's
 * placement, when it names a mask, MK13, then ` filter=<hash>` and, for a filter applied to the backdrop, ` fmode=1`, D-FL13), `g` (a group pop),
 * `I res=picture:<hash>` (an instance),
 * `P class=N reason=N source=N code=N approx=N map=<hash> box=<x0> <y0> <x1> <y1>` (a placeholder, list.h PH1: the
 * class and reason the planning pass wrote for it, PH3, in every configuration whatever its caps claim; `map` the
 * composed map's hash and `box` the item's box under it in target units, `-` for none; nothing is drawn or stamped),
 * `K res=<kind>:<hash> style=<id> map=<hash> box=<x0> <y0> <x1> <y1> expand=N outline=<hash>` (a stroke, S20: `style`
 * the style's resource id, `map` the composed map's hash, `box` SK10's bound of the centerline's box in target units
 * (`-` when empty), `expand` the `GSHSCENE_STROKE_NATIVE_*` bits, in decimal, of the features the stroke requires that
 * the caps do not emit (0 for a stroke drawn as a stroke; the rest are expanded, `STROKE_EXPAND`), `outline` the 16 hex
 * digits of `gshgeom_stroke_outline_hash` of the stroke's expansion (strokes story S4, SC10: the style converted by
 * `gshscene_resource_stroke_geometry`, the composed map in pixels, `gshgeom_stroke_canonical_map`, the default tolerance;
 * for every configuration and disposition, a status outline included; on a raster target the very outline shape-cpu
 * draws; for a run the expansion of its centerline, strokes story S5, ST10); a stroke whose centerline or expansion does
 * not fit the sink's scratch is refused, `RESOURCE_LIMIT`; a gradient stroke has ` grad=<id>` before
 * `box=`), or `X class=N reason=N` (a unit not
 * drawn: refused, or inside a refused block, or a gradient fill or a stroke that draws
 * nothing, class 5, `NOTICE`, which is not stamped; sink.h, S17, S20); after a
 * gradient fill's record, the first time the render meets that gradient, its
 * record `R <id> <hash> space=<space> stops=N` (the interpolation space as
 * `P:T:<gamma hex>`) and one line `r <offset> <r> <g> <b> <a>` per stop as
 * `gshscene_gradient_resolve` gives it (each double's bits; the request's list's
 * foreground and palette, the target's resolved space): once per gradient per
 * render, by id, as a writer emits one; for a mesh, likewise, `N <id> <hash> kind=N space=<space> elements=N stops=N`
 * and one line `n <offset> <r> <g> <b> <a>` per stop of its color line, or with none `n <r> <g> <b> <a>` per corner; after a stroke's record, the first time the render meets its style, its record
 * `Q <id> <hash> width=<hex> space=N join=N miter=<hex> cap=N degenerate=N align=N rule=N scope=N offset=<hex>
 * dashes=N profile=<hash>` (the style's dump fields) and a line `d <hex>` per dash, once per style per render, as a
 * writer emits a style once, then the gradient's record as for a fill; after a group's record, when it names a mask the
 * render has not yet met, `W <id> <hash> picture=<hash> mode=N coeff=N acts=N rspace=<space> lspace=<space> backdrop=<hex> <hex>
 * <hex> bspace=<space>` (MK14: once per render by id, as a writer emits an `SMask` once; never the picture's items), `w kind=N
 * c0=<hex> c1=<hex> n=<hex> samples=N pieces=N`, an `s <hex>` per top-level sample and a `p lo=<hex> hi=<hex> e0=<hex> e1=<hex>
 * leaf=N c0=<hex> c1=<hex> n=<hex> samples=N` per piece with an `s <hex>` per sample of its own; for a fill or clip of a run from a
 * font, after its record, one line per glyph, `Y <index> f <hash> status=N` (the
 * fast tier: `gshgeom_device_path_hash` of the device path, the whole pixel
 * added, and the provider's hint status), `Y <index> g <hash> status=0` (the
 * general route: FNV-1a 64 of `u64` `gshgeom_path_hash` of the outline and `u64`
 * `gshgeom_map_hash` of the glyph's map) or `Y <index> x reason=N` (a refused
 * glyph); for a pixel target, after the unit,
 * `S <x0> <y0> <x1> <y1> <mark>` for each stamp it makes (decimal pixel edges,
 * the mark as 8 hexadecimal digits); and last `E result=N processed=P done=D`.  A
 * chain is its indices in decimal joined by `.`; a hash is 16 hexadecimal digits
 * and a `double` the 16 hexadecimal digits of its bit pattern; `map` is
 * `gshgeom_map_hash` of the composed map.  The **output hash** is FNV-1a 64 of the
 * dump's bytes: the test sink's output is a text document, so its spelling is its
 * text.
 *
 * ### Pattern records (S22)
 *
 * A fill or stroke painted with a pattern (pattern.h) has ` pat=<id>` before `box=`, and after its record, the first time the render
 * meets the pattern's id, the tile `V <id> <hash> items=N` (the picture's id, content hash and item count; never its items, which the
 * planning pass walks) when the render has not met the tile's id, then the pattern `Z <id> <hash> tile=<id> cell=<x> <y> <w> <h>
 * step=<xs> <ys> repeat=<rx><ry> map=<hash> tint=<-|kind r g b a space entry>` with each double as 16 hexadecimal digits.  Each is
 * written once per id, as a writer emits a tile once and refers to it by handle.  A configuration without ::GSHSCENE_CAP_PATTERN
 * refuses the unit (`PATTERN`) and writes neither record; a pattern with a unit in its tile the caps refuse is refused as well, and the
 * unit in the tile is the planning pass's entry, with the chain `[... , i, j]`.
 *
 * ### Hatch records (S23)
 *
 * A fill painted with a hatch (hatch.h) has ` hatch=<id> lines=<n> pieces=<hash|->` before `box=`, in every configuration that draws
 * hatches: `lines` is the lines of the use (shape-geometry's hatch.h, HX5) and `pieces` the 16-digit hash of the pieces
 * (`gshgeom_hatch_pieces_hash`) at the canonical map (the composed map with its translation's fraction), `-` for a hatch that draws no
 * piece; the box is the region's outset as a stroke's is, without a join (::gshscene_hatch_bounds).  After the fill's record, the
 * first time the render meets the hatch's id, its style's `Q` record and `H <id> <hash> unit=N nesting=N style=<id> map=<hash>
 * ink=<kind r g b a primaries:transfer:gamma entry> families=N`, then for each family `h <angle> <ox> <oy> <dx> <dy> dashes=N` and a
 * line `d <dash>` for each element, every double as 16 hexadecimal digits: a record that states the resource, so a writer (or a test)
 * can rebuild an equal one.  A configuration without ::GSHSCENE_CAP_HATCH refuses the unit (`HATCH`) and writes neither.
 *
 * ` pat=<id>` is followed by ` copies=<n>`: the number of copies of the use (pattern.h PT5; shape-geometry's lattice.h, the
 * function a sink that draws patterns counts with), at the top level of the tile (a pattern nested in the tile is not summed).
 * The chain is `T I_1 .. I_k M G`, composed in one call.  The rectangle is the item's box in whole pixels (rounded out, the
 * stamp's rectangle) met with every clip in force and the extent, **whatever the damage** (a render of a part has the whole
 * render's count), taken as a closed rectangle; a writer's target, which has no extent, leaves that out.  `copies=0` when the
 * rectangle is empty; `copies=>4194304` when the copies are more than 2^22 (this field only: the test sink has no limit on a render);
 * `copies=-` when the composed map or the lattice is one the enumeration refuses.  A pattern that draws nothing (PT10) is a
 * notice and has no record, so no field.  A stroke's rectangle is its `box=` (SK10's bound of the centerline, wider than the outline
 * a rasterizer measures), so a sink compares its own count with a stroke's field only where that box is its own.
 *
 * ### Primitive and arc records (PR10)
 *
 * Only when the configuration's `records` asks (default none).  After the record of a fill, clip or stroke of a path resource: with
 * `PRIMITIVES`, for a tagged path, a line `T prim=<kind> flip_x=N flip_y=N` followed by the parameters, each as `name=<16 hex digits>`:
 * `rect` and `rounded-rect` have `x y w h`, `rounded-rect` then `rtlx rtly rtrx rtry rbrx rbry rblx rbly` (the radii top-left, top-right, bottom-right,
 * bottom-left), `ellipse` has `cx cy rx ry`; with `ARCS`, for each arc element of the path, a line `a <index> circular=1 centre=<x> <y>
 * radius=<r> positive=N` (a circular arc under a similarity, the centre and radius in target units, `positive` 1 for the positive sense on the
 * target) or `a <index> circular=0` (an elliptical arc, or an arc under a map that is not a similarity, or whose map is singular).
 *
 * ### Units and cancel
 *
 * Each unit is one unit of work (`work_measure` "units").  In-line, a render
 * completes inside `begin`.  Deferred (::GSHSCENE_DUMP_SINK_DEFERRED), `begin`
 * returns with the job running and ::gshscene_dump_sink_step goes through up to
 * `step_units` units of every running job, the way an event loop turns; `wait`
 * steps until the job is done when the caps say it can block.
 */

#ifndef GHOTI_IO_GSHSCENE_DUMP_SINK_H
#define GHOTI_IO_GSHSCENE_DUMP_SINK_H

#include <ghoti.io/shape-scene/allocator.h>
#include <ghoti.io/shape-scene/core.h>
#include <ghoti.io/shape-scene/macros.h>
#include <ghoti.io/shape-scene/sink.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief When a job of the test sink completes. */
typedef enum GSHSCENE_Dump_Sink_Completion {
  GSHSCENE_DUMP_SINK_INLINE = 0,   ///< Inside `begin`.
  GSHSCENE_DUMP_SINK_DEFERRED = 1, ///< When stepped (::gshscene_dump_sink_step) or waited for.
  GSHSCENE_DUMP_SINK_COMPLETION_COUNT
} GSHSCENE_Dump_Sink_Completion;

/**
 * @brief Records a configuration asks the test sink for (PR10); the dump's spelling is in the file comment.
 *
 * `PRIMITIVES` is the writer-like configuration: a fill, clip or stroke of a tagged path resource is followed by a line `T` that
 * names the tag and its parameters, so that a writer can emit `<circle>`, `<ellipse>`, `<rect>` or `re`; a circle is an ellipse with equal
 * radii and "circular" the writer's predicate over the recorded parameters, not a tag.  `ARCS` is the toolpath-like configuration: every
 * arc element of the item's path is followed by a line `a` that says what a G2 or G3 needs under the item's composed map (the circle
 * for a circular arc under a similarity, otherwise `circular=0`), never the chord and never a refusal.  A raster-like sink needs neither.
 */
typedef enum GSHSCENE_Dump_Sink_Records {
  GSHSCENE_DUMP_RECORD_PRIMITIVES = 1, ///< The `T` line of a tagged path.
  GSHSCENE_DUMP_RECORD_ARCS = 2,       ///< An `a` line for each arc of a path.
  GSHSCENE_DUMP_RECORD_CLIP_UNION = 4, ///< The `m` lines of a clip union: one per member, in canonical order, after the union's `C` line (CU23).
  GSHSCENE_DUMP_RECORDS_ALL = 7        ///< All three.
} GSHSCENE_Dump_Sink_Records;

/** @brief The test sink's configuration.  Start from ::gshscene_dump_sink_config_default. */
typedef struct GSHSCENE_Dump_Sink_Config {
  GSHSCENE_Sink_Caps raster_caps; ///< Its caps for an RGBA 8-bit raster target.
  GSHSCENE_Sink_Caps stream_caps; ///< Its caps for a stream target.
  uint32_t targets;               ///< Bit `1 << kind` for each target kind it accepts (raster, stream).
  uint32_t completion;            ///< A ::GSHSCENE_Dump_Sink_Completion.
  size_t step_units;              ///< Deferred: units a step goes through per job; 0 is all of them.
  /** The resource limit: a fill or clip whose box is wider or taller than this, in target units, is refused while drawing.  0 is none. */
  double max_extent;
  /**
   * The resource limit on a stroke: the most points one part of its outline may hold, the same on every target; a stroke past it is
   * refused while drawing.  0 is the default, 131072.  The sink gives the expansion 512 bytes for each point, so a render that
   * holds a stroke needs that much workspace (64 MiB at the default); a count too large to size is refused at creation.  The
   * pinned hashes of the test corpus are for the default: a dump made under another cap is not comparable with them.
   */
  size_t max_stroke_points;
  /** For a raster target, where the dump goes; NULL for nowhere (the output hash is still kept).  Not owned. */
  const GSHSCENE_Writer * log;
  /**
   * Which records a writer or a toolpath sink would need beyond the drawing, a bit set of ::GSHSCENE_Dump_Sink_Records (primitive.h, PR10).  0, the
   * default, is none, and the dump is exactly what it was without them.  The bits are the configuration's, not capabilities: no
   * capability bit or report reason is added for a primitive, and a sink that does not read the tag does not know it exists.
   */
  uint32_t records;
  uint8_t _reserved[12];          ///< Zero.
} GSHSCENE_Dump_Sink_Config;

/**
 * @brief The default configuration: both targets; for each, every item kind, operator and gradient kind, every
 *   stroke feature native (`stroke_native` ::GSHSCENE_STROKE_NATIVE_ALL), the flags
 *   `CAN_BLOCK`, `READBACK` (raster only), `CALLER_MEMORY`, `GLYPHS_FROM_FONT`, `CLIP_AA`, `BLEND_SPACES`,
 *   `GRADIENT_SPACES`, `PREPARE`, `STROKE_RUNS`, `IMAGE_FILTER_SPACES`, `GROUP_SOFT_MASK`, `PATTERN` and `HATCH`; cancel
 *   between units with a work bound of 1 unit; in-line; no extent limit; no log.  NULL is ignored.
 */
GSHSCENE_API void gshscene_dump_sink_config_default(GSHSCENE_Dump_Sink_Config * config);

/**
 * @brief Make a test sink.
 *
 * @param alloc Its allocator (every allocation of a render that is not `CALLER_MEMORY`), or NULL for the default.
 * @param limits `max_jobs` (sink.h); NULL for the defaults.
 * @param config The configuration (copied), or NULL for the default.
 * @param out The sink; written only on success.  Destroy it with ::gshscene_sink_destroy.
 * @return ::GSHSCENE_OK; ::GSHSCENE_ERR_INVALID (NULL @p out; caps with undefined bits (flags, gradient kinds or stroke features), a cancel unit outside its
 *   enum, a NULL work measure, nonzero reserved bytes; `CAN_BLOCK` and `THREAD_AFFINE` differing between the two
 *   caps; an unknown target bit or completion; a negative or non-finite `max_extent`; an in-line sink that cannot
 *   block); ::GSHSCENE_ERR_OOM.
 */
GSHSCENE_API GSHSCENE_Result gshscene_dump_sink_create(const GSHSCENE_Allocator * alloc,
    const GSHSCENE_Limits * limits, const GSHSCENE_Dump_Sink_Config * config, GSHSCENE_Sink ** out);

/**
 * @brief Turn the event loop of a deferred test sink once: up to `step_units` units of every running job.
 *
 * Jobs complete here (and their `on_complete` runs here).  Call it from the creating thread of an affine sink.
 *
 * @param out_running The jobs still running afterwards, or NULL.
 * @return ::GSHSCENE_OK; ::GSHSCENE_ERR_INVALID (NULL, not a test sink, the wrong thread).
 */
GSHSCENE_API GSHSCENE_Result gshscene_dump_sink_step(GSHSCENE_Sink * sink, size_t * out_running);

/**
 * @brief The output hash of a completed job of a test sink (see the file comment).
 *
 * @return ::GSHSCENE_OK; ::GSHSCENE_ERR_INVALID (NULL, not done, not a test sink's job).
 */
GSHSCENE_API GSHSCENE_Result gshscene_dump_sink_output_hash(const GSHSCENE_Job * job, uint64_t * out);

#ifdef __cplusplus
}
#endif

#endif /* GHOTI_IO_GSHSCENE_DUMP_SINK_H */
