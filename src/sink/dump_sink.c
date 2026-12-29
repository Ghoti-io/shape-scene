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
 * The test sink (dump_sink.h): a second backend that composites nothing.  It
 * writes a dump of every unit, stamps marker rectangles into a raster, and its
 * caps are whatever its configuration says, so that every path of the contract
 * is reachable.
 */

#include <ghoti.io/shape-scene/macros.h>

#include "../internal.h"
#include "sink_internal.h"

#include <ghoti.io/shape-geometry/device.h>
#include <ghoti.io/shape-geometry/hatch.h>
#include <ghoti.io/shape-geometry/lattice.h>
#include <ghoti.io/shape-geometry/path.h>

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

/** The dump's format, in its first line. */
#define DUMP_FORMAT 1u

/** Room for one record after its chain. */
#define LINE_BYTES 320u

/** What the workspace is carved in. */
#define CARVE_ALIGN 16u

/**
 * The scratch one glyph's provider paths take (dump_sink.h): carved from the run's memory, so a render allocates
 * nothing for its glyphs, and a glyph whose paths do not fit is refused (`RESOURCE_LIMIT`, the sink's own limit).
 */
#define GLYPH_BYTES ((size_t)65536)

/**
 * The scratch of a stroke's expansion (strokes stories S4 and S5): STROKE_BYTES_PER_POINT bytes for each point of the cap
 * (64 MiB at the default), carved from the render's memory only when the list holds a stroke (so no list without one has a
 * workspace that moves).  The expansion of a line of text is far past the 64 KiB of a glyph's paths (a flattened ring is
 * some thousand points, and the allocator keeps every block it has handed out until the stroke is done).  The scratch is
 * not what decides whether a stroke is drawn: the bytes a stroke needs differ with the word size (shape-geometry's records
 * hold sizes and pointers), so a cap in bytes would refuse a different set of strokes on a 32-bit target.  The cap is a
 * count of points in each part of the outline, the same on every target (the configuration's `max_stroke_points`,
 * STROKE_MAX_POINTS_DEFAULT when 0); the scratch is room for any stroke within it.  The strokes of the tests take at most
 * about 102 bytes a point of the outline on x86-64, so three parts at the cap come to about 306 bytes for each point of the
 * cap, against the 512 given.  A stroke past the cap, or one that still does not fit, is the sink's resource limit, in
 * every mode alike, and a stroke of a run and a stroke of the path the run defines are alike in this (ST11).
 */
#define STROKE_BYTES_PER_POINT ((size_t)512)
#define STROKE_MAX_POINTS_DEFAULT ((size_t)131072)

/**
 * The scratch in which a stroke of a run's centerline is made (ST1): the glyphs' outlines it is made from and the path, one
 * MiB, carved only when the list holds a stroke of a run.  A run that does not fit is the item's resource limit.
 */
#define CENTERLINE_BYTES ((size_t)1048576)

/**
 * The range a box edge is clamped to before it is made a whole pixel: an `int32_t`'s.  A double becomes an
 * integer through a 32-bit conversion only, because i686 has no SSE instruction for a 64-bit one and would use the
 * x87 stack (AD-17, the no-x87 gate).  So the test sink stamps within 2^31 - 1 pixels of the origin.
 */
#define EDGE_LOW (-2147483648.0)
#define EDGE_HIGH 2147483647.0

/** One cached resource (S9). */
typedef struct Cached {
  uint64_t id;
  const GSHSCENE_Resource * resource;
} Cached;

/** The most copies a pattern fill's `copies=` counts: past it the field says so (4 Mi, a sink-side bound of the test sink only). */
#define COPIES_BOUND ((uint64_t)1 << 22)

/** An open clip or group of a run. */
typedef struct Block {
  int group;           /* a group (else a clip) */
  GSHSCENE_Rect clip;  /* the clip in force for what is inside it */
  GSHSCENE_Rect clip_whole; /* the same with the damage left out (the extent), which is what a pattern's copies are counted over */
  GSHSCENE_Rect outer; /* a group: the clip in force at its push */
  GSHSCENE_Rect gathered; /* a group: the union of what it drew */
  int has_gathered;
  uint32_t mark;       /* a group: its push's mark */
} Block;

typedef struct Dump_Sink Dump_Sink;

/**
 * A bump allocator over the glyph scratch, reset for each glyph: a block is a 16-byte header (its size) and its
 * payload.  A realloc is always a new block and a copy: shape-geometry grows a path's arrays in turn, so the block
 * it regrows is never the last one handed out, and growing that one in place would be a branch nothing takes.
 */
typedef struct Glyph_Arena {
  unsigned char * base;
  size_t capacity;
  size_t used;
  GSHGEOM_Allocator self;
} Glyph_Arena;

/** One render of the test sink: what it has to remember between units. */
typedef struct Run {
  Dump_Sink * sink;
  GSHSCENE_Job * job;
  unsigned char * memory; /* the allocation, when not the workspace */
  size_t bytes;           /* the scratch it uses */
  GSHSCENE_Expansion walk;
  GSHGEOM_Map * maps;     /* a map per level */
  Block * blocks;
  size_t block_count;
  size_t groups_open;
  GSHSCENE_Skip skip;
  GSHSCENE_Reason skip_reason;
  GIMG_Raster * raster;   /* a pixel target's surface */
  GSHSCENE_Rect area;     /* the extent and the damage */
  GSHSCENE_Rect whole;    /* the extent alone; a writer's target, which has none, is the whole range of a whole-pixel box */
  const GSHSCENE_Writer * out;
  uint64_t hash;
  size_t processed;
  size_t done;
  int started;            /* the header is written */
  size_t * stop;          /* the chain of the unit a refusal stopped at */
  size_t stop_count;
  char * line;
  Glyph_Arena glyphs;     /* the scratch of one glyph's provider paths */
  Glyph_Arena strokes;    /* the scratch of a stroke's expansion (STROKE_BYTES, or none) */
  Glyph_Arena centerlines; /* the scratch of a stroke of a run's centerline (CENTERLINE_BYTES, or none) */
  uint64_t * gradients;   /* the ids of the gradients written so far (S17: once per gradient per render) */
  size_t gradient_count;
  uint64_t * styles;      /* the ids of the stroke styles written so far (S20: once per style per render) */
  size_t style_count;
  GSHSCENE_Resolved_Stop * stops; /* room for the most stops of a gradient the list names */
  size_t stop_capacity;
} Run;

struct Dump_Sink {
  GSHSCENE_Allocator alloc;
  GSHSCENE_Dump_Sink_Config config;
  GSHSCENE_Sink * sink;   /* the contract's object */
  GCU_MUTEX_T lock;       /* the pending runs and the cache */
  Run ** pending;      /* max_jobs of them: the contract's busy table never holds more */
  size_t pending_count;
  Cached * cache;
  size_t cache_count;
  size_t cache_capacity;
  uint64_t static_bytes;
};

/* --- the configuration -------------------------------------------------------- */

/** The number a resource goes by in a dump: its place in its store, the low half of its id.  The high half names the store, and which
 * store a resource is in depends on how many the process made before, which a dump (and the hash over it) must not. */
static uint64_t dump_id(const GSHSCENE_Resource * resource) {
  return gshscene_resource_id(resource) & 0xFFFFFFFFull;
}

/** Fill @p caps, which the caller has zero-filled. */
static void caps_full(GSHSCENE_Sink_Caps * caps, int readback) {
  /* Every kind: it records each, a stroke included (S20). */
  for (uint32_t k = GSHSCENE_ITEM_FILL; k < GSHSCENE_ITEM_KIND_COUNT; k++) {
    caps->item_kinds |= UINT32_C(1) << k;
  }
  caps->stroke_native = GSHSCENE_STROKE_NATIVE_ALL; /* every stroke feature, recorded as a stroke */
  for (uint32_t c = 0; c < GSHSCENE_COMPOSITE_COUNT; c++) {
    caps->composites |= UINT32_C(1) << c;
  }
  caps->flags = GSHSCENE_CAP_CAN_BLOCK | GSHSCENE_CAP_CALLER_MEMORY | GSHSCENE_CAP_GLYPHS_FROM_FONT |
      GSHSCENE_CAP_CLIP_AA | GSHSCENE_CAP_BLEND_SPACES | GSHSCENE_CAP_GRADIENT_SPACES | GSHSCENE_CAP_PREPARE |
      GSHSCENE_CAP_STROKE_RUNS | GSHSCENE_CAP_ANTIALIAS_NONE | GSHSCENE_CAP_ANTIALIAS_NONE_TOP_LEFT |
      GSHSCENE_CAP_PATTERN_OVERFLOW |
      (readback ? GSHSCENE_CAP_READBACK : 0);
  for (uint32_t k = GSHSCENE_GRADIENT_LINEAR; k < GSHSCENE_GRADIENT_KIND_COUNT; k++) {
    caps->gradient_kinds |= UINT32_C(1) << k;
  }
  caps->gradient_extends = GSHSCENE_GRADIENT_EXTENDS_ALL;
  for (uint32_t k = GSHSCENE_MESH_TRIANGLES; k < GSHSCENE_MESH_KIND_COUNT; k++) {
    caps->mesh_kinds |= UINT32_C(1) << k;
  }
  /* Every image paint: it records each, by handle (S21). */
  caps->image_filters = (UINT32_C(1) << GSHSCENE_IMAGE_FILTER_COUNT) - 1u;
  caps->image_extends = (UINT32_C(1) << GSHSCENE_IMAGE_EXTEND_COUNT) - 1u;
  caps->image_formats = GSHSCENE_IMAGE_FORMAT_ALL;
  caps->flags |= GSHSCENE_CAP_IMAGE_FILTER_SPACES;
  /* Every mask feature, recorded by handle (MK14); a configuration clears them for a writer that lacks some. */
  caps->flags |= GSHSCENE_CAP_GROUP_SOFT_MASK;
  caps->mask_native = GSHSCENE_MASK_NATIVE_ALL;
  /* Every filter primitive and feature, recorded by handle (D-FL11); a configuration clears them for a writer that lacks some. */
  caps->flags |= GSHSCENE_CAP_GROUP_FILTER;
  caps->filter_native = GSHSCENE_FILTER_NATIVE_ALL;
  /* Every pattern, recorded by handle (S22). */
  caps->flags |= GSHSCENE_CAP_PATTERN;
  /* Every clip union, overlapping members included, recorded by handle with its members (S24, CU23). */
  /* Every hatch, recorded by handle with its lines and pieces (S23). */
  caps->flags |= GSHSCENE_CAP_CLIP_UNION | GSHSCENE_CAP_CLIP_UNION_GENERAL | GSHSCENE_CAP_CLIP_UNION_INNER | GSHSCENE_CAP_HATCH;
  /* Every projective item, recorded by handle with its composed homography (PJ9). */
  caps->flags |= GSHSCENE_CAP_PROJECTIVE;
  caps->cancel_unit = GSHSCENE_CANCEL_BETWEEN_UNITS;
  caps->cancel_work_bound = 1;
  caps->work_measure = "units";
}

void gshscene_dump_sink_config_default(GSHSCENE_Dump_Sink_Config * config) {
  if (!config) {
    return;
  }
  memset(config, 0, sizeof *config);
  caps_full(&config->raster_caps, 1);
  caps_full(&config->stream_caps, 0);
  config->targets = (UINT32_C(1) << GSHSCENE_TARGET_RASTER) | (UINT32_C(1) << GSHSCENE_TARGET_STREAM);
  /* In-line, no step limit, no extent limit and no log: the zeros the memset wrote. */
}

static int caps_valid(const GSHSCENE_Sink_Caps * caps) {
  for (size_t i = 0; i < sizeof caps->_reserved; i++) {
    if (caps->_reserved[i]) {
      return 0;
    }
  }
  const uint32_t kinds = ((UINT32_C(1) << GSHSCENE_GRADIENT_KIND_COUNT) - 1u) & ~UINT32_C(1);
  return !(caps->flags & ~GSHSCENE_CAP_FLAGS_ALL) && !(caps->gradient_kinds & ~kinds) &&
      !(caps->gradient_extends & ~GSHSCENE_GRADIENT_EXTENDS_ALL) &&
      !(caps->mesh_kinds & ~(((UINT32_C(1) << GSHSCENE_MESH_KIND_COUNT) - 1u) & ~UINT32_C(1))) &&
      !(caps->image_filters & ~((UINT32_C(1) << GSHSCENE_IMAGE_FILTER_COUNT) - 1u)) &&
      !(caps->image_extends & ~((UINT32_C(1) << GSHSCENE_IMAGE_EXTEND_COUNT) - 1u)) &&
      !(caps->image_formats & ~GSHSCENE_IMAGE_FORMAT_ALL) &&
      !(caps->stroke_native & ~GSHSCENE_STROKE_NATIVE_ALL) && !(caps->mask_native & ~GSHSCENE_MASK_NATIVE_ALL) &&
      !(caps->filter_native & ~GSHSCENE_FILTER_NATIVE_ALL) &&
      caps->cancel_unit >= GSHSCENE_CANCEL_BETWEEN_UNITS &&
      caps->cancel_unit < GSHSCENE_CANCEL_UNIT_COUNT && caps->work_measure != NULL;
}

/* --- the sink's operations ------------------------------------------------------ */

/** RGBA, 8 bits a channel, interleaved, unsigned normalized: the one raster format the test sink stamps. */
static int raster_drawable(const GIMG_Raster * raster) {
  const GIMG_Pixel_Format * f = gimg_raster_format(raster);
  return f && f->channel_model == GIMG_CHANNEL_RGBA && f->channel_type == GIMG_CHANNEL_UNORM &&
      f->layout == GIMG_LAYOUT_INTERLEAVED && f->channel_count == 4 && f->bits_per_channel[0] == 8 &&
      f->bits_per_channel[1] == 8 && f->bits_per_channel[2] == 8 && f->bits_per_channel[3] == 8;
}

static GSHSCENE_Result op_caps(void * impl, const GSHSCENE_Target * target, GSHSCENE_Sink_Caps * out) {
  Dump_Sink * ds = impl;
  if (!(ds->config.targets & (UINT32_C(1) << target->kind))) {
    return GSHSCENE_ERR_UNSUPPORTED;
  }
  if (target->kind == GSHSCENE_TARGET_RASTER) {
    if (!raster_drawable(target->surface)) {
      return GSHSCENE_ERR_UNSUPPORTED;
    }
    *out = ds->config.raster_caps;
  } else {
    *out = ds->config.stream_caps;
  }
  return GSHSCENE_OK;
}

/** The most clips and groups open at once in @p list's expansion. */
static size_t nesting(const GSHSCENE_List * list) {
  size_t depth = 0;
  size_t most = 0;
  size_t count = gshscene_list_count(list);
  for (size_t i = 0; i < count; i++) {
    const GSHSCENE_Item * item = NULL;
    if (gshscene_list_item(list, i, &item) != GSHSCENE_OK) {
      break;
    }
    if (item->kind == GSHSCENE_ITEM_CLIP_PUSH || item->kind == GSHSCENE_ITEM_GROUP_PUSH) {
      depth++;
    } else if ((item->kind == GSHSCENE_ITEM_CLIP_POP || item->kind == GSHSCENE_ITEM_GROUP_POP) && depth > 0) {
      depth--;
    } else if (item->kind == GSHSCENE_ITEM_INSTANCE) {
      size_t inner = gshscene_sat_add(depth, nesting(gshscene_resource_picture(item->resource)));
      most = inner > most ? inner : most;
    }
    most = depth > most ? depth : most;
  }
  return most;
}

/**
 * The gradient fills and strokes of @p list's expansion (@p fills, saturating), the most stops one of their gradients
 * has, and the strokes (@p strokes, saturating).
 */
