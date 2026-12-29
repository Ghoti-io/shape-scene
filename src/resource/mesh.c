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
 * The mesh resource (mesh.h, ME1 to ME7): its validity, canonical form,
 * equality, hash and dump, the conversion of its colors at draw time, and the
 * one tessellation of its patches.
 */

#include <ghoti.io/shape-scene/macros.h>

#include "../internal.h"

#include <string.h>

/** The format of a mesh's hash and dump (resource.h). */
#define MESH_FORMAT_VERSION 1u

#define HEX(x) ((unsigned long long)(x))

size_t gshscene_mesh_points(uint32_t kind) {
  switch (kind) {
    case GSHSCENE_MESH_TRIANGLES:
      return 3;
    case GSHSCENE_MESH_COONS:
      return 12;
    case GSHSCENE_MESH_TENSOR:
      return 16;
    default:
      return 0;
  }
}

size_t gshscene_mesh_corners(uint32_t kind) {
  switch (kind) {
    case GSHSCENE_MESH_TRIANGLES:
      return 3;
    case GSHSCENE_MESH_COONS:
    case GSHSCENE_MESH_TENSOR:
      return 4;
    default:
      return 0;
  }
}

static double canonical_zero(double x) {
  return x == 0.0 ? 0.0 : x;
}

/** G14: zero, or a magnitude in the gradient's bounds. */
static int within(double x) {
  double m = x < 0.0 ? -x : x;
  return m == 0.0 || (m >= GSHSCENE_GRADIENT_VALUE_MIN && m <= GSHSCENE_GRADIENT_VALUE_MAX);
}

static int bounded(double x) {
  return x >= -GSHSCENE_MESH_VALUE_MAX && x <= GSHSCENE_MESH_VALUE_MAX;
}

static int same_bits(double a, double b) {
  return gshgeom_f64_bits(a) == gshgeom_f64_bits(b);
}

/* --- the canonical content ------------------------------------------------------- */

/** A corner or stop color by G3: the check, and the canonical paint in @p out. */
static GSHSCENE_Result check_color(const GSHSCENE_Store * store, const GSHSCENE_Paint * in, int target_space,
    GSHSCENE_Paint * out) {
  if (in->kind != GSHSCENE_PAINT_SOLID && in->kind != GSHSCENE_PAINT_FOREGROUND && in->kind != GSHSCENE_PAINT_PALETTE) {
    return GSHSCENE_ERR_INVALID;
  }
  GSHSCENE_Result result = gshscene_list_canonical_paint_valid(store, in, out);
  if (result != GSHSCENE_OK) {
    return result;
  }
  if (out->kind == GSHSCENE_PAINT_SOLID && !target_space && gshscene_color_space_is_target(&out->space)) {
    return GSHSCENE_ERR_INVALID;
  }
  return GSHSCENE_OK;
}

/**
 * Check @p in and write its canonical form to @p out, whose arrays are the ones given (room for the counts of @p in).
 * @p out->stops are not yet sorted.  The bounds (ME7) are decided by the caller through @p over.
 */
static GSHSCENE_Result canonical(const GSHSCENE_Store * store, const GSHSCENE_Mesh * in, GSHSCENE_Mesh * out,
    double * points, GSHSCENE_Paint * colors, double * params, GSHSCENE_Gradient_Stop * stops, int * over) {
  const size_t np = in->element_count * gshscene_mesh_points(in->kind);
  const size_t nc = in->element_count * gshscene_mesh_corners(in->kind);
  if (in->premultiplied > 1u || (in->map.dim != 2 && in->map.dim != 3) ||
      gshscene_list_canonical_map(&in->map, &out->map) != GSHSCENE_OK) {
    return GSHSCENE_ERR_INVALID;
  }
  GSHSCENE_Result result = gshscene_color_space_check(&in->space);
  if (result != GSHSCENE_OK) {
    return result;
  }
  const int target = gshscene_color_space_is_target(&in->space);
  *over = 0;
  for (size_t i = 0; i < 2 * np; i++) {
    if (!gshscene_finite(in->points[i])) {
      return GSHSCENE_ERR_INVALID;
    }
    *over |= !bounded(in->points[i]);
    points[i] = canonical_zero(in->points[i]);
  }
  for (size_t i = 0; i < nc; i++) {
    if (in->stop_count) {
      if (!gshscene_finite(in->params[i])) {
        return GSHSCENE_ERR_INVALID;
      }
      *over |= !bounded(in->params[i]);
      params[i] = canonical_zero(in->params[i]);
    } else {
      result = check_color(store, &in->colors[i], target, &colors[i]);
      if (result != GSHSCENE_OK) {
        return result;
      }
      *over |= !gshscene_color_bounded(colors[i].rgba);
    }
  }
  for (size_t i = 0; i < in->stop_count; i++) {
    if (!gshscene_finite(in->stops[i].offset)) {
      return GSHSCENE_ERR_INVALID;
    }
    result = check_color(store, &in->stops[i].color, target, &stops[i].color);
    if (result != GSHSCENE_OK) {
      return result;
    }
    stops[i].offset = canonical_zero(in->stops[i].offset);
    *over |= !within(stops[i].offset) || !gshscene_color_bounded(stops[i].color.rgba);
  }
  const double entries[6] = {out->map.m[0][0], out->map.m[0][1], out->map.m[1][0], out->map.m[1][1], out->map.t[0], out->map.t[1]};
  for (int i = 0; i < 6; i++) {
    *over |= !within(entries[i]);
  }
  out->kind = in->kind;
  out->element_count = in->element_count;
  out->points = np ? points : NULL;
  out->colors = nc && !in->stop_count ? colors : NULL;
  out->params = nc && in->stop_count ? params : NULL;
  out->stop_count = in->stop_count;
  out->stops = in->stop_count ? stops : NULL;
  out->space = in->space;
  out->premultiplied = in->premultiplied;
  return in->map.dim == 3 ? GSHSCENE_ERR_UNSUPPORTED : GSHSCENE_OK;
}

