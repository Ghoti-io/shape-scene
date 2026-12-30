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
 * @file
 *
 * The structures of the store, the resources and the lists, and the functions
 * the three source files share.  Internal: not installed.
 */

#ifndef GHOTI_IO_GSHSCENE_INTERNAL_H
#define GHOTI_IO_GSHSCENE_INTERNAL_H

#include <ghoti.io/shape-scene/macros.h>

#include <ghoti.io/shape-scene/shape-scene.h>

#include <ghoti.io/cutil/atomic.h>
#include <ghoti.io/cutil/mutex.h>

#include <ghoti.io/shape-geometry/hash.h>

#include <stddef.h>
#include <stdint.h>

/** Items per list segment, for the first; each segment holds twice the one before. */
#define GSHSCENE_SEGMENT_FIRST 16u

/** Segments a list can have: with 16 items in the first, `16 * (2^28 - 1)` items. */
#define GSHSCENE_SEGMENT_MAX 28u

/** Bytes of a standard arena chunk's payload. */
#define GSHSCENE_CHUNK_PAYLOAD 16384u

/** Alignment of everything the arena returns. */
#define GSHSCENE_ARENA_ALIGN 16u

/** An arena chunk; its payload follows, aligned. */
typedef struct GSHSCENE_Chunk {
  struct GSHSCENE_Chunk * next;
  size_t capacity; /* payload bytes */
  size_t used;
} GSHSCENE_Chunk;

/** One registered listener. */
typedef struct GSHSCENE_Listener {
  uint64_t token;
  GSHSCENE_Release_Fn fn;
  void * ctx;
} GSHSCENE_Listener;

/** A copy-on-write array of listeners, counted. */
typedef struct GSHSCENE_Listeners {
  GCU_Atomic_Size refs;
  size_t count;
  GSHSCENE_Listener items[]; /* count of them */
} GSHSCENE_Listeners;