static void gradient_need(const GSHSCENE_List * list, size_t * fills, size_t * stops, size_t * strokes) {
  size_t count = gshscene_list_count(list);
  for (size_t i = 0; i < count; i++) {
    const GSHSCENE_Item * item = NULL;
    if (gshscene_list_item(list, i, &item) != GSHSCENE_OK) {
      break;
    }
    if (item->kind == GSHSCENE_ITEM_STROKE) {
      *strokes = gshscene_sat_add(*strokes, 1);
    }
    if (item->kind == GSHSCENE_ITEM_GROUP_PUSH && item->group.soft_mask) {
      *fills = gshscene_sat_add(*fills, 1); /* its mask's record, once per render, by id */
    }
    if ((item->kind == GSHSCENE_ITEM_FILL || item->kind == GSHSCENE_ITEM_STROKE) &&
        item->paint.kind == GSHSCENE_PAINT_GRADIENT) {
      *fills = gshscene_sat_add(*fills, 1);
      size_t n = item->paint.resource->u.gradient.g.stop_count;
      *stops = n > *stops ? n : *stops;
    } else if ((item->kind == GSHSCENE_ITEM_FILL || item->kind == GSHSCENE_ITEM_STROKE) &&
               item->paint.kind == GSHSCENE_PAINT_MESH) {
      *fills = gshscene_sat_add(*fills, 1); /* one record a mesh, and its line's stops resolved */
      const size_t line = item->paint.resource->u.mesh.m.stop_count;
      *stops = line > *stops ? line : *stops;
    } else if ((item->kind == GSHSCENE_ITEM_FILL || item->kind == GSHSCENE_ITEM_STROKE) &&
               item->paint.kind == GSHSCENE_PAINT_IMAGE) {
      *fills = gshscene_sat_add(*fills, 2); /* its image paint and its image: each recorded once per render, by id */
    } else if ((item->kind == GSHSCENE_ITEM_FILL || item->kind == GSHSCENE_ITEM_STROKE) &&
               item->paint.kind == GSHSCENE_PAINT_PATTERN) {
      *fills = gshscene_sat_add(*fills, 2); /* its pattern and its tile: each recorded once per render, by id */
    } else if (item->kind == GSHSCENE_ITEM_FILL && item->paint.kind == GSHSCENE_PAINT_HATCH) {
      *fills = gshscene_sat_add(*fills, 1);     /* its hatch, recorded once per render, by id */
      *strokes = gshscene_sat_add(*strokes, 1); /* and its style */
    } else if (item->kind == GSHSCENE_ITEM_INSTANCE) {
      gradient_need(gshscene_resource_picture(item->resource), fills, stops, strokes);
    }
  }
}

/** Whether @p list's expansion holds a stroke (@p any) and a stroke of a glyph run (@p of_run). */
static void stroke_kinds(const GSHSCENE_List * list, int * any, int * of_run) {
  size_t count = gshscene_list_count(list);
  for (size_t i = 0; i < count; i++) {
    const GSHSCENE_Item * item = NULL;
    if (gshscene_list_item(list, i, &item) != GSHSCENE_OK) {
      break;
    }
    if (item->kind == GSHSCENE_ITEM_STROKE || (item->kind == GSHSCENE_ITEM_FILL && item->paint.kind == GSHSCENE_PAINT_HATCH)) {
      *any = 1; /* a hatch fill's pieces and expansion are made in the stroke scratch */
      *of_run |= item->resource && item->resource->kind == GSHSCENE_RESOURCE_GLYPH_RUN;
    } else if (item->kind == GSHSCENE_ITEM_INSTANCE) {
      stroke_kinds(gshscene_resource_picture(item->resource), any, of_run);
    }
  }
}

/** The cap of points of a stroke under @p config: its `max_stroke_points`, or the default for 0. */
static size_t stroke_points(const GSHSCENE_Dump_Sink_Config * config) {
  return config->max_stroke_points ? config->max_stroke_points : STROKE_MAX_POINTS_DEFAULT;
}

/** The bytes of the two stroke scratches @p list needs (for @p points and CENTERLINE_BYTES), 0 for one it does not. */
static void stroke_scratch(const GSHSCENE_List * list, size_t points, size_t * expansion, size_t * centerline) {
  int any = 0;
  int of_run = 0;
  stroke_kinds(list, &any, &of_run);
  *expansion = any ? gshscene_sat_mul(points, STROKE_BYTES_PER_POINT) : 0;
  *centerline = of_run ? CENTERLINE_BYTES : 0;
}

static size_t align_up(size_t n) {
  return gshscene_sat_add(n, CARVE_ALIGN - 1) & ~(size_t)(CARVE_ALIGN - 1);
}

/** The bytes a run of @p list needs, the slack for an unaligned workspace included. */
static size_t run_bytes(const GSHSCENE_List * list, size_t points, size_t * levels, size_t * blocks, size_t * fills, size_t * stops,
    size_t * strokes) {
  *levels = gshscene_sat_add(gshscene_list_picture_depth(list), 1);
  *blocks = gshscene_sat_add(nesting(list), 1);
  *fills = 0;
  *stops = 0;
  *strokes = 0;
  gradient_need(list, fills, stops, strokes);
  size_t n = CARVE_ALIGN - 1;
  n = gshscene_sat_add(n, align_up(sizeof(Run)));
  n = gshscene_sat_add(n, align_up(gshscene_expansion_bytes(list)));
  n = gshscene_sat_add(n, align_up(gshscene_sat_mul(gshscene_sat_add(*levels, 1), sizeof(GSHGEOM_Map))));
  n = gshscene_sat_add(n, align_up(gshscene_sat_mul(*blocks, sizeof(Block))));
  n = gshscene_sat_add(n, align_up(gshscene_sat_mul(*levels, sizeof(size_t))));
  n = gshscene_sat_add(n, align_up(LINE_BYTES));
  n = gshscene_sat_add(n, align_up(gshscene_sat_mul(*fills, sizeof(uint64_t))));
  n = gshscene_sat_add(n, align_up(gshscene_sat_mul(*stops, sizeof(GSHSCENE_Resolved_Stop))));
  n = gshscene_sat_add(n, align_up(gshscene_sat_mul(*strokes, sizeof(uint64_t))));
  n = gshscene_sat_add(n, GLYPH_BYTES);
  size_t expansion;
  size_t centerline;
  stroke_scratch(list, points, &expansion, &centerline);
  n = gshscene_sat_add(n, align_up(expansion));
  n = gshscene_sat_add(n, align_up(centerline));
  return n;
}

/* --- the glyph scratch --------------------------------------------------------------- */

static void * arena_take(Glyph_Arena * a, size_t size) {
  size_t payload = align_up(size ? size : 1);
  if (payload == SIZE_MAX || payload > a->capacity || a->capacity - payload < a->used + CARVE_ALIGN) {
    return NULL;
  }
  unsigned char * block = a->base + a->used;
  memcpy(block, &size, sizeof size);
  a->used += CARVE_ALIGN + payload;
  return block + CARVE_ALIGN;
}

static void * arena_malloc(void * ctx, size_t size) {
  return arena_take(ctx, size);
}

static void * arena_calloc(void * ctx, size_t count, size_t size) {
  if (size != 0 && count > SIZE_MAX / size) {
    return NULL;
  }
  void * p = arena_take(ctx, count * size);
  if (p) {
    memset(p, 0, count * size);
  }
  return p;
}

static void * arena_realloc(void * ctx, void * pointer, size_t size) {
  Glyph_Arena * a = ctx;
  if (!pointer) {
    return arena_take(a, size);
  }
  size_t old;
  memcpy(&old, (unsigned char *)pointer - CARVE_ALIGN, sizeof old);
  void * p = arena_take(a, size);
  if (p) {
    memcpy(p, pointer, old < size ? old : size);
  }
  return p;
}

static void arena_free(void * ctx, void * pointer) {
  (void)ctx;
  (void)pointer; /* kept until the arena is reset */
}

static void arena_init(Glyph_Arena * a, unsigned char * memory, size_t bytes) {
  a->base = memory;
  a->capacity = bytes;
  a->used = 0;
  a->self.ctx = a;
  a->self.malloc_fn = arena_malloc;
  a->self.calloc_fn = arena_calloc;
  a->self.realloc_fn = arena_realloc;
  a->self.free_fn = arena_free;
}

static void arena_reset(Glyph_Arena * a) {
  a->used = 0;
}

static GSHSCENE_Result op_workspace_bytes(void * impl, const GSHSCENE_Render_Request * request, size_t * out) {
  const Dump_Sink * ds = impl;
  size_t levels;
  size_t blocks;
  size_t fills;
  size_t stops;
  size_t strokes;
  *out = run_bytes(request->list, stroke_points(&ds->config), &levels, &blocks, &fills, &stops, &strokes);
  return GSHSCENE_OK;
}

/** Carve @p bytes from @p *cursor. */
static void * carve(unsigned char ** cursor, size_t bytes) {
  void * p = *cursor;
  *cursor += align_up(bytes);
  return p;
}

/* --- output ------------------------------------------------------------------------ */

static void emit(Run * run, const char * text, size_t count, GSHSCENE_Result * failed) {
  for (size_t i = 0; i < count; i++) {
    run->hash = (run->hash ^ (unsigned char)text[i]) * GSHGEOM_FNV_PRIME;
  }
  if (run->out && *failed == GSHSCENE_OK) {
    GSHSCENE_Result r = run->out->write(run->out->ctx, text, count);
    if (r != GSHSCENE_OK) {
      *failed = r;
    }
  }
}

static void emit_text(Run * run, const char * text, GSHSCENE_Result * failed) {
  emit(run, text, strlen(text), failed);
}

static void emit_chain(Run * run, const size_t * chain, size_t count, GSHSCENE_Result * failed) {
  char piece[32];
  for (size_t i = 0; i < count; i++) {
    int n = snprintf(piece, sizeof piece, i ? ".%" PRIu64 : "%" PRIu64, (uint64_t)chain[i]);
    emit(run, piece, (size_t)n, failed);
  }
}

/** The mark of a unit: the low 32 bits of FNV-1a 64 over `u64` chain length and `u64` each index. */
static uint32_t mark_of(const size_t * chain, size_t count) {
  GSHGEOM_Hash h;
  gshgeom_hash_init(&h);
  gshgeom_hash_u64(&h, (uint64_t)count);
  for (size_t i = 0; i < count; i++) {
    gshgeom_hash_u64(&h, (uint64_t)chain[i]);
  }
  return (uint32_t)(gshgeom_hash_value(&h) & UINT32_C(0xffffffff));
}

/* --- boxes ------------------------------------------------------------------------- */

/** A box in model space. */
typedef struct Box {
  int empty;
  double x0, y0, x1, y1;
} Box;

static void box_add(Box * box, double x0, double y0, double x1, double y1) {
  if (box->empty) {
    box->x0 = x0;
    box->y0 = y0;
    box->x1 = x1;
    box->y1 = y1;
    box->empty = 0;
    return;
  }
  box->x0 = x0 < box->x0 ? x0 : box->x0;
  box->y0 = y0 < box->y0 ? y0 : box->y0;
  box->x1 = x1 > box->x1 ? x1 : box->x1;
  box->y1 = y1 > box->y1 ? y1 : box->y1;
}

/**
 * The model-space box of a run from a font: each glyph's design box (the provider's) through the glyph's
 * placement, `x + (size / upem) u` and `y - (size / upem) v`.  A glyph whose box the provider cannot give adds
 * nothing (it is refused when it is drawn).
 */
static int font_box(const GSHSCENE_Resource * resource, const GSHSCENE_Glyph_Run * run, Box * box) {
  GSHSCENE_Face_Info info;
  if (gshscene_face_info(run->face, &info) != GSHSCENE_OK) {
    return 1;
  }
  double s = run->size / (double)(int32_t)info.upem / 64.0; /* model units per 26.6 design unit */
  for (size_t i = 0; i < run->glyph_count; i++) {
    GSHSCENE_Glyph_Box b;
    if (gshscene_glyph_box(resource, i, &b) != GSHSCENE_OK || b.empty) {
      continue;
    }
    const GSHSCENE_Glyph * g = &run->glyphs[i];
    box_add(box, g->x + s * (double)b.x_min, g->y - s * (double)b.y_max, g->x + s * (double)b.x_max,
        g->y - s * (double)b.y_min);
  }
  return 0;
}

/** The model-space box of a path or glyph run (see dump_sink.h); 0, or nonzero when it cannot be formed. */
static int resource_box(const GSHSCENE_Resource * resource, Box * box) {
  box->empty = 1;
  box->x0 = box->y0 = box->x1 = box->y1 = 0.0;
  const GSHGEOM_Path * path = gshscene_resource_path(resource);
  if (path) {
    GSHGEOM_Bounds b;
    if (gshgeom_path_bounds(path, &b) != GSHGEOM_OK) {
      return 1;
    }
    if (!b.empty) {
      box_add(box, b.min.x, b.min.y, b.max.x, b.max.y);
    }
    return 0;
  }
  GSHSCENE_Glyph_Run run;
  if (gshscene_resource_glyph_run(resource, &run) != GSHSCENE_OK) {
    return 1;
  }
  if (run.source == GSHSCENE_GLYPHS_FROM_FONT) {
    return font_box(resource, &run, box);
  }
  for (size_t i = 0; i < run.glyph_count; i++) {
    const GSHSCENE_Glyph * g = &run.glyphs[i];
    const GSHGEOM_Path * outline = gshscene_resource_path(g->outline);
    GSHGEOM_Bounds b;
    if (!outline || gshgeom_path_bounds(outline, &b) != GSHGEOM_OK) {
      return 1;
    }
    if (!b.empty) {
      box_add(box, b.min.x + g->x, b.min.y + g->y, b.max.x + g->x, b.max.y + g->y);
    }
  }
  return 0;
}

/**
 * CU23: the model-space box of a clip union through the member items' maps: the bounding box of the members' boxes, each placed by
 * its own composed map (the one CU14 makes).  The result is in device-pixel space already, so it is returned as an empty-flag box
 * in that space.  Nonzero when a member's box or map cannot be formed.
 */
static int union_device_box(Run * run, const GSHSCENE_Item * item, size_t count, Box * out);

/** @p box through @p map: the box of its four corners; nonzero when a corner is not finite. */
static int box_map(const GSHGEOM_Map * map, const Box * in, Box * out) {
  out->empty = 1;
  out->x0 = out->y0 = out->x1 = out->y1 = 0.0;
  if (in->empty) {
    return 0;
  }
  const double xs[2] = {in->x0, in->x1};
  const double ys[2] = {in->y0, in->y1};
  for (int i = 0; i < 2; i++) {
    for (int j = 0; j < 2; j++) {
      GSHGEOM_Point p = {xs[i], ys[j], 0.0};
      GSHGEOM_Point q;
      if (gshgeom_map_apply_point(map, p, &q) != GSHGEOM_OK) {
        return 1;
      }
      box_add(out, q.x, q.y, q.x, q.y);
    }
  }
  return 0;
}

/** The largest whole number not above @p x, clamped to the range of an `int32_t` first. */
static int64_t edge_floor(double x) {
  x = x < EDGE_LOW ? EDGE_LOW : (x > EDGE_HIGH ? EDGE_HIGH : x);
  int32_t t = (int32_t)x;
  return (double)t > x ? (int64_t)t - 1 : (int64_t)t;
}

/** The smallest whole number not below @p x, clamped likewise. */
static int64_t edge_ceil(double x) {
  x = x < EDGE_LOW ? EDGE_LOW : (x > EDGE_HIGH ? EDGE_HIGH : x);
  int32_t t = (int32_t)x;
  return (double)t < x ? (int64_t)t + 1 : (int64_t)t;
}

static GSHSCENE_Rect rect_meet(GSHSCENE_Rect a, GSHSCENE_Rect b) {
  GSHSCENE_Rect r;
  r.x0 = a.x0 > b.x0 ? a.x0 : b.x0;
  r.y0 = a.y0 > b.y0 ? a.y0 : b.y0;
  r.x1 = a.x1 < b.x1 ? a.x1 : b.x1;
  r.y1 = a.y1 < b.y1 ? a.y1 : b.y1;
  return r;
}

static int rect_empty(GSHSCENE_Rect r) {
  return r.x0 >= r.x1 || r.y0 >= r.y1;
}

static GSHSCENE_Rect rect_join(GSHSCENE_Rect a, GSHSCENE_Rect b) {
  GSHSCENE_Rect r;
  r.x0 = a.x0 < b.x0 ? a.x0 : b.x0;
  r.y0 = a.y0 < b.y0 ? a.y0 : b.y0;
  r.x1 = a.x1 > b.x1 ? a.x1 : b.x1;
  r.y1 = a.y1 > b.y1 ? a.y1 : b.y1;
  return r;
}

/** A device box in whole pixels: rounded out. */
static GSHSCENE_Rect box_pixels(const Box * box) {
  GSHSCENE_Rect r = {0, 0, 0, 0};
  if (!box->empty) {
    r.x0 = edge_floor(box->x0);
    r.y0 = edge_floor(box->y0);
    r.x1 = edge_ceil(box->x1);
    r.y1 = edge_ceil(box->y1);
  }
  return r;
}

/* --- stamps -------------------------------------------------------------------------- */