/** G2: sort by offset, stably (a merge sort through @p scratch). */
static void sort_stops(GSHSCENE_Gradient_Stop * stops, GSHSCENE_Gradient_Stop * scratch, size_t count) {
  for (size_t width = 1; width < count; width *= 2) {
    for (size_t lo = 0; lo < count; lo += 2 * width) {
      size_t mid = lo + width < count ? lo + width : count;
      size_t hi = mid + width < count ? mid + width : count;
      size_t a = lo, b = mid, k = lo;
      while (a < mid && b < hi) {
        scratch[k++] = stops[b].offset < stops[a].offset ? stops[b++] : stops[a++];
      }
      while (a < mid) {
        scratch[k++] = stops[a++];
      }
      while (b < hi) {
        scratch[k++] = stops[b++];
      }
    }
    memcpy(stops, scratch, count * sizeof *stops);
  }
}

/* --- hash and equality ---------------------------------------------------------- */

static void paint_hash(GSHGEOM_Hash * h, const GSHSCENE_Paint * paint) {
  gshgeom_hash_u8(h, (uint8_t)paint->kind);
  for (int k = 0; k < 4; k++) {
    gshgeom_hash_f64(h, paint->rgba[k]);
  }
  gshscene_space_hash(h, &paint->space);
  gshgeom_hash_u32(h, paint->entry);
}

static int paint_same(const GSHSCENE_Paint * a, const GSHSCENE_Paint * b) {
  if (a->kind != b->kind || a->entry != b->entry || !gshscene_space_equal(&a->space, &b->space)) {
    return 0;
  }
  for (int k = 0; k < 4; k++) {
    if (!same_bits(a->rgba[k], b->rgba[k])) {
      return 0;
    }
  }
  return 1;
}

static uint64_t content_hash(const GSHSCENE_Mesh * m) {
  const size_t np = m->element_count * gshscene_mesh_points(m->kind);
  const size_t nc = m->element_count * gshscene_mesh_corners(m->kind);
  GSHGEOM_Hash h;
  gshgeom_hash_init(&h);
  gshgeom_hash_u32(&h, MESH_FORMAT_VERSION);
  gshgeom_hash_u32(&h, (uint32_t)GSHSCENE_RESOURCE_MESH);
  gshgeom_hash_u8(&h, (uint8_t)m->kind);
  gshscene_space_hash(&h, &m->space);
  gshgeom_hash_u8(&h, (uint8_t)m->premultiplied);
  gshgeom_hash_u64(&h, gshgeom_map_hash(&m->map));
  gshgeom_hash_u64(&h, (uint64_t)m->element_count);
  gshgeom_hash_u64(&h, (uint64_t)m->stop_count);
  for (size_t i = 0; i < 2 * np; i++) {
    gshgeom_hash_f64(&h, m->points[i]);
  }
  for (size_t i = 0; i < nc; i++) {
    if (m->stop_count) {
      gshgeom_hash_f64(&h, m->params[i]);
    } else {
      paint_hash(&h, &m->colors[i]);
    }
  }
  for (size_t i = 0; i < m->stop_count; i++) {
    gshgeom_hash_f64(&h, m->stops[i].offset);
    paint_hash(&h, &m->stops[i].color);
  }
  return gshgeom_hash_value(&h);
}

int gshscene_mesh_matches(const GSHSCENE_Resource * resource, const void * source) {
  const GSHSCENE_Mesh * a = &resource->u.mesh.m;
  const GSHSCENE_Mesh * b = (const GSHSCENE_Mesh *)source;
  if (a->kind != b->kind || a->element_count != b->element_count || a->stop_count != b->stop_count ||
      a->premultiplied != b->premultiplied || !gshscene_space_equal(&a->space, &b->space) || a->map.kind != b->map.kind) {
    return 0;
  }
  for (int i = 0; i < 2; i++) {
    if (!same_bits(a->map.m[i][0], b->map.m[i][0]) || !same_bits(a->map.m[i][1], b->map.m[i][1]) ||
        !same_bits(a->map.t[i], b->map.t[i])) {
      return 0;
    }
  }
  const size_t np = a->element_count * gshscene_mesh_points(a->kind);
  const size_t nc = a->element_count * gshscene_mesh_corners(a->kind);
  for (size_t i = 0; i < 2 * np; i++) {
    if (!same_bits(a->points[i], b->points[i])) {
      return 0;
    }
  }
  for (size_t i = 0; i < nc; i++) {
    if (a->stop_count ? !same_bits(a->params[i], b->params[i]) : !paint_same(&a->colors[i], &b->colors[i])) {
      return 0;
    }
  }
  for (size_t i = 0; i < a->stop_count; i++) {
    if (!same_bits(a->stops[i].offset, b->stops[i].offset) || !paint_same(&a->stops[i].color, &b->stops[i].color)) {
      return 0;
    }
  }
  return 1;
}