struct GSHSCENE_Resource {
  GSHSCENE_Store * store;
  struct GSHSCENE_Resource * next; /* the table's chain */
  GCU_Atomic_Size refs;
  uint64_t id;
  uint64_t hash;  /* the content hash */
  uint64_t index; /* what the table is indexed by */
  size_t bytes;   /* accounted bytes (resource.h) */
  GSHSCENE_Resource_Kind kind;
  GSHSCENE_Primitive primitive; /* a path's tag (primitive.h); kind NONE and zero for every other resource */
  union {
    GSHGEOM_Path * path;
    struct {
      GSHSCENE_Glyph_Run run; /* glyphs points at the copy below */
      GSHSCENE_Glyph * glyphs;
    } glyphs;
    struct {
      GSHSCENE_List * list;
      size_t depth;
    } picture;
    struct {
      GSHSCENE_Face face;           /* coords points at the copy below */
      int16_t * coords;
      GSHSCENE_Glyph_Provider ops;  /* the binding's ops, copied; meaningful when bound */
      void * ctx;
      GSHSCENE_Face_Info info;      /* as face_info gave it when the face was built */
      int bound;
    } face;
    struct {
      GSHSCENE_Color * colors; /* count of them, copied */
      size_t count;
    } palette;
    struct {
      GSHSCENE_Run_Text t; /* clusters points at `block`, text just past them */
      void * block;
    } run_text;
    struct {
      GSHSCENE_Gradient g;            /* canonical; stops points at the copy below */
      GSHSCENE_Gradient_Stop * stops; /* sorted stably by offset, stop_count of them */
      uint32_t palette_need;          /* the largest palette entry a stop names, plus one; 0 for none */
      int foreground;                 /* a stop is a foreground paint */
    } gradient;
    struct {
      GSHSCENE_Mesh m;                /* canonical (mesh.h); the arrays point at the copies below */
      double * points;
      GSHSCENE_Paint * colors;        /* NULL with a color line */
      double * params;                /* NULL without one */
      GSHSCENE_Gradient_Stop * stops; /* sorted stably by offset */
      uint32_t palette_need;          /* the largest palette entry a corner or stop names, plus one; 0 for none */
      int foreground;                 /* a corner or stop is a foreground paint */
    } mesh;
    struct {
      GSHSCENE_Stroke_Style s; /* canonical (SK3); dashes points at the copy below */
      double * dashes;         /* dash_count of them, NULL for none */
    } stroke;
    struct {
      GSHGEOM_Width_Stop * stops;  /* count of them, copied, `-0` as `+0` */
      GSHGEOM_Width_Profile geom;  /* the geometry library's view of the stops, for a style's conversion */
      double max_factor;           /* the largest factor, for a stroke's bounds */
    } profile;
    struct {
      GSHSCENE_Linetype_Element * elements; /* element_count of them, their strings in `pool` */
      char * pool;                          /* the name, the description and every element's strings */
      const char * name;
      const char * description;             /* NULL for none */
      size_t element_count;
      int complex;                          /* an element is TEXT or SHAPE (LT5) */
    } linetype;
    struct {
      GSHSCENE_Filter f;          /* canonical (FL1); the arrays point into the arena below, the images are retained */
      uint8_t * arena;            /* the primitives, their inputs and their tables, one block */
      uint8_t * canon;            /* the canonical string (FL12): the content's one definition */
      size_t canon_len;
    } filter;
    struct {
      GSHSCENE_Image_Paint p;     /* canonical (IP1); image and tint point at the copies below */
      GSHSCENE_Paint tint;        /* the tint, when the image is alpha-only */
      const GSHSCENE_Resource * image; /* retained */
      int foreground;             /* the tint is a foreground paint */
      uint32_t palette_need;      /* the tint's palette entry, plus one; 0 for none */
    } imagepaint;
    struct {
      GSHSCENE_Image_Info info;   /* IM1 */
      const unsigned char * rows; /* the first row: the copy below, or the taken raster's pixels */
      size_t stride;              /* bytes between rows: a copy's is its row, a raster's is its own */
      size_t row_bytes;           /* bytes of samples in a row */
      unsigned char * copy;       /* a copy's samples, tightly packed; NULL for a take */
      GIMG_Raster * raster;       /* a taken raster; NULL for a copy */
      int owns_raster;            /* the raster is the store's to destroy (set once the intern has linked it) */
      uint64_t * tiles;           /* tiles_x * tiles_y hashes in tile order */
    } image;
    struct {
      GSHSCENE_Pattern p;             /* canonical (PT1); the tile points at the retained copy below */
      const GSHSCENE_Resource * tile; /* retained */
      size_t depth;                   /* PT11: the tile's picture depth, which a list that names the pattern counts */
      int foreground;                 /* the tile (or a picture nested in it) or the tint reads the foreground (PT12) */
      uint32_t palette_need;          /* the largest palette entry the tile or the tint names, plus one; 0 for none (PT12) */
      int extent_state;               /* PT15: 0 not asked (overflow 0), 1 `extent` is the cell widened to the tile's content, 2 the content's box is unknown */
      double extent[4];               /* PT15: {left, top, right, bottom} in pattern space, when `extent_state` is 1 */
    } pattern;
    struct {
      GSHSCENE_Clip_Member * members; /* count of them, canonical order (CU8); each member's resource is retained */
      size_t count;
      GSHSCENE_Clip_Inner * inners;   /* every member's inner clips, one after another in member order; each resource is retained (CI6) */
      size_t inner_total;
    } clipunion;
    struct {
      GSHSCENE_Hatch h;                   /* canonical (HX1); the style, the families and their elements point at the copies below */
      GSHSCENE_Hatch_Family * families;   /* family_count of them */
      double * dashes;                    /* every family's elements, in order; NULL for none */
      const GSHSCENE_Resource * style;    /* retained */
      int foreground;                     /* the ink is a foreground paint */
      uint32_t palette_need;              /* the ink's palette entry plus one; 0 for none */
    } hatch;
    struct {
      GSHSCENE_Mask m;                    /* canonical (MK1); the picture and the transfer's arrays point at the copies below */
      GSHSCENE_Transfer_Piece * pieces;   /* the stitching's pieces, NULL for none */
      double * samples;                   /* every table's samples, the top level's first, then each piece's; NULL for none */
    } mask;
  } u;
};