static void stamp(Run * run, GSHSCENE_Rect r, uint32_t mark, GSHSCENE_Result * failed) {
  r = rect_meet(r, run->area);
  if (rect_empty(r)) {
    return;
  }
  unsigned char * pixels = gimg_raster_pixels(run->raster);
  size_t stride = gimg_raster_stride_bytes(run->raster);
  unsigned char bytes[4] = {(unsigned char)(mark & 0xffu), (unsigned char)((mark >> 8) & 0xffu),
      (unsigned char)((mark >> 16) & 0xffu), (unsigned char)((mark >> 24) & 0xffu)};
  for (int64_t y = r.y0; y < r.y1; y++) {
    unsigned char * row = pixels + (size_t)y * stride;
    for (int64_t x = r.x0; x < r.x1; x++) {
      memcpy(row + (size_t)x * 4u, bytes, 4);
    }
  }
  snprintf(run->line, LINE_BYTES, "S %" PRId64 " %" PRId64 " %" PRId64 " %" PRId64 " %08" PRIx32 "\n", r.x0, r.y0,
      r.x1, r.y1, mark);
  emit_text(run, run->line, failed);
}

/** The innermost open group, or NULL. */
static Block * innermost_group(Run * run) {
  for (size_t i = run->block_count; i > 0; i--) {
    if (run->blocks[i - 1].group) {
      return &run->blocks[i - 1];
    }
  }
  return NULL;
}

/** The clip in force: the innermost block's, or the area. */
static GSHSCENE_Rect clip_now(const Run * run) {
  return run->block_count ? run->blocks[run->block_count - 1].clip : run->area;
}

/** The clip in force with the damage left out: the innermost block's, or the extent. */
static GSHSCENE_Rect clip_whole_now(const Run * run) {
  return run->block_count ? run->blocks[run->block_count - 1].clip_whole : run->whole;
}

/** Draw @p r: stamped now outside every group, gathered by the innermost group inside one. */
static void draw_rect(Run * run, GSHSCENE_Rect r, uint32_t mark, GSHSCENE_Result * failed) {
  r = rect_meet(r, clip_now(run));
  Block * g = innermost_group(run);
  if (!g) {
    stamp(run, r, mark, failed);
    return;
  }
  if (rect_empty(r)) {
    return;
  }
  g->gathered = g->has_gathered ? rect_join(g->gathered, r) : r;
  g->has_gathered = 1;
}

/**
 * A pattern fill's `copies=<n>` (dump_sink.h): the copies of the use (PT5, shape-geometry's ::gshgeom_lattice_each), counted
 * over the closed rectangle of the whole pixels of @p box met with the clips in force and the extent, whatever the damage.
 * The chain is `T I_1 .. I_k M G` composed in one call, the pattern's map the leaf.  `copies=0` when the rectangle is empty;
 * `copies=>N` past the count's bound `N`; `copies=-` when the lattice cannot be enumerated (a composed map or lattice it
 * refuses).  The field is written after ` pat=<id>`.
 */
static void copies_record(Run * run, const GSHSCENE_Item * item, size_t count, const Box * box, GSHSCENE_Result * failed) {
  GSHSCENE_Pattern p;
  if (gshscene_resource_pattern(item->paint.resource, &p) != GSHSCENE_OK) {
    emit_text(run, " copies=-", failed);
    return;
  }
  GSHSCENE_Rect r = rect_meet(box_pixels(box), clip_whole_now(run));
  if (box->empty || rect_empty(r)) {
    emit_text(run, " copies=0", failed);
    return;
  }
  GSHGEOM_Map chain;
  GSHGEOM_Lattice lattice = {p.x, p.y, p.w, p.h, p.x_step, p.y_step, p.repeat_x, p.repeat_y};
  run->maps[count] = p.map; /* [count - 1] is the item's map, set with the unit's own */
  const int64_t rect[4] = {r.x0, r.y0, r.x1, r.y1};
  uint64_t n = 0;
  GSHGEOM_Result g = gshgeom_map_compose_chain(run->maps, count + 1, &run->job->target.map, &chain);
  if (g == GSHGEOM_OK) {
    g = gshgeom_lattice_each(&chain, &lattice, rect, COPIES_BOUND, NULL, NULL, &n);
  }
  if (g == GSHGEOM_OK) {
    snprintf(run->line, LINE_BYTES, " copies=%" PRIu64, n);
  } else if (g == GSHGEOM_ERR_LIMIT) {
    snprintf(run->line, LINE_BYTES, " copies=>%" PRIu64, (uint64_t)COPIES_BOUND);
  } else {
    snprintf(run->line, LINE_BYTES, " copies=-");
  }
  emit_text(run, run->line, failed);
}

/* --- one unit ---------------------------------------------------------------------- */

/** The maps of the instances that enclose the unit, root to leaf, in @p run->maps[0] to [count - 2]. */
static int instance_maps(Run * run, size_t count) {
  for (size_t i = 0; i + 1 < count; i++) {
    const GSHSCENE_Item * instance = NULL;
    if (gshscene_list_item(run->walk.lists[i], run->walk.chain[i], &instance) != GSHSCENE_OK) {
      return 1;
    }
    run->maps[i] = instance->map;
  }
  return 0;
}

/** The composed map of the unit: the instances' maps, the item's, the target's last (AD-24). */
static int unit_map(Run * run, const GSHSCENE_Item * item, size_t count, GSHGEOM_Map * out) {
  if (instance_maps(run, count)) {
    return 1;
  }
  run->maps[count - 1] = item->map;
  return gshgeom_map_compose_chain(run->maps, count, &run->job->target.map, out) != GSHGEOM_OK;
}

static int union_device_box(Run * run, const GSHSCENE_Item * item, size_t count, Box * out) {
  out->empty = 1;
  out->x0 = out->y0 = out->x1 = out->y1 = 0.0;
  size_t n = gshscene_resource_clip_union_count(item->resource);
  for (size_t i = 0; i < n; i++) {
    GSHSCENE_Item member;
    GSHGEOM_Map member_map;
    Box model, placed;
    if (gshscene_clip_union_member_item(item, i, &member) != GSHSCENE_OK || unit_map(run, &member, count, &member_map) ||
        resource_box(member.resource, &model) || box_map(&member_map, &model, &placed)) {
      return 1;
    }
    if (!placed.empty) {
      box_add(out, placed.x0, placed.y0, placed.x1, placed.y1);
    }
  }
  return 0;
}

static void path_records(Run * run, const GSHSCENE_Resource * resource, const GSHGEOM_Map * map, GSHSCENE_Result * failed);

static GSHSCENE_Result glyph_records(Run * run, const GSHSCENE_Item * item, const GSHGEOM_Map * map,
    const GSHSCENE_Glyph_Route * route, const size_t * chain, size_t count, size_t member, GSHSCENE_Result * failed);

/**
 * CU24: the glyph records and entries of a part of a union that is a glyph run from a font, as a plain clip push of the run has them,
 * the entries naming the part by @p member.  Always made, whatever records the configuration asks for: the entries are the render's.
 * @return 0 to go on; ::GSHSCENE_ERR_REFUSED to stop (a glyph refused under strict); an error from the report or the stream.
 */
static GSHSCENE_Result union_font_part(Run * run, const GSHSCENE_Item * part, const GSHGEOM_Map * part_map, const size_t * chain,
    size_t count, size_t member, GSHSCENE_Result * failed) {
  GSHSCENE_Glyph_Run glyphs;
  if (gshscene_resource_glyph_run(part->resource, &glyphs) != GSHSCENE_OK || glyphs.source != GSHSCENE_GLYPHS_FROM_FONT) {
    return GSHSCENE_OK;
  }
  GSHSCENE_Glyph_Route route;
  memset(&route, 0, sizeof route);
  if (gshscene_glyph_route(part->resource, part_map, run->job->target.kind, &route) != GSHSCENE_OK ||
      route.entry_class == GSHSCENE_ENTRY_REFUSED) {
    return GSHSCENE_OK; /* the planning pass refused the push for it and the block is skipped: the render does not get here */
  }
  return glyph_records(run, part, part_map, &route, chain, count, member, failed);
}

/**
 * CU24: the reason the planning pass refused the push of the union @p item for one of its parts that is a glyph run from a font (an unbound
 * face), or 0 when none is refused.  Decided as the plan decided it, by the part's route under its composed map.
 */
static GSHSCENE_Reason union_refused_part(Run * run, const GSHSCENE_Item * item, size_t count) {
  const size_t n = gshscene_resource_clip_union_count(item->resource);
  for (size_t i = 0; i < n; i++) {
    GSHSCENE_Clip_Member info;
    if (gshscene_resource_clip_union_member(item->resource, i, &info) != GSHSCENE_OK) {
      return (GSHSCENE_Reason)0;
    }
    for (size_t k = 0; k <= info.inner_count; k++) {
      GSHSCENE_Item part;
      GSHGEOM_Map part_map;
      GSHSCENE_Glyph_Run glyphs;
      if ((k == 0 ? gshscene_clip_union_member_item(item, i, &part) : gshscene_clip_union_inner_item(item, i, k - 1u, &part)) !=
              GSHSCENE_OK ||
          gshscene_resource_glyph_run(part.resource, &glyphs) != GSHSCENE_OK || glyphs.source != GSHSCENE_GLYPHS_FROM_FONT ||
          unit_map(run, &part, count, &part_map)) {
        continue;
      }
      GSHSCENE_Glyph_Route route;
      memset(&route, 0, sizeof route);
      if (gshscene_glyph_route(part.resource, &part_map, run->job->target.kind, &route) == GSHSCENE_OK &&
          route.entry_class == GSHSCENE_ENTRY_REFUSED) {
        return (GSHSCENE_Reason)route.reason;
      }
    }
  }
  return (GSHSCENE_Reason)0;
}

/** CU23: one `m` line for each member of a union clip, in canonical order, and the member's own `T` and `a` lines as asked; CU24 the glyph records of its font parts. */
static GSHSCENE_Result union_records(Run * run, const GSHSCENE_Item * item, const size_t * chain, size_t count,
    GSHSCENE_Result * failed) {
  const int text = (run->sink->config.records & GSHSCENE_DUMP_RECORD_CLIP_UNION) != 0;
  size_t n = gshscene_resource_clip_union_count(item->resource);
  for (size_t i = 0; i < n; i++) {
    GSHSCENE_Item member;
    GSHGEOM_Map member_map;
    if (gshscene_clip_union_member_item(item, i, &member) != GSHSCENE_OK || unit_map(run, &member, count, &member_map)) {
      return GSHSCENE_ERR_INTERNAL; /* the box of the same member was formed a moment ago */
    }
    if (text) {
      snprintf(run->line, LINE_BYTES, "m %llu res=%s:%016" PRIx64 " map=%016" PRIx64 " rule=%d\n", (unsigned long long)i,
          gshscene_resource_kind_string(gshscene_resource_kind(member.resource)), gshscene_resource_hash(member.resource),
          gshgeom_map_hash(&member_map), (int)member.fill_rule);
      emit_text(run, run->line, failed);
      path_records(run, member.resource, &member_map, failed);
    }
    GSHSCENE_Result fr = union_font_part(run, &member, &member_map, chain, count, GSHSCENE_REPORT_MEMBER(i), failed);
    if (fr != GSHSCENE_OK) {
      return fr;
    }
    GSHSCENE_Clip_Member info;
    if (gshscene_resource_clip_union_member(item->resource, i, &info) != GSHSCENE_OK) {
      return GSHSCENE_ERR_INTERNAL;
    }
    for (size_t k = 0; k < info.inner_count; k++) { /* CI1: each inner clip of the member, as its own region under the composed map */
      GSHSCENE_Item inner;
      GSHGEOM_Map inner_map;
      if (gshscene_clip_union_inner_item(item, i, k, &inner) != GSHSCENE_OK || unit_map(run, &inner, count, &inner_map)) {
        return GSHSCENE_ERR_INTERNAL;
      }
      if (text) {
        snprintf(run->line, LINE_BYTES, "i %llu %llu res=%s:%016" PRIx64 " map=%016" PRIx64 " rule=%d\n", (unsigned long long)i,
            (unsigned long long)k, gshscene_resource_kind_string(gshscene_resource_kind(inner.resource)),
            gshscene_resource_hash(inner.resource), gshgeom_map_hash(&inner_map), (int)inner.fill_rule);
        emit_text(run, run->line, failed);
        path_records(run, inner.resource, &inner_map, failed);
      }
      fr = union_font_part(run, &inner, &inner_map, chain, count, GSHSCENE_REPORT_INNER(i, k), failed);
      if (fr != GSHSCENE_OK) {
        return fr;
      }
    }
  }
  return GSHSCENE_OK;
}

static void hex(Run * run, const char * prefix, uint64_t value, GSHSCENE_Result * failed) {
  snprintf(run->line, LINE_BYTES, "%s%016" PRIx64, prefix, value);
  emit_text(run, run->line, failed);
}

/** The primitive and arc records of a path resource (dump_sink.h, PR10), when the configuration asks for them. */
static void path_records(Run * run, const GSHSCENE_Resource * resource, const GSHGEOM_Map * map, GSHSCENE_Result * failed) {
  const uint32_t records = run->sink->config.records;
  if (!records || !resource) { /* a resource that is not a path has no tag and no arcs: the accessor and the path say so */
    return;
  }
  GSHSCENE_Primitive prim;
  if ((records & GSHSCENE_DUMP_RECORD_PRIMITIVES) && gshscene_resource_primitive(resource, &prim) == GSHSCENE_OK &&
      prim.kind != GSHSCENE_PRIMITIVE_NONE) {
    snprintf(run->line, LINE_BYTES, "T prim=%s flip_x=%d flip_y=%d", gshscene_primitive_kind_string(prim.kind), prim.flip_x,
        prim.flip_y);
    emit_text(run, run->line, failed);
    static const char * const names[2][12] = {
        {"x", "y", "w", "h", "rtlx", "rtly", "rtrx", "rtry", "rbrx", "rbry", "rblx", "rbly"}, /* a rect takes the first four */
        {"cx", "cy", "rx", "ry"}};
    double v[12];
    size_t n = 4;
    if (prim.kind == GSHSCENE_PRIMITIVE_ELLIPSE) {
      v[0] = prim.cx;
      v[1] = prim.cy;
      v[2] = prim.rx;
      v[3] = prim.ry;
    } else {
      v[0] = prim.x;
      v[1] = prim.y;
      v[2] = prim.w;
      v[3] = prim.h;
      if (prim.kind == GSHSCENE_PRIMITIVE_ROUNDED_RECT) {
        n = 12;
        for (int i = 0; i < 4; i++) {
          v[4 + 2 * i] = prim.r[i].rx;
          v[5 + 2 * i] = prim.r[i].ry;
        }
      }
    }
    const char * const * label = names[prim.kind == GSHSCENE_PRIMITIVE_ELLIPSE ? 1 : 0];
    for (size_t i = 0; i < n; i++) {
      snprintf(run->line, LINE_BYTES, " %s=%016" PRIx64, label[i], gshgeom_f64_bits(v[i]));
      emit_text(run, run->line, failed);
    }
    emit_text(run, "\n", failed);
  }
  if (records & GSHSCENE_DUMP_RECORD_ARCS) {
    const GSHGEOM_Path * path = gshscene_resource_path(resource);
    const size_t count = gshgeom_path_element_count(path);
    for (size_t i = 0; i < count; i++) {
      GSHGEOM_Verb verb;
      GSHGEOM_Arc arc, mapped;
      if (gshgeom_path_verb(path, i, &verb) != GSHGEOM_OK || verb != GSHGEOM_VERB_ARC) {
        continue;
      }
      GSHGEOM_Point centre;
      double radius = 0.0;
      int positive = 0;
      /* gshgeom_arc_circle refuses an arc without the circular flag, which the map keeps only under a similarity */
      if (gshgeom_path_arc(path, i, &arc) == GSHGEOM_OK && gshgeom_arc_map(map, &arc, &mapped) == GSHGEOM_OK &&
          gshgeom_arc_circle(&mapped, &centre, &radius, &positive) == GSHGEOM_OK) {
        snprintf(run->line, LINE_BYTES, "a %" PRIu64 " circular=1 centre=%016" PRIx64 " %016" PRIx64 " radius=%016" PRIx64 " positive=%d\n",
            (uint64_t)i, gshgeom_f64_bits(centre.x), gshgeom_f64_bits(centre.y), gshgeom_f64_bits(radius), positive ? 1 : 0);
      } else {
        snprintf(run->line, LINE_BYTES, "a %" PRIu64 " circular=0\n", (uint64_t)i);
      }
      emit_text(run, run->line, failed);
    }
  }
}

/** A refusal while drawing (S6): the entry is the caller's; under strict the render stops at this unit. */
static GSHSCENE_Result stop_here(Run * run, const size_t * chain, size_t count, GSHSCENE_Result failed) {
  memcpy(run->stop, chain, count * sizeof *chain);
  run->stop_count = count;
  return failed != GSHSCENE_OK ? failed : GSHSCENE_ERR_REFUSED;
}