/* --- build, free, intern -------------------------------------------------------------- */

static void note_paint(GSHSCENE_Resource * resource, const GSHSCENE_Paint * p) {
  if (p->kind == GSHSCENE_PAINT_FOREGROUND) {
    resource->u.mesh.foreground = 1;
  } else if (p->kind == GSHSCENE_PAINT_PALETTE && p->entry + 1u > resource->u.mesh.palette_need) {
    resource->u.mesh.palette_need = p->entry + 1u;
  }
}

/** A copy of @p count items of @p size, or NULL for none; @p ok is cleared when the allocation fails. */
static void * copy_array(const GSHSCENE_Allocator * alloc, const void * from, size_t count, size_t size, int * ok) {
  if (!count) {
    return NULL;
  }
  void * to = gshscene_alloc(alloc, gshscene_sat_mul(count, size));
  if (!to) {
    *ok = 0;
    return NULL;
  }
  memcpy(to, from, count * size);
  return to;
}

static GSHSCENE_Result build_mesh(GSHSCENE_Store * store, const void * source, GSHSCENE_Resource ** out) {
  const GSHSCENE_Mesh * m = (const GSHSCENE_Mesh *)source;
  GSHSCENE_Resource * resource = gshscene_store_new_resource(store, GSHSCENE_RESOURCE_MESH);
  if (!resource) {
    return GSHSCENE_ERR_OOM;
  }
  const size_t np = m->element_count * gshscene_mesh_points(m->kind);
  const size_t nc = m->element_count * gshscene_mesh_corners(m->kind);
  int ok = 1;
  resource->u.mesh.points = copy_array(&store->alloc, m->points, 2 * np, sizeof(double), &ok);
  resource->u.mesh.colors = copy_array(&store->alloc, m->colors, m->colors ? nc : 0, sizeof(GSHSCENE_Paint), &ok);
  resource->u.mesh.params = copy_array(&store->alloc, m->params, m->params ? nc : 0, sizeof(double), &ok);
  resource->u.mesh.stops = copy_array(&store->alloc, m->stops, m->stop_count, sizeof(GSHSCENE_Gradient_Stop), &ok);
  if (!ok) {
    gshscene_store_discard_resource(resource);
    return GSHSCENE_ERR_OOM;
  }
  resource->u.mesh.m = *m;
  resource->u.mesh.m.points = resource->u.mesh.points;
  resource->u.mesh.m.colors = resource->u.mesh.colors;
  resource->u.mesh.m.params = resource->u.mesh.params;
  resource->u.mesh.m.stops = resource->u.mesh.stops;
  for (size_t i = 0; m->colors && i < nc; i++) {
    note_paint(resource, &m->colors[i]);
  }
  for (size_t i = 0; i < m->stop_count; i++) {
    note_paint(resource, &m->stops[i].color);
  }
  *out = resource;
  return GSHSCENE_OK;
}

void gshscene_mesh_free(GSHSCENE_Resource * resource) {
  const GSHSCENE_Allocator * alloc = &resource->store->alloc;
  gshscene_free(alloc, resource->u.mesh.points);
  gshscene_free(alloc, resource->u.mesh.colors);
  gshscene_free(alloc, resource->u.mesh.params);
  gshscene_free(alloc, resource->u.mesh.stops);
}

