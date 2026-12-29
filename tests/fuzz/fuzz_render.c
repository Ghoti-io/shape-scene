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
 * The render request driven by bytes, through the test sink (story 13a, CAP-15,
 * AD-19): one entry point for libFuzzer and for the replay gate.
 *
 * Seven header bytes choose the test sink's caps (what it refuses, whether it
 * clips with antialiasing and blends in stated spaces, whether it can block,
 * when it can cancel, whether it takes caller memory, its affinity), the request
 * (strict, caller memory and the workspace's size against the need, a raster or
 * a stream target, the conflation flag, a damage, an extent), where the token is
 * set, the sink's extent limit and the report's cap, the write of the stream and
 * the allocation that fail, and how many units a deferred step goes through.  The
 * rest builds up to three pictures and a list (fills of paths, of glyph runs from
 * a face and from outlines, foreground fills, gradient fills of every kind, two
 * of them degenerate and one with a missing palette stop, some under a map that
 * is not invertible, clips, groups with every operator, blend space and
 * ordering, instances), always balanced and closed.  Since color-paint story
 * P2 a gradient fill's gradient may instead be built from the input: every kind,
 * extend, interpolation space and flag, no stops to four (unsorted, equal
 * offsets, foreground and palette stops), a gradient map that turns or is flat,
 * and values at and past G14's bounds (refused at intern: the fill is then not
 * recorded).  N1 (Corey, 2026-10-21): a fill whose `c` byte has its two high
 * bits set takes a color at `2^16` or one step past it, in a gamma-10 or gamma-0.1
 * space (past it is refused, `ERR_LIMIT`, and not recorded); a group whose `a % 4`
 * is 3 and `c` has its high bit blends in gamma 0.1; a built gradient's solid stop
 * of the top color byte is `2^16` in gamma 10 when the gradient interpolates in
 * linear sRGB; and every built gradient is resolved and its stops checked finite
 * and within the saturation.  The step byte's high bits
 * take radial gradients, every gradient, or stated interpolation spaces away
 * from the sink's caps (S17).  After the
 * render the contract's invariants are checked, and a violation is an `abort`:
 *
 * - the result is one the contract allows for the request, and the report's
 *   summary says the same; its entries are in the stated order and its counts
 *   agree with them; the cap is a limit, never a silent truncation;
 * - units done never exceed units processed, nor those the total; the work
 *   between two checks is within the declared bound; a cancel at unit k stops
 *   after exactly k units on a between-units sink;
 * - strict with a refusal found by the plan, the conflation flag, a refused or
 *   too small workspace and a cancel before the start leave the target as it was;
 *   a raster's pixels outside the damage and the extent are never touched;
 * - nothing leaks: the sink and the report take every byte from a counting
 *   allocator (which also fails the chosen call), and it says nothing is live at
 *   the end.
 *
 * Masks-images-patterns story M1: a group whose `c` byte has bits 4 to 6 set takes a mask whose mode, coefficient set, luminance
 * and render space, backdrop, transfer (identity, exponential, table, stitching), acting-on and placement come from the
 * group's own bytes, over a picture of the list (which may itself hold masked groups); the stroke byte's high nibble takes mask
 * features, or the flag itself, away from the sink's caps (MK9, MK14).  After the render a mask feature is refused only by caps
 * that lack it and its entry names exactly the bits missing, an entry inside a mask's picture carries the chain `[group, item]`,
 * and, where nothing is made to fail, a second render of the same request on the same sink writes the same pixels and the same
 * report (planning is a function of the list and the caps).
 *
 * The replay fails if the corpus never reaches an outcome (each result, an
 * approximation, a tie, a deferred completion, a before-submit sink running past
 * its token): tools/gen-render-corpus.py writes it.
 */

#include <ghoti.io/shape-scene/shape-scene.h>

#include "../glyph_test_provider.h"