/**
 * The glyph records of a run from a font (dump_sink.h): for each glyph, its route's answer and the entry the
 * provider's answer makes (glyph.h).  @return 0 to go on; ::GSHSCENE_ERR_REFUSED to stop (a glyph refused under
 * strict); an error from the report or the stream.
 */
static GSHSCENE_Result glyph_records(Run * run, const GSHSCENE_Item * item, const GSHGEOM_Map * map,
    const GSHSCENE_Glyph_Route * route, const size_t * chain, size_t count, size_t member, GSHSCENE_Result * failed) {
  GSHSCENE_Glyph_Run glyphs;
  if (gshscene_resource_glyph_run(item->resource, &glyphs) != GSHSCENE_OK) {
    return GSHSCENE_ERR_INTERNAL;
  }
  for (size_t i = 0; i < glyphs.glyph_count; i++) {
    arena_reset(&run->glyphs);
    GSHSCENE_Glyph_Note note;
    memset(&note, 0, sizeof note);
    uint64_t hash = 0;
    char tier = route->route == GSHSCENE_GLYPH_FAST ? 'f' : 'g';
    GSHSCENE_Result r;
    if (tier == 'f') {
      GSHSCENE_Glyph_Origin origin;
      GSHGEOM_Device_Path * path = NULL;
      r = gshscene_glyph_origin(item->resource, map, i, &origin);
      if (r == GSHSCENE_OK) {
        r = gshscene_glyph_device_path(item->resource, route, i, &origin, &run->glyphs.self, NULL, &path, &note);
      }
      if (r == GSHSCENE_OK && path) {
        hash = gshgeom_device_path_hash(path);
      }
      gshgeom_device_path_destroy(path);
    } else {
      GSHGEOM_Map glyph_map;
      GSHGEOM_Path * path = NULL;
      r = gshscene_glyph_map(item->resource, map, i, &glyph_map);
      if (r == GSHSCENE_OK) {
        r = gshscene_glyph_outline(item->resource, i, &run->glyphs.self, NULL, &path, &note);
      }
      if (r == GSHSCENE_OK && path) {
        GSHGEOM_Hash h;
        gshgeom_hash_init(&h);
        gshgeom_hash_u64(&h, gshgeom_path_hash(path));
        gshgeom_hash_u64(&h, gshgeom_map_hash(&glyph_map));
        hash = gshgeom_hash_value(&h);
      }
      gshgeom_path_destroy(path);
    }
    if (r == GSHSCENE_ERR_LIMIT || r == GSHSCENE_ERR_OOM) {
      /* An origin past 26.6, a map past its bounds, or paths past the glyph scratch: the sink's own limit. */
      note.entry_class = GSHSCENE_ENTRY_REFUSED;
      note.reason = GSHSCENE_REASON_RESOURCE_LIMIT;
    } else if (r != GSHSCENE_OK) {
      return r;
    }
    if (note.entry_class == GSHSCENE_ENTRY_REFUSED) {
      snprintf(run->line, LINE_BYTES, "Y %" PRIu64 " x reason=%u\n", (uint64_t)i, (unsigned)note.reason);
    } else {
      snprintf(run->line, LINE_BYTES, "Y %" PRIu64 " %c %016" PRIx64 " status=%u\n", (uint64_t)i, tier, hash,
          (unsigned)note.status);
    }
    emit_text(run, run->line, failed);
    if (note.entry_class) {
      r = member ? gshscene_job_report_part(run->job, (GSHSCENE_Entry_Class)note.entry_class, (GSHSCENE_Reason)note.reason,
                       chain, count, i, member)
                 : gshscene_job_report_glyph(run->job, (GSHSCENE_Entry_Class)note.entry_class, (GSHSCENE_Reason)note.reason,
                       chain, count, i);
      if (r != GSHSCENE_OK) {
        return r;
      }
      if (note.entry_class == GSHSCENE_ENTRY_REFUSED && (run->job->request.flags & GSHSCENE_RENDER_STRICT)) {
        return stop_here(run, chain, count, *failed);
      }
    }
  }
  return GSHSCENE_OK;
}

/**
 * The gradient's record (dump_sink.h), the first time a render meets its id (S17): its stops through the one
 * conversion, against the list's foreground and palette and the target's space.
 */
static GSHSCENE_Result gradient_record(Run * run, const GSHSCENE_Resource * gradient, GSHSCENE_Result * failed) {
  uint64_t id = dump_id(gradient);
  for (size_t i = 0; i < run->gradient_count; i++) {
    if (run->gradients[i] == id) {
      return GSHSCENE_OK;
    }
  }
  const GSHSCENE_List * list = run->job->request.list;
  GSHSCENE_Color foreground;
  GSHSCENE_Color_Space space;
  gshscene_list_foreground(list, &foreground);
  GSHSCENE_Result r = gshscene_gradient_resolve(gradient, &foreground, gshscene_list_palette(list),
      &run->job->target_space, &space, run->stops, run->stop_capacity);
  if (r != GSHSCENE_OK) {
    return GSHSCENE_ERR_INTERNAL; /* the plan refused a missing entry; nothing else can fail */
  }
  run->gradients[run->gradient_count++] = id;
  size_t n = gradient->u.gradient.g.stop_count;
  snprintf(run->line, LINE_BYTES, "R %" PRIu64 " %016" PRIx64 " space=%u:%u:%016" PRIx64 " stops=%" PRIu64 "\n", id,
      gshscene_resource_hash(gradient), (unsigned)space.primaries, (unsigned)space.transfer,
      gshgeom_f64_bits(space.gamma), (uint64_t)n);
  emit_text(run, run->line, failed);
  for (size_t i = 0; i < n; i++) {
    const GSHSCENE_Resolved_Stop * s = &run->stops[i];
    snprintf(run->line, LINE_BYTES, "r %016" PRIx64 " %016" PRIx64 " %016" PRIx64 " %016" PRIx64 " %016" PRIx64 "\n",
        gshgeom_f64_bits(s->offset), gshgeom_f64_bits(s->rgba[0]), gshgeom_f64_bits(s->rgba[1]),
        gshgeom_f64_bits(s->rgba[2]), gshgeom_f64_bits(s->rgba[3]));
    emit_text(run, run->line, failed);
  }
  return GSHSCENE_OK;
}

/**
 * The mesh's record (dump_sink.h), the first time a render meets its id (S17a): its colors through the one conversion,
 * an element's corners or the color line's stops.
 */
static GSHSCENE_Result mesh_record(Run * run, const GSHSCENE_Resource * mesh, GSHSCENE_Result * failed) {
  uint64_t id = dump_id(mesh);
  for (size_t i = 0; i < run->gradient_count; i++) {
    if (run->gradients[i] == id) {
      return GSHSCENE_OK;
    }
  }
  const GSHSCENE_List * list = run->job->request.list;
  const GSHSCENE_Resource * palette = gshscene_list_palette(list);
  const GSHSCENE_Mesh * m = &mesh->u.mesh.m;
  GSHSCENE_Color front;
  GSHSCENE_Color_Space space;
  gshscene_list_foreground(list, &front);
  if (gshscene_mesh_resolve_stops(mesh, &front, palette, &run->job->target_space, &space, run->stops,
          run->stop_capacity) != GSHSCENE_OK) {
    return GSHSCENE_ERR_INTERNAL; /* the plan refused a missing entry; nothing else can fail */
  }
  run->gradients[run->gradient_count++] = id;
  snprintf(run->line, LINE_BYTES,
      "N %" PRIu64 " %016" PRIx64 " kind=%u space=%u:%u:%016" PRIx64 " elements=%" PRIu64 " stops=%" PRIu64 "\n", id,
      gshscene_resource_hash(mesh), (unsigned)m->kind, (unsigned)space.primaries, (unsigned)space.transfer,
      gshgeom_f64_bits(space.gamma), (uint64_t)m->element_count, (uint64_t)m->stop_count);
  emit_text(run, run->line, failed);
  for (size_t i = 0; i < m->stop_count; i++) {
    const GSHSCENE_Resolved_Stop * stop = &run->stops[i];
    snprintf(run->line, LINE_BYTES, "n %016" PRIx64 " %016" PRIx64 " %016" PRIx64 " %016" PRIx64 " %016" PRIx64 "\n",
        gshgeom_f64_bits(stop->offset), gshgeom_f64_bits(stop->rgba[0]), gshgeom_f64_bits(stop->rgba[1]),
        gshgeom_f64_bits(stop->rgba[2]), gshgeom_f64_bits(stop->rgba[3]));
    emit_text(run, run->line, failed);
  }
  const size_t corners = gshscene_mesh_corners(m->kind);
  for (size_t e = 0; !m->stop_count && e < m->element_count; e++) {
    double rgba[GSHSCENE_MESH_CORNERS_MAX][4];
    if (gshscene_mesh_corner_colors(mesh, e, &front, palette, &run->job->target_space, NULL, rgba) != GSHSCENE_OK) {
      return GSHSCENE_ERR_INTERNAL;
    }
    for (size_t c = 0; c < corners; c++) {
      snprintf(run->line, LINE_BYTES, "n %016" PRIx64 " %016" PRIx64 " %016" PRIx64 " %016" PRIx64 "\n",
          gshgeom_f64_bits(rgba[c][0]), gshgeom_f64_bits(rgba[c][1]), gshgeom_f64_bits(rgba[c][2]),
          gshgeom_f64_bits(rgba[c][3]));
      emit_text(run, run->line, failed);
    }
  }
  return GSHSCENE_OK;
}

/**
 * A mask's records (dump_sink.h, MK14), the first time a render meets its id: the mask's own dump with the id and the picture's
 * hash, never the picture's items, as a writer emits an `SMask` once and names it by handle.
 */
static GSHSCENE_Result mask_record(Run * run, const GSHSCENE_Resource * mask, GSHSCENE_Result * failed) {
  uint64_t id = dump_id(mask);
  for (size_t i = 0; i < run->gradient_count; i++) {
    if (run->gradients[i] == id) {
      return GSHSCENE_OK;
    }
  }
  run->gradients[run->gradient_count++] = id;
  const GSHSCENE_Mask * m = &mask->u.mask.m;
  const GSHSCENE_Transfer * t = &m->transfer;
  snprintf(run->line, LINE_BYTES,
      "W %" PRIu64 " %016" PRIx64 " picture=%016" PRIx64 " mode=%u coeff=%u acts=%u rspace=%u:%u:%016" PRIx64
      " lspace=%u:%u:%016" PRIx64 " backdrop=%016" PRIx64 " %016" PRIx64 " %016" PRIx64 " bspace=%u:%u:%016" PRIx64 "\n",
      id, gshscene_resource_hash(mask), gshscene_resource_hash(m->picture), m->mode, m->coefficients, m->acts_on,
      (unsigned)m->render_space.primaries, (unsigned)m->render_space.transfer, gshgeom_f64_bits(m->render_space.gamma),
      (unsigned)m->space.primaries, (unsigned)m->space.transfer, gshgeom_f64_bits(m->space.gamma),
      gshgeom_f64_bits(m->backdrop[0]), gshgeom_f64_bits(m->backdrop[1]), gshgeom_f64_bits(m->backdrop[2]),
      (unsigned)m->backdrop_space.primaries, (unsigned)m->backdrop_space.transfer, gshgeom_f64_bits(m->backdrop_space.gamma));
  emit_text(run, run->line, failed);
  snprintf(run->line, LINE_BYTES, "w kind=%u c0=%016" PRIx64 " c1=%016" PRIx64 " n=%016" PRIx64 " samples=%" PRIu64 " pieces=%" PRIu64 "\n",
      t->kind, gshgeom_f64_bits(t->c0), gshgeom_f64_bits(t->c1), gshgeom_f64_bits(t->n), (uint64_t)t->sample_count,
      (uint64_t)t->piece_count);
  emit_text(run, run->line, failed);
  for (size_t i = 0; i < t->sample_count; i++) {
    snprintf(run->line, LINE_BYTES, "s %016" PRIx64 "\n", gshgeom_f64_bits(t->samples[i]));
    emit_text(run, run->line, failed);
  }
  for (size_t i = 0; i < t->piece_count; i++) {
    const GSHSCENE_Transfer_Piece * p = &t->pieces[i];
    snprintf(run->line, LINE_BYTES,
        "p lo=%016" PRIx64 " hi=%016" PRIx64 " e0=%016" PRIx64 " e1=%016" PRIx64 " leaf=%u c0=%016" PRIx64 " c1=%016" PRIx64
        " n=%016" PRIx64 " samples=%" PRIu64 "\n",
        gshgeom_f64_bits(p->lo), gshgeom_f64_bits(p->hi), gshgeom_f64_bits(p->e0), gshgeom_f64_bits(p->e1), p->leaf_kind,
        gshgeom_f64_bits(p->c0), gshgeom_f64_bits(p->c1), gshgeom_f64_bits(p->n), (uint64_t)p->sample_count);
    emit_text(run, run->line, failed);
    for (size_t j = 0; j < p->sample_count; j++) {
      snprintf(run->line, LINE_BYTES, "s %016" PRIx64 "\n", gshgeom_f64_bits(p->samples[j]));
      emit_text(run, run->line, failed);
    }
  }
  return GSHSCENE_OK;
}

/**
 * An image paint's records (dump_sink.h, S21), the first time a render meets each id: the image,
 * `M <id> <hash> w=N h=N layout=L type=T bits=B alpha=A alphaonly=N space=<space>`, then the paint,
 * `J <id> <hash> image=<id> window=x0 y0 x1 y1 map=<hash> extend=X,Y filter=MAG,MIN space=<space> tint=<-|kind r g b a space entry>`,
 * as a writer emits an image once and names it by handle.  They share the table of ids with the gradients (an id is never
 * issued twice by a store, whatever the kind).
 */
static GSHSCENE_Result image_paint_record(Run * run, const GSHSCENE_Resource * paint, GSHSCENE_Result * failed) {
  GSHSCENE_Image_Paint p;
  if (gshscene_resource_image_paint(paint, &p) != GSHSCENE_OK) {
    return GSHSCENE_ERR_INTERNAL;
  }
  uint64_t paint_id = dump_id(paint);
  for (size_t i = 0; i < run->gradient_count; i++) {
    if (run->gradients[i] == paint_id) {
      return GSHSCENE_OK;
    }
  }
  uint64_t image_id = dump_id(p.image);
  int image_known = 0;
  for (size_t i = 0; i < run->gradient_count; i++) {
    image_known = image_known || run->gradients[i] == image_id;
  }
  if (!image_known) {
    GSHSCENE_Image_Info info;
    if (gshscene_resource_image(p.image, &info) != GSHSCENE_OK) {
      return GSHSCENE_ERR_INTERNAL;
    }
    run->gradients[run->gradient_count++] = image_id;
    snprintf(run->line, LINE_BYTES,
        "M %" PRIu64 " %016" PRIx64 " w=%u h=%u layout=%u type=%u bits=%u alpha=%u alphaonly=%u space=%u:%u:%016" PRIx64 "\n",
        image_id, gshscene_resource_hash(p.image), info.width, info.height, info.layout, info.sample_type, info.bits,
        info.alpha_form, info.alpha_only, (unsigned)info.space.primaries, (unsigned)info.space.transfer,
        gshgeom_f64_bits(info.space.gamma));
    emit_text(run, run->line, failed);
  }
  run->gradients[run->gradient_count++] = paint_id;
  snprintf(run->line, LINE_BYTES,
      "J %" PRIu64 " %016" PRIx64 " image=%" PRIu64 " window=%u %u %u %u map=%016" PRIx64
      " extend=%u,%u filter=%u,%u space=%u:%u:%016" PRIx64 " tint=",
      paint_id, gshscene_resource_hash(paint), image_id, p.window[0], p.window[1], p.window[2], p.window[3],
      gshgeom_map_hash(&p.map), p.extend_x, p.extend_y, p.magnify, p.minify, (unsigned)p.filter_space.primaries,
      (unsigned)p.filter_space.transfer, gshgeom_f64_bits(p.filter_space.gamma));
  emit_text(run, run->line, failed);
  if (!p.tint) {
    emit_text(run, "-\n", failed);
  } else {
    snprintf(run->line, LINE_BYTES, "%u %016" PRIx64 " %016" PRIx64 " %016" PRIx64 " %016" PRIx64 " %u:%u:%016" PRIx64 " %u\n",
        (unsigned)p.tint->kind, gshgeom_f64_bits(p.tint->rgba[0]), gshgeom_f64_bits(p.tint->rgba[1]),
        gshgeom_f64_bits(p.tint->rgba[2]), gshgeom_f64_bits(p.tint->rgba[3]), (unsigned)p.tint->space.primaries,
        (unsigned)p.tint->space.transfer, gshgeom_f64_bits(p.tint->space.gamma), p.tint->entry);
    emit_text(run, run->line, failed);
  }
  return GSHSCENE_OK;
}