GSHSCENE_Result gshscene_store_intern_mesh(
    GSHSCENE_Store * store, const GSHSCENE_Mesh * mesh, const GSHSCENE_Resource ** out) {
  if (!store || !mesh || !out || !gshscene_mesh_points(mesh->kind)) {
    return GSHSCENE_ERR_INVALID;
  }
  const size_t count = mesh->element_count;
  if ((count && (!mesh->points || (mesh->stop_count ? !mesh->params : !mesh->colors))) ||
      (mesh->stop_count ? mesh->colors != NULL : mesh->params != NULL) || (mesh->stop_count && !mesh->stops)) {
    return GSHSCENE_ERR_INVALID;
  }
  if (count > store->limits.max_resource_elements / gshscene_mesh_points(mesh->kind) ||
      mesh->stop_count > store->limits.max_resource_elements || mesh->stop_count > GSHSCENE_GRADIENT_STOPS_MAX) {
    return GSHSCENE_ERR_LIMIT;
  }
  const size_t np = count * gshscene_mesh_points(mesh->kind);
  const size_t nc = count * gshscene_mesh_corners(mesh->kind);
  const size_t ns = mesh->stop_count;
  int ok = 1;
  double * points = np ? gshscene_alloc(&store->alloc, gshscene_sat_mul(np, 2 * sizeof(double))) : NULL;
  GSHSCENE_Paint * colors = nc && !ns ? gshscene_alloc(&store->alloc, gshscene_sat_mul(nc, sizeof *colors)) : NULL;
  double * params = nc && ns ? gshscene_alloc(&store->alloc, gshscene_sat_mul(nc, sizeof *params)) : NULL;
  /* The canonical stops, then the sort's scratch. */
  GSHSCENE_Gradient_Stop * stops = ns ? gshscene_alloc(&store->alloc, 2 * ns * sizeof *stops) : NULL;
  ok = (!np || points) && (!(nc && !ns) || colors) && (!(nc && ns) || params) && (!ns || stops);
  GSHSCENE_Result result = GSHSCENE_ERR_OOM;
  if (ok) {
    GSHSCENE_Mesh m;
    int over = 0;
    memset(&m, 0, sizeof m);
    result = canonical(store, mesh, &m, points, colors, params, stops, &over);
    if (result == GSHSCENE_OK && over) {
      result = GSHSCENE_ERR_LIMIT; /* ME7, after every validity check */
    }
    if (result == GSHSCENE_OK) {
      sort_stops(stops, ns ? stops + ns : NULL, ns);
      size_t bytes = gshscene_sat_add(GSHSCENE_BYTES_BASE, gshscene_sat_mul(np, 2 * sizeof(double)));
      bytes = gshscene_sat_add(bytes, gshscene_sat_mul(nc, ns ? sizeof(double) : sizeof(GSHSCENE_Paint)));
      bytes = gshscene_sat_add(bytes, gshscene_sat_mul(ns, GSHSCENE_BYTES_PER_STOP));
      GSHSCENE_Probe probe = {GSHSCENE_RESOURCE_MESH, content_hash(&m), bytes, &m, build_mesh};
      result = gshscene_store_intern(store, &probe, out);
    }
  }
  gshscene_free(&store->alloc, stops);
  gshscene_free(&store->alloc, params);
  gshscene_free(&store->alloc, colors);
  gshscene_free(&store->alloc, points);
  return result;
}

GSHSCENE_Result gshscene_resource_mesh(const GSHSCENE_Resource * resource, GSHSCENE_Mesh * out) {
  if (!resource || !out || resource->kind != GSHSCENE_RESOURCE_MESH) {
    return GSHSCENE_ERR_INVALID;
  }
  *out = resource->u.mesh.m;
  return GSHSCENE_OK;
}

/* --- dump ------------------------------------------------------------------------------- */

static int dump_paint(FILE * out, const GSHSCENE_Paint * p) {
  if (fprintf(out, " paint=%u %016llx %016llx %016llx %016llx space=", (unsigned)p->kind,
          HEX(gshgeom_f64_bits(p->rgba[0])), HEX(gshgeom_f64_bits(p->rgba[1])), HEX(gshgeom_f64_bits(p->rgba[2])),
          HEX(gshgeom_f64_bits(p->rgba[3]))) < 0 ||
      gshscene_space_dump(out, &p->space) < 0 || fprintf(out, " entry=%u\n", (unsigned)p->entry) < 0) {
    return -1;
  }
  return 0;
}

int gshscene_mesh_dump(const GSHSCENE_Resource * resource, FILE * out) {
  const GSHSCENE_Mesh * m = &resource->u.mesh.m;
  const size_t np = gshscene_mesh_points(m->kind);
  const size_t nc = gshscene_mesh_corners(m->kind);
  if (fprintf(out, "mesh kind=%u space=", (unsigned)m->kind) < 0 || gshscene_space_dump(out, &m->space) < 0 ||
      fprintf(out, " premul=%u map=%016llx elements=%llu stops=%llu\n", (unsigned)m->premultiplied,
          HEX(gshgeom_map_hash(&m->map)), HEX(m->element_count), HEX(m->stop_count)) < 0) {
    return -1;
  }
  for (size_t e = 0; e < m->element_count; e++) {
    if (fputc('e', out) == EOF) {
      return -1;
    }
    for (size_t i = 2 * np * e; i < 2 * np * (e + 1); i++) {
      if (fprintf(out, " %016llx", HEX(gshgeom_f64_bits(m->points[i]))) < 0) {
        return -1;
      }
    }
    if (fputc('\n', out) == EOF) {
      return -1;
    }
    for (size_t i = nc * e; i < nc * (e + 1); i++) {
      if (m->stop_count ? fprintf(out, "t %016llx\n", HEX(gshgeom_f64_bits(m->params[i]))) < 0
                        : fputc('c', out) == EOF || dump_paint(out, &m->colors[i]) < 0) {
        return -1;
      }
    }
  }
  for (size_t i = 0; i < m->stop_count; i++) {
    if (fprintf(out, "s %016llx", HEX(gshgeom_f64_bits(m->stops[i].offset))) < 0 || dump_paint(out, &m->stops[i].color) < 0) {
      return -1;
    }
  }
  return 0;
}

/* --- G3: the colors at draw time --------------------------------------------------- */

static int resolve_ready(const GSHSCENE_Resource * mesh, const GSHSCENE_Color * foreground,
    const GSHSCENE_Resource * palette, const GSHSCENE_Color_Space * target_space) {
  return mesh && mesh->kind == GSHSCENE_RESOURCE_MESH && foreground && target_space &&
      (!palette || palette->kind == GSHSCENE_RESOURCE_PALETTE) && !gshscene_color_space_is_target(target_space) &&
      gshscene_color_space_check(target_space) == GSHSCENE_OK;
}