struct GSHSCENE_Store {
  GSHSCENE_Allocator alloc;
  GSHSCENE_Limits limits; /* effective: no zero field */
  GSHSCENE_Index_Hash_Fn index_fn;
  void * index_ctx;
  GCU_Atomic_Size refs; /* the creator and every resource */
  GCU_MUTEX_T lock;
  struct GSHSCENE_Resource ** buckets;
  size_t bucket_count; /* a power of two */
  uint64_t serial;  /* this store among the stores of the process, from 1: the high half of every id it issues */
  uint64_t next_id; /* the resources it has made: the low half */
  uint64_t next_token;
  uint64_t live;
  uint64_t bytes; /* accounted bytes of the live resources */
  uint64_t hits;
  uint64_t collisions;
  GSHSCENE_Listeners * listeners;
};

/** Whether @p text is a run text of @p store that goes with the glyph run @p run. */
int gshscene_text_fits_run(const GSHSCENE_Store * store, const GSHSCENE_Resource * text, const GSHSCENE_Resource * run);

/** Whether two lists, equal otherwise, have the same run texts and tags item for item (RT5, TG4). */
int gshscene_list_same_beside(const GSHSCENE_List * a, const GSHSCENE_List * b);

struct GSHSCENE_List {
  GSHSCENE_Allocator alloc;
  GSHSCENE_Limits limits; /* effective: no zero field */
  GSHSCENE_Store * store;
  GSHSCENE_Chunk * head;  /* standard chunks, newest first */
  GSHSCENE_Chunk * first; /* the oldest standard chunk: kept by a reset */
  GSHSCENE_Chunk * big;   /* dedicated chunks */
  size_t bytes;           /* chunk bytes taken from the allocator, headers included */
  GSHSCENE_Item * segments[GSHSCENE_SEGMENT_MAX];
  size_t segment_count;
  size_t capacity; /* items the segments hold */
  size_t count;
  uint8_t * stack; /* what each open push was */
  size_t stack_capacity;
  size_t depth;
  size_t expansion;
  size_t picture_depth; /* the deepest picture an instance names */
  size_t nonflat;       /* group pushes whose ordering is not flat: close has an order to make when it is not 0 */
  GSHSCENE_Color foreground;
  const GSHSCENE_Resource * palette; /* the palette parameter (N14), retained; NULL for none */
  GSHSCENE_Tie * ties;  /* the resolved depth ties, ascending by second item */
  size_t tie_count;
  size_t tie_capacity;
  int closed;
};

/** What an intern looks for, and how to build it on a miss. */
typedef struct GSHSCENE_Probe {
  GSHSCENE_Resource_Kind kind;
  uint64_t hash;
  size_t bytes; /* the accounted bytes the resource will have */
  const void * source;
  /** Build the resource (not linked, one reference, a reference on the store). */
  GSHSCENE_Result (*build)(GSHSCENE_Store * store, const void * source, GSHSCENE_Resource ** out);
} GSHSCENE_Probe;

/* --- allocation through the caller's allocator ---------------------------- */

static inline void * gshscene_alloc(const GSHSCENE_Allocator * alloc, size_t size) {
  return alloc->malloc_fn(alloc->ctx, size);
}

static inline void * gshscene_calloc(const GSHSCENE_Allocator * alloc, size_t count, size_t size) {
  return alloc->calloc_fn(alloc->ctx, count, size);
}

static inline void gshscene_free(const GSHSCENE_Allocator * alloc, void * pointer) {
  if (pointer) {
    alloc->free_fn(alloc->ctx, pointer);
  }
}

/** @p a plus @p b, saturating at the largest size_t. */
static inline size_t gshscene_sat_add(size_t a, size_t b) {
  return a > SIZE_MAX - b ? SIZE_MAX : a + b;
}

/** @p a times @p b, saturating at the largest size_t. */
static inline size_t gshscene_sat_mul(size_t a, size_t b) {
  return (b != 0 && a > SIZE_MAX / b) ? SIZE_MAX : a * b;
}

/** A finite double: not NaN, not infinite. */
static inline int gshscene_finite(double x) {
  return x - x == 0.0;
}

/** N1: `sat(x)`, @p x clamped to `[-2^64, 2^64]` (an infinity to its end; a value inside is returned bit for bit). */
static inline double gshscene_saturate(double x) {
  return x > GSHSCENE_COLOR_SATURATION ? GSHSCENE_COLOR_SATURATION
      : x < -GSHSCENE_COLOR_SATURATION ? -GSHSCENE_COLOR_SATURATION : x;
}