/**
 * A pattern's records (dump_sink.h, S22), the first time a render meets each id: the tile,
 * `V <id> <hash> items=N` (never its items: the tile's units are the plan's to walk), then the pattern,
 * `Z <id> <hash> tile=<id> cell=<x> <y> <w> <h> step=<xs> <ys> repeat=<rx><ry> map=<hash> tint=<-|kind r g b a space entry>`
 * with each double as 16 hexadecimal digits, as a writer emits a tile once and names it by handle.  They share the table of
 * ids with the gradients (an id is never issued twice by a store, whatever the kind).
 */
static GSHSCENE_Result pattern_record(Run * run, const GSHSCENE_Resource * pattern, GSHSCENE_Result * failed) {
  GSHSCENE_Pattern p;
  if (gshscene_resource_pattern(pattern, &p) != GSHSCENE_OK) {
    return GSHSCENE_ERR_INTERNAL;
  }
  uint64_t pattern_id = dump_id(pattern);
  for (size_t i = 0; i < run->gradient_count; i++) {
    if (run->gradients[i] == pattern_id) {
      return GSHSCENE_OK;
    }
  }
  uint64_t tile_id = dump_id(p.tile);
  int tile_known = 0;
  for (size_t i = 0; i < run->gradient_count; i++) {
    tile_known = tile_known || run->gradients[i] == tile_id;
  }
  if (!tile_known) {
    run->gradients[run->gradient_count++] = tile_id;
    snprintf(run->line, LINE_BYTES, "V %" PRIu64 " %016" PRIx64 " items=%" PRIu64 "\n", tile_id, gshscene_resource_hash(p.tile),
        (uint64_t)gshscene_list_count(gshscene_resource_picture(p.tile)));
    emit_text(run, run->line, failed);
  }
  run->gradients[run->gradient_count++] = pattern_id;
  snprintf(run->line, LINE_BYTES,
      "Z %" PRIu64 " %016" PRIx64 " tile=%" PRIu64 " cell=%016" PRIx64 " %016" PRIx64 " %016" PRIx64 " %016" PRIx64
      " step=%016" PRIx64 " %016" PRIx64 " repeat=%u%u map=%016" PRIx64 " tint=",
      pattern_id, gshscene_resource_hash(pattern), tile_id, gshgeom_f64_bits(p.x), gshgeom_f64_bits(p.y),
      gshgeom_f64_bits(p.w), gshgeom_f64_bits(p.h), gshgeom_f64_bits(p.x_step), gshgeom_f64_bits(p.y_step), p.repeat_x,
      p.repeat_y, gshgeom_map_hash(&p.map));
  emit_text(run, run->line, failed);
  if (!p.has_tint) {
    emit_text(run, "-\n", failed);
  } else {
    snprintf(run->line, LINE_BYTES, "%u %016" PRIx64 " %016" PRIx64 " %016" PRIx64 " %016" PRIx64 " %u:%u:%016" PRIx64 " %u\n",
        (unsigned)p.tint.kind, gshgeom_f64_bits(p.tint.rgba[0]), gshgeom_f64_bits(p.tint.rgba[1]),
        gshgeom_f64_bits(p.tint.rgba[2]), gshgeom_f64_bits(p.tint.rgba[3]), (unsigned)p.tint.space.primaries,
        (unsigned)p.tint.space.transfer, gshgeom_f64_bits(p.tint.space.gamma), p.tint.entry);
    emit_text(run, run->line, failed);
  }
  return GSHSCENE_OK;
}

/**
 * The style's record (dump_sink.h), the first time a render meets its id (S20): `Q <id> <hash>` and its fields as
 * the style's dump spells them, then a `d` line per dash, as a writer emits a style once.
 */
static GSHSCENE_Result style_record(Run * run, const GSHSCENE_Resource * style, GSHSCENE_Result * failed) {
  uint64_t id = dump_id(style);
  for (size_t i = 0; i < run->style_count; i++) {
    if (run->styles[i] == id) {
      return GSHSCENE_OK;
    }
  }
  GSHSCENE_Stroke_Style s;
  if (gshscene_resource_stroke_style(style, &s) != GSHSCENE_OK) {
    return GSHSCENE_ERR_INTERNAL;
  }
  run->styles[run->style_count++] = id;
  snprintf(run->line, LINE_BYTES,
      "Q %" PRIu64 " %016" PRIx64 " width=%016" PRIx64 " space=%u join=%u miter=%016" PRIx64 " cap=%u degenerate=%u "
      "align=%u rule=%u scope=%u offset=%016" PRIx64 " dashes=%" PRIu64 " profile=%016" PRIx64 "\n",
      id, gshscene_resource_hash(style), gshgeom_f64_bits(s.width), (unsigned)s.width_space, (unsigned)s.join,
      gshgeom_f64_bits(s.miter_limit), (unsigned)s.cap, (unsigned)s.degenerate, (unsigned)s.alignment,
      (unsigned)s.alignment_rule, (unsigned)s.dash_scope, gshgeom_f64_bits(s.dash_offset), (uint64_t)s.dash_count,
      (uint64_t)0);
  emit_text(run, run->line, failed);
  for (size_t i = 0; i < s.dash_count; i++) {
    snprintf(run->line, LINE_BYTES, "d %016" PRIx64 "\n", gshgeom_f64_bits(s.dashes[i]));
    emit_text(run, run->line, failed);
  }
  return GSHSCENE_OK;
}

/**
 * HX14: the hatch of a fill by handle, once per render: its style's record, then `H <id> <hash> unit=N nesting=N style=<id> map=<hash>
 * ink=<kind> <r> <g> <b> <a> <primaries>:<transfer>:<gamma> <entry> families=N`, a line `h <angle> <ox> <oy> <dx> <dy> dashes=N` for each
 * family and `d <dash>` for each element.  The record states the resource: reading it back gives an equal hatch.
 */
static GSHSCENE_Result hatch_record(Run * run, const GSHSCENE_Resource * hatch, GSHSCENE_Result * failed) {
  GSHSCENE_Hatch h;
  if (gshscene_resource_hatch(hatch, &h) != GSHSCENE_OK) {
    return GSHSCENE_ERR_INTERNAL;
  }
  uint64_t id = dump_id(hatch);
  for (size_t i = 0; i < run->gradient_count; i++) {
    if (run->gradients[i] == id) {
      return GSHSCENE_OK;
    }
  }
  GSHSCENE_Result r = style_record(run, h.style, failed);
  if (r != GSHSCENE_OK) {
    return r;
  }
  run->gradients[run->gradient_count++] = id;
  snprintf(run->line, LINE_BYTES,
      "H %" PRIu64 " %016" PRIx64 " unit=%u nesting=%u style=%" PRIu64 " map=%016" PRIx64 " ink=%u %016" PRIx64 " %016" PRIx64
      " %016" PRIx64 " %016" PRIx64 " %u:%u:%016" PRIx64 " %u families=%" PRIu64 "\n",
      id, gshscene_resource_hash(hatch), (unsigned)h.angle_unit, (unsigned)h.nesting, dump_id(h.style),
      gshgeom_map_hash(&h.map), (unsigned)h.ink.kind, gshgeom_f64_bits(h.ink.rgba[0]), gshgeom_f64_bits(h.ink.rgba[1]),
      gshgeom_f64_bits(h.ink.rgba[2]), gshgeom_f64_bits(h.ink.rgba[3]), (unsigned)h.ink.space.primaries,
      (unsigned)h.ink.space.transfer, gshgeom_f64_bits(h.ink.space.gamma), h.ink.entry, (uint64_t)h.family_count);
  emit_text(run, run->line, failed);
  for (size_t i = 0; i < h.family_count; i++) {
    const GSHSCENE_Hatch_Family * f = &h.families[i];
    snprintf(run->line, LINE_BYTES, "h %016" PRIx64 " %016" PRIx64 " %016" PRIx64 " %016" PRIx64 " %016" PRIx64 " dashes=%" PRIu64 "\n",
        gshgeom_f64_bits(f->angle), gshgeom_f64_bits(f->origin_x), gshgeom_f64_bits(f->origin_y), gshgeom_f64_bits(f->offset_along),
        gshgeom_f64_bits(f->offset_across), (uint64_t)f->dash_count);
    emit_text(run, run->line, failed);
    for (size_t k = 0; k < f->dash_count; k++) {
      snprintf(run->line, LINE_BYTES, "d %016" PRIx64 "\n", gshgeom_f64_bits(f->dashes[k]));
      emit_text(run, run->line, failed);
    }
  }
  return GSHSCENE_OK;
}

/**
 * HX14: the pieces of a hatch fill at the canonical map (shape-geometry's hatch.h), the lines of the use and the hash of the pieces.  The region
 * is the item's path, or for a run the path of all its glyphs' contours (the run is one region), made in the centerline scratch; the pieces in
 * the stroke scratch.  A scratch too small, or a limit of shape-geometry's, is ::GSHSCENE_ERR_LIMIT, the sink's resource limit.
 */
static GSHSCENE_Result hatch_pieces_fields(Run * run, const GSHSCENE_Item * item, const GSHGEOM_Map * map, uint64_t * lines,
    uint64_t * hash, int * has, const size_t * chain, size_t count, int * stopped) {
  *lines = 0;
  *hash = 0;
  *has = 0;
  *stopped = 0;
  GSHSCENE_Hatch h;
  if (gshscene_resource_hatch(item->paint.resource, &h) != GSHSCENE_OK) {
    return GSHSCENE_ERR_INTERNAL;
  }
  const GSHGEOM_Path * path = gshscene_resource_path(item->resource);
  GSHSCENE_Glyph_Run glyphs;
  memset(&glyphs, 0, sizeof glyphs);
  int is_run = !path && gshscene_resource_glyph_run(item->resource, &glyphs) == GSHSCENE_OK;
  if (!path && !is_run) {
    return GSHSCENE_OK;
  }
  GSHGEOM_Map pixels = *map;
  double size = gshscene_stroke_pixel_size(run->job->target.unit);
  if (size != 1.0) {
    GSHGEOM_Map scale;
    if (!(size > 0.0) || gshgeom_map_scale(2, 1.0 / size, 1.0 / size, 1.0, &scale) != GSHGEOM_OK ||
        gshgeom_map_compose(&scale, map, &pixels) != GSHGEOM_OK) {
      return GSHSCENE_ERR_LIMIT;
    }
  }
  GSHGEOM_Map canon;
  int64_t sx;
  int64_t sy;
  if (gshgeom_stroke_canonical_map(&pixels, &canon, &sx, &sy) != GSHGEOM_OK) {
    return GSHSCENE_ERR_LIMIT;
  }
  /* the notice is the plan's and the record's (an X line); here the hatch draws something */
  GSHGEOM_Hatch geom;
  memset(&geom, 0, sizeof geom);
  geom.angle_unit = h.angle_unit;
  geom.nesting = h.nesting;
  geom.map = h.map;
  geom.family_count = h.family_count;
  Glyph_Arena * scratch = &run->centerlines;
  run->strokes.used = 0;
  scratch->used = 0;
  GSHGEOM_Hatch_Family * families = run->strokes.self.malloc_fn(run->strokes.self.ctx, h.family_count * sizeof *families);
  if (!families) {
    return GSHSCENE_ERR_LIMIT;
  }
  for (size_t i = 0; i < h.family_count; i++) {
    families[i].angle = h.families[i].angle;
    families[i].origin_x = h.families[i].origin_x;
    families[i].origin_y = h.families[i].origin_y;
    families[i].offset_along = h.families[i].offset_along;
    families[i].offset_across = h.families[i].offset_across;
    families[i].dash_count = h.families[i].dash_count;
    families[i].dashes = h.families[i].dashes;
  }
  geom.families = families;
  GSHGEOM_Path * centerline = NULL;
  if (is_run) {
    /* the notes of the glyphs are the plan's and the record's, never read here: none are asked for, so the scratch holds only the contours */
    GSHSCENE_Result cr = gshscene_glyph_run_centerline(item->resource, &scratch->self, NULL, &centerline, NULL);
    if (cr == GSHSCENE_ERR_OOM || cr == GSHSCENE_ERR_LIMIT) {
      return GSHSCENE_ERR_LIMIT;
    }
    if (cr != GSHSCENE_OK) {
      return GSHSCENE_ERR_INTERNAL;
    }
    path = centerline;
  }
  GSHGEOM_Limits limits;
  gshgeom_limits_default(&limits);
  limits.max_points = stroke_points(&run->sink->config);
  GSHGEOM_Hatch_Pieces * pieces = NULL;
  GSHGEOM_Result g = gshgeom_hatch_pieces(path, item->fill_rule, &geom, &canon, 0, &run->strokes.self, &limits, &pieces);
  gshgeom_path_destroy(centerline);
  if (g != GSHGEOM_OK) {
    return GSHSCENE_ERR_LIMIT;
  }
  *lines = gshgeom_hatch_pieces_lines(pieces);
  if (gshgeom_hatch_pieces_count(pieces) != 0) {
    *hash = gshgeom_hatch_pieces_hash(pieces);
    *has = 1;
  }
  gshgeom_hatch_pieces_destroy(pieces);
  (void)chain;
  (void)count;
  return GSHSCENE_OK;
}

/** Refused while drawing (S6), for @p reason: the record and the entry; under strict the render stops here. */
static GSHSCENE_Result refuse_here(Run * run, const GSHSCENE_Item * item, const size_t * chain, size_t count,
    GSHSCENE_Reason reason, GSHSCENE_Result failed) {
  snprintf(run->line, LINE_BYTES, " X class=%d reason=%d\n", (int)GSHSCENE_ENTRY_REFUSED, (int)reason);
  emit_text(run, run->line, &failed);
  GSHSCENE_Result r = gshscene_job_report(run->job, GSHSCENE_ENTRY_REFUSED, reason, chain, count);
  if (r != GSHSCENE_OK) {
    return r;
  }
  if (run->job->request.flags & GSHSCENE_RENDER_STRICT) {
    return stop_here(run, chain, count, failed);
  }
  gshscene_skip_begin(&run->skip, item, count);
  run->skip_reason = reason;
  return failed;
}

/**
 * The hash of the stroke's expansion (strokes stories S4 and S5, SC10, ST10): the style converted by the one conversion,
 * the composed map in pixels split by shape-geometry's canonical map, expanded at the default tolerance, and
 * `gshgeom_stroke_outline_hash` of the outline, status outlines (EMPTY, NOT_INVERTIBLE) included.  On a raster target
 * this is the very outline shape-cpu draws.  The centerline is the path, or for a run ST1's `P`, built by the one
 * function every sink calls.  The centerline is made in the centerline scratch and the expansion in the stroke scratch (a
 * stroke calls no route and no hint context), so it allocates nothing, and a stroke whose centerline or expansion do not fit
 * is the sink's resource limit, in every mode alike.  The notes of the run's glyphs (ST1) are reported once the expansion is made, as a fill's are, and
 * a refused one stops a strict render here: @p stopped is set and nothing is recorded.
 *
 * @return ::GSHSCENE_OK; ::GSHSCENE_ERR_LIMIT (the scratch, or shape-geometry's limits); an error of the report.
 */