static GSHSCENE_Result resolve_one(const GSHSCENE_Paint * paint, const GSHSCENE_Color * foreground,
    const GSHSCENE_Resource * palette, const GSHSCENE_Color_Space * target_space, const GSHSCENE_Color_Space * into,
    double rgba[4]) {
  GSHSCENE_Color c;
  GSHSCENE_Result r = gshscene_paint_resolve(paint, foreground, palette, &c);
  if (r != GSHSCENE_OK) {
    return r;
  }
  const GSHSCENE_Color_Space * from = gshscene_color_space_is_target(&c.space) ? target_space : &c.space;
  gshscene_convert_straight(from, into, c.rgba, rgba);
  rgba[3] = c.rgba[3];
  return GSHSCENE_OK;
}

GSHSCENE_Result gshscene_mesh_corner_colors(const GSHSCENE_Resource * mesh, size_t element,
    const GSHSCENE_Color * foreground, const GSHSCENE_Resource * palette, const GSHSCENE_Color_Space * target_space,
    GSHSCENE_Color_Space * out_space, double out[GSHSCENE_MESH_CORNERS_MAX][4]) {
  if (!resolve_ready(mesh, foreground, palette, target_space) || !out || element >= mesh->u.mesh.m.element_count ||
      mesh->u.mesh.m.stop_count) {
    return GSHSCENE_ERR_INVALID;
  }
  const GSHSCENE_Mesh * m = &mesh->u.mesh.m;
  const GSHSCENE_Color_Space * into = gshscene_color_space_is_target(&m->space) ? target_space : &m->space;
  const size_t nc = gshscene_mesh_corners(m->kind);
  for (size_t i = 0; i < nc; i++) {
    GSHSCENE_Result r = resolve_one(&m->colors[element * nc + i], foreground, palette, target_space, into, out[i]);
    if (r != GSHSCENE_OK) {
      return r;
    }
  }
  if (out_space) {
    *out_space = *into;
  }
  return GSHSCENE_OK;
}

GSHSCENE_Result gshscene_mesh_resolve_stops(const GSHSCENE_Resource * mesh, const GSHSCENE_Color * foreground,
    const GSHSCENE_Resource * palette, const GSHSCENE_Color_Space * target_space, GSHSCENE_Color_Space * out_space,
    GSHSCENE_Resolved_Stop * out, size_t capacity) {
  if (!resolve_ready(mesh, foreground, palette, target_space) || capacity < mesh->u.mesh.m.stop_count ||
      (mesh->u.mesh.m.stop_count && !out)) {
    return GSHSCENE_ERR_INVALID;
  }
  if (mesh->u.mesh.palette_need && (!palette || mesh->u.mesh.palette_need > palette->u.palette.count)) {
    return GSHSCENE_ERR_REFUSED;
  }
  const GSHSCENE_Mesh * m = &mesh->u.mesh.m;
  const GSHSCENE_Color_Space * into = gshscene_color_space_is_target(&m->space) ? target_space : &m->space;
  for (size_t i = 0; i < m->stop_count; i++) {
    GSHSCENE_Result r = resolve_one(&m->stops[i].color, foreground, palette, target_space, into, out[i].rgba);
    if (r != GSHSCENE_OK) {
      return r;
    }
    out[i].offset = m->stops[i].offset;
  }
  if (out_space) {
    *out_space = *into;
  }
  return GSHSCENE_OK;
}

/* --- tessellation (ME2, ME3, ME5) ------------------------------------------------------ */

void gshscene_mesh_weights(uint32_t kind, double u, double v, double out[GSHSCENE_MESH_CORNERS_MAX]) {
  if (kind == GSHSCENE_MESH_TRIANGLES) {
    out[0] = 1.0 - u - v;
    out[1] = u;
    out[2] = v;
    out[3] = 0.0;
    return;
  }
  out[0] = (1.0 - u) * (1.0 - v);
  out[1] = (1.0 - u) * v;
  out[2] = u * v;
  out[3] = u * (1.0 - v);
}

/** Where each of points 1 to 16 goes: column (u) and row (v). */
static const uint8_t ORDER[16][2] = {{0, 0}, {0, 1}, {0, 2}, {0, 3}, {1, 3}, {2, 3}, {3, 3}, {3, 2}, {3, 1}, {3, 0},
    {2, 0}, {1, 0}, {1, 1}, {1, 2}, {2, 2}, {2, 1}};

/** A patch's control points after the map: p[column][row][xy]. */
typedef struct Patch {
  double p[4][4][2];
} Patch;

static void map_point(const GSHGEOM_Map * map, const double * xy, double out[2]) {
  const double x = xy[0], y = xy[1];
  out[0] = map->m[0][0] * x + map->m[0][1] * y + map->t[0];
  out[1] = map->m[1][0] * x + map->m[1][1] * y + map->t[1];
}

/** One inner point of a Coons patch (8.7.4.5.8): @p c the near corner, then its two neighbours and so on. */
static double coons_inner(double c, double n0, double n1, double f0, double f1, double o0, double o1, double d) {
  return (-4.0 * c + 6.0 * (n0 + n1) - 2.0 * (f0 + f1) + 3.0 * (o0 + o1) - d) / 9.0;
}