/** N1: the three color components of @p rgba (finite) within `[-2^16, 2^16]`; the alpha is the validity check's. */
static inline int gshscene_color_bounded(const double rgba[4]) {
  for (int i = 0; i < 3; i++) {
    if (!(rgba[i] >= -GSHSCENE_COLOR_COMPONENT_MAX && rgba[i] <= GSHSCENE_COLOR_COMPONENT_MAX)) {
      return 0;
    }
  }
  return 1;
}

/* --- store.c --------------------------------------------------------------- */

void gshscene_store_ref(GSHSCENE_Store * store);
void gshscene_store_unref(GSHSCENE_Store * store);

/** Make an unlinked resource of @p kind: one reference, a reference on the store.  The union is zero. */
GSHSCENE_Resource * gshscene_store_new_resource(GSHSCENE_Store * store, GSHSCENE_Resource_Kind kind);

/** Free a resource that was never linked: its content, itself, its reference on the store. */
void gshscene_store_discard_resource(GSHSCENE_Resource * resource);

GSHSCENE_Result gshscene_store_intern(GSHSCENE_Store * store, const GSHSCENE_Probe * probe,
    const GSHSCENE_Resource ** out);

/* --- resource.c ------------------------------------------------------------ */

/** Whether @p resource has the content @p probe describes (bit for bit). */
int gshscene_resource_matches(const GSHSCENE_Resource * resource, const GSHSCENE_Probe * probe);

/** Release what the resource's content holds and frees its arrays. */
void gshscene_resource_free_content(GSHSCENE_Resource * resource);

/** Intern @p path with the tag @p prim (kind NONE for none); the path is copied.  The only place a tag is attached. */
GSHSCENE_Result gshscene_store_intern_path_tagged(GSHSCENE_Store * store, const GSHGEOM_Path * path,
    const GSHSCENE_Primitive * prim, const GSHSCENE_Resource ** out);

/** Intern the image resource @p from into @p store: the same samples and descriptor, read from the resource (image.c). */
GSHSCENE_Result gshscene_store_copy_image(GSHSCENE_Store * store, const GSHSCENE_Resource * from, const GSHSCENE_Resource ** out);

/* --- glyph.c --------------------------------------------------------------- */

/**
 * Append every element of @p outline under @p map to @p path, all or none (glyph.c): an arc is mapped as an arc, or, when the arc map
 * refuses it as invalid (a singular map), as its exact pieces; never as its chord.  @p refused is set when the map takes a point out of range.
 */
GSHGEOM_Result gshscene_glyph_append_outline(
    GSHGEOM_Path * path, const GSHGEOM_Path * outline, const GSHGEOM_Map * map, int * refused);

/* --- primitive.c ----------------------------------------------------------- */

/** Validate @p in (PR2) and build its path in the store's allocator, with the canonical tag (PR4's square corners, A2-D2). */
GSHSCENE_Result gshscene_primitive_build(
    GSHSCENE_Store * store, const GSHSCENE_Primitive * in, GSHGEOM_Path ** path, GSHSCENE_Primitive * canon);

/** Add a tag to a path resource's content hash (PR7); nothing for kind NONE. */
void gshscene_primitive_hash(GSHGEOM_Hash * h, const GSHSCENE_Primitive * p);

/** Whether two tags are the same content, bit for bit (PR7). */
int gshscene_primitive_equal(const GSHSCENE_Primitive * a, const GSHSCENE_Primitive * b);

/** The dump line of a tag (PR7), none for kind NONE.  A write failure is the stream's error flag, which the caller reads. */
void gshscene_primitive_dump(const GSHSCENE_Primitive * p, FILE * out);

/* --- gradient.c ------------------------------------------------------------- */

/** Whether a gradient resource has the canonical content @p source (a GSHSCENE_Gradient, stops sorted). */
int gshscene_gradient_matches(const GSHSCENE_Resource * resource, const void * source);

/** Free a gradient's stops. */
void gshscene_gradient_free(GSHSCENE_Resource * resource);

/** The payload of a gradient's dump (resource.h); the result of the writes, negative on failure. */
int gshscene_gradient_dump(const GSHSCENE_Resource * resource, FILE * out);