static GSHSCENE_Result stroke_outline_hash(Run * run, const GSHSCENE_Item * item, const GSHGEOM_Map * map, uint64_t * hash,
    int * has, const size_t * chain, size_t count, int * stopped) {
  *has = 0;
  *stopped = 0;
  const GSHGEOM_Path * path = gshscene_resource_path(item->resource);
  GSHGEOM_Stroke params;
  GSHSCENE_Glyph_Run glyphs;
  memset(&glyphs, 0, sizeof glyphs);
  int is_run = !path && gshscene_resource_glyph_run(item->resource, &glyphs) == GSHSCENE_OK;
  if (!path && !is_run) {
    return GSHSCENE_OK;
  }
  if (gshscene_resource_stroke_geometry(item->style, &params) != GSHSCENE_OK) {
    return GSHSCENE_ERR_INTERNAL;
  }
  GSHGEOM_Map pixels = *map;
  double size = gshscene_stroke_pixel_size(run->job->target.unit);
  if (size != 1.0) {
    GSHGEOM_Map scale;
    if (!(size > 0.0) || gshgeom_map_scale(2, 1.0 / size, 1.0 / size, 1.0, &scale) != GSHGEOM_OK ||
        gshgeom_map_compose(&scale, map, &pixels) != GSHGEOM_OK) {
      return GSHSCENE_ERR_LIMIT;
    }
  }
  GSHGEOM_Map canon;
  int64_t sx;
  int64_t sy;
  if (gshgeom_stroke_canonical_map(&pixels, &canon, &sx, &sy) != GSHGEOM_OK) {
    return GSHSCENE_ERR_LIMIT;
  }
  Glyph_Arena * scratch = &run->centerlines;
  run->strokes.used = 0;
  scratch->used = 0;
  GSHGEOM_Path * centerline = NULL;
  GSHSCENE_Glyph_Note * notes = NULL;
  if (is_run) {
    /* ST1: the one function; a scratch too small, or a path past the limits, is the item's resource limit (a run is one
     * region, never stroked in part). */
    if (glyphs.glyph_count > 0) {
      notes = scratch->self.calloc_fn(scratch->self.ctx, glyphs.glyph_count, sizeof *notes);
      if (!notes) {
        return GSHSCENE_ERR_LIMIT;
      }
    }
    GSHSCENE_Result cr = gshscene_glyph_run_centerline(item->resource, &scratch->self, NULL, &centerline, notes);
    if (cr == GSHSCENE_ERR_OOM || cr == GSHSCENE_ERR_LIMIT) {
      return GSHSCENE_ERR_LIMIT;
    }
    if (cr != GSHSCENE_OK) {
      return GSHSCENE_ERR_INTERNAL;
    }
    path = centerline;
  }
  GSHGEOM_Stroke_Outline * outline = NULL;
  GSHGEOM_Limits stroke_limits;
  gshgeom_limits_default(&stroke_limits);
  stroke_limits.max_points = stroke_points(&run->sink->config);
  if (gshgeom_stroke_expand(path, &params, &canon, &run->strokes.self, &stroke_limits, &outline) != GSHGEOM_OK) {
    gshgeom_path_destroy(centerline);
    return GSHSCENE_ERR_LIMIT;
  }
  *hash = gshgeom_stroke_outline_hash(outline);
  *has = 1;
  gshgeom_stroke_outline_destroy(outline);
  gshgeom_path_destroy(centerline);
  for (size_t i = 0; notes && i < glyphs.glyph_count; i++) {
    if (!notes[i].entry_class) {
      continue;
    }
    GSHSCENE_Result r = gshscene_job_report_glyph(run->job, (GSHSCENE_Entry_Class)notes[i].entry_class,
        (GSHSCENE_Reason)notes[i].reason, chain, count, i);
    if (r != GSHSCENE_OK) {
      return r;
    }
    if (notes[i].entry_class == GSHSCENE_ENTRY_REFUSED && (run->job->request.flags & GSHSCENE_RENDER_STRICT)) {
      *stopped = 1;
      return GSHSCENE_OK;
    }
  }
  return GSHSCENE_OK;
}

/** AA6: ` aa=N` after the head of a fill's or a stroke's record whose mode is not the default; nothing otherwise. */
static void emit_antialias(Run * run, const GSHSCENE_Item * item, GSHSCENE_Result * failed) {
  if (item->antialias != (uint32_t)GSHSCENE_ANTIALIAS_AREA) {
    snprintf(run->line, LINE_BYTES, " aa=%u", (unsigned)item->antialias);
    emit_text(run, run->line, failed);
  }
}

/**
 * A stroke (S20): its notice (SK8, SK9: an `X` record, not stamped); its box, SK10's bound of its centerline's box
 * (the model box a fill of it would have) under the composed map, in target units; the features it requires that the
 * caps do not emit (expanded, since the plan let it through); then its record, the style's record and the gradient's
 * the first time the render meets them, and its stamp.  A run from an unbound face has no geometry: the plan refuses
 * it (ST5), and the check here is only a defense for a caller that skipped the plan.
 */
static GSHSCENE_Result stroke_unit(Run * run, const GSHSCENE_Item * item, const size_t * chain, size_t count,
    GSHSCENE_Result failed) {
  GSHSCENE_Reason notice = gshscene_stroke_notice(item, run->maps, count - 1, &run->job->target.map);
  if (notice) {
    snprintf(run->line, LINE_BYTES, " X class=%d reason=%d\n", (int)GSHSCENE_ENTRY_NOTICE, (int)notice);
    emit_text(run, run->line, &failed);
    return failed;
  }
  GSHSCENE_Glyph_Run glyphs;
  GSHSCENE_Face_Info info;
  if (gshscene_resource_glyph_run(item->resource, &glyphs) == GSHSCENE_OK && glyphs.source == GSHSCENE_GLYPHS_FROM_FONT &&
      gshscene_face_info(glyphs.face, &info) != GSHSCENE_OK) {
    return refuse_here(run, item, chain, count, GSHSCENE_REASON_FACE_UNBOUND, failed);
  }
  GSHGEOM_Map map;
  Box model;
  GSHGEOM_Bounds b;
  memset(&b, 0, sizeof b);
  int bad = unit_map(run, item, count, &map) || resource_box(item->resource, &model);
  if (!bad) {
    GSHGEOM_Bounds centerline;
    memset(&centerline, 0, sizeof centerline);
    centerline.empty = model.empty;
    centerline.min.x = model.x0;
    centerline.min.y = model.y0;
    centerline.max.x = model.x1;
    centerline.max.y = model.y1;
    bad = gshscene_stroke_bounds(item->style, &centerline, &map, run->job->target.unit, &b) != GSHSCENE_OK;
  }
  double limit = run->sink->config.max_extent;
  if (bad || (limit > 0.0 && !b.empty && (b.max.x - b.min.x > limit || b.max.y - b.min.y > limit))) {
    return refuse_here(run, item, chain, count, GSHSCENE_REASON_RESOURCE_LIMIT, failed);
  }
  uint64_t outline_hash = 0;
  int has_outline = 0;
  int stopped = 0;
  GSHSCENE_Result sr = stroke_outline_hash(run, item, &map, &outline_hash, &has_outline, chain, count, &stopped);
  if (sr == GSHSCENE_ERR_LIMIT) {
    return refuse_here(run, item, chain, count, GSHSCENE_REASON_RESOURCE_LIMIT, failed);
  }
  if (sr != GSHSCENE_OK) {
    return sr;
  }
  if (stopped) {
    return stop_here(run, chain, count, failed);
  }
  char outline_text[24];
  if (has_outline) {
    snprintf(outline_text, sizeof outline_text, "%016" PRIx64, outline_hash);
  } else {
    snprintf(outline_text, sizeof outline_text, "-");
  }
  uint32_t expand =
      gshscene_stroke_required(item, run->maps, count - 1, &run->job->target.map) & ~run->job->caps.stroke_native;
  snprintf(run->line, LINE_BYTES, " K res=%s:%016" PRIx64 " style=%" PRIu64 " map=%016" PRIx64,
      gshscene_resource_kind_string(gshscene_resource_kind(item->resource)), gshscene_resource_hash(item->resource),
      dump_id(item->style), gshgeom_map_hash(&map));
  emit_text(run, run->line, &failed);
  emit_antialias(run, item, &failed);
  if (item->paint.kind == GSHSCENE_PAINT_GRADIENT) {
    snprintf(run->line, LINE_BYTES, " grad=%" PRIu64, dump_id(item->paint.resource));
    emit_text(run, run->line, &failed);
  } else if (item->paint.kind == GSHSCENE_PAINT_IMAGE) {
    snprintf(run->line, LINE_BYTES, " img=%" PRIu64, dump_id(item->paint.resource));
    emit_text(run, run->line, &failed);
  } else if (item->paint.kind == GSHSCENE_PAINT_PATTERN) {
    snprintf(run->line, LINE_BYTES, " pat=%" PRIu64, dump_id(item->paint.resource));
    emit_text(run, run->line, &failed);
    Box sbox = {b.empty, b.min.x, b.min.y, b.max.x, b.max.y};
    copies_record(run, item, count, &sbox, &failed);
  }
  if (item->paint.kind == GSHSCENE_PAINT_MESH) {
    snprintf(run->line, LINE_BYTES, " mesh=%" PRIu64, dump_id(item->paint.resource));
    emit_text(run, run->line, &failed);
  }
  if (b.empty) {
    snprintf(run->line, LINE_BYTES, " box=- expand=%u outline=%s\n", (unsigned)expand, outline_text);
  } else {
    snprintf(run->line, LINE_BYTES,
        " box=%016" PRIx64 " %016" PRIx64 " %016" PRIx64 " %016" PRIx64 " expand=%u outline=%s\n",
        gshgeom_f64_bits(b.min.x), gshgeom_f64_bits(b.min.y), gshgeom_f64_bits(b.max.x), gshgeom_f64_bits(b.max.y),
        (unsigned)expand, outline_text);
  }
  emit_text(run, run->line, &failed);
  path_records(run, item->resource, &map, &failed);
  GSHSCENE_Result r = style_record(run, item->style, &failed);
  if (r == GSHSCENE_OK && item->paint.kind == GSHSCENE_PAINT_GRADIENT) {
    r = gradient_record(run, item->paint.resource, &failed);
  } else if (r == GSHSCENE_OK && item->paint.kind == GSHSCENE_PAINT_MESH) {
    r = mesh_record(run, item->paint.resource, &failed);
  } else if (r == GSHSCENE_OK && item->paint.kind == GSHSCENE_PAINT_IMAGE) {
    r = image_paint_record(run, item->paint.resource, &failed);
  } else if (r == GSHSCENE_OK && item->paint.kind == GSHSCENE_PAINT_PATTERN) {
    r = pattern_record(run, item->paint.resource, &failed);
  }
  if (r != GSHSCENE_OK) {
    return r;
  }
  if (run->raster) {
    Box box = {b.empty, b.min.x, b.min.y, b.max.x, b.max.y};
    GSHSCENE_Rect zero = {0, 0, 0, 0};
    draw_rect(run, box.empty ? zero : box_pixels(&box), mark_of(chain, count), &failed);
  }
  return failed;
}

/**
 * A placeholder (list.h, PH1): drawn as nothing and recorded as `P class=N reason=N source=N code=N approx=N map=<hash>
 * box=<x0> <y0> <x1> <y1>` (the box under the composed map, in target units; `-` for none, and for a composition the
 * map bounds refuse).  The class and reason are the planning pass's, which wrote the entry (PH3, PH6): a configuration
 * does not decide a placeholder, whatever its caps claim.
 */
static GSHSCENE_Result placeholder_unit(Run * run, const GSHSCENE_Item * item, GSHSCENE_Disposition d, size_t count,
    GSHSCENE_Result failed) {
  GSHGEOM_Map map;
  int composed = !unit_map(run, item, count, &map);
  const GSHSCENE_Placeholder * p = &item->placeholder;
  snprintf(run->line, LINE_BYTES, " P class=%d reason=%d source=%u code=%u approx=%u map=", (int)d.entry_class, (int)d.reason,
      (unsigned)p->source, (unsigned)p->code, (unsigned)p->approximated);
  emit_text(run, run->line, &failed);
  if (composed) {
    snprintf(run->line, LINE_BYTES, "%016" PRIx64, gshgeom_map_hash(&map));
  } else {
    snprintf(run->line, LINE_BYTES, "-");
  }
  emit_text(run, run->line, &failed);
  emit_text(run, " box=", &failed);
  Box model;
  Box box;
  model.empty = !p->has_box;
  model.x0 = p->box[0];
  model.y0 = p->box[1];
  model.x1 = p->box[2];
  model.y1 = p->box[3];
  if (!composed || model.empty || box_map(&map, &model, &box)) {
    emit_text(run, "-\n", &failed);
  } else {
    snprintf(run->line, LINE_BYTES, "%016" PRIx64 " %016" PRIx64 " %016" PRIx64 " %016" PRIx64 "\n",
        gshgeom_f64_bits(box.x0), gshgeom_f64_bits(box.y0), gshgeom_f64_bits(box.x1), gshgeom_f64_bits(box.y1));
    emit_text(run, run->line, &failed);
  }
  return failed;
}


/**
 * A projective item (projective.h, PJ1): recorded as `J res=picture:<hash> window=x0 y0 x1 y1 filter=M,N P=<hash> box=<x0> <y0> <x1>
 * <y1>`, `P` the hash of the nine doubles of the composed homography (PJ2) and the box the bounds of the polygon's image in target
 * units (four 16-digit patterns), `-` for either when the composition is past the maps' bounds.  The picture is not entered: the
 * items of the picture are the texels' own (PJ4) and a sink that draws them records them as it draws.
 */
static GSHSCENE_Result projective_unit(Run * run, const GSHSCENE_Item * item, const size_t * chain, size_t count,
    GSHSCENE_Result failed) {
  const GSHSCENE_Projective * pj = &item->projective;
  double p[9];
  const int composed = gshscene_projective_compose(item, run->maps, count - 1, &run->job->target.map, p) == GSHSCENE_OK;
  hex(run, " J res=picture:", gshscene_resource_hash(item->resource), &failed);
  snprintf(run->line, LINE_BYTES, " window=%d %d %d %d filter=%u,%u P=", (int)pj->window[0], (int)pj->window[1], (int)pj->window[2],
      (int)pj->window[3], (unsigned)pj->magnify, (unsigned)pj->minify);
  emit_text(run, run->line, &failed);
  Box box = {1, 0.0, 0.0, 0.0, 0.0};
  if (composed) {
    GSHGEOM_Hash h;
    gshgeom_hash_init(&h);
    for (int k = 0; k < 9; k++) {
      gshgeom_hash_f64(&h, p[k]);
    }
    snprintf(run->line, LINE_BYTES, "%016" PRIx64, gshgeom_hash_value(&h));
    for (uint32_t i = 0; i < pj->vertex_count; i++) {
      const double x = pj->polygon[2u * i], y = pj->polygon[2u * i + 1u];
      const double w = p[6] * x + p[7] * y + p[8];
      const double dx = (p[0] * x + p[1] * y + p[2]) / w, dy = (p[3] * x + p[4] * y + p[5]) / w;
      if (!(w > 0.0) || dx != dx || dy != dy) {
        box.empty = 1;
        break;
      }
      if (box.empty && i == 0) {
        box.empty = 0;
        box.x0 = box.x1 = dx;
        box.y0 = box.y1 = dy;
      } else {
        box.x0 = dx < box.x0 ? dx : box.x0;
        box.y0 = dy < box.y0 ? dy : box.y0;
        box.x1 = dx > box.x1 ? dx : box.x1;
        box.y1 = dy > box.y1 ? dy : box.y1;
      }
    }
  } else {
    snprintf(run->line, LINE_BYTES, "-");
  }
  emit_text(run, run->line, &failed);
  emit_text(run, " box=", &failed);
  if (box.empty) {
    emit_text(run, "-\n", &failed);
  } else {
    snprintf(run->line, LINE_BYTES, "%016" PRIx64 " %016" PRIx64 " %016" PRIx64 " %016" PRIx64 "\n", gshgeom_f64_bits(box.x0),
        gshgeom_f64_bits(box.y0), gshgeom_f64_bits(box.x1), gshgeom_f64_bits(box.y1));
    emit_text(run, run->line, &failed);
  }
  if (run->raster) {
    const GSHSCENE_Rect zero = {0, 0, 0, 0};
    draw_rect(run, box.empty ? zero : box_pixels(&box), mark_of(chain, count), &failed);
  }
  return failed;
}

/**
 * Go through one unit.  @return 0 to go on; a result to stop with (::GSHSCENE_ERR_REFUSED for a strict refusal while
 * drawing, an I/O error from the stream).
 */