/** The control points of patch @p element under @p map; 0 when one is not finite. */
static int patch_of(const GSHSCENE_Mesh * m, size_t element, const GSHGEOM_Map * map, Patch * out) {
  const size_t np = gshscene_mesh_points(m->kind);
  const double * xy = m->points + 2 * np * element;
  for (size_t i = 0; i < np; i++) {
    map_point(map, xy + 2 * i, out->p[ORDER[i][0]][ORDER[i][1]]);
  }
  if (m->kind == GSHSCENE_MESH_COONS) {
    /* The equations are affine combinations (their weights sum to 1), so they hold after the map. */
    for (int k = 0; k < 2; k++) {
#define P(i, j) out->p[i][j][k]
      const double p11 = coons_inner(P(0, 0), P(0, 1), P(1, 0), P(0, 3), P(3, 0), P(3, 1), P(1, 3), P(3, 3));
      const double p12 = coons_inner(P(0, 3), P(0, 2), P(1, 3), P(0, 0), P(3, 3), P(3, 2), P(1, 0), P(3, 0));
      const double p21 = coons_inner(P(3, 0), P(3, 1), P(2, 0), P(3, 3), P(0, 0), P(0, 1), P(2, 3), P(0, 3));
      const double p22 = coons_inner(P(3, 3), P(3, 2), P(2, 3), P(3, 0), P(0, 3), P(0, 2), P(2, 0), P(0, 0));
      P(1, 1) = p11;
      P(1, 2) = p12;
      P(2, 1) = p21;
      P(2, 2) = p22;
#undef P
    }
  }
  for (int i = 0; i < 4; i++) {
    for (int j = 0; j < 4; j++) {
      if (!gshscene_finite(out->p[i][j][0]) || !gshscene_finite(out->p[i][j][1])) {
        return 0;
      }
    }
  }
  return 1;
}

static double magnitude(double x, double y) {
  return (x < 0.0 ? -x : x) + (y < 0.0 ? -y : y);
}

static double larger(double a, double b) {
  return a > b ? a : b;
}

/** The second difference of three points; the same bits with the first and last exchanged. */
static double bend(const double a[2], const double b[2], const double c[2]) {
  return magnitude((a[0] + c[0]) - 2.0 * b[0], (a[1] + c[1]) - 2.0 * b[1]);
}

/** The four edges: 0 is v = 0, 1 is v = 1 (both along u), 2 is u = 0, 3 is u = 1 (both along v). */
static void edge_of(const Patch * patch, int edge, double out[4][2]) {
  for (int k = 0; k < 4; k++) {
    const double * p = edge == 0 ? patch->p[k][0] : edge == 1 ? patch->p[k][3] : edge == 2 ? patch->p[0][k] : patch->p[3][k];
    out[k][0] = p[0];
    out[k][1] = p[1];
  }
}

/** The fewest halvings at which the chords of an edge are within @p tolerance; past the cap, the cap plus 1. */
static uint32_t edge_level(const Patch * patch, int edge, double tolerance) {
  double c[4][2];
  edge_of(patch, edge, c);
  double need = 0.75 * larger(bend(c[0], c[1], c[2]), bend(c[1], c[2], c[3]));
  uint32_t k = 0;
  while (k <= GSHSCENE_MESH_LEVEL_MAX && !(need <= tolerance)) {
    need *= 0.25;
    k++;
  }
  return k;
}

typedef struct Levels {
  uint32_t edge[4];
  uint32_t ku, kv;
} Levels;

static int patch_levels(const Patch * patch, double tolerance, Levels * out) {
  for (int e = 0; e < 4; e++) {
    out->edge[e] = edge_level(patch, e, tolerance);
    if (out->edge[e] > GSHSCENE_MESH_LEVEL_MAX) {
      return 0;
    }
  }
  /* The surface's second derivatives are bounded by 6 times the second differences (u u and v v) and 9 times the mixed. */
  double uu = 0.0, vv = 0.0, uv = 0.0;
  for (int a = 0; a < 4; a++) {
    for (int b = 0; b < 2; b++) {
      uu = larger(uu, bend(patch->p[b][a], patch->p[b + 1][a], patch->p[b + 2][a]));
      vv = larger(vv, bend(patch->p[a][b], patch->p[a][b + 1], patch->p[a][b + 2]));
    }
  }
  for (int i = 0; i < 3; i++) {
    for (int j = 0; j < 3; j++) {
      uv = larger(uv, magnitude((patch->p[i + 1][j + 1][0] - patch->p[i + 1][j][0]) - (patch->p[i][j + 1][0] - patch->p[i][j][0]),
                          (patch->p[i + 1][j + 1][1] - patch->p[i + 1][j][1]) - (patch->p[i][j + 1][1] - patch->p[i][j][1])));
    }
  }
  uint32_t ku = out->edge[0] > out->edge[1] ? out->edge[0] : out->edge[1];
  uint32_t kv = out->edge[2] > out->edge[3] ? out->edge[2] : out->edge[3];
  for (;;) {
    const double hu = 1.0 / (double)(1u << ku);
    const double hv = 1.0 / (double)(1u << kv);
    const double mixed = hu * hv * 9.0 * uv;
    const double a = hu * hu * 6.0 * uu + mixed;
    const double b = hv * hv * 6.0 * vv + mixed;
    if ((a + b) / 8.0 <= tolerance) {
      break;
    }
    if (ku < GSHSCENE_MESH_LEVEL_MAX && (a >= b || kv >= GSHSCENE_MESH_LEVEL_MAX)) {
      ku++;
    } else if (kv < GSHSCENE_MESH_LEVEL_MAX) {
      kv++;
    } else {
      return 0;
    }
  }
  out->ku = ku;
  out->kv = kv;
  return 1;
}