/** G11's condition on one map: its 2x2 linear part's determinant is exactly zero (a zero-filled map is the identity). */
int gshscene_map_singular(const GSHGEOM_Map * map);

/** G10: whether a gradient draws nothing wherever it is. */
int gshscene_gradient_degenerate(const GSHSCENE_Gradient * g);

/* --- mesh.c ------------------------------------------------------------------ */

/** Whether a mesh resource has the canonical content @p source (a GSHSCENE_Mesh, stops sorted). */
int gshscene_mesh_matches(const GSHSCENE_Resource * resource, const void * source);

/** Free a mesh's arrays. */
void gshscene_mesh_free(GSHSCENE_Resource * resource);

/** The payload of a mesh's dump; negative on failure. */
int gshscene_mesh_dump(const GSHSCENE_Resource * resource, FILE * out);

/* --- stroke.c ---------------------------------------------------------------- */

/** Whether a stroke style resource has the canonical content @p source (a GSHSCENE_Stroke_Style). */
int gshscene_stroke_matches(const GSHSCENE_Resource * resource, const void * source);

/** Free a stroke style's dashes. */
void gshscene_stroke_free(GSHSCENE_Resource * resource);

/** The payload of a stroke style's dump (resource.h, SK12); negative on failure. */
int gshscene_stroke_dump(const GSHSCENE_Resource * resource, FILE * out);

/**
 * SK10: the box of a centerline (a path or a glyph run) in its model space: a path's bounds; a run's glyphs placed,
 * each outline's bounds moved by the glyph's position, or (from a font, SK7's general route) each glyph's design box
 * under its glyph map.  ::GSHSCENE_ERR_UNSUPPORTED when it cannot be had (a 3D path, an unbound face, a map past its
 * bounds): the bound is unknown.
 */
GSHSCENE_Result gshscene_centerline_box(const GSHSCENE_Resource * resource, GSHGEOM_Bounds * out);

/* --- image_paint.c ---------------------------------------------------------- */

/** Whether an image-paint resource has the canonical content @p source (a GSHSCENE_Image_Paint, window explicit). */
int gshscene_image_paint_matches(const GSHSCENE_Resource * resource, const void * source);

/** Release the image an image paint holds. */
void gshscene_image_paint_free(GSHSCENE_Resource * resource);

/** The payload of an image paint's dump (image_paint.h, IP13); negative on failure. */
int gshscene_image_paint_dump(const GSHSCENE_Resource * resource, FILE * out);

/** The distinct reasons a map of an image paint's chain makes the fill draw nothing: 1 when the paint's own map is singular. */
int gshscene_image_paint_singular(const GSHSCENE_Resource * resource);

/* --- clip_union.c ----------------------------------------------------------- */

/** Whether a clip union resource has the canonical content @p source (clip_union.c Source). */
int gshscene_clip_union_matches(const GSHSCENE_Resource * resource, const void * source);

/** The linetype resource (linetype.c, LT1 to LT3): equality with a probe's source, freeing it, and the payload of its dump (negative on failure). */
int gshscene_linetype_matches(const GSHSCENE_Resource * resource, const void * source);
void gshscene_linetype_free(GSHSCENE_Resource * resource);
int gshscene_linetype_dump(const GSHSCENE_Resource * resource, FILE * out);

/** The width profile resource (width_profile.c, SW1): equality with a probe's source, freeing its stops, and the payload of its dump (negative on failure). */
int gshscene_width_profile_matches(const GSHSCENE_Resource * resource, const void * source);
void gshscene_width_profile_free(GSHSCENE_Resource * resource);
int gshscene_width_profile_dump(const GSHSCENE_Resource * resource, FILE * out);

/** Release the members' resources and free the array. */
void gshscene_clip_union_free(GSHSCENE_Resource * resource);

/** The payload of a clip union's dump (clip_union.h, CU9); negative on failure. */
int gshscene_clip_union_dump(const GSHSCENE_Resource * resource, FILE * out);

/* --- pattern.c -------------------------------------------------------------- */

/** Whether a pattern resource has the canonical content @p source (a pattern.c Source). */
int gshscene_pattern_matches(const GSHSCENE_Resource * resource, const void * source);

/** Release the tile a pattern holds. */
void gshscene_pattern_free(GSHSCENE_Resource * resource);