static GSHSCENE_Result unit(Run * run, const GSHSCENE_Item * item, const size_t * chain, size_t count) {
  GSHSCENE_Result failed = GSHSCENE_OK;
  const GSHSCENE_Render_Request * request = &run->job->request;
  int pixel = run->raster != NULL;
  emit_text(run, "U ", &failed);
  emit_chain(run, chain, count, &failed);
  if (gshscene_skip_step(&run->skip, item, count)) {
    snprintf(run->line, LINE_BYTES, " X class=%d reason=%d\n", (int)GSHSCENE_ENTRY_REFUSED, (int)run->skip_reason);
    emit_text(run, run->line, &failed);
    return failed;
  }
  if (instance_maps(run, count)) {
    return GSHSCENE_ERR_INTERNAL; /* the walk's own lists: unreachable */
  }
  GSHSCENE_Disposition d = gshscene_caps_disposition(&run->job->caps, item, run->maps, count - 1, &run->job->target.map,
      &run->job->target_space, gshscene_list_palette(run->job->request.list));
  if (item->kind == GSHSCENE_ITEM_PLACEHOLDER) {
    return placeholder_unit(run, item, d, count, failed); /* PH6: the plan wrote the entry; this is the record */
  }
  if (item->kind == GSHSCENE_ITEM_PROJECTIVE && d.entry_class != GSHSCENE_ENTRY_REFUSED) {
    return projective_unit(run, item, chain, count, failed);
  }
  if (d.entry_class == GSHSCENE_ENTRY_REFUSED) {
    snprintf(run->line, LINE_BYTES, " X class=%d reason=%d\n", (int)d.entry_class, (int)d.reason);
    emit_text(run, run->line, &failed);
    gshscene_skip_begin(&run->skip, item, count);
    run->skip_reason = d.reason;
    return failed;
  }
  switch (item->kind) {
    case GSHSCENE_ITEM_FILL:
    case GSHSCENE_ITEM_CLIP_PUSH: {
      GSHGEOM_Map map;
      Box model;
      Box box;
      int mapped = !unit_map(run, item, count, &map);
      /* S17: a gradient fill that draws nothing (the plan wrote its notice) is gone through and not drawn. */
      GSHSCENE_Reason notice = gshscene_paint_notice(item, run->maps, count - 1, &run->job->target.map);
      if (notice) {
        snprintf(run->line, LINE_BYTES, " X class=%d reason=%d\n", (int)GSHSCENE_ENTRY_NOTICE, (int)notice);
        emit_text(run, run->line, &failed);
        return failed;
      }
      /* A run from a font: its route, decided as the plan decided it; a refused run was reported by the plan. */
      GSHSCENE_Glyph_Run glyphs;
      GSHSCENE_Glyph_Route route;
      int font = gshscene_resource_glyph_run(item->resource, &glyphs) == GSHSCENE_OK &&
          glyphs.source == GSHSCENE_GLYPHS_FROM_FONT;
      memset(&route, 0, sizeof route);
      int routed = font && mapped && gshscene_glyph_route(item->resource, &map, run->job->target.kind, &route) == GSHSCENE_OK;
      if (routed && route.entry_class == GSHSCENE_ENTRY_REFUSED) {
        snprintf(run->line, LINE_BYTES, " X class=%d reason=%d\n", (int)route.entry_class, (int)route.reason);
        emit_text(run, run->line, &failed);
        gshscene_skip_begin(&run->skip, item, count);
        run->skip_reason = (GSHSCENE_Reason)route.reason;
        return failed;
      }
      if (item->kind == GSHSCENE_ITEM_CLIP_PUSH && gshscene_resource_kind(item->resource) == GSHSCENE_RESOURCE_CLIP_UNION) {
        const GSHSCENE_Reason refused = union_refused_part(run, item, count); /* CU24: a font part the plan refused */
        if (refused) {
          snprintf(run->line, LINE_BYTES, " X class=%d reason=%d\n", (int)GSHSCENE_ENTRY_REFUSED, (int)refused);
          emit_text(run, run->line, &failed);
          gshscene_skip_begin(&run->skip, item, count);
          run->skip_reason = refused;
          return failed;
        }
      }
      /* PL4, PL6: the plane has no box, so no extent limit applies to it and nothing is sized from it. */
      int plane = item->kind == GSHSCENE_ITEM_FILL && gshscene_resource_kind(item->resource) == GSHSCENE_RESOURCE_PLANE;
      /* HX15: a hatch fill's box is its region's, outset as a stroke's is (the caps of the trimmed lines reach outside it). */
      int hatched = item->kind == GSHSCENE_ITEM_FILL && item->paint.kind == GSHSCENE_PAINT_HATCH;
      int bad = !mapped || (font && !routed) ||
          (plane ? 0
              : (item->kind == GSHSCENE_ITEM_CLIP_PUSH && gshscene_resource_kind(item->resource) == GSHSCENE_RESOURCE_CLIP_UNION)
                  ? union_device_box(run, item, count, &box)
                  : (resource_box(item->resource, &model) || box_map(&map, &model, &box)));
      if (!bad && hatched) {
        GSHGEOM_Bounds region, hb;
        memset(&region, 0, sizeof region);
        region.empty = model.empty;
        region.min.x = model.x0;
        region.min.y = model.y0;
        region.max.x = model.x1;
        region.max.y = model.y1;
        memset(&hb, 0, sizeof hb);
        bad = gshscene_hatch_bounds(gshscene_hatch_style(item->paint.resource), &region, &map, run->job->target.unit, &hb) != GSHSCENE_OK;
        box.empty = hb.empty;
        box.x0 = hb.min.x;
        box.y0 = hb.min.y;
        box.x1 = hb.max.x;
        box.y1 = hb.max.y;
      }
      double limit = run->sink->config.max_extent;
      if (plane) {
        box.empty = 1;
        box.x0 = box.y0 = box.x1 = box.y1 = 0.0;
        limit = 0.0;
      }
      if (bad || (limit > 0.0 && !box.empty && (box.x1 - box.x0 > limit || box.y1 - box.y0 > limit))) {
        /* The sink's own resource limit, found while drawing (S6). */
        snprintf(run->line, LINE_BYTES, " X class=%d reason=%d\n", (int)GSHSCENE_ENTRY_REFUSED,
            (int)GSHSCENE_REASON_RESOURCE_LIMIT);
        emit_text(run, run->line, &failed);
        GSHSCENE_Result r = gshscene_job_report(run->job, GSHSCENE_ENTRY_REFUSED, GSHSCENE_REASON_RESOURCE_LIMIT, chain, count);
        if (r != GSHSCENE_OK) {
          return r;
        }
        if (request->flags & GSHSCENE_RENDER_STRICT) {
          return stop_here(run, chain, count, failed);
        }
        gshscene_skip_begin(&run->skip, item, count);
        run->skip_reason = GSHSCENE_REASON_RESOURCE_LIMIT;
        return failed;
      }
      snprintf(run->line, LINE_BYTES, " %c res=%s:%016" PRIx64 " map=%016" PRIx64 " rule=%d",
          item->kind == GSHSCENE_ITEM_FILL ? 'F' : 'C', gshscene_resource_kind_string(gshscene_resource_kind(item->resource)),
          gshscene_resource_hash(item->resource), gshgeom_map_hash(&map), (int)item->fill_rule);
      emit_text(run, run->line, &failed);
      emit_antialias(run, item, &failed);
      if (item->kind == GSHSCENE_ITEM_FILL && item->paint.kind == GSHSCENE_PAINT_GRADIENT) {
        snprintf(run->line, LINE_BYTES, " grad=%" PRIu64, dump_id(item->paint.resource));
        emit_text(run, run->line, &failed);
      } else if (item->kind == GSHSCENE_ITEM_FILL && item->paint.kind == GSHSCENE_PAINT_IMAGE) {
        snprintf(run->line, LINE_BYTES, " img=%" PRIu64, dump_id(item->paint.resource));
        emit_text(run, run->line, &failed);
      } else if (item->kind == GSHSCENE_ITEM_FILL && item->paint.kind == GSHSCENE_PAINT_PATTERN) {
        snprintf(run->line, LINE_BYTES, " pat=%" PRIu64, dump_id(item->paint.resource));
        emit_text(run, run->line, &failed);
        copies_record(run, item, count, &box, &failed);
      } else if (hatched) {
        /* HX14: the hatch by handle, its lines and the hash of its pieces at the canonical map, in every configuration. */
        uint64_t hlines = 0;
        uint64_t hhash = 0;
        int hhas = 0;
        int hstopped = 0;
        GSHSCENE_Result hr = hatch_pieces_fields(run, item, &map, &hlines, &hhash, &hhas, chain, count, &hstopped);
        if (hr == GSHSCENE_ERR_LIMIT) {
          return refuse_here(run, item, chain, count, GSHSCENE_REASON_RESOURCE_LIMIT, failed);
        }
        if (hr != GSHSCENE_OK) {
          return hr;
        }
        if (hhas) {
          snprintf(run->line, LINE_BYTES, " hatch=%" PRIu64 " lines=%" PRIu64 " pieces=%016" PRIx64,
              dump_id(item->paint.resource), hlines, hhash);
        } else {
          snprintf(run->line, LINE_BYTES, " hatch=%" PRIu64 " lines=%" PRIu64 " pieces=-", dump_id(item->paint.resource),
              hlines);
        }
        emit_text(run, run->line, &failed);
      }
      if (item->kind == GSHSCENE_ITEM_FILL && item->paint.kind == GSHSCENE_PAINT_MESH) {
        snprintf(run->line, LINE_BYTES, " mesh=%" PRIu64, dump_id(item->paint.resource));
        emit_text(run, run->line, &failed);
      }
      emit_text(run, " box=", &failed);
      if (plane) {
        emit_text(run, "*\n", &failed); /* PL6: unbounded, not empty */
      } else if (box.empty) {
        emit_text(run, "-\n", &failed);
      } else {
        snprintf(run->line, LINE_BYTES, "%016" PRIx64 " %016" PRIx64 " %016" PRIx64 " %016" PRIx64 "\n",
            gshgeom_f64_bits(box.x0), gshgeom_f64_bits(box.y0), gshgeom_f64_bits(box.x1), gshgeom_f64_bits(box.y1));
        emit_text(run, run->line, &failed);
      }
      if (item->kind == GSHSCENE_ITEM_FILL && item->paint.kind == GSHSCENE_PAINT_GRADIENT) {
        GSHSCENE_Result r = gradient_record(run, item->paint.resource, &failed);
        if (r != GSHSCENE_OK) {
          return r;
        }
      } else if (item->kind == GSHSCENE_ITEM_FILL && item->paint.kind == GSHSCENE_PAINT_MESH) {
        GSHSCENE_Result r = mesh_record(run, item->paint.resource, &failed);
        if (r != GSHSCENE_OK) {
          return r;
        }
      } else if (item->kind == GSHSCENE_ITEM_FILL && item->paint.kind == GSHSCENE_PAINT_IMAGE) {
        GSHSCENE_Result r = image_paint_record(run, item->paint.resource, &failed);
        if (r != GSHSCENE_OK) {
          return r;
        }
      } else if (item->kind == GSHSCENE_ITEM_FILL && item->paint.kind == GSHSCENE_PAINT_PATTERN) {
        GSHSCENE_Result r = pattern_record(run, item->paint.resource, &failed);
        if (r != GSHSCENE_OK) {
          return r;
        }
      } else if (hatched) {
        GSHSCENE_Result r = hatch_record(run, item->paint.resource, &failed);
        if (r != GSHSCENE_OK) {
          return r;
        }
      }
      if (item->kind == GSHSCENE_ITEM_CLIP_PUSH && gshscene_resource_kind(item->resource) == GSHSCENE_RESOURCE_CLIP_UNION) {
        GSHSCENE_Result r = union_records(run, item, chain, count, &failed);
        if (r != GSHSCENE_OK) {
          return r;
        }
      }
      path_records(run, item->resource, &map, &failed);
      if (routed) {
        GSHSCENE_Result r = glyph_records(run, item, &map, &route, chain, count, 0, &failed);
        if (r != GSHSCENE_OK) {
          return r;
        }
      }
      GSHSCENE_Rect r = plane ? run->area : (box.empty ? (GSHSCENE_Rect){0, 0, 0, 0} : box_pixels(&box));
      if (item->kind == GSHSCENE_ITEM_FILL) {
        if (pixel) {
          draw_rect(run, r, mark_of(chain, count), &failed);
        }
      } else {
        GSHSCENE_Rect inside = rect_meet(clip_now(run), r);
        GSHSCENE_Rect inside_whole = rect_meet(clip_whole_now(run), r);
        Block * b = &run->blocks[run->block_count++];
        memset(b, 0, sizeof *b);
        b->clip = inside;
        b->clip_whole = inside_whole;
      }
      break;
    }
    case GSHSCENE_ITEM_GROUP_PUSH: {
      if (gshscene_group_pdf_default(item->group.isolation, item->group.knockout, item->group.soft_mask, item->group.filter,
              item->group.filter_mode)) {
        snprintf(run->line, LINE_BYTES, " G opacity=%016" PRIx64 " composite=%u\n", gshgeom_f64_bits(item->group.opacity),
            (unsigned)item->group.composite);
      } else {
        /* T1: a sink whose caps claim PDF's group fields records them (a configuration can claim them). */
        snprintf(run->line, LINE_BYTES, " G opacity=%016" PRIx64 " composite=%u isolation=%u knockout=%u mask=%016" PRIx64 "\n",
            gshgeom_f64_bits(item->group.opacity), (unsigned)item->group.composite, (unsigned)item->group.isolation,
            (unsigned)item->group.knockout, item->group.soft_mask ? gshscene_resource_hash(item->group.soft_mask) : 0);
        if (item->group.soft_mask) {
          /* MK13, MK14: the placement follows the mask's hash, before the line's end. */
          size_t at = strlen(run->line) - 1;
          snprintf(run->line + at, LINE_BYTES - at, " maskmap=%016" PRIx64 "\n", gshgeom_map_hash(&item->group.soft_mask_map));
        }
        if (item->group.filter) {
          /* FL12: the filter's content hash follows the mask and its placement, before the line's end. */
          size_t at = strlen(run->line) - 1;
          snprintf(run->line + at, LINE_BYTES - at, " filter=%016" PRIx64 "\n", gshscene_resource_hash(item->group.filter));
          if (item->group.filter_mode != 0) {
            at = strlen(run->line) - 1; /* D-FL13: a backdrop filter says so after the hash */
            snprintf(run->line + at, LINE_BYTES - at, " fmode=%u\n", (unsigned)item->group.filter_mode);
          }
        }
      }
      emit_text(run, run->line, &failed);
      if (item->group.soft_mask) {
        GSHSCENE_Result mr = mask_record(run, item->group.soft_mask, &failed);
        if (mr != GSHSCENE_OK) {
          return mr;
        }
      }
      GSHSCENE_Rect outer = clip_now(run);
      Block * b = &run->blocks[run->block_count++];
      memset(b, 0, sizeof *b);
      b->group = 1;
      b->outer = outer;
      b->clip = run->area; /* a group does not take the clips around it into its own layer (N9) */
      b->clip_whole = run->whole;
      b->mark = mark_of(chain, count);
      run->groups_open++;
      break;
    }
    case GSHSCENE_ITEM_CLIP_POP:
    case GSHSCENE_ITEM_GROUP_POP: {
      emit_text(run, item->kind == GSHSCENE_ITEM_CLIP_POP ? " c\n" : " g\n", &failed);
      if (run->block_count == 0) {
        return GSHSCENE_ERR_INTERNAL;
      }
      Block b = run->blocks[--run->block_count];
      if (b.group) {
        run->groups_open--;
        if (pixel && b.has_gathered) {
          GSHSCENE_Rect r = rect_meet(b.gathered, b.outer);
          Block * g = innermost_group(run);
          if (!g) {
            stamp(run, r, b.mark, &failed);
          } else if (!rect_empty(r)) {
            g->gathered = g->has_gathered ? rect_join(g->gathered, r) : r;
            g->has_gathered = 1;
          }
        }
      }
      break;
    }
    case GSHSCENE_ITEM_INSTANCE:
      hex(run, " I res=picture:", gshscene_resource_hash(item->resource), &failed);
      emit_text(run, "\n", &failed);
      break;
    case GSHSCENE_ITEM_STROKE:
      return stroke_unit(run, item, chain, count, failed);
    default:
      return GSHSCENE_ERR_INTERNAL;
  }
  return failed;
}

/* --- a run: start, step, finish -------------------------------------------------------- */

static void pending_remove(Dump_Sink * ds, Run * run) {
  GCU_MUTEX_LOCK(ds->lock);
  for (size_t i = 0; i < ds->pending_count; i++) {
    if (ds->pending[i] == run) {
      ds->pending[i] = ds->pending[--ds->pending_count];
      break;
    }
  }
  GCU_MUTEX_UNLOCK(ds->lock);
}

/** Write the last line, hand the result to the contract, release the run. */
static void finish(Run * run, GSHSCENE_Result result) {
  GSHSCENE_Result failed = GSHSCENE_OK;
  snprintf(run->line, LINE_BYTES, "E result=%d processed=%" PRIu64 " done=%" PRIu64 "\n", (int)result,
      (uint64_t)run->processed, (uint64_t)run->done);
  emit_text(run, run->line, &failed);
  if (result == GSHSCENE_OK && failed != GSHSCENE_OK) {
    result = failed;
  }
  Dump_Sink * ds = run->sink;
  GSHSCENE_Job * job = run->job;
  pending_remove(ds, run);
  gshscene_job_set_impl_value(job, run->hash);
  gshscene_job_set_frame_bytes(job, run->bytes);
  gshscene_job_set_impl_state(job, NULL);
  const char * reason = result == GSHSCENE_OK ? NULL
      : result == GSHSCENE_ERR_CANCELLED ? "cancelled between units"
      : result == GSHSCENE_ERR_REFUSED ? "strict: refused while drawing (the sink's resource limit, or a glyph)"
      : result == GSHSCENE_ERR_IO ? "the stream refused a write"
      : "the test sink failed";
  unsigned char * memory = run->memory;
  gshscene_job_complete(job, result, run->stop, run->stop_count, reason);
  gshscene_free(&ds->alloc, memory);
}