#include <ghoti.io/image/raster.h>
#include <ghoti.io/shape-geometry/shape-geometry.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond) \
  do { \
    if (!(cond)) { \
      fprintf(stderr, "fuzz_render: invariant failed: %s (line %d)\n", #cond, __LINE__); \
      abort(); \
    } \
  } while (0)

/* --- the outcomes the corpus must reach ----------------------------------------------------------- */

enum {
  OUT_OK = 0, OUT_STRICT_PLANNED, OUT_STRICT_DRAWING, OUT_CANCEL_START, OUT_CANCEL_MID, OUT_SUBMITTED_PAST_CANCEL,
  OUT_LIMIT_WORKSPACE, OUT_LIMIT_REPORT, OUT_IO, OUT_OOM, OUT_SEAMLESS, OUT_CALLER_MEMORY_REFUSED, OUT_APPROXIMATED,
  OUT_TIES, OUT_DEFERRED, OUT_INVALID, OUT_UNSUPPORTED, OUT_GRADIENT_DRAWN, OUT_GRADIENT_REFUSED, OUT_NOTICE,
  OUT_GRADIENT_BUILT, OUT_GRADIENT_LIMIT, OUT_COLOR_LIMIT, OUT_COLOR_AT_BOUND, OUT_STOP_SATURATED, OUT_BLEND_RECORDED,
  OUT_BLEND_REFUSED, OUT_PDF_REFUSED, OUT_PDF_RECORDED, OUT_STROKE_DRAWN, OUT_STROKE_EXPANDED, OUT_STROKE_REFUSED,
  OUT_STROKE_NOTICE, OUT_STROKE_KIND_REFUSED, OUT_PLACEHOLDER_REFUSED, OUT_PLACEHOLDER_APPROXIMATED,
  OUT_MASK_RECORDED, OUT_MASK_FEATURE, OUT_MASK_PICTURE_ENTRY, OUT_MASK_REPLAYED, OUT_COUNT
};

static const char * const outcome_names[OUT_COUNT] = {"ok", "strict, refused by the plan", "strict, refused while drawing",
    "cancelled before the start", "cancelled between units", "a before-submit sink completing past its token",
    "a workspace too small", "the report's cap", "a failed write", "a failed allocation", "the conflation flag",
    "caller memory refused", "an approximation", "a tie", "a deferred completion", "an invalid request",
    "an unsupported target", "a gradient resolved by the test sink", "a gradient kind refused",
    "a notice (a gradient that draws nothing)", "a gradient built from the input",
    "a gradient past G14's bounds refused", "a fill's color past N1's bound refused",
    "a fill's color at N1's bound recorded", "a stop resolved to N1's saturation", "a blend-mode group recorded",
    "a blend mode refused by the caps", "a group of PDF's fields refused (S19)", "a group of PDF's fields recorded",
    "a stroke recorded (S20)", "a stroke recorded with features to expand", "a stroke refused for its style",
    "a stroke that draws nothing (SK8)", "a stroke refused by caps without the kind",
    "a placeholder reported refused (PH3)", "a placeholder reported approximated (PH3)",
    "a group with a mask recorded (MK14)", "a mask refused for a feature the caps lack (MK9)",
    "an entry inside a mask's picture (MK9)", "a second render with the same pixels and the same report"};

static unsigned long outcomes[OUT_COUNT];

int gshscene_fuzz_unreached(void);

int gshscene_fuzz_unreached(void) {
  int missing = 0;
  for (int i = 0; i < OUT_COUNT; i++) {
    if (outcomes[i] == 0) {
      fprintf(stderr, "fuzz_render: the corpus never reached: %s\n", outcome_names[i]);
      missing++;
    }
  }
  return missing;
}

/* --- a counting allocator that can fail one call -------------------------------------------------- */

typedef struct Counter {
  long live;
  long calls;
  long fail_at; /* -1 never */
} Counter;

static int fails(Counter * c) {
  return c->fail_at >= 0 && c->calls++ == c->fail_at;
}

static void * c_malloc(void * ctx, size_t n) {
  Counter * c = ctx;
  if (fails(c)) {
    return NULL;
  }
  void * p = malloc(n ? n : 1);
  if (p) {
    c->live++;
  }
  return p;
}

static void * c_calloc(void * ctx, size_t k, size_t n) {
  Counter * c = ctx;
  if (fails(c)) {
    return NULL;
  }
  void * p = calloc(k ? k : 1, n ? n : 1);
  if (p) {
    c->live++;
  }
  return p;
}

static void * c_realloc(void * ctx, void * old, size_t n) {
  Counter * c = ctx;
  if (fails(c)) {
    return NULL;
  }
  void * p = realloc(old, n ? n : 1);
  if (p && !old) {
    c->live++;
  }
  return p;
}

static void c_free(void * ctx, void * p) {
  if (p) {
    ((Counter *)ctx)->live--;
  }
  free(p);
}

/* --- the input ---------------------------------------------------------------------------------------- */

typedef struct Input {
  const uint8_t * data;
  size_t size;
  size_t at;
} Input;

static uint8_t next(Input * in) {
  return in->at < in->size ? in->data[in->at++] : 0;
}

/* --- the stream target ---------------------------------------------------------------------------------- */

/* S20: the stroke features the sink in this run may be asked to expand (none without GSHSCENE_CAP_STROKE_EXPAND). */
static uint32_t expandable;

typedef struct Stream {
  long writes;
  long fail_at; /* -1 never */
  uint64_t hash;
} Stream;

static GSHSCENE_Result stream_write(void * ctx, const void * bytes, size_t count) {
  Stream * s = ctx;
  if (s->fail_at >= 0 && s->writes == s->fail_at) {
    s->writes++;
    return GSHSCENE_ERR_IO;
  }
  s->writes++;
  const unsigned char * b = bytes;
  /* The test sink writes a gradient's record in one write, once per gradient per render (S17). */
  outcomes[OUT_GRADIENT_DRAWN] += count > 2 && b[0] == 'R' && b[1] == ' ';
  /* B1 and T1: a group record names its composite, and PDF's fields when a configuration claims them.  Both are
   * looked for in the whole write: the fields follow the composite, so stopping at a blend mode missed them. */
  int pdf_fields = 0;
  int blend_mode = 0;
  for (size_t i = 0; i + 13 <= count; i++) {
    pdf_fields = pdf_fields || memcmp(b + i, " isolation=", 11) == 0;
    blend_mode = blend_mode || (memcmp(b + i, " composite=", 11) == 0 && b[i + 11] >= '1' && b[i + 11] <= '2' &&
                                   b[i + 12] >= '0' && b[i + 12] <= '9' && (b[i + 11] == '2' || b[i + 12] >= '3'));
  }
  outcomes[OUT_PDF_RECORDED] += pdf_fields;
  outcomes[OUT_BLEND_RECORDED] += blend_mode; /* 13 to 29: a blend mode */
  /* S20: a stroke's record; the features it names to expand are ones the caps lack, and only a sink that expands has
   * any (the plan refuses the stroke otherwise). */
  outcomes[OUT_STROKE_DRAWN] += count > 7 && memcmp(b, " K res=", 7) == 0;
  for (size_t i = 0; i + 8 <= count; i++) {
    if (memcmp(b + i, " expand=", 8) == 0) {
      unsigned long features = strtoul((const char *)b + i + 8, NULL, 10);
      CHECK((features & ~(unsigned long)expandable) == 0);
      outcomes[OUT_STROKE_EXPANDED] += features != 0;
      break;
    }
  }
  for (size_t i = 0; i < count; i++) {
    s->hash = (s->hash ^ b[i]) * UINT64_C(0x100000001b3);
  }
  return GSHSCENE_OK;
}

/* --- the progress callback: set the token at unit k --------------------------------------------------------- */

typedef struct Progress {
  GSHSCENE_Cancel * cancel;
  size_t at; /* 0: never */
  size_t last;
} Progress;

static void on_progress(void * ctx, const GSHSCENE_Job * job, size_t units) {
  (void)job;
  Progress * p = ctx;
  CHECK(units == p->last + 1); /* one call per unit, in order */
  p->last = units;
  if (units == p->at) {
    gshscene_cancel_set(p->cancel);
  }
}

static int completions;

static void on_complete(void * ctx, GSHSCENE_Job * job, GSHSCENE_Result result) {
  (void)ctx;
  (void)job;
  (void)result;
  completions++;
}

/* --- building the scene ---------------------------------------------------------------------------------- */

#define MAX_HELD 256
#define PICTURES 3
#define OPS_MAX 160
#define SIDE 48

typedef struct Scene {
  GSHSCENE_Store * store;
  const GSHSCENE_Resource * held[MAX_HELD];
  size_t held_count;
  const GSHSCENE_Resource * pictures[PICTURES];
  size_t picture_count;
  const GSHSCENE_Resource * gradients[6]; /* made on first use (S17) */
  const GSHSCENE_Resource * styles[8];    /* made on first use (SK1) */
} Scene;

static const GSHSCENE_Resource * keep(Scene * s, const GSHSCENE_Resource * r) {
  if (r && s->held_count < MAX_HELD) {
    s->held[s->held_count++] = r;
    return r;
  }
  gshscene_resource_release(r);
  return NULL;
}

static const GSHSCENE_Resource * square(Scene * s, double x, double y, double size) {
  GSHGEOM_Path * p = NULL;
  if (gshgeom_path_create(NULL, NULL, 2, &p) != GSHGEOM_OK) {
    return NULL;
  }
  gshgeom_path_move_to(p, (GSHGEOM_Point){x, y, 0});
  gshgeom_path_line_to(p, (GSHGEOM_Point){x + size, y, 0});
  gshgeom_path_quadratic_to(p, (GSHGEOM_Point){x + size + 1, y + size / 2, 0}, (GSHGEOM_Point){x + size, y + size, 0});
  gshgeom_path_line_to(p, (GSHGEOM_Point){x, y + size, 0});
  gshgeom_path_close(p);
  const GSHSCENE_Resource * r = NULL;
  gshscene_store_intern_path(s->store, p, &r);
  gshgeom_path_destroy(p);
  return keep(s, r);
}

/**
 * A shape for a fill or a clip: the square above, a tagged rectangle, ellipse or rounded rectangle (primitive.h), or the same
 * ellipse as an untagged path of arcs.  The tag changes no coverage, so the renders below must be as good for these as for the square.
 */
static const GSHSCENE_Resource * shape(Scene * s, double x, double y, double size, unsigned pick) {
  GSHSCENE_Primitive p;
  memset(&p, 0, sizeof p);
  const GSHGEOM_Corner corners[4] = {{size / 4, size / 4}, {size / 2, size / 4}, {size / 8, size / 8}, {0, 0}};
  switch (pick % 6) {
    case 1:
    case 2:
      p.kind = GSHSCENE_PRIMITIVE_RECT;
      p.flip_x = (pick >> 3) & 1;
      p.flip_y = (pick >> 4) & 1;
      p.x = x;
      p.y = y;
      p.w = size;
      p.h = size / 2;
      break;
    case 3:
      p.kind = GSHSCENE_PRIMITIVE_ELLIPSE;
      p.flip_x = (pick >> 3) & 1;
      p.flip_y = (pick >> 4) & 1;
      p.cx = x + size;
      p.cy = y + size;
      p.rx = size;
      p.ry = size / 2 + 0.5;
      break;
    case 4:
      p.kind = GSHSCENE_PRIMITIVE_ROUNDED_RECT;
      p.x = x;
      p.y = y;
      p.w = size + 1;
      p.h = size + 1;
      for (int i = 0; i < 4; i++) {
        p.r[i] = corners[i];
      }
      break;
    case 5: {
      GSHGEOM_Path * path = NULL;
      if (gshgeom_path_create(NULL, NULL, 2, &path) != GSHGEOM_OK) {
        return NULL;
      }
      gshgeom_path_add_ellipse(path, x + size, y + size, size, size, 0, 0);
      const GSHSCENE_Resource * r = NULL;
      gshscene_store_intern_path(s->store, path, &r);
      gshgeom_path_destroy(path);
      return keep(s, r);
    }
    default:
      return square(s, x, y, size);
  }
  const GSHSCENE_Resource * r = NULL;
  gshscene_store_intern_primitive(s->store, &p, &r);
  return keep(s, r);
}

/**
 * The faces a run from a font names (story 14a): unbound, or bound to one of two test providers (a 2048-unit face
 * with a program, a 1000-unit one without), with the fast tier or without it, at one of three instances.  The
 * providers live for the process; their counters are not read.
 */
static GSHSCENE_Test_Provider provider_program = {2048u, GSHSCENE_FACE_HINTING, 0, 0, 0, {0}, {0}, {0}, {0}, {0}, {0}, {0}};
static GSHSCENE_Test_Provider provider_plain = {1000u, 0, 0, 0, 0, {0}, {0}, {0}, {0}, {0}, {0}, {0}};

static const GSHSCENE_Resource * face_from(Scene * s, uint8_t a) {
  int16_t coord = (int16_t)((a % 3) * 4096);
  GSHSCENE_Face_Desc desc;
  memset(&desc, 0, sizeof desc);
  desc.font_key = 0x77u + (a & 3u);
  desc.coord_count = 1;
  desc.coords = &coord;
  switch (a & 3u) {
    case 0:
      break; /* unbound */
    case 1:
      desc.provider = gshscene_tp_ops(1);
      desc.ctx = &provider_program;
      break;
    case 2:
      desc.provider = gshscene_tp_ops(0);
      desc.ctx = &provider_program;
      break;
    default:
      desc.provider = gshscene_tp_ops(1);
      desc.ctx = &provider_plain;
      break;
  }
  const GSHSCENE_Resource * face = NULL;
  gshscene_store_intern_face(s->store, &desc, &face);
  return keep(s, face);
}

static const GSHSCENE_Resource * run_from(Scene * s, int font, uint8_t a) {
  GSHSCENE_Glyph glyphs[2];
  memset(glyphs, 0, sizeof glyphs);
  GSHSCENE_Glyph_Run run;
  memset(&run, 0, sizeof run);
  glyphs[0].x = (double)(a % 20);
  glyphs[0].y = (double)(a % 30);
  glyphs[1].x = glyphs[0].x + 5;
  glyphs[1].y = glyphs[0].y;
  run.glyph_count = 2;
  run.glyphs = glyphs;
  if (font) {
    run.source = GSHSCENE_GLYPHS_FROM_FONT;
    run.face = face_from(s, a);
    if (!run.face) {
      return NULL;
    }
    run.size = 1.0 + (a % 7);
    run.hint_mode = (uint32_t)((a / 4u) % 3u);
    glyphs[0].id = (uint32_t)(a % 9u);
    glyphs[1].id = (uint32_t)((a / 9u) % 9u);
  } else {
    run.source = GSHSCENE_GLYPHS_FROM_OUTLINES;
    glyphs[0].outline = square(s, 0, 0, 2 + a % 5);
    glyphs[1].outline = square(s, 1, 1, 3);
    if (!glyphs[0].outline || !glyphs[1].outline) {
      return NULL;
    }
  }
  const GSHSCENE_Resource * r = NULL;
  gshscene_store_intern_glyph_run(s->store, &run, &r);
  return keep(s, r);
}

/**
 * One of eight stroke styles (strokes story S1, SK1): SK1's defaults; width 0 (SK8, a notice); a device hairline with
 * round joins and caps; an odd dash array (SK3 doubles it) with bevel joins and square caps; a miter-clip join; an
 * arcs join with dashes across subpaths; inside alignment with round joins, square caps and degenerate subpaths
 * omitted; and outside alignment by even-odd at SK2's smallest width.
 */
static const GSHSCENE_Resource * style_from(Scene * s, unsigned k) {
  k %= 8;
  if (s->styles[k]) {
    return s->styles[k];
  }
  static const double odd[3] = {3.0, 1.0, 2.0};
  static const double even[2] = {2.0, 2.0};
  GSHSCENE_Stroke_Style st;
  gshscene_stroke_style_init(&st);
  switch (k) {
    case 1:
      st.width = 0.0;
      break;
    case 2:
      st.width_space = GSHSCENE_STROKE_WIDTH_DEVICE;
      st.join = GSHSCENE_STROKE_JOIN_ROUND;
      st.cap = GSHSCENE_STROKE_CAP_ROUND;
      break;
    case 3:
      st.width = 2.0;
      st.join = GSHSCENE_STROKE_JOIN_BEVEL;
      st.cap = GSHSCENE_STROKE_CAP_SQUARE;
      st.dash_count = 3;
      st.dashes = odd;
      st.dash_offset = 1.0;
      break;
    case 4:
      st.width = 3.0;
      st.join = GSHSCENE_STROKE_JOIN_MITER_CLIP;
      st.miter_limit = 2.0;
      break;
    case 5:
      st.width = 1.5;
      st.join = GSHSCENE_STROKE_JOIN_ARCS;
      st.cap = GSHSCENE_STROKE_CAP_ROUND;
      st.dash_count = 2;
      st.dashes = even;
      st.dash_scope = GSHSCENE_STROKE_DASH_PATH;
      break;
    case 6:
      st.width = 4.0;
      st.join = GSHSCENE_STROKE_JOIN_ROUND;
      st.cap = GSHSCENE_STROKE_CAP_SQUARE;
      st.degenerate = GSHSCENE_STROKE_DEGENERATE_OMIT;
      st.alignment = GSHSCENE_STROKE_ALIGN_INSIDE;
      break;
    case 7:
      st.width = GSHSCENE_STROKE_VALUE_MIN;
      st.alignment = GSHSCENE_STROKE_ALIGN_OUTSIDE;
      st.alignment_rule = GSHGEOM_FILL_EVEN_ODD;
      break;
    default:
      break;
  }
  const GSHSCENE_Resource * r = NULL;
  GSHSCENE_Result result = gshscene_store_intern_stroke_style(s->store, &st, &r);
  CHECK(result == GSHSCENE_OK || result == GSHSCENE_ERR_OOM);
  s->styles[k] = keep(s, r);
  return s->styles[k];
}

/** Build a list from the ops; balanced and closed; NULL when the input built nothing usable. */
/**
 * One of six gradients (color-paint story P1, S17): a linear, a radial cone and a sweep that draw; a linear with
 * p0 = p1 and a sweep with a0 = a1 under repeat, which draw nothing (G10); and a linear with a stop of palette entry
 * 2, which the list's two-entry palette does not have.
 */
static const GSHSCENE_Resource * gradient_from(Scene * s, unsigned k) {
  k %= 6;
  if (s->gradients[k]) {
    return s->gradients[k];
  }
  GSHSCENE_Gradient_Stop stops[2];
  memset(stops, 0, sizeof stops);
  stops[0].color.kind = GSHSCENE_PAINT_FOREGROUND;
  stops[0].color.rgba[3] = 1.0;
  stops[1].offset = 1.0;
  stops[1].color.kind = GSHSCENE_PAINT_SOLID;
  stops[1].color.rgba[2] = 1.0;
  stops[1].color.rgba[3] = 0.5;
  GSHSCENE_Gradient g;
  memset(&g, 0, sizeof g);
  gshgeom_map_identity(2, &g.map);
  g.stop_count = 2;
  g.stops = stops;
  g.kind = k == 1 ? GSHSCENE_GRADIENT_RADIAL : (k == 2 || k == 4) ? GSHSCENE_GRADIENT_SWEEP : GSHSCENE_GRADIENT_LINEAR;
  g.p1[0] = k == 3 ? 0.0 : 20.0;
  if (k == 1) {
    g.c0[0] = 4;
    g.r0 = 2;
    g.c1[0] = 30;
    g.r1 = 8;
  }
  if (k == 2 || k == 4) {
    g.center[0] = g.center[1] = 24;
    g.angle_unit = GSHGEOM_ANGLE_TURNS;
    g.a1 = k == 2 ? 1.0 : 0.0;
    g.extend_start = g.extend_end = k == 4 ? GSHSCENE_EXTEND_REPEAT : GSHSCENE_EXTEND_PAD;
  }
  if (k == 5) {
    stops[0].color.kind = GSHSCENE_PAINT_PALETTE;
    stops[0].color.entry = 2;
    g.space.primaries = GCOL_PRIMARIES_SRGB;
    g.space.transfer = GCOL_TRANSFER_LINEAR;
    stops[1].color.space = g.space;
  }
  const GSHSCENE_Resource * r = NULL;
  if (gshscene_store_intern_gradient(s->store, &g, &r) != GSHSCENE_OK) {
    return NULL;
  }
  s->gradients[k] = keep(s, r);
  return s->gradients[k];
}

/**
 * A gradient built from the input (story P2), or NULL where the store refuses it.  A value past G14's bounds is never
 * interned.
 */
static const GSHSCENE_Resource * gradient_built(Scene * s, Input * in) {
  static const double edge[4] = {0x1p64, 0x1.0000000000001p64, 0x1p-64, 0x1.fffffffffffffp-65};
  int beyond = 0;
  double v[6];
  for (int i = 0; i < 6; i++) {
    uint8_t b = next(in);
    if (b >= 252) {
      v[i] = edge[b - 252];
      beyond |= b == 253 || b == 255;
    } else {
      v[i] = (double)((int)(b % 64) - 16) / (b & 64 ? 2.0 : 1.0);
    }
  }
  GSHSCENE_Gradient g;
  memset(&g, 0, sizeof g);
  uint8_t k = next(in);
  g.kind = 1u + k % 3u;
  if (g.kind == GSHSCENE_GRADIENT_LINEAR) {
    g.p0[0] = v[0], g.p0[1] = v[1], g.p1[0] = v[2], g.p1[1] = v[3];
    if (k & 4) {
      g.d[0] = v[4], g.d[1] = v[5];
    }
  } else if (g.kind == GSHSCENE_GRADIENT_RADIAL) {
    g.c0[0] = v[0], g.c0[1] = v[1], g.r0 = v[2], g.c1[0] = v[3], g.c1[1] = v[4], g.r1 = v[5];
  } else {
    g.center[0] = v[0], g.center[1] = v[1], g.a0 = v[2], g.a1 = v[3];
    g.angle_unit = (k >> 3) % GSHGEOM_ANGLE_UNIT_COUNT;
  }
  uint8_t f = next(in);
  g.extend_start = f & 0x40 ? (uint32_t)GSHSCENE_EXTEND_NONE : (uint32_t)(f % 3);
  g.extend_end = f & 0x80 ? (uint32_t)GSHSCENE_EXTEND_NONE : (uint32_t)(f % 3);
  g.premultiplied = (f >> 2) & 1u;
  if (f & 8) {
    g.space.primaries = GCOL_PRIMARIES_SRGB;
    g.space.transfer = GCOL_TRANSFER_LINEAR;
  }
  const double flat[4] = {1.0, 2.0, 2.0, 4.0};
  const double turn[4] = {0.6, -0.8, 0.8, 0.6};
  const double t[2] = {(double)(f >> 4), 0.0};
  if (gshgeom_map_from_matrix(2, (f & 0x30) == 0x30 ? flat : turn, t, &g.map) != GSHGEOM_OK || (f & 0x30) == 0) {
    gshgeom_map_identity(2, &g.map);
  }
  GSHSCENE_Gradient_Stop stops[4];
  memset(stops, 0, sizeof stops);
  size_t n = next(in) % 5;
  for (size_t i = 0; i < n; i++) {
    uint8_t o = next(in);
    stops[i].offset = o >= 252 ? edge[o - 252] : (double)(o % 9) / 8.0;
    beyond |= o == 253 || o == 255;
    uint8_t c = next(in);
    stops[i].color.rgba[3] = (double)(c % 5) / 4.0;
    if (c % 6 == 4) {
      stops[i].color.kind = GSHSCENE_PAINT_FOREGROUND;
    } else if (c % 6 == 5) {
      stops[i].color.kind = GSHSCENE_PAINT_PALETTE;
      stops[i].color.entry = (c >> 3) % 3; /* entry 2 is missing from the two-entry palette */
    } else {
      stops[i].color.kind = GSHSCENE_PAINT_SOLID;
      stops[i].color.rgba[0] = (double)(c >> 4) / 15.0;
      stops[i].color.space = g.space; /* the target's only in a target-space gradient (G3) */
      if ((c >> 4) == 15 && (f & 8)) {
        /* N1: at the bound in gamma 10, so that the resolve into linear sRGB decodes to 2^160 and saturates. */
        stops[i].color.rgba[0] = 0x1p16;
        stops[i].color.space.primaries = GCOL_PRIMARIES_SRGB;
        stops[i].color.space.transfer = GCOL_TRANSFER_GAMMA;
        stops[i].color.space.gamma = 10.0;
      }
    }
  }
  g.stop_count = n;
  g.stops = n ? stops : NULL;
  /* G14's bound, from the values the gradient holds (a draw above may go unused). */
  beyond = 0;
  const double held[22] = {g.p0[0], g.p0[1], g.p1[0], g.p1[1], g.d[0], g.d[1], g.c0[0], g.c0[1], g.r0, g.c1[0], g.c1[1],
      g.r1, g.center[0], g.center[1], g.a0, g.a1, g.map.m[0][0], g.map.m[0][1], g.map.m[1][0], g.map.m[1][1], g.map.t[0],
      g.map.t[1]};
  for (size_t i = 0; i < 22 + n; i++) {
    double x = i < 22 ? held[i] : stops[i - 22].offset;
    double m = x < 0 ? -x : x;
    beyond |= m != 0.0 && (m > 0x1p64 || m < 0x1p-64);
  }
  const GSHSCENE_Resource * r = NULL;
  GSHSCENE_Result result = gshscene_store_intern_gradient(s->store, &g, &r);
  CHECK(result == GSHSCENE_OK || result == GSHSCENE_ERR_LIMIT || result == GSHSCENE_ERR_OOM);
  CHECK(!beyond || result != GSHSCENE_OK); /* G14 */
  outcomes[OUT_GRADIENT_BUILT] += result == GSHSCENE_OK;
  outcomes[OUT_GRADIENT_LIMIT] += beyond && result == GSHSCENE_ERR_LIMIT;
  if (result == GSHSCENE_OK) {
    /* N1: every resolved stop is finite and within the saturation, whatever the spaces. */
    GSHSCENE_Color fg;
    gshscene_color_init(&fg);
    GSHSCENE_Color_Space target;
    memset(&target, 0, sizeof target);
    target.primaries = GCOL_PRIMARIES_SRGB;
    target.transfer = GCOL_TRANSFER_SRGB;
    GSHSCENE_Resolved_Stop resolved[4];
    if (gshscene_gradient_resolve(r, &fg, NULL, &target, NULL, resolved, 4) == GSHSCENE_OK) {
      for (size_t i = 0; i < n; i++) {
        for (int k = 0; k < 4; k++) {
          double x = resolved[i].rgba[k];
          CHECK(x - x == 0.0 && x <= 0x1p64 && x >= -0x1p64);
          outcomes[OUT_STOP_SATURATED] += x == 0x1p64 || x == -0x1p64;
        }
      }
    }
  }
  return result == GSHSCENE_OK ? keep(s, r) : NULL;
}

static GSHSCENE_List * build(Scene * s, Input * in, int * ties) {
  GSHSCENE_List * list = NULL;
  if (gshscene_list_create(NULL, NULL, s->store, &list) != GSHSCENE_OK) {
    return NULL;
  }
  uint8_t stack[64];
  size_t depth = 0;
  size_t ops = 1 + next(in) % OPS_MAX;
  if (ops % 3 != 0) {
    /* N14: two entries, so that a palette fill of entry 2 is missing and refused by the plan. */
    static const uint8_t entries[8] = {255, 0, 0, 255, 0, 64, 255, 128};
    const GSHSCENE_Resource * palette = NULL;
    if (gshscene_store_intern_palette_rgba8(s->store, 2, entries, &palette) == GSHSCENE_OK) {
      gshscene_list_set_palette(list, keep(s, palette));
    }
  }
  for (size_t i = 0; i < ops && in->at < in->size; i++) {
    uint8_t op = next(in) % 12; /* 11 is the placeholder (P5); a file made of ops 0 to 10 reads as it did */
    uint8_t a = next(in);
    uint8_t b = next(in);
    uint8_t c = next(in);
    GSHSCENE_Paint paint;
    memset(&paint, 0, sizeof paint);
    paint.kind = GSHSCENE_PAINT_SOLID;
    paint.rgba[0] = (a & 1) ? 1.0 : 0.25;
    paint.rgba[3] = (b & 1) ? 1.0 : 0.5;
    int32_t layer = (int32_t)(c % 3);
    double d = (double)((c >> 2) % 3);
    switch (op) {
      case 0:
      case 9: {
        GSHGEOM_Map flat;
        const double m[4] = {1, 0, 0, 0};
        const double t[2] = {0, 0};
        gshgeom_map_from_matrix(2, m, t, &flat);
        int singular = 0;
        if (op == 9) {
          memset(&paint, 0, sizeof paint);
          paint.kind = (a & 2) ? GSHSCENE_PAINT_PALETTE : GSHSCENE_PAINT_FOREGROUND;
          paint.entry = (a & 2) ? (uint32_t)(b % 3) : 0;
          paint.rgba[3] = 0.75;
          if ((a & 12) == 12) {
            /* S17: a gradient, a quarter of the time; under a map that is not invertible, an eighth of those. */
            paint.kind = GSHSCENE_PAINT_GRADIENT;
            paint.entry = 0;
            paint.resource = b >= 200 ? gradient_built(s, in) : gradient_from(s, b);
            singular = (c & 0xe0) == 0xe0;
          }
        }
        int past = 0;
        int at_bound = 0;
        if (op == 0 && (c & 0xC0) == 0xC0) {
          /* N1: a color at 2^16 or one step past it, in a space whose transfer raises it (gamma 10) or not (0.1). */
          static const double bound[4] = {0x1p16, -0x1p16, 0x1.0000000000001p16, -0x1.0000000000001p16};
          unsigned w = (b >> 5) & 3u;
          paint.rgba[(a >> 6) % 3] = bound[w];
          paint.space.primaries = GCOL_PRIMARIES_SRGB;
          paint.space.transfer = GCOL_TRANSFER_GAMMA;
          paint.space.gamma = (a & 2) ? 10.0 : 0.1;
          past = w >= 2;
          at_bound = !past;
        }
        const GSHSCENE_Resource * r = shape(s, a % SIDE, b % SIDE, 1 + c % 20, c >> 4);
        if (r && (paint.kind != GSHSCENE_PAINT_GRADIENT || paint.resource)) {
          GSHSCENE_Result fr = gshscene_list_fill(list, r, singular ? &flat : NULL, (GSHGEOM_Fill_Rule)(a & 1), &paint,
              layer, d);
          if (past || at_bound) {
            CHECK(fr == (past ? GSHSCENE_ERR_LIMIT : GSHSCENE_OK) || fr == GSHSCENE_ERR_OOM);
            outcomes[OUT_COLOR_LIMIT] += past && fr == GSHSCENE_ERR_LIMIT;
            outcomes[OUT_COLOR_AT_BOUND] += at_bound && fr == GSHSCENE_OK;
          }
        }
        break;
      }
      case 1: {
        const GSHSCENE_Resource * r = shape(s, a % SIDE, b % SIDE, 4 + c % 40, c >> 4);
        if (depth < sizeof stack && r && gshscene_list_clip_push(list, r, NULL, GSHGEOM_FILL_NONZERO, layer, d) == GSHSCENE_OK) {
          stack[depth++] = 1;
        }
        break;
      }
      case 2:
        if (depth && stack[depth - 1] == 1 && gshscene_list_clip_pop(list) == GSHSCENE_OK) {
          depth--;
        }
        break;
      case 3: {
        GSHSCENE_Group g;
        memset(&g, 0, sizeof g);
        g.opacity = (a % 3) / 2.0;
        g.composite = (uint32_t)(b % GSHSCENE_COMPOSITE_COUNT);
        g.ordering = (uint32_t)(c % 3);
        if (a % 4 == 1) {
          g.blend_space.primaries = GCOL_PRIMARIES_SRGB;
          g.blend_space.transfer = GCOL_TRANSFER_LINEAR;
        } else if (a % 4 == 2) {
          g.blend_space.primaries = GCOL_PRIMARIES_SRGB;
          g.blend_space.transfer = GCOL_TRANSFER_SRGB;
        } else if (a % 4 == 3 && (c & 0x80)) {
          /* N1: a gamma-0.1 group, whose encode raises a fill's color to the tenth power. */
          g.blend_space.primaries = GCOL_PRIMARIES_SRGB;
          g.blend_space.transfer = GCOL_TRANSFER_GAMMA;
          g.blend_space.gamma = 0.1;
        }
        /* T1, S19: PDF's group fields on a group whose b has its top bits 101 (non-isolated), 110 (knockout) or 111
         * (both), and a soft mask (a picture) when c's bits 4 to 6 are all set. */
        unsigned pdf = (unsigned)(b >> 5);
        if (pdf >= 5) {
          g.isolation = pdf != 6 ? GSHSCENE_ISOLATION_NON_ISOLATED : GSHSCENE_ISOLATION_ISOLATED;
          g.knockout = pdf != 5;
        }
        const GSHSCENE_Resource * mask = NULL;
        if ((c & 0x70) == 0x70 && s->picture_count) {
          /* M1: the mode (b bit 0), its coefficient set (a bits 2 and 3), a luminance space (b bit 1; for an alpha mask a render
           * space), a backdrop (c bit 0, luminance only), a transfer (a bits 4 and 5), the acting-on (a bit 6) and a
           * placement (c bit 7). */
          static const double table[3] = {0.0, 0.25, 1.0};
          static const GSHSCENE_Transfer_Piece pieces[2] = {
              {0.0, 0.5, 0.0, 1.0, GSHSCENE_TRANSFER_IDENTITY, 0.0, 0.0, 0.0, 0, NULL},
              {0.5, 1.0, 1.0, 0.0, GSHSCENE_TRANSFER_EXPONENTIAL, 0.0, 1.0, 0.5, 0, NULL}};
          GSHSCENE_Mask content;
          memset(&content, 0, sizeof content);
          content.picture = s->pictures[a % s->picture_count];
          content.mode = (b & 1) ? GSHSCENE_MASK_LUMINANCE : GSHSCENE_MASK_ALPHA;
          GSHSCENE_Color_Space linear;
          memset(&linear, 0, sizeof linear);
          linear.primaries = GCOL_PRIMARIES_SRGB;
          linear.transfer = GCOL_TRANSFER_LINEAR;
          if (content.mode == GSHSCENE_MASK_LUMINANCE) {
            content.coefficients = (a >> 2) & 3u;
            if (b & 2) {
              content.space = linear;
            }
            if (c & 1) {
              content.backdrop[0] = 0.5;
              content.backdrop[1] = 0.25;
              content.backdrop[2] = 1.0;
            }
          } else if (b & 2) {
            content.render_space = linear;
          }
          switch ((a >> 4) & 3u) {
            case 1:
              content.transfer.kind = GSHSCENE_TRANSFER_EXPONENTIAL;
              content.transfer.c1 = 1.0;
              content.transfer.n = 2.0;
              break;
            case 2:
              content.transfer.kind = GSHSCENE_TRANSFER_TABLE;
              content.transfer.sample_count = 3;
              content.transfer.samples = table;
              break;
            case 3:
              content.transfer.kind = GSHSCENE_TRANSFER_STITCHING;
              content.transfer.piece_count = 2;
              content.transfer.pieces = pieces;
              break;
            default:
              break;
          }
          content.acts_on = (a >> 6) & 1u;
          if (gshscene_store_intern_mask(s->store, &content, &mask) == GSHSCENE_OK) {
            g.soft_mask = mask;
            if (c & 0x80) {
              gshgeom_map_translate(2, (double)(a % 8), (double)(b % 8), 0.0, &g.soft_mask_map);
            }
          }
        }
        if (depth < sizeof stack && gshscene_list_group_push(list, &g, layer, d) == GSHSCENE_OK) {
          stack[depth++] = 2;
        }
        gshscene_resource_release(mask); /* the list holds its own */
        break;
      }
      case 4:
        if (depth && stack[depth - 1] == 2 && gshscene_list_group_pop(list) == GSHSCENE_OK) {
          depth--;
        }
        break;
      case 5:
        if (s->picture_count) {
          GSHGEOM_Map move;
          gshgeom_map_translate(2, (double)(a % 30), (double)(b % 30), 0.0, &move);
          gshscene_list_instance(list, s->pictures[c % s->picture_count], &move, layer, d);
        }
        break;
      case 6:
      case 7: {
        const GSHSCENE_Resource * r = run_from(s, op == 6, a);
        if (r) {
          gshscene_list_fill(list, r, NULL, GSHGEOM_FILL_NONZERO, &paint, layer, d);
        }
        break;
      }
      case 8:
        if (s->picture_count < PICTURES) {
          while (depth) {
            if (stack[--depth] == 1) {
              gshscene_list_clip_pop(list);
            } else {
              gshscene_list_group_pop(list);
            }
          }
          /* A picture has no palette of its own (N14): its palette fills resolve against the list that draws it. */
          const GSHSCENE_Resource * palette = gshscene_list_palette(list); /* held by the scene (keep) */
          gshscene_list_set_palette(list, NULL);
          const GSHSCENE_Resource * picture = NULL;
          if (gshscene_list_close(list) == GSHSCENE_OK &&
              gshscene_store_intern_picture(s->store, list, &picture) == GSHSCENE_OK) {
            if (keep(s, picture)) {
              s->pictures[s->picture_count++] = picture;
            }
          }
          gshscene_list_reset(list);
          gshscene_list_set_palette(list, palette);
        }
        break;
      case 11: {
        /* A placeholder (P5, PH1): source 1 to 3 (0, invalid, when c & 0x80), code 1 to 3 (0 when c & 0x40), approximated
         * when c & 1 (2, invalid, when c & 0x04 too), a box when c & 0x20, a map when a & 0x80. */
        unsigned source = c & 0x80 ? 0u : 1u + a % 3u;
        unsigned code = c & 0x40 ? 0u : 1u + b % 3u;
        unsigned approx = (c & 1u) ? ((c & 4u) ? 2u : 1u) : 0u;
        const double box[4] = {(double)(a % SIDE), (double)(b % SIDE), (double)(a % SIDE + 1 + c % 20), (double)(b % SIDE + 1 + c % 20)};
        GSHGEOM_Map move;
        gshgeom_map_translate(2, (double)(a % 8), (double)(b % 8), 0.0, &move);
        GSHSCENE_Result pr = gshscene_list_placeholder(list, (uint16_t)source, (uint16_t)code, approx,
            (c & 0x20) ? box : NULL, (a & 0x80) ? &move : NULL, layer, d);
        CHECK(pr == ((source && code && approx <= 1) ? GSHSCENE_OK : GSHSCENE_ERR_INVALID) || pr == GSHSCENE_ERR_OOM ||
              pr == GSHSCENE_ERR_LIMIT);
        break;
      }
      case 10: {
        /* A stroke (S1): of a square, or of a glyph run when c & 0x10 (from a font, perhaps unbound, when c & 0x08);
         * style c >> 5; under an anisotropic map when a & 0x80, a singular one when a & 0x40 alone; a gradient paint
         * when b's two high bits are set. */
        const GSHSCENE_Resource * line = (c & 0x10) ? run_from(s, (c & 0x08) != 0, a) : square(s, a % SIDE, b % SIDE, c % 20);
        const GSHSCENE_Resource * style = style_from(s, (unsigned)(c >> 5));
        GSHGEOM_Map map;
        const double m[4] = {(a & 0x80) ? 2.0 : 1.0, 0, 0, (a & 0x80) ? 0.5 : 0.0};
        const double t[2] = {0, 0};
        gshgeom_map_from_matrix(2, m, t, &map);
        const GSHGEOM_Map * placed = (a & 0xC0) ? &map : NULL;
        if ((b & 0xC0) == 0xC0) {
          memset(&paint, 0, sizeof paint); /* a gradient paint has an alpha and no color of its own (G1) */
          paint.kind = GSHSCENE_PAINT_GRADIENT;
          paint.rgba[3] = 0.75;
          paint.resource = gradient_from(s, b);
        }
        if (line && style && (paint.kind != GSHSCENE_PAINT_GRADIENT || paint.resource)) {
          GSHSCENE_Result sr = gshscene_list_stroke(list, line, style, placed, &paint, layer, d);
          CHECK(sr == GSHSCENE_OK || sr == GSHSCENE_ERR_OOM);
        }
        break;
      }
    }
  }
  while (depth) {
    if (stack[--depth] == 1) {
      gshscene_list_clip_pop(list);
    } else {
      gshscene_list_group_pop(list);
    }
  }
  if (gshscene_list_close(list) != GSHSCENE_OK) {
    gshscene_list_destroy(list);
    return NULL;
  }
  *ties = gshscene_list_tie_count(list) != 0;
  return list;
}

/* --- the checks after a render --------------------------------------------------------------------- */

static int chain_less_eq(const GSHSCENE_Report_Entry * a, const GSHSCENE_Report_Entry * b) {
  size_t n = a->chain_count < b->chain_count ? a->chain_count : b->chain_count;
  for (size_t i = 0; i < n; i++) {
    if (a->chain[i] != b->chain[i]) {
      return a->chain[i] < b->chain[i] ? 1 : 0;
    }
  }
  if (a->chain_count != b->chain_count) {
    return a->chain_count < b->chain_count;
  }
  if (a->entry_class != b->entry_class) {
    return a->entry_class < b->entry_class;
  }
  return a->reason <= b->reason;
}

static void check_report(const GSHSCENE_Report * report, size_t cap, GSHSCENE_Result result,
    const GSHSCENE_Sink_Caps * caps, const GSHSCENE_List * list) {
  GSHSCENE_Report_Summary sum;
  CHECK(gshscene_report_summary(report, &sum) == GSHSCENE_OK);
  CHECK(sum.result == result);
  CHECK(sum.failure.result == result);
  CHECK(sum.failure.reason != NULL);
  size_t count = gshscene_report_count(report);
  CHECK(count <= cap);
  CHECK(sum.counted >= count);
  CHECK((sum.counted > count) == (sum.overflowed != 0));
  CHECK(!sum.overflowed || count == cap);
  size_t by[GSHSCENE_ENTRY_CLASS_COUNT] = {0, 0, 0, 0, 0, 0};
  GSHSCENE_Report_Entry prev;
  memset(&prev, 0, sizeof prev);
  for (size_t i = 0; i < count; i++) {
    GSHSCENE_Report_Entry e;
    CHECK(gshscene_report_entry(report, i, &e) == GSHSCENE_OK);
    CHECK(e.entry_class >= GSHSCENE_ENTRY_REFUSED && e.entry_class < GSHSCENE_ENTRY_CLASS_COUNT);
    CHECK(e.reason >= GSHSCENE_REASON_ITEM_KIND && e.reason < GSHSCENE_REASON_COUNT);
    CHECK((e.chain_count == 0) == (e.chain == NULL));
    by[e.entry_class]++;
    /* S17: a notice names what draws nothing, and only a refusal names a gradient's kind. */
    CHECK(e.entry_class != GSHSCENE_ENTRY_NOTICE || e.reason == GSHSCENE_REASON_MAP_NOT_INVERTIBLE ||
          e.reason == GSHSCENE_REASON_GRADIENT_DEGENERATE || e.reason == GSHSCENE_REASON_STROKE_ZERO_WIDTH);
    /* S20, SK8, SK11: a zero width is a notice, never a refusal; a style is refused only by caps that do not expand,
     * naming features they lack; and a stroke is refused for its kind only by caps without it. */
    CHECK(e.reason != GSHSCENE_REASON_STROKE_ZERO_WIDTH || e.entry_class == GSHSCENE_ENTRY_NOTICE);
    outcomes[OUT_STROKE_NOTICE] += e.reason == GSHSCENE_REASON_STROKE_ZERO_WIDTH;
    if (e.reason == GSHSCENE_REASON_STROKE_STYLE) {
      CHECK(e.entry_class == GSHSCENE_ENTRY_REFUSED);
      CHECK(!(caps->flags & GSHSCENE_CAP_STROKE_EXPAND));
      CHECK(e.second != 0 && (e.second & ~(size_t)GSHSCENE_STROKE_NATIVE_ALL) == 0);
      CHECK((e.second & caps->stroke_native) == 0);
      outcomes[OUT_STROKE_REFUSED]++;
    }
    outcomes[OUT_STROKE_KIND_REFUSED] += e.reason == GSHSCENE_REASON_ITEM_KIND &&
                                         !(caps->item_kinds & (UINT32_C(1) << GSHSCENE_ITEM_STROKE));
    if (e.reason == GSHSCENE_REASON_PLACEHOLDER) {
      /* PH3, PH4: refused or approximated by the list alone, and the entry names a source and a code. */
      CHECK(e.entry_class == GSHSCENE_ENTRY_REFUSED || e.entry_class == GSHSCENE_ENTRY_APPROXIMATED);
      CHECK((e.second >> 16) != 0 && (e.second & 0xffffu) != 0 && (e.second >> 16) <= 3 && e.depth == 0.0);
      outcomes[OUT_PLACEHOLDER_REFUSED] += e.entry_class == GSHSCENE_ENTRY_REFUSED;
      outcomes[OUT_PLACEHOLDER_APPROXIMATED] += e.entry_class == GSHSCENE_ENTRY_APPROXIMATED;
    }
    if (e.reason == GSHSCENE_REASON_MASK_FEATURE) {
      /* MK9: refused, never approximated, only by caps that claim the flag and lack a feature, and the entry names the
       * missing bits and no others. */
      CHECK(e.entry_class == GSHSCENE_ENTRY_REFUSED);
      CHECK(caps->flags & GSHSCENE_CAP_GROUP_SOFT_MASK);
      CHECK(e.second != 0 && (e.second & ~(size_t)GSHSCENE_MASK_NATIVE_ALL) == 0);
      CHECK((e.second & caps->mask_native) == 0);
      outcomes[OUT_MASK_FEATURE]++;
    }
    if (list && e.chain_count >= 2) {
      /* MK9: an entry inside a mask's picture is [the group's push, the item]; the group's own content starts after the push. */
      const GSHSCENE_Item * head = NULL;
      if (gshscene_list_item(list, e.chain[0], &head) == GSHSCENE_OK && head->kind == GSHSCENE_ITEM_GROUP_PUSH && head->group.soft_mask) {
        CHECK(caps->flags & GSHSCENE_CAP_GROUP_SOFT_MASK);
        outcomes[OUT_MASK_PICTURE_ENTRY]++;
      }
    }
    CHECK(e.reason != GSHSCENE_REASON_GRADIENT || e.entry_class == GSHSCENE_ENTRY_REFUSED);
    CHECK(e.reason != GSHSCENE_REASON_GRADIENT_EXTEND || (e.entry_class == GSHSCENE_ENTRY_REFUSED && e.second != 0));
    CHECK(e.reason != GSHSCENE_REASON_INTERPOLATION_SPACE || e.entry_class == GSHSCENE_ENTRY_APPROXIMATED);
    outcomes[OUT_GRADIENT_REFUSED] += e.reason == GSHSCENE_REASON_GRADIENT;
    /* S19: PDF's group fields are refused, never approximated, and only by caps that lack them. */
    if (e.reason == GSHSCENE_REASON_GROUP_ISOLATION || e.reason == GSHSCENE_REASON_GROUP_KNOCKOUT ||
        e.reason == GSHSCENE_REASON_SOFT_MASK) {
      CHECK(e.entry_class == GSHSCENE_ENTRY_REFUSED);
      CHECK(!(caps->flags & (e.reason == GSHSCENE_REASON_GROUP_ISOLATION ? GSHSCENE_CAP_GROUP_NON_ISOLATED
                             : e.reason == GSHSCENE_REASON_GROUP_KNOCKOUT ? GSHSCENE_CAP_GROUP_KNOCKOUT
                                                                          : GSHSCENE_CAP_GROUP_SOFT_MASK)));
      outcomes[OUT_PDF_REFUSED]++;
    }
    outcomes[OUT_BLEND_REFUSED] += e.reason == GSHSCENE_REASON_COMPOSITE && caps->composites != 0x0fffffffu &&
                                   (caps->composites >> GSHSCENE_COMPOSITE_HUE) == 0;
    if (i) {
      CHECK(chain_less_eq(&prev, &e));
    }
    prev = e;
  }
  size_t total = 0;
  for (int c = GSHSCENE_ENTRY_REFUSED; c < GSHSCENE_ENTRY_CLASS_COUNT; c++) {
    CHECK(sum.overflowed || sum.by_class[c] == by[c]);
    total += sum.by_class[c];
  }
  CHECK(total == sum.counted);
  CHECK(sum.units_done <= sum.units_processed);
  CHECK(sum.units_processed <= sum.units_total);
  if (sum.overflowed && result == GSHSCENE_ERR_LIMIT) {
    outcomes[OUT_LIMIT_REPORT]++;
  }
  if (sum.by_class[GSHSCENE_ENTRY_APPROXIMATED]) {
    outcomes[OUT_APPROXIMATED]++;
  }
  if (sum.by_class[GSHSCENE_ENTRY_RESOLVED_AMBIGUITY]) {
    outcomes[OUT_TIES]++;
  }
  if (sum.by_class[GSHSCENE_ENTRY_NOTICE]) {
    outcomes[OUT_NOTICE]++;
  }
}

static uint64_t raster_hash(const GIMG_Raster * r) {
  uint64_t h = UINT64_C(0xcbf29ce484222325);
  const unsigned char * px = gimg_raster_pixels_const(r);
  for (uint32_t y = 0; y < gimg_raster_height(r); y++) {
    for (size_t i = 0; i < (size_t)gimg_raster_width(r) * 4u; i++) {
      h = (h ^ px[y * gimg_raster_stride_bytes(r) + i]) * UINT64_C(0x100000001b3);
    }
  }
  return h;
}

/* --- the entry point ---------------------------------------------------------------------------------- */

int LLVMFuzzerTestOneInput(const uint8_t * data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t * data, size_t size) {
  Input in = {data, size, 0};
  uint8_t h_caps = next(&in);
  uint8_t h_request = next(&in);
  uint8_t h_cancel = next(&in);
  uint8_t h_limits = next(&in);
  uint8_t h_write = next(&in);
  uint8_t h_alloc = next(&in);
  uint8_t h_step = next(&in);
  uint8_t h_stroke = next(&in);

  Counter counter = {0, 0, -1};
  GSHSCENE_Allocator alloc = {&counter, c_malloc, c_calloc, c_realloc, c_free};

  Scene scene;
  memset(&scene, 0, sizeof scene);
  if (gshscene_store_create(NULL, NULL, &scene.store) != GSHSCENE_OK) {
    return 0;
  }
  int ties = 0;
  GSHSCENE_List * list = build(&scene, &in, &ties);

  /* The sink. */
  GSHSCENE_Dump_Sink_Config config;
  gshscene_dump_sink_config_default(&config);
  static const double extents[6] = {0.0, 4.0, 7.5, 12.0, 30.0, 100.0};
  config.max_extent = extents[h_limits % 6];
  config.step_units = h_step % 5;
  GSHSCENE_Sink_Caps * both[2] = {&config.raster_caps, &config.stream_caps};
  for (int i = 0; i < 2; i++) {
    GSHSCENE_Sink_Caps * c = both[i];
    if (h_caps & 1) {
      c->flags &= ~GSHSCENE_CAP_GLYPHS_FROM_FONT;
    }
    if (h_caps & 2) {
      c->composites &= ~((1u << GSHSCENE_COMPOSITE_XOR) | (1u << GSHSCENE_COMPOSITE_CLEAR));
    }
    if (h_caps & 4) {
      c->flags &= ~GSHSCENE_CAP_CLIP_AA;
    }
    if (h_caps & 8) {
      c->flags &= ~GSHSCENE_CAP_BLEND_SPACES;
    }
    if (h_caps & 16) {
      c->flags &= ~GSHSCENE_CAP_CAN_BLOCK;
    }
    if (h_caps & 32) {
      c->cancel_unit = GSHSCENE_CANCEL_BEFORE_SUBMIT;
      c->cancel_work_bound = UINT64_MAX;
    }
    if (h_caps & 64) {
      c->flags &= ~GSHSCENE_CAP_CALLER_MEMORY;
    }
    if (h_caps & 128) {
      c->flags |= GSHSCENE_CAP_THREAD_AFFINE;
    }
    /* B13, S19: a sink of the separable blend modes only, and one that claims PDF's group fields (and records them). */
    if (h_limits & 0x40) {
      c->composites &= (UINT32_C(1) << GSHSCENE_COMPOSITE_HUE) - 1u;
    }
    if (h_limits & 0x80) {
      c->flags |= GSHSCENE_CAP_GROUP_NON_ISOLATED | GSHSCENE_CAP_GROUP_KNOCKOUT | GSHSCENE_CAP_GROUP_SOFT_MASK;
    }
    /* S17: a sink without radial gradients, without any, or interpolating only in the target's space. */
    if (h_step & 32) {
      c->gradient_kinds &= ~(UINT32_C(1) << GSHSCENE_GRADIENT_RADIAL);
      c->gradient_extends &= ~(UINT32_C(1) << GSHSCENE_EXTEND_NONE);
    }
    if (h_step & 64) {
      c->gradient_kinds = 0;
      c->gradient_extends &= ~GSHSCENE_GRADIENT_EXTENDS_DIFFERENT;
    }
    if (h_step & 128) {
      c->flags &= ~GSHSCENE_CAP_GRADIENT_SPACES;
    }
    /* S20: a sink that expands what it lacks; one that emits a writer's set, a toolpath's or no feature; one without
     * the stroke kind at all. */
    static const uint32_t natives[4] = {GSHSCENE_STROKE_NATIVE_ALL,
        GSHSCENE_STROKE_NATIVE_JOIN_MITER | GSHSCENE_STROKE_NATIVE_JOIN_ROUND | GSHSCENE_STROKE_NATIVE_JOIN_BEVEL |
            GSHSCENE_STROKE_NATIVE_CAP_BUTT | GSHSCENE_STROKE_NATIVE_CAP_ROUND | GSHSCENE_STROKE_NATIVE_CAP_SQUARE |
            GSHSCENE_STROKE_NATIVE_WIDTH_LOCAL | GSHSCENE_STROKE_NATIVE_WIDTH_LOCAL_ANISOTROPIC |
            GSHSCENE_STROKE_NATIVE_DASH,
        GSHSCENE_STROKE_NATIVE_JOIN_ROUND | GSHSCENE_STROKE_NATIVE_CAP_ROUND | GSHSCENE_STROKE_NATIVE_CAP_BUTT |
            GSHSCENE_STROKE_NATIVE_WIDTH_LOCAL | GSHSCENE_STROKE_NATIVE_WIDTH_DEVICE,
        0};
    c->stroke_native = natives[(h_stroke >> 1) & 3u];
    if (h_stroke & 1) {
      c->flags |= GSHSCENE_CAP_STROKE_EXPAND;
    }
    if (h_stroke & 8) {
      c->item_kinds &= ~(UINT32_C(1) << GSHSCENE_ITEM_STROKE);
    }
    /* M1, MK9, MK14: a sink that applies no mask (a toolpath's), a writer's (alpha and luminance in the web coefficient sets, no
     * transfer, backdrop or acting on the shape), one without a transfer table or a stitching, one without the shape or the
     * backdrop, and one that applies the alpha mask alone. */
    switch (h_stroke >> 4) {
      case 1:
        c->flags &= ~GSHSCENE_CAP_GROUP_SOFT_MASK;
        c->mask_native = 0;
        break;
      case 2:
        c->mask_native = GSHSCENE_MASK_NATIVE_ALPHA | GSHSCENE_MASK_NATIVE_LUMINANCE | GSHSCENE_MASK_NATIVE_COEFF_W3C |
            GSHSCENE_MASK_NATIVE_COEFF_REC709 | GSHSCENE_MASK_NATIVE_SPACES;
        break;
      case 3:
        c->mask_native &= ~(GSHSCENE_MASK_NATIVE_TRANSFER_TABLE | GSHSCENE_MASK_NATIVE_TRANSFER_STITCHING);
        break;
      case 4:
        c->mask_native &= ~(GSHSCENE_MASK_NATIVE_ACTS_ON_SHAPE | GSHSCENE_MASK_NATIVE_BACKDROP);
        break;
      case 5:
        c->mask_native = GSHSCENE_MASK_NATIVE_ALPHA;
        break;
      default:
        break;
    }
  }
  expandable = (h_stroke & 1) ? GSHSCENE_STROKE_NATIVE_ALL & ~config.stream_caps.stroke_native : 0;
  if (h_caps & 16) {
    config.completion = GSHSCENE_DUMP_SINK_DEFERRED;
  }
  GSHSCENE_Sink * sink = NULL;
  CHECK(gshscene_dump_sink_create(&alloc, NULL, &config, &sink) == GSHSCENE_OK);

  /* The report. */
  static const size_t caps_table[4] = {0, 1, 2, 5};
  GSHSCENE_Limits limits;
  memset(&limits, 0, sizeof limits);
  limits.max_report_entries = caps_table[(h_limits >> 3) % 4];
  size_t cap = limits.max_report_entries ? limits.max_report_entries : GSHSCENE_LIMITS_DEFAULT_MAX_REPORT_ENTRIES;
  GSHSCENE_Report * report = NULL;
  CHECK(gshscene_report_create(&alloc, &limits, &report) == GSHSCENE_OK);

  /* The target. */
  GIMG_Raster * raster = NULL;
  CHECK(gimg_raster_create(SIDE, SIDE, &GIMG_PIXEL_RGBA8, GIMG_RASTER_OWNED, NULL, 0, &raster) == GIMG_OK);
  memset(gimg_raster_pixels(raster), 0x5a, gimg_raster_stride_bytes(raster) * SIDE);
  Stream stream = {0, h_write ? (long)h_write - 1 : -1, 0};
  GSHSCENE_Writer writer = {stream_write, &stream};
  GSHSCENE_Target target;
  memset(&target, 0, sizeof target);
  GSHSCENE_Rect damage = {(int64_t)(h_step % 20), (int64_t)(h_write % 20), 20 + (int64_t)(h_alloc % 40), 30};
  int stream_target = (h_request & 4) != 0;
  if (stream_target) {
    target.kind = GSHSCENE_TARGET_STREAM;
    target.surface = &writer;
    target.unit = 1 + (h_step % 4);
  } else {
    target.kind = GSHSCENE_TARGET_RASTER;
    target.surface = raster;
    if (h_request & 64) {
      target.damage = &damage;
    }
    if (h_request & 128) {
      target.extent = (GSHSCENE_Rect){4, 4, 40, 44};
    }
  }
  if (h_request & 8) {
    target.flags = GSHSCENE_TARGET_SEAMLESS;
  }
  if ((h_cancel & 0xf0) == 0xf0 && h_cancel != 0xff) {
    target.kind = GSHSCENE_TARGET_GPU_TEXTURE; /* reserved: unsupported */
  }

  GSHSCENE_Cancel cancel;
  gshscene_cancel_init(&cancel);
  Progress progress = {&cancel, 0, 0};
  if (h_cancel == 0xff) {
    gshscene_cancel_set(&cancel);
  } else if (h_cancel && h_cancel < 0xe0) {
    progress.at = h_cancel;
  }
  GSHSCENE_Render_Request request;
  memset(&request, 0, sizeof request);
  request.list = (h_cancel & 0xf0) == 0xe0 ? NULL : list; /* no list: invalid */
  request.target = &target;
  request.report = report;
  request.cancel = &cancel;
  request.progress = on_progress;
  request.progress_ctx = &progress;
  request.on_complete = on_complete;
  if (h_request & 1) {
    request.flags |= GSHSCENE_RENDER_STRICT;
  }
  unsigned char * workspace = NULL;
  size_t need = 0;
  if (h_request & 2) {
    request.flags |= GSHSCENE_RENDER_CALLER_MEMORY;
    if (list && gshscene_sink_workspace_bytes(sink, &request, &need) == GSHSCENE_OK) {
      size_t mode = (h_request >> 4) & 3;
      size_t bytes = mode == 1 ? need - 1 : (mode == 2 ? need + 7 : need);
      workspace = malloc(bytes + 1);
      request.workspace = workspace + 1;
      request.workspace_bytes = bytes;
    }
  }
  uint64_t before = raster_hash(raster);
  counter.calls = 0;
  counter.fail_at = h_alloc ? (long)h_alloc - 1 : -1;
  completions = 0;

  GSHSCENE_Job job;
  memset(&job, 0, sizeof job);
  GSHSCENE_Result begun = gshscene_sink_begin(sink, &request, &job);
  GSHSCENE_Job_Status st;
  CHECK(gshscene_job_poll(&job, &st) == GSHSCENE_OK);
  GSHSCENE_Result result = begun;
  if (st.state == GSHSCENE_JOB_IDLE) {
    CHECK(begun != GSHSCENE_OK);
    CHECK(completions == 0);
    CHECK(raster_hash(raster) == before);
    if (begun == GSHSCENE_ERR_INVALID) {
      outcomes[OUT_INVALID]++;
    } else if (begun == GSHSCENE_ERR_UNSUPPORTED) {
      outcomes[OUT_UNSUPPORTED]++;
    }
  } else {
    int turns = 0;
    while (st.state == GSHSCENE_JOB_RUNNING) {
      CHECK(gshscene_dump_sink_step(sink, NULL) == GSHSCENE_OK);
      CHECK(gshscene_job_poll(&job, &st) == GSHSCENE_OK);
      CHECK(++turns < 100000);
      outcomes[OUT_DEFERRED] += st.state == GSHSCENE_JOB_DONE;
    }
    result = st.result;
    CHECK(completions == 1);
    GSHSCENE_Sink_Caps caps;
    CHECK(gshscene_sink_caps(sink, &target, &caps) == GSHSCENE_OK);
    counter.fail_at = -1;
    check_report(report, cap, result, &caps, list);
    GSHSCENE_Report_Summary sum;
    gshscene_report_summary(report, &sum);
    CHECK(sum.work_max <= caps.cancel_work_bound);
    CHECK(st.units_processed == sum.units_processed && st.units_done == sum.units_done);
    int untouched = 0;
    switch (result) {
      case GSHSCENE_OK:
        outcomes[OUT_OK]++;
        CHECK(sum.units_processed == sum.units_total);
        CHECK(!(request.flags & GSHSCENE_RENDER_STRICT) || sum.by_class[GSHSCENE_ENTRY_REFUSED] == 0);
        if (progress.at && progress.at <= sum.units_total) {
          CHECK(caps.cancel_unit == GSHSCENE_CANCEL_BEFORE_SUBMIT);
          outcomes[OUT_SUBMITTED_PAST_CANCEL]++;
        }
        break;
      case GSHSCENE_ERR_REFUSED:
        CHECK(sum.by_class[GSHSCENE_ENTRY_REFUSED] >= 1);
        if (target.flags & GSHSCENE_TARGET_SEAMLESS) {
          outcomes[OUT_SEAMLESS]++;
          untouched = 1;
        } else if ((request.flags & GSHSCENE_RENDER_CALLER_MEMORY) && !(caps.flags & GSHSCENE_CAP_CALLER_MEMORY)) {
          outcomes[OUT_CALLER_MEMORY_REFUSED]++;
          untouched = 1;
        } else {
          CHECK(request.flags & GSHSCENE_RENDER_STRICT);
          if (sum.failure.chain_count) {
            outcomes[OUT_STRICT_DRAWING]++;
          } else {
            outcomes[OUT_STRICT_PLANNED]++;
            CHECK(sum.units_processed == 0);
            untouched = 1;
          }
        }
        break;
      case GSHSCENE_ERR_CANCELLED:
        if (sum.units_processed == 0 && h_cancel == 0xff) {
          outcomes[OUT_CANCEL_START]++;
          untouched = 1;
        } else {
          CHECK(caps.cancel_unit == GSHSCENE_CANCEL_BETWEEN_UNITS);
          CHECK(sum.units_processed == progress.at);
          outcomes[OUT_CANCEL_MID]++;
        }
        break;
      case GSHSCENE_ERR_LIMIT:
        if (sum.overflowed) {
          break;
        }
        CHECK(request.flags & GSHSCENE_RENDER_CALLER_MEMORY);
        /* S9: a short workspace states no need, and nothing was allocated to find one. */
        CHECK(sum.workspace_needed == 0);
        CHECK(counter.calls == 0);
        outcomes[OUT_LIMIT_WORKSPACE]++;
        untouched = 1;
        break;
      case GSHSCENE_ERR_IO:
        CHECK(stream_target);
        outcomes[OUT_IO]++;
        break;
      case GSHSCENE_ERR_OOM:
        CHECK(counter.fail_at >= 0 || h_alloc);
        outcomes[OUT_OOM]++;
        break;
      default:
        CHECK(!"an unexpected result");
    }
    if (untouched && !stream_target) {
      CHECK(raster_hash(raster) == before);
    }
    if (untouched && stream_target) {
      CHECK(stream.writes == 0);
    }
    /* MK14: a masked group the caps carry in full is recorded. */
    for (size_t i = 0; list && result == GSHSCENE_OK && i < gshscene_list_count(list); i++) {
      const GSHSCENE_Item * it;
      CHECK(gshscene_list_item(list, i, &it) == GSHSCENE_OK);
      outcomes[OUT_MASK_RECORDED] += it->kind == GSHSCENE_ITEM_GROUP_PUSH && it->group.soft_mask &&
          (caps.flags & GSHSCENE_CAP_GROUP_SOFT_MASK) && !(gshscene_mask_required(it->group.soft_mask) & ~caps.mask_native);
    }
    /* Planning and drawing are functions of the list and the caps: where nothing is made to fail, a second render of the
     * request, on the same sink into a second raster, writes the same pixels and the same report (MK9). */
    if (!h_alloc && !h_cancel && !stream_target && !(h_request & 2) && !(h_caps & 16) &&
        (result == GSHSCENE_OK || result == GSHSCENE_ERR_REFUSED)) {
      GIMG_Raster * raster2 = NULL;
      GSHSCENE_Report * report2 = NULL;
      CHECK(gimg_raster_create(SIDE, SIDE, &GIMG_PIXEL_RGBA8, GIMG_RASTER_OWNED, NULL, 0, &raster2) == GIMG_OK);
      memset(gimg_raster_pixels(raster2), 0x5a, gimg_raster_stride_bytes(raster2) * SIDE);
      CHECK(gshscene_report_create(&alloc, &limits, &report2) == GSHSCENE_OK);
      GSHSCENE_Target target2 = target;
      target2.surface = raster2;
      GSHSCENE_Render_Request request2 = request;
      request2.target = &target2;
      request2.report = report2;
      progress.last = 0; /* one call per unit, counted again */
      GSHSCENE_Job job2;
      memset(&job2, 0, sizeof job2);
      GSHSCENE_Result begun2 = gshscene_sink_begin(sink, &request2, &job2);
      GSHSCENE_Job_Status st2;
      CHECK(gshscene_job_poll(&job2, &st2) == GSHSCENE_OK);
      int turns2 = 0;
      while (st2.state == GSHSCENE_JOB_RUNNING) {
        CHECK(gshscene_dump_sink_step(sink, NULL) == GSHSCENE_OK);
        CHECK(gshscene_job_poll(&job2, &st2) == GSHSCENE_OK);
        CHECK(++turns2 < 100000);
      }
      CHECK(begun2 == begun && st2.state != GSHSCENE_JOB_IDLE && st2.result == result);
      CHECK(raster_hash(raster2) == raster_hash(raster));
      GSHSCENE_Report_Summary sum2;
      CHECK(gshscene_report_summary(report2, &sum2) == GSHSCENE_OK);
      CHECK(sum2.counted == sum.counted && sum2.units_total == sum.units_total && sum2.units_processed == sum.units_processed &&
            sum2.units_done == sum.units_done && sum2.overflowed == sum.overflowed && sum2.work_max == sum.work_max);
      for (int k = 0; k < GSHSCENE_ENTRY_CLASS_COUNT; k++) {
        CHECK(sum2.by_class[k] == sum.by_class[k]);
      }
      CHECK(gshscene_report_count(report2) == gshscene_report_count(report));
      for (size_t k = 0; k < gshscene_report_count(report); k++) {
        GSHSCENE_Report_Entry x, y;
        CHECK(gshscene_report_entry(report, k, &x) == GSHSCENE_OK && gshscene_report_entry(report2, k, &y) == GSHSCENE_OK);
        CHECK(x.entry_class == y.entry_class && x.reason == y.reason && x.chain_count == y.chain_count && x.second == y.second &&
              x.depth == y.depth);
        CHECK(x.chain_count == 0 || memcmp(x.chain, y.chain, x.chain_count * sizeof *x.chain) == 0);
      }
      outcomes[OUT_MASK_REPLAYED]++;
      gshscene_report_destroy(report2);
      gimg_raster_destroy(raster2);
    }
  }
  /* Outside the damage and the extent, the raster is as it was. */
  if (!stream_target) {
    const unsigned char * px = gimg_raster_pixels_const(raster);
    for (int64_t y = 0; y < SIDE; y++) {
      for (int64_t x = 0; x < SIDE; x++) {
        int inside = 1;
        if (target.damage) {
          inside = inside && x >= damage.x0 && x < damage.x1 && y >= damage.y0 && y < damage.y1;
        }
        if (h_request & 128) {
          inside = inside && x >= 4 && x < 40 && y >= 4 && y < 44;
        }
        if (!inside) {
          const unsigned char * p = px + (size_t)y * gimg_raster_stride_bytes(raster) + (size_t)x * 4u;
          CHECK(p[0] == 0x5a && p[1] == 0x5a && p[2] == 0x5a && p[3] == 0x5a);
        }
      }
    }
  }
  (void)ties;
  counter.fail_at = -1;
  CHECK(gshscene_sink_destroy(sink) == GSHSCENE_OK);
  gshscene_report_destroy(report);
  gimg_raster_destroy(raster);
  free(workspace);
  gshscene_list_destroy(list);
  for (size_t i = 0; i < scene.held_count; i++) {
    gshscene_resource_release(scene.held[i]);
  }
  gshscene_store_destroy(scene.store);
  CHECK(counter.live == 0);
  return 0;
}