#define EDGE_POINTS ((1u << GSHSCENE_MESH_LEVEL_MAX) + 1u)

/**
 * The `2^level` chords of a cubic, each point by halving down to it: the middle of two points is their sum either way
 * round, so the edge read from its other end gives the same points.
 */
static void flatten_edge(double c[4][2], uint32_t level, double (*out)[2]) {
  const size_t n = (size_t)1 << level;
  out[0][0] = c[0][0];
  out[0][1] = c[0][1];
  out[n][0] = c[3][0];
  out[n][1] = c[3][1];
  for (size_t i = 1; i < n; i++) {
    double a[4][2];
    memcpy(a, c, sizeof a);
    size_t lo = 0;
    for (size_t half = n / 2; lo != i; half /= 2) {
      const int high = i >= lo + half;
      for (int k = 0; k < 2; k++) {
        const double q0 = 0.5 * a[0][k] + 0.5 * a[1][k];
        const double q1 = 0.5 * a[1][k] + 0.5 * a[2][k];
        const double q2 = 0.5 * a[2][k] + 0.5 * a[3][k];
        const double r0 = 0.5 * q0 + 0.5 * q1;
        const double r1 = 0.5 * q1 + 0.5 * q2;
        const double mid = 0.5 * r0 + 0.5 * r1;
        if (high) {
          a[0][k] = mid;
          a[1][k] = r1;
          a[2][k] = q2;
        } else {
          a[1][k] = q0;
          a[2][k] = r0;
          a[3][k] = mid;
        }
      }
      lo += high ? half : 0;
    }
    out[i][0] = a[0][0];
    out[i][1] = a[0][1];
  }
}

static void cubic_weights(double t, double b[4]) {
  const double s = 1.0 - t;
  b[0] = s * s * s;
  b[1] = 3.0 * t * s * s;
  b[2] = 3.0 * t * t * s;
  b[3] = t * t * t;
}

/** The flattened edges of one patch. */
typedef struct Edges {
  double p[4][EDGE_POINTS][2];
} Edges;

/**
 * The vertex (@p i, @p j) of the grid.  A vertex on a boundary takes the nearest point of that edge's own flattening, so
 * that the boundary of the triangles is exactly the edge's chords whatever the grid inside.
 */
static void grid_vertex(const Patch * patch, const Levels * lv, const Edges * edges, size_t i, size_t j,
    GSHSCENE_Mesh_Vertex * out) {
  const size_t nu = (size_t)1 << lv->ku;
  const size_t nv = (size_t)1 << lv->kv;
  int edge = -1;
  size_t at = 0;
  if (j == 0 || j == nv) {
    edge = j == 0 ? 0 : 1;
    at = i;
  } else if (i == 0 || i == nu) {
    edge = i == 0 ? 2 : 3;
    at = j;
  }
  if (edge >= 0) {
    const uint32_t shift = (edge < 2 ? lv->ku : lv->kv) - lv->edge[edge];
    const size_t k = (at + (shift ? (size_t)1 << (shift - 1) : 0)) >> shift;
    const double t = (double)k / (double)((size_t)1 << lv->edge[edge]);
    out->x = edges->p[edge][k][0];
    out->y = edges->p[edge][k][1];
    out->u = edge < 2 ? t : (edge == 2 ? 0.0 : 1.0);
    out->v = edge < 2 ? (edge == 0 ? 0.0 : 1.0) : t;
    return;
  }
  double bu[4], bv[4];
  out->u = (double)i / (double)nu;
  out->v = (double)j / (double)nv;
  cubic_weights(out->u, bu);
  cubic_weights(out->v, bv);
  out->x = 0.0;
  out->y = 0.0;
  for (int a = 0; a < 4; a++) {
    for (int b = 0; b < 4; b++) {
      out->x += patch->p[a][b][0] * bu[a] * bv[b];
      out->y += patch->p[a][b][1] * bu[a] * bv[b];
    }
  }
}

static int element_ready(const GSHSCENE_Resource * mesh, size_t element, const GSHGEOM_Map * map) {
  return mesh && mesh->kind == GSHSCENE_RESOURCE_MESH && map && map->dim == 2 && element < mesh->u.mesh.m.element_count;
}