/** The payload of a pattern's dump (pattern.h, PT3): its line, then the tile's list; negative on failure. */
int gshscene_pattern_dump(const GSHSCENE_Resource * resource, FILE * out);

/** PT10: 1 when a map of the pattern paint's own chain (the pattern's map) is singular, for the stroke notice's list. */
int gshscene_pattern_singular(const GSHSCENE_Resource * resource);

/** PT12, N13: whether a paint reads the foreground (a foreground paint, or a gradient, image paint or pattern that names one). */
int gshscene_paint_reads_foreground(const GSHSCENE_Paint * paint);

/** PT12, N13: the palette entry a paint reads plus one, the largest over what it names; 0 for none. */
uint32_t gshscene_paint_palette_need(const GSHSCENE_Paint * paint);

/** The most maps and levels the tile check of PT13 holds; a tile nested deeper is refused (see pattern.c). */
#define GSHSCENE_PATTERN_CHECK_LEVELS 64u
/** The maps the tile check holds: a pattern's two for a level and an enclosing chain of at most as many levels again. */
#define GSHSCENE_PATTERN_CHECK_MAPS (3u * GSHSCENE_PATTERN_CHECK_LEVELS + 2u)

/**
 * PT13: whether the unit @p item, painted with a pattern, has a unit in its tile (an expanded picture's or a nested tile's
 * included) that @p caps refuse, with the chain that unit has: @p instance_maps, then the item's map and the pattern's, then
 * the tile's own.  1 also for a tile too deeply nested for the check.
 */
int gshscene_pattern_tile_refused(const GSHSCENE_Sink_Caps * caps, const GSHSCENE_Item * item,
    const GSHGEOM_Map * instance_maps, size_t instance_count, const GSHGEOM_Map * target_map,
    const GSHSCENE_Color_Space * target_space, const GSHSCENE_Resource * palette);

/**
 * The caps' own dispositions of one unit, without the walk into a tile (PT13): what ::gshscene_caps_disposition decides
 * before it asks for the tile.
 */
GSHSCENE_Disposition gshscene_caps_disposition_unit(const GSHSCENE_Sink_Caps * caps, const GSHSCENE_Item * item,
    const GSHGEOM_Map * instance_maps, size_t instance_count, const GSHGEOM_Map * target_map,
    const GSHSCENE_Color_Space * target_space, const GSHSCENE_Resource * palette);

/* --- image.c ---------------------------------------------------------------- */

/** Whether an image resource has the content @p source describes (an image.c Image_Source). */
int gshscene_image_matches(const GSHSCENE_Resource * resource, const void * source);

/** Free an image's tile hashes and copy, and destroy a taken raster the store owns. */
void gshscene_image_free(GSHSCENE_Resource * resource);

/** The payload of an image's dump (image.h, IM12); negative on failure. */
int gshscene_image_dump(const GSHSCENE_Resource * resource, FILE * out);

/* --- mask.c ----------------------------------------------------------------- */

/** Whether a mask resource has the canonical content @p source (a GSHSCENE_Mask, `-0` allowed). */
/** The filter resource (filter.c, FL1): equality with a probe's source, freeing its arena and handles, and the payload of its dump (negative on failure). */
int gshscene_filter_matches(const GSHSCENE_Resource * resource, const void * source);
void gshscene_filter_free(GSHSCENE_Resource * resource);
int gshscene_filter_dump(const GSHSCENE_Resource * resource, FILE * out);
/** D-FL8: whether the map a group's filter is drawn under (the instances' maps composed, then the target's) is not axis aligned, or cannot be formed. */
int gshscene_filter_needs_canonical(const GSHGEOM_Map * instance_maps, size_t instance_count, const GSHGEOM_Map * target_map);
int gshscene_mask_matches(const GSHSCENE_Resource * resource, const void * source);

/** Release the picture a mask holds and free its transfer's arrays. */
void gshscene_mask_free(GSHSCENE_Resource * resource);

/** The payload of a mask's dump (mask.h, MK13); negative on failure. */
int gshscene_mask_dump(const GSHSCENE_Resource * resource, FILE * out);

/* --- hatch.c ----------------------------------------------------------------- */