/** Go through up to @p limit units (0: all); 1 when the run finished (and is gone). */
static int advance(Run * run, size_t limit) {
  GSHSCENE_Result failed = GSHSCENE_OK;
  if (!run->started) {
    run->started = 1;
    snprintf(run->line, LINE_BYTES, "gshscene.dump-sink %u kind=%u unit=%u units=%" PRIu64 " list=%016" PRIx64 "\n",
        DUMP_FORMAT, (unsigned)run->job->target.kind, (unsigned)run->job->target.unit,
        (uint64_t)run->job->units_total, gshscene_list_hash(run->job->request.list));
    emit_text(run, run->line, &failed);
    if (failed != GSHSCENE_OK) {
      finish(run, failed);
      return 1;
    }
  }
  size_t steps = 0;
  const GSHSCENE_Item * item;
  const size_t * chain;
  size_t count;
  while (limit == 0 || steps < limit) {
    if (!gshscene_expansion_next(&run->walk, &item, &chain, &count)) {
      finish(run, GSHSCENE_OK);
      return 1;
    }
    steps++;
    gshscene_job_work(run->job, 1);
    GSHSCENE_Result r = unit(run, item, chain, count);
    if (r != GSHSCENE_OK) {
      finish(run, r);
      return 1;
    }
    run->processed++;
    if (run->groups_open == 0) {
      run->done = run->processed;
    }
    if (gshscene_job_unit(run->job, run->processed, run->done)) {
      finish(run, GSHSCENE_ERR_CANCELLED);
      return 1;
    }
  }
  return 0;
}

static GSHSCENE_Result op_begin(void * impl, GSHSCENE_Job * job) {
  Dump_Sink * ds = impl;
  const GSHSCENE_Render_Request * request = gshscene_job_request(job);
  size_t levels;
  size_t blocks;
  size_t fills;
  size_t stops;
  size_t strokes;
  size_t need = run_bytes(request->list, stroke_points(&ds->config), &levels, &blocks, &fills, &stops, &strokes);
  unsigned char * memory = NULL;
  unsigned char * base;
  if (request->flags & GSHSCENE_RENDER_CALLER_MEMORY) {
    base = request->workspace; /* the contract layer has checked it holds need bytes */
  } else {
    memory = need == SIZE_MAX ? NULL : gshscene_alloc(&ds->alloc, need);
    if (!memory) {
      return GSHSCENE_ERR_OOM;
    }
    base = memory;
  }
  unsigned char * cursor = (unsigned char *)(((uintptr_t)base + (CARVE_ALIGN - 1)) & ~(uintptr_t)(CARVE_ALIGN - 1));
  Run * run = carve(&cursor, sizeof(Run));
  memset(run, 0, sizeof *run);
  void * walk_memory = carve(&cursor, gshscene_expansion_bytes(request->list));
  run->maps = carve(&cursor, (levels + 1) * sizeof(GSHGEOM_Map)); /* one more than the chain: a pattern's map is its leaf */
  run->blocks = carve(&cursor, blocks * sizeof(Block));
  run->stop = carve(&cursor, levels * sizeof(size_t));
  run->line = carve(&cursor, LINE_BYTES);
  run->gradients = carve(&cursor, fills * sizeof(uint64_t));
  run->stops = carve(&cursor, stops * sizeof(GSHSCENE_Resolved_Stop));
  run->stop_capacity = stops;
  run->styles = carve(&cursor, strokes * sizeof(uint64_t));
  arena_init(&run->glyphs, carve(&cursor, GLYPH_BYTES), GLYPH_BYTES);
  size_t expansion_bytes;
  size_t centerline_bytes;
  stroke_scratch(request->list, stroke_points(&ds->config), &expansion_bytes, &centerline_bytes);
  arena_init(&run->strokes, carve(&cursor, expansion_bytes), expansion_bytes);
  arena_init(&run->centerlines, carve(&cursor, centerline_bytes), centerline_bytes);
  run->sink = ds;
  run->job = job;
  run->memory = memory;
  run->bytes = need;
  run->hash = GSHGEOM_FNV_OFFSET_BASIS;
  if (gshscene_expansion_init(&run->walk, request->list, walk_memory, gshscene_expansion_bytes(request->list)) != GSHSCENE_OK) {
    gshscene_free(&ds->alloc, memory);
    return GSHSCENE_ERR_INTERNAL;
  }
  const GSHSCENE_Target * target = request->target;
  if (target->kind == GSHSCENE_TARGET_RASTER) {
    run->raster = target->surface;
    run->area = target->damage ? rect_meet(target->extent, *target->damage) : target->extent;
    run->whole = target->extent;
    run->out = ds->config.log;
  } else {
    run->out = target->surface;
    run->whole.x0 = run->whole.y0 = -((int64_t)1 << 40);
    run->whole.x1 = run->whole.y1 = (int64_t)1 << 40;
  }
  gshscene_job_set_impl_state(job, run);
  if (ds->config.completion == GSHSCENE_DUMP_SINK_DEFERRED) {
    GCU_MUTEX_LOCK(ds->lock);
    /* The contract's busy table holds at most max_jobs, and so does this one. */
    ds->pending[ds->pending_count++] = run;
    GCU_MUTEX_UNLOCK(ds->lock);
    return GSHSCENE_OK;
  }
  advance(run, 0);
  return GSHSCENE_OK;
}

static GSHSCENE_Result op_wait(void * impl, GSHSCENE_Job * job) {
  (void)impl;
  Run * run = gshscene_job_impl_state(job);
  if (run) {
    advance(run, 0);
  }
  return GSHSCENE_OK;
}

GSHSCENE_Result gshscene_dump_sink_step(GSHSCENE_Sink * sink, size_t * out_running) {
  if (!sink || !gshscene_dump_sink_is(sink)) {
    return GSHSCENE_ERR_INVALID;
  }
  Dump_Sink * ds = sink->impl;
  if (sink->ops.thread_affine && gshscene_thread_token() != sink->creator) {
    return GSHSCENE_ERR_INVALID;
  }
  /* The runs pending now; a run begun by a completion callback during this step waits for the next. */
  GCU_MUTEX_LOCK(ds->lock);
  size_t count = ds->pending_count;
  GCU_MUTEX_UNLOCK(ds->lock);
  size_t i = 0;
  while (i < count) {
    GCU_MUTEX_LOCK(ds->lock);
    Run * run = i < ds->pending_count ? ds->pending[i] : NULL;
    GCU_MUTEX_UNLOCK(ds->lock);
    if (!run) {
      break;
    }
    if (advance(run, ds->config.step_units)) {
      count--; /* it left the array, and the last pending run took its place */
    } else {
      i++;
    }
  }
  if (out_running) {
    GCU_MUTEX_LOCK(ds->lock);
    *out_running = ds->pending_count;
    GCU_MUTEX_UNLOCK(ds->lock);
  }
  return GSHSCENE_OK;
}

static GSHSCENE_Result op_readback(void * impl, const GSHSCENE_Job * job, GIMG_Raster * out) {
  (void)impl;
  const GSHSCENE_Target * target = &job->target;
  const GIMG_Raster * raster = target->surface;
  const unsigned char * src = gimg_raster_pixels_const(raster);
  unsigned char * dst = gimg_raster_pixels(out);
  size_t src_stride = gimg_raster_stride_bytes(raster);
  size_t dst_stride = gimg_raster_stride_bytes(out);
  size_t row = (size_t)(target->extent.x1 - target->extent.x0) * 4u;
  for (int64_t y = target->extent.y0; y < target->extent.y1; y++) {
    memcpy(dst + (size_t)(y - target->extent.y0) * dst_stride, src + (size_t)y * src_stride + (size_t)target->extent.x0 * 4u,
        row);
  }
  return GSHSCENE_OK;
}

/* --- prepare and evict (S9) ---------------------------------------------------------------- */

/** Hold @p resource by id, if not held yet. */
static GSHSCENE_Result cache_hold(Dump_Sink * ds, const GSHSCENE_Resource * resource) {
  uint64_t id = gshscene_resource_id(resource);
  for (size_t i = 0; i < ds->cache_count; i++) {
    if (ds->cache[i].id == id) {
      return GSHSCENE_OK;
    }
  }
  if (ds->cache_count == ds->cache_capacity) {
    size_t want = ds->cache_capacity ? ds->cache_capacity * 2 : 16;
    Cached * grown = ds->alloc.realloc_fn(ds->alloc.ctx, ds->cache, want * sizeof *grown);
    if (!grown) {
      return GSHSCENE_ERR_OOM;
    }
    ds->cache = grown;
    ds->cache_capacity = want;
  }
  ds->cache[ds->cache_count].id = id;
  ds->cache[ds->cache_count].resource = gshscene_resource_retain(resource);
  ds->cache_count++;
  ds->static_bytes += gshscene_resource_bytes(resource);
  return GSHSCENE_OK;
}

/** Hold every resource @p list names, its pictures' and their outlines. */
static GSHSCENE_Result cache_list(Dump_Sink * ds, const GSHSCENE_List * list) {
  size_t count = gshscene_list_count(list);
  for (size_t i = 0; i < count; i++) {
    const GSHSCENE_Item * item = NULL;
    if (gshscene_list_item(list, i, &item) != GSHSCENE_OK) {
      return GSHSCENE_ERR_INTERNAL;
    }
    if (!item->resource) {
      continue;
    }
    GSHSCENE_Result result = cache_hold(ds, item->resource);
    GSHSCENE_Glyph_Run run;
    if (result == GSHSCENE_OK && gshscene_resource_glyph_run(item->resource, &run) == GSHSCENE_OK) {
      for (size_t g = 0; g < run.glyph_count && result == GSHSCENE_OK; g++) {
        if (run.glyphs[g].outline) {
          result = cache_hold(ds, run.glyphs[g].outline);
        }
      }
    }
    if (result == GSHSCENE_OK && item->kind == GSHSCENE_ITEM_INSTANCE) {
      result = cache_list(ds, gshscene_resource_picture(item->resource));
    }
    if (result != GSHSCENE_OK) {
      return result;
    }
  }
  return GSHSCENE_OK;
}

static GSHSCENE_Result op_prepare(void * impl, const GSHSCENE_List * list, const GSHSCENE_Target * target) {
  (void)target;
  Dump_Sink * ds = impl;
  GCU_MUTEX_LOCK(ds->lock);
  GSHSCENE_Result result = cache_list(ds, list);
  GCU_MUTEX_UNLOCK(ds->lock);
  return result;
}

static GSHSCENE_Result op_evict(void * impl, uint64_t id) {
  Dump_Sink * ds = impl;
  const GSHSCENE_Resource * released = NULL;
  GCU_MUTEX_LOCK(ds->lock);
  for (size_t i = 0; i < ds->cache_count; i++) {
    if (ds->cache[i].id == id) {
      released = ds->cache[i].resource;
      ds->static_bytes -= gshscene_resource_bytes(released);
      ds->cache[i] = ds->cache[--ds->cache_count];
      break;
    }
  }
  GCU_MUTEX_UNLOCK(ds->lock);
  gshscene_resource_release(released);
  return GSHSCENE_OK;
}

static uint64_t op_static_bytes(void * impl) {
  Dump_Sink * ds = impl;
  GCU_MUTEX_LOCK(ds->lock);
  uint64_t bytes = ds->static_bytes;
  GCU_MUTEX_UNLOCK(ds->lock);
  return bytes;
}

static void op_destroy(void * impl) {
  Dump_Sink * ds = impl;
  for (size_t i = 0; i < ds->cache_count; i++) {
    gshscene_resource_release(ds->cache[i].resource);
  }
  GSHSCENE_Allocator alloc = ds->alloc;
  GCU_MUTEX_DESTROY(ds->lock);
  gshscene_free(&alloc, ds->cache);
  gshscene_free(&alloc, ds->pending);
  gshscene_free(&alloc, ds);
}

/* --- making one ------------------------------------------------------------------------------- */

int gshscene_dump_sink_is(const GSHSCENE_Sink * sink) {
  return sink && sink->ops.caps == op_caps;
}

GSHSCENE_Result gshscene_dump_sink_create(const GSHSCENE_Allocator * alloc, const GSHSCENE_Limits * limits,
    const GSHSCENE_Dump_Sink_Config * config, GSHSCENE_Sink ** out) {
  if (!out) {
    return GSHSCENE_ERR_INVALID;
  }
  GSHSCENE_Dump_Sink_Config c;
  if (config) {
    c = *config;
  } else {
    gshscene_dump_sink_config_default(&c);
  }
  uint32_t affine = c.raster_caps.flags & GSHSCENE_CAP_THREAD_AFFINE;
  int can_block = (c.raster_caps.flags & GSHSCENE_CAP_CAN_BLOCK) != 0;
  for (size_t i = 0; i < sizeof c._reserved; i++) {
    if (c._reserved[i]) {
      return GSHSCENE_ERR_INVALID;
    }
  }
  if (c.records & ~(uint32_t)GSHSCENE_DUMP_RECORDS_ALL) {
    return GSHSCENE_ERR_INVALID;
  }
  if (!caps_valid(&c.raster_caps) || !caps_valid(&c.stream_caps) ||
      affine != (c.stream_caps.flags & GSHSCENE_CAP_THREAD_AFFINE) ||
      can_block != ((c.stream_caps.flags & GSHSCENE_CAP_CAN_BLOCK) != 0) ||
      (c.targets & ~((UINT32_C(1) << GSHSCENE_TARGET_RASTER) | (UINT32_C(1) << GSHSCENE_TARGET_STREAM))) ||
      c.completion >= GSHSCENE_DUMP_SINK_COMPLETION_COUNT || !(c.max_extent >= 0.0) || !gshscene_finite(c.max_extent) ||
      (c.completion == GSHSCENE_DUMP_SINK_INLINE && !can_block) || (c.log && !c.log->write) ||
      gshscene_sat_mul(stroke_points(&c), STROKE_BYTES_PER_POINT) == SIZE_MAX) {
    return GSHSCENE_ERR_INVALID;
  }
  if (!alloc) {
    alloc = gshscene_allocator_default();
  }
  size_t max_jobs = limits && limits->max_jobs ? limits->max_jobs : GSHSCENE_LIMITS_DEFAULT_MAX_JOBS;
  Dump_Sink * ds = gshscene_calloc(alloc, 1, sizeof *ds);
  if (!ds) {
    return GSHSCENE_ERR_OOM;
  }
  ds->alloc = *alloc;
  ds->config = c;
  ds->pending = max_jobs > SIZE_MAX / sizeof(Run *) ? NULL : gshscene_calloc(alloc, max_jobs, sizeof(Run *));
  if (!ds->pending) {
    gshscene_free(alloc, ds);
    return GSHSCENE_ERR_OOM;
  }
  if (GCU_MUTEX_CREATE(ds->lock) != 0) {
    gshscene_free(alloc, ds->pending);
    gshscene_free(alloc, ds);
    return GSHSCENE_ERR_OOM;
  }
  GSHSCENE_Sink_Ops ops = {0};
  ops.name = "dump";
  ops.thread_affine = affine != 0;
  ops.caps = op_caps;
  ops.workspace_bytes = op_workspace_bytes;
  ops.begin = op_begin;
  ops.wait = op_wait;
  ops.readback = op_readback;
  ops.prepare = op_prepare;
  ops.evict = op_evict;
  ops.static_bytes = op_static_bytes;
  ops.destroy = op_destroy;
  GSHSCENE_Result result = gshscene_sink_create(alloc, limits, &ops, ds, &ds->sink);
  if (result != GSHSCENE_OK) {
    op_destroy(ds);
    return result;
  }
  *out = ds->sink;
  return GSHSCENE_OK;
}

GSHSCENE_Result gshscene_dump_sink_output_hash(const GSHSCENE_Job * job, uint64_t * out) {
  if (!job || !out || !gshscene_dump_sink_is(job->sink)) {
    return GSHSCENE_ERR_INVALID;
  }
  GSHSCENE_Job_Status status;
  if (gshscene_job_poll(job, &status) != GSHSCENE_OK || status.state != GSHSCENE_JOB_DONE) {
    return GSHSCENE_ERR_INVALID;
  }
  *out = gshscene_job_impl_value(job);
  return GSHSCENE_OK;
}