GSHSCENE_Result gshscene_mesh_element_bounds(
    const GSHSCENE_Resource * mesh, size_t element, const GSHGEOM_Map * map, double box[4]) {
  if (!element_ready(mesh, element, map) || !box) {
    return GSHSCENE_ERR_INVALID;
  }
  const GSHSCENE_Mesh * m = &mesh->u.mesh.m;
  Patch patch;
  double triangle[3][2];
  const double * v = &triangle[0][0];
  size_t count = 3;
  if (m->kind == GSHSCENE_MESH_TRIANGLES) {
    for (size_t i = 0; i < 3; i++) {
      map_point(map, m->points + 6 * element + 2 * i, triangle[i]);
      if (!gshscene_finite(triangle[i][0]) || !gshscene_finite(triangle[i][1])) {
        return GSHSCENE_ERR_LIMIT;
      }
    }
  } else {
    if (!patch_of(m, element, map, &patch)) {
      return GSHSCENE_ERR_LIMIT;
    }
    v = &patch.p[0][0][0];
    count = 16;
  }
  box[0] = box[2] = v[0];
  box[1] = box[3] = v[1];
  for (size_t i = 1; i < count; i++) {
    box[0] = v[2 * i] < box[0] ? v[2 * i] : box[0];
    box[1] = v[2 * i + 1] < box[1] ? v[2 * i + 1] : box[1];
    box[2] = v[2 * i] > box[2] ? v[2 * i] : box[2];
    box[3] = v[2 * i + 1] > box[3] ? v[2 * i + 1] : box[3];
  }
  return GSHSCENE_OK;
}

GSHSCENE_Result gshscene_mesh_element_levels(const GSHSCENE_Resource * mesh, size_t element, const GSHGEOM_Map * map,
    double tolerance, uint32_t * ku, uint32_t * kv) {
  if (!element_ready(mesh, element, map) || !ku || !kv || !gshscene_finite(tolerance) || !(tolerance > 0.0)) {
    return GSHSCENE_ERR_INVALID;
  }
  if (mesh->u.mesh.m.kind == GSHSCENE_MESH_TRIANGLES) {
    double box[4];
    *ku = *kv = 0;
    return gshscene_mesh_element_bounds(mesh, element, map, box);
  }
  Patch patch;
  Levels lv;
  if (!patch_of(&mesh->u.mesh.m, element, map, &patch) || !patch_levels(&patch, tolerance, &lv)) {
    return GSHSCENE_ERR_LIMIT;
  }
  *ku = lv.ku;
  *kv = lv.kv;
  return GSHSCENE_OK;
}

GSHSCENE_Result gshscene_mesh_tessellate(const GSHSCENE_Resource * mesh, size_t element, const GSHGEOM_Map * map,
    double tolerance, GSHSCENE_Mesh_Triangle_Fn fn, void * ctx) {
  if (!element_ready(mesh, element, map) || !fn || !gshscene_finite(tolerance) || !(tolerance > 0.0)) {
    return GSHSCENE_ERR_INVALID;
  }
  const GSHSCENE_Mesh * m = &mesh->u.mesh.m;
  GSHSCENE_Mesh_Vertex out[3];
  if (m->kind == GSHSCENE_MESH_TRIANGLES) {
    static const double uv[3][2] = {{0.0, 0.0}, {1.0, 0.0}, {0.0, 1.0}};
    for (size_t i = 0; i < 3; i++) {
      double xy[2];
      map_point(map, m->points + 6 * element + 2 * i, xy);
      if (!gshscene_finite(xy[0]) || !gshscene_finite(xy[1])) {
        return GSHSCENE_ERR_LIMIT;
      }
      out[i].x = xy[0];
      out[i].y = xy[1];
      out[i].u = uv[i][0];
      out[i].v = uv[i][1];
    }
    (void)fn(ctx, out);
    return GSHSCENE_OK;
  }
  Patch patch;
  Levels lv;
  if (!patch_of(m, element, map, &patch) || !patch_levels(&patch, tolerance, &lv)) {
    return GSHSCENE_ERR_LIMIT;
  }
  Edges edges;
  for (int e = 0; e < 4; e++) {
    double c[4][2];
    edge_of(&patch, e, c);
    flatten_edge(c, lv.edge[e], edges.p[e]);
  }
  const size_t nu = (size_t)1 << lv.ku;
  const size_t nv = (size_t)1 << lv.kv;
  GSHSCENE_Mesh_Vertex rows[2][EDGE_POINTS];
  for (size_t i = 0; i <= nu; i++) {
    grid_vertex(&patch, &lv, &edges, i, 0, &rows[0][i]);
  }
  /* Rows of v outward, u along each: a later triangle is at a larger v, then a larger u (ME3). */
  for (size_t j = 1; j <= nv; j++) {
    const GSHSCENE_Mesh_Vertex * low = rows[(j - 1) & 1u];
    GSHSCENE_Mesh_Vertex * high = rows[j & 1u];
    for (size_t i = 0; i <= nu; i++) {
      grid_vertex(&patch, &lv, &edges, i, j, &high[i]);
    }
    for (size_t i = 0; i < nu; i++) {
      out[0] = low[i];
      out[1] = low[i + 1];
      out[2] = high[i + 1];
      if (fn(ctx, out)) {
        return GSHSCENE_OK;
      }
      out[1] = high[i + 1];
      out[2] = high[i];
      if (fn(ctx, out)) {
        return GSHSCENE_OK;
      }
    }
  }
  return GSHSCENE_OK;
}