/** Whether a hatch resource has the canonical content @p source (a hatch.c Source). */
int gshscene_hatch_matches(const GSHSCENE_Resource * resource, const void * source);

/** Free a hatch's copies and release its style. */
void gshscene_hatch_free(GSHSCENE_Resource * resource);

/** The payload of a hatch's dump (hatch.h, HX2): its two kinds of line; negative on failure. */
int gshscene_hatch_dump(const GSHSCENE_Resource * resource, FILE * out);

/** The stroke style a hatch resource holds (hatch.c); NULL for another kind. */
const GSHSCENE_Resource * gshscene_hatch_style(const GSHSCENE_Resource * resource);

/** HX9: 1 when the hatch's own map is singular. */

/* --- convert.c -------------------------------------------------------------- */

/** MK3: the Y row of N3's RGB-to-XYZ matrix of a concrete space: the luminance coefficients `SPACE_Y` names. */
void gshscene_space_luminance_row(const GSHSCENE_Color_Space * space, double out[3]);

/** N2, N3: a straight color from space @p from to space @p to, both concrete (not zero); exact when they are equal. */
void gshscene_convert_straight(const GSHSCENE_Color_Space * from, const GSHSCENE_Color_Space * to, const double in[3],
    double out[3]);

/* --- list.c ---------------------------------------------------------------- */

/** Make a list with limits already effective (no zero field). */
GSHSCENE_Result gshscene_list_create_effective(const GSHSCENE_Allocator * alloc,
    const GSHSCENE_Limits * effective, GSHSCENE_Store * store, GSHSCENE_List ** out);

/** The limits with every zero field replaced by its default. */
void gshscene_limits_effective(const GSHSCENE_Limits * limits, GSHSCENE_Limits * out);

/** A closed copy of a closed list, from @p alloc. */
GSHSCENE_Result gshscene_list_copy(
    const GSHSCENE_List * source, const GSHSCENE_Allocator * alloc, GSHSCENE_List ** out);

/** The deepest picture the list's instances name (0 for none); the list is not NULL. */
size_t gshscene_list_picture_depth(const GSHSCENE_List * list);

/**
 * The picture a group's pop draws besides its content: its soft mask's picture (MK1) or, when it has none, the picture of its
 * filter (FL25).  A group has at most one of them (the list refuses a mask on a group whose filter has a picture), so a unit's chain
 * `[... , i, j]` through a group's push names exactly one picture.  NULL for neither.
 */
static inline const GSHSCENE_Resource * gshscene_group_picture(const GSHSCENE_Resource * soft_mask, const GSHSCENE_Resource * filter) {
  if (soft_mask) {
    return soft_mask->u.mask.m.picture;
  }
  return filter ? filter->u.filter.f.picture : NULL;
}

/** Close a list whose items are already in paint order (a version's emission): no permutation, ties as recorded. */
GSHSCENE_Result gshscene_list_close_ordered(GSHSCENE_List * list);

/** Record a tie on an open list being emitted in paint order (not validated: the emitter owns the indices). */
GSHSCENE_Result gshscene_list_add_tie(GSHSCENE_List * list, size_t first, size_t second, double depth,
    GSHSCENE_Tie_Reason reason);

/**
 * How a context orders two units by their keys (N11): negative if @p a is painted before @p b, positive if after, 0 if
 * the context cannot tell them apart.  Flat never tells.  Depth is far first, then ascending layer; overlay is ascending
 * layer.  @p tied is set to 1 when the context is depth and the depths are equal, else 0.
 */
int gshscene_order_compare(uint32_t context, int32_t layer_a, double depth_a, int32_t layer_b, double depth_b,
    int * tied);

/** Whether two color spaces are the same, the gamma bit for bit. */
int gshscene_space_equal(const GSHSCENE_Color_Space * a, const GSHSCENE_Color_Space * b);

/** Whether a color is the default foreground (opaque black in the target's space), bit for bit. */
int gshscene_color_is_default(const GSHSCENE_Color * color);
/** Whether two colors are equal, bit for bit (the components and the space). */
int gshscene_color_equal(const GSHSCENE_Color * a, const GSHSCENE_Color * b);

/** A space, then a color, in the spelling of paint.h's N-text (hash.h's primitives): u8 primaries, u8 transfer, f64 gamma; four f64 and a space. */
void gshscene_space_hash(GSHGEOM_Hash * h, const GSHSCENE_Color_Space * space);
void gshscene_color_hash(GSHGEOM_Hash * h, const GSHSCENE_Color * color);
/** SK4: whether a path or glyph run is not planar (a 3D path, or a run whose outline is one). */
int gshscene_centerline_3d(const GSHSCENE_Resource * resource);

/** A paint as a fill spells it in a hash (list.h): `u8` kind, four `f64`, a space, `u32` entry, `u64` the gradient's hash. */
void gshscene_paint_hash(GSHGEOM_Hash * h, const GSHSCENE_Paint * paint);
/** A space as `P:T:G` in a dump (the gamma as 16 hexadecimal digits); the result of fprintf. */
int gshscene_space_dump(FILE * out, const GSHSCENE_Color_Space * space);

/**
 * A paint by a fill's rules (list.h), for the list of @p store: a gradient must be a gradient resource of it; then
 * N1's bound on its components (::GSHSCENE_ERR_LIMIT), after every validity check.
 */
GSHSCENE_Result gshscene_list_canonical_paint(const GSHSCENE_Store * store, const GSHSCENE_Paint * paint,
    GSHSCENE_Paint * out);

/** The validity checks of ::gshscene_list_canonical_paint alone, without N1's bound (a gradient's stops: G14). */
GSHSCENE_Result gshscene_list_canonical_paint_valid(const GSHSCENE_Store * store, const GSHSCENE_Paint * paint,
    GSHSCENE_Paint * out);

/** The validity checks of ::gshscene_color_check alone, without N1's bound (a palette's entries, all checked first). */
GSHSCENE_Result gshscene_color_check_valid(const GSHSCENE_Color * color);

/** A map by an item's rules (list.h): valid, and only the entries a map of its dimension uses. */
GSHSCENE_Result gshscene_list_canonical_map(const GSHGEOM_Map * map, GSHGEOM_Map * out);

/** The same checks as a record call's, for a retained scene's nodes. */
GSHSCENE_Result gshscene_list_canonical_group(
    const GSHSCENE_Store * store, const GSHSCENE_Group * group, GSHSCENE_Group * out);

/** T1: whether a group's isolation, knockout and soft mask are the defaults (isolated, 0, none). */
int gshscene_group_pdf_default(uint32_t isolation, uint32_t knockout, const GSHSCENE_Resource * soft_mask,
    const GSHSCENE_Resource * filter, uint32_t filter_mode);

/** T1, MK13: a group's `u8` composite in a hash, and after it PDF's fields when one is not the default, the mask's placement after its hash (list.h). */
void gshscene_group_hash_composite(GSHGEOM_Hash * h, uint32_t composite, uint32_t isolation, uint32_t knockout,
    const GSHSCENE_Resource * soft_mask, const GSHGEOM_Map * soft_mask_map, const GSHSCENE_Resource * filter, uint32_t filter_mode);

/** T1, MK13: ` isolation=N knockout=N mask=<hash>` (and ` maskmap=<hash>` with a mask) in a dump when one of them is not the default; else nothing.  < 0 on error. */
int gshscene_group_dump_pdf(FILE * out, uint32_t isolation, uint32_t knockout, const GSHSCENE_Resource * soft_mask,
    const GSHGEOM_Map * soft_mask_map, const GSHSCENE_Resource * filter, uint32_t filter_mode);
GSHSCENE_Result gshscene_list_canonical_depth(double depth, double * out);

/** PH1, PH2: a placeholder's fields by the rules of the record call (a retained scene's node shares them); -0 becomes +0. */
GSHSCENE_Result gshscene_placeholder_canonical(uint16_t source, uint16_t code, uint32_t approximated, const double * box,
    GSHSCENE_Placeholder * out);

/** PH1: a placeholder's content in a list's or a version's hash (list.h). */
void gshscene_placeholder_hash(GSHGEOM_Hash * h, const GSHSCENE_Placeholder * p);

/** PH1: ` source=N code=N approx=N box=...` in a dump (list.h).  < 0 on error. */
int gshscene_placeholder_dump(FILE * out, const GSHSCENE_Placeholder * p);

#endif /* GHOTI_IO_GSHSCENE_INTERNAL_H */
