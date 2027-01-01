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
 * The contract layer (sink.h, S1 to S16): the sink object and its busy guard,
 * the validation of a request and a target, the planning pass, the job, the
 * walk over a list's expansion and the disposition predicate.
 */

#include <ghoti.io/shape-scene/macros.h>

#include "../internal.h"
#include "../rounding.h"
#include "sink_internal.h"

#include <ghoti.io/color/color.h>

#include <string.h>

/* --- the calling thread -------------------------------------------------------- */

uintptr_t gshscene_thread_token(void) {
  /* Never written: only its address is used, and each live thread has its own. */
  static _Thread_local unsigned char token;
  return (uintptr_t)&token;
}

/* --- the walk ------------------------------------------------------------------ */

/** The levels a walk of @p list needs: the list and each picture nested under it. */
static size_t walk_levels(const GSHSCENE_List * list) {
  return gshscene_sat_add(gshscene_list_picture_depth(list), 1);
}

size_t gshscene_expansion_bytes(const GSHSCENE_List * list) {
  if (!list) {
    return 0;
  }
  return gshscene_sat_mul(walk_levels(list), sizeof(const GSHSCENE_List *) + sizeof(size_t));
}

GSHSCENE_Result gshscene_expansion_init(GSHSCENE_Expansion * walk, const GSHSCENE_List * list, void * memory, size_t bytes) {
  if (!walk || !list || !memory || !gshscene_list_is_closed(list) || bytes < gshscene_expansion_bytes(list)) {
    return GSHSCENE_ERR_INVALID;
  }
  size_t levels = walk_levels(list);
  walk->lists = memory;
  walk->chain = (size_t *)(void *)((unsigned char *)memory + levels * sizeof(const GSHSCENE_List *));
  walk->capacity = levels;
  walk->lists[0] = list;
  walk->chain[0] = 0;
  walk->level = 1;
  walk->pending = 0;
  walk->plan = 0;
  return GSHSCENE_OK;
}

int gshscene_expansion_next(
    GSHSCENE_Expansion * walk, const GSHSCENE_Item ** out_item, const size_t ** out_chain, size_t * out_count) {
  if (!walk || !out_item || !out_chain || !out_count || walk->level == 0) {
    return 0;
  }
  /* Step past the unit the last call yielded: into its picture, or to the next item; then leave finished lists. */
  if (walk->pending == 2) {
    walk->chain[walk->level] = 0;
    walk->level++;
  } else if (walk->pending == 1) {
    walk->chain[walk->level - 1]++;
  }
  walk->pending = 0;
  while (walk->level > 0 && walk->chain[walk->level - 1] >= gshscene_list_count(walk->lists[walk->level - 1])) {
    walk->level--;
    if (walk->level > 0) {
      walk->chain[walk->level - 1]++;
    }
  }
  if (walk->level == 0) {
    return 0;
  }
  const GSHSCENE_Item * item = NULL;
  if (gshscene_list_item(walk->lists[walk->level - 1], walk->chain[walk->level - 1], &item) != GSHSCENE_OK) {
    walk->level = 0;
    return 0;
  }
  const GSHSCENE_List * picture = item->kind == GSHSCENE_ITEM_INSTANCE ? gshscene_resource_picture(item->resource) : NULL;
  if (walk->plan && item->kind == GSHSCENE_ITEM_GROUP_PUSH && gshscene_group_picture(item->group.soft_mask, item->group.filter)) {
    /* MK9, FL25: the planning pass alone enters a mask's picture (or, when the group has none, its filter's), as the unit after
     * the group's push; its content follows. */
    picture = gshscene_resource_picture(gshscene_group_picture(item->group.soft_mask, item->group.filter));
  }
  if (walk->plan && item->kind == GSHSCENE_ITEM_PROJECTIVE) {
    /* PJ9: likewise the picture of a projective item, whose items the sink draws for the texels. */
    picture = gshscene_resource_picture(item->resource);
  }
  if (walk->plan && (item->kind == GSHSCENE_ITEM_FILL || item->kind == GSHSCENE_ITEM_STROKE) &&
      item->paint.kind == GSHSCENE_PAINT_PATTERN && item->paint.resource &&
      item->paint.resource->kind == GSHSCENE_RESOURCE_PATTERN) {
    /* PT13: likewise a pattern's tile, as the units after the unit painted with it. */
    picture = gshscene_resource_picture(item->paint.resource->u.pattern.tile);
  }
  if (picture && walk->level < walk->capacity) {
    walk->lists[walk->level] = picture;
    walk->pending = 2;
  } else {
    walk->pending = 1;
  }
  *out_item = item;
  *out_chain = walk->chain;
  *out_count = walk->level;
  return 1;
}

/* --- the predicate of the planning pass (S6) ------------------------------------ */

/** Whether @p resource is a glyph run whose glyphs are named by a font. */
static int glyphs_from_font(const GSHSCENE_Resource * resource) {
  GSHSCENE_Glyph_Run run;
  return gshscene_resource_glyph_run(resource, &run) == GSHSCENE_OK && run.source == GSHSCENE_GLYPHS_FROM_FONT;
}

/**
 * The mask features @p group's mask needs and @p caps lack (MK9).  `SPACES` is dropped from the need when the mask's
 * render, luminance and (for a nonzero backdrop) backdrop spaces all resolve to the space the group composites in, which is
 * its blend space, or @p target_space when that is the target's; with neither known the need stays conservative.
 */
static uint32_t mask_missing(const GSHSCENE_Sink_Caps * caps, const GSHSCENE_Item * group, const GSHSCENE_Color_Space * target_space) {
  const GSHSCENE_Resource * mask = group->group.soft_mask;
  uint32_t need = gshscene_mask_required(mask);
  if (need & GSHSCENE_MASK_NATIVE_SPACES) {
    const GSHSCENE_Color_Space * enclosing =
        gshscene_color_space_is_target(&group->group.blend_space) ? target_space : &group->group.blend_space;
    GSHSCENE_Mask_Resolved r;
    if (enclosing && !gshscene_color_space_is_target(enclosing) && gshscene_mask_resolve(mask, enclosing, &r) == GSHSCENE_OK) {
      const GSHSCENE_Mask * m = &mask->u.mask.m;
      int backdrop = m->backdrop[0] != 0.0 || m->backdrop[1] != 0.0 || m->backdrop[2] != 0.0;
      int same = gshscene_space_equal(&r.render_space, enclosing) && gshscene_space_equal(&r.luminance_space, enclosing) &&
          (!backdrop || gshscene_space_equal(&r.backdrop_space, enclosing));
      if (same) {
        need &= ~GSHSCENE_MASK_NATIVE_SPACES;
      }
    }
  }
  return need & ~caps->mask_native;
}

/** The part code (report.h, `member`) of the first part of the union @p resource that is a glyph run from a font, in the order members, each with its inner clips; 0 for none. */
static size_t gshscene_union_first_font(const GSHSCENE_Resource * resource) {
  const size_t n = gshscene_resource_clip_union_count(resource);
  for (size_t i = 0; i < n; i++) {
    GSHSCENE_Clip_Member m;
    if (gshscene_resource_clip_union_member(resource, i, &m) != GSHSCENE_OK) {
      return 0;
    }
    if (glyphs_from_font(m.resource)) {
      return GSHSCENE_REPORT_MEMBER(i);
    }
    for (size_t k = 0; k < m.inner_count; k++) {
      if (glyphs_from_font(m.inner[k].resource)) {
        return GSHSCENE_REPORT_INNER(i, k);
      }
    }
  }
  return 0;
}

GSHSCENE_Disposition gshscene_caps_disposition_unit(const GSHSCENE_Sink_Caps * caps, const GSHSCENE_Item * item,
    const GSHGEOM_Map * instance_maps, size_t instance_count, const GSHGEOM_Map * target_map,
    const GSHSCENE_Color_Space * target_space, const GSHSCENE_Resource * palette) {
  GSHSCENE_Disposition d = {(GSHSCENE_Entry_Class)0, (GSHSCENE_Reason)0, 0};
  if (!caps || !item) {
    return d;
  }
  /* PH3: a placeholder draws nothing and is reported by the list alone, before every caps test: no sink claims the kind,
   * and a sink that does is no different. */
  if (item->kind == GSHSCENE_ITEM_PLACEHOLDER) {
    d.entry_class = item->placeholder.approximated ? GSHSCENE_ENTRY_APPROXIMATED : GSHSCENE_ENTRY_REFUSED;
    d.reason = GSHSCENE_REASON_PLACEHOLDER;
    d.detail = ((uint64_t)item->placeholder.source << 16) | (uint64_t)item->placeholder.code; /* PH4 */
    return d;
  }
  /* PJ9: a projective item needs the flag, whatever the kinds say; the reason names the feature before the generic one. */
  if (item->kind == GSHSCENE_ITEM_PROJECTIVE && !(caps->flags & GSHSCENE_CAP_PROJECTIVE)) {
    d.entry_class = GSHSCENE_ENTRY_REFUSED;
    d.reason = GSHSCENE_REASON_PROJECTIVE;
    return d;
  }
  uint32_t kind = (uint32_t)item->kind;
  if (kind >= 32 || !(caps->item_kinds & (UINT32_C(1) << kind))) {
    d.entry_class = GSHSCENE_ENTRY_REFUSED;
    d.reason = GSHSCENE_REASON_ITEM_KIND;
    return d;
  }
  /* A stroke's paint and centerline are a fill's: the same refusals (SK4, SK7).  A stroke that draws nothing (its notice,
   * SK8, SK9) requires nothing of its centerline (ST5): none of the three refusals that follow is made for it. */
  int painted = item->kind == GSHSCENE_ITEM_FILL || item->kind == GSHSCENE_ITEM_STROKE;
  int stroked_run = item->kind == GSHSCENE_ITEM_STROKE && item->resource && item->resource->kind == GSHSCENE_RESOURCE_GLYPH_RUN;
  int draws_nothing = stroked_run && gshscene_stroke_notice(item, instance_maps, instance_count, target_map);
  /* ST5 (1), X6: a stroke of a run from an unbound face is refused here, before the target is touched, since no route is
   * asked for a stroke (SK7) to refuse it. */
  if (stroked_run && !draws_nothing && item->resource->u.glyphs.run.source == GSHSCENE_GLYPHS_FROM_FONT &&
      !(item->resource->u.glyphs.run.face && item->resource->u.glyphs.run.face->u.face.bound)) {
    d.entry_class = GSHSCENE_ENTRY_REFUSED;
    d.reason = GSHSCENE_REASON_FACE_UNBOUND;
    return d;
  }
  /* ST5 (2) */
  if ((painted || item->kind == GSHSCENE_ITEM_CLIP_PUSH) && !(caps->flags & GSHSCENE_CAP_GLYPHS_FROM_FONT) &&
      !draws_nothing && glyphs_from_font(item->resource)) {
    d.entry_class = GSHSCENE_ENTRY_REFUSED;
    d.reason = GSHSCENE_REASON_GLYPH_SOURCE;
    return d;
  }
  /* CU24: a union clip push with a part that is a glyph run from a font needs the capability as a plain one does; the first such
   * part is named by the entry's `member` (the detail is its code, report.h). */
  if (item->kind == GSHSCENE_ITEM_CLIP_PUSH && !(caps->flags & GSHSCENE_CAP_GLYPHS_FROM_FONT) && item->resource &&
      item->resource->kind == GSHSCENE_RESOURCE_CLIP_UNION) {
    const size_t first = gshscene_union_first_font(item->resource);
    if (first) {
      d.entry_class = GSHSCENE_ENTRY_REFUSED;
      d.reason = GSHSCENE_REASON_GLYPH_SOURCE;
      d.detail = first;
      return d;
    }
  }
  /* S24, CU13: a union clip push.  A sink that does not draw unions refuses it, `CLIP_UNION`; one that draws only disjoint unions
   * refuses it when the one predicate (CU16) cannot show the members disjoint, `UNION_OVERLAP`, naming the first pair it could
   * not separate as `i << 16 | j` (or `i << 16 | i` for a member whose box could not be formed).  The refusals come before every
   * approximation, so the clip's block is skipped (S6) and nothing inside it is drawn unclipped. */
  if (item->kind == GSHSCENE_ITEM_CLIP_PUSH && item->resource && item->resource->kind == GSHSCENE_RESOURCE_CLIP_UNION) {
    if (!(caps->flags & GSHSCENE_CAP_CLIP_UNION)) {
      d.entry_class = GSHSCENE_ENTRY_REFUSED;
      d.reason = GSHSCENE_REASON_CLIP_UNION;
      return d;
    }
    if (!(caps->flags & GSHSCENE_CAP_CLIP_UNION_INNER)) {
      /* CI5: a member that carries inner clips needs a sink that draws them; one that does not refuses the push, `UNION_INNER`, naming the first. */
      const size_t n = gshscene_resource_clip_union_count(item->resource);
      for (size_t i = 0; i < n; i++) {
        GSHSCENE_Clip_Member member;
        if (gshscene_resource_clip_union_member(item->resource, i, &member) == GSHSCENE_OK && member.inner_count > 0) {
          d.entry_class = GSHSCENE_ENTRY_REFUSED;
          d.reason = GSHSCENE_REASON_UNION_INNER;
          d.detail = ((uint64_t)i << 16) | (uint64_t)i;
          return d;
        }
      }
    }
    if (!(caps->flags & GSHSCENE_CAP_CLIP_UNION_GENERAL)) {
      GSHSCENE_Union_Verdict verdict;
      if (gshscene_clip_union_disjoint(item, instance_maps, instance_count, target_map, &verdict) != GSHSCENE_OK ||
          !verdict.disjoint) {
        d.entry_class = GSHSCENE_ENTRY_REFUSED;
        d.reason = GSHSCENE_REASON_UNION_OVERLAP;
        d.detail = ((uint64_t)verdict.first << 16) | (uint64_t)verdict.second;
        return d;
      }
    }
  }
  const GSHSCENE_Resource * gradient = painted && item->paint.kind == GSHSCENE_PAINT_GRADIENT ? item->paint.resource : NULL;
  if (gradient) {
    /* S17: a kind the sink does not draw is refused, never drawn wrong. */
    uint32_t gk = gradient->u.gradient.g.kind;
    if (gk >= 32 || !(caps->gradient_kinds & (UINT32_C(1) << gk))) {
      d.entry_class = GSHSCENE_ENTRY_REFUSED;
      d.reason = GSHSCENE_REASON_GRADIENT;
      return d;
    }
    /* S17: and so are ends it cannot draw.  The modes are below GSHSCENE_EXTEND_COUNT: the store refused any other. */
    const uint32_t start = gradient->u.gradient.g.extend_start, end = gradient->u.gradient.g.extend_end;
    const uint32_t ends = (UINT32_C(1) << start) | (UINT32_C(1) << end) |
        (start != end ? GSHSCENE_GRADIENT_EXTENDS_DIFFERENT : 0);
    if (ends & ~caps->gradient_extends) {
      d.entry_class = GSHSCENE_ENTRY_REFUSED;
      d.reason = GSHSCENE_REASON_GRADIENT_EXTEND;
      d.detail = ends & ~caps->gradient_extends;
      return d;
    }
    /* G3, N14: a palette stop whose entry the palette in force does not have refuses the fill. */
    uint32_t need = gradient->u.gradient.palette_need;
    if (need && (!palette || palette->kind != GSHSCENE_RESOURCE_PALETTE || need > palette->u.palette.count)) {
      d.entry_class = GSHSCENE_ENTRY_REFUSED;
      d.reason = GSHSCENE_REASON_PALETTE_ENTRY;
      return d;
    }
  }
  const GSHSCENE_Resource * mesh = painted && item->paint.kind == GSHSCENE_PAINT_MESH && item->paint.resource &&
          item->paint.resource->kind == GSHSCENE_RESOURCE_MESH ? item->paint.resource : NULL;
  if (mesh) {
    /* ME6: a kind the sink does not draw is refused; the store refused any other value than the three. */
    if (!(caps->mesh_kinds & (UINT32_C(1) << mesh->u.mesh.m.kind))) {
      d.entry_class = GSHSCENE_ENTRY_REFUSED;
      d.reason = GSHSCENE_REASON_MESH;
      return d;
    }
    uint32_t need = mesh->u.mesh.palette_need;
    if (need && (!palette || palette->kind != GSHSCENE_RESOURCE_PALETTE || need > palette->u.palette.count)) {
      d.entry_class = GSHSCENE_ENTRY_REFUSED;
      d.reason = GSHSCENE_REASON_PALETTE_ENTRY;
      return d;
    }
  }
  const GSHSCENE_Resource * image_paint =
      painted && item->paint.kind == GSHSCENE_PAINT_IMAGE && item->paint.resource &&
          item->paint.resource->kind == GSHSCENE_RESOURCE_IMAGE_PAINT ? item->paint.resource : NULL;
  if (image_paint) {
    /* S21, IP15: an edge mode or a sample format the sink does not draw is refused, the missing ones named, and a sink with
     * no image capability at all is refused for all of them; never drawn wrong. */
    uint32_t have = (caps->image_extends & ((UINT32_C(1) << GSHSCENE_IMAGE_REQUIRED_FORMAT_SHIFT) - 1u)) |
        (caps->image_formats << GSHSCENE_IMAGE_REQUIRED_FORMAT_SHIFT);
    uint32_t missing = gshscene_image_required(item) & ~have;
    if (missing) {
      d.entry_class = GSHSCENE_ENTRY_REFUSED;
      d.reason = GSHSCENE_REASON_IMAGE;
      d.detail = missing;
      return d;
    }
    /* N14: a palette tint whose entry the palette in force does not have refuses the fill. */
    uint32_t need = image_paint->u.imagepaint.palette_need;
    if (need && (!palette || palette->kind != GSHSCENE_RESOURCE_PALETTE || need > palette->u.palette.count)) {
      d.entry_class = GSHSCENE_ENTRY_REFUSED;
      d.reason = GSHSCENE_REASON_PALETTE_ENTRY;
      return d;
    }
  }
  if (painted && item->paint.kind == GSHSCENE_PAINT_PATTERN && item->paint.resource &&
      item->paint.resource->kind == GSHSCENE_RESOURCE_PATTERN) {
    /* S22, PT13: a sink without the flag refuses the unit, whatever else is true of it. */
    if (!(caps->flags & GSHSCENE_CAP_PATTERN)) {
      d.entry_class = GSHSCENE_ENTRY_REFUSED;
      d.reason = GSHSCENE_REASON_PATTERN;
      return d;
    }
    /* PT8, N14: an uncolored pattern's palette tint whose entry the palette in force does not have refuses the unit. */
    const GSHSCENE_Pattern * p = &item->paint.resource->u.pattern.p;
    if (p->has_tint && p->tint.kind == GSHSCENE_PAINT_PALETTE &&
        (!palette || palette->kind != GSHSCENE_RESOURCE_PALETTE || p->tint.entry >= palette->u.palette.count)) {
      d.entry_class = GSHSCENE_ENTRY_REFUSED;
      d.reason = GSHSCENE_REASON_PALETTE_ENTRY;
      return d;
    }
  }
  const int hatched = item->kind == GSHSCENE_ITEM_FILL && item->paint.kind == GSHSCENE_PAINT_HATCH && item->paint.resource &&
      item->paint.resource->kind == GSHSCENE_RESOURCE_HATCH;
  if (hatched) {
    /* S23, HX14: a sink without the flag refuses the fill, whatever else is true of it. */
    if (!(caps->flags & GSHSCENE_CAP_HATCH)) {
      d.entry_class = GSHSCENE_ENTRY_REFUSED;
      d.reason = GSHSCENE_REASON_HATCH;
      return d;
    }
    /* HX1, N14: an ink named by a palette entry the palette in force does not have refuses the fill. */
    uint32_t need = item->paint.resource->u.hatch.palette_need;
    if (need && (!palette || palette->kind != GSHSCENE_RESOURCE_PALETTE || need > palette->u.palette.count)) {
      d.entry_class = GSHSCENE_ENTRY_REFUSED;
      d.reason = GSHSCENE_REASON_PALETTE_ENTRY;
      return d;
    }
  }
  if (painted && item->paint.kind == GSHSCENE_PAINT_PALETTE) {
    /* N14: the one resolution decides; the foreground is not read for a palette paint. */
    GSHSCENE_Color unused;
    GSHSCENE_Color resolved;
    gshscene_color_init(&unused);
    if (gshscene_paint_resolve(&item->paint, &unused, palette, &resolved) != GSHSCENE_OK) {
      d.entry_class = GSHSCENE_ENTRY_REFUSED;
      d.reason = GSHSCENE_REASON_PALETTE_ENTRY;
      return d;
    }
  }
  if (item->kind == GSHSCENE_ITEM_GROUP_PUSH &&
      (item->group.composite >= 32 || !(caps->composites & (UINT32_C(1) << item->group.composite)))) {
    d.entry_class = GSHSCENE_ENTRY_REFUSED;
    d.reason = GSHSCENE_REASON_COMPOSITE;
    return d;
  }
  /* S19: PDF's group fields, each refused without its cap, never drawn as the default group. */
  if (item->kind == GSHSCENE_ITEM_GROUP_PUSH) {
    GSHSCENE_Reason refused = (GSHSCENE_Reason)0;
    if (item->group.isolation != (uint32_t)GSHSCENE_ISOLATION_ISOLATED && !(caps->flags & GSHSCENE_CAP_GROUP_NON_ISOLATED)) {
      refused = GSHSCENE_REASON_GROUP_ISOLATION;
    } else if (item->group.knockout && !(caps->flags & GSHSCENE_CAP_GROUP_KNOCKOUT)) {
      refused = GSHSCENE_REASON_GROUP_KNOCKOUT;
    } else if (item->group.soft_mask && !(caps->flags & GSHSCENE_CAP_GROUP_SOFT_MASK)) {
      refused = GSHSCENE_REASON_SOFT_MASK;
    } else if (item->group.filter && !(caps->flags & GSHSCENE_CAP_GROUP_FILTER)) {
      refused = GSHSCENE_REASON_FILTER;
    } else if (item->group.soft_mask) {
      /* MK9: the features the mask needs and the sink lacks, named.  SPACES is needed only where a space differs from the
       * one the group composites in, when that one is known. */
      uint32_t missing = mask_missing(caps, item, target_space);
      if (missing) {
        d.entry_class = GSHSCENE_ENTRY_REFUSED;
        d.reason = GSHSCENE_REASON_MASK_FEATURE;
        d.detail = missing;
        return d;
      }
    }
    if (refused) {
      d.entry_class = GSHSCENE_ENTRY_REFUSED;
      d.reason = refused;
      return d;
    }
    if (item->group.filter) {
      /* D-FL11: the primitives and features the filter needs and the sink lacks, named; then the map (D-FL8). */
      const uint32_t lacks = (gshscene_filter_required(item->group.filter) |
          (item->group.filter_mode == (uint32_t)GSHSCENE_FILTER_MODE_BACKDROP ? GSHSCENE_FILTER_NATIVE_BACKDROP : 0u)) &
          ~caps->filter_native;
      if (lacks) {
        d.entry_class = GSHSCENE_ENTRY_REFUSED;
        d.reason = GSHSCENE_REASON_FILTER_PRIMITIVE;
        d.detail = lacks;
        return d;
      }
      if (gshscene_filter_needs_canonical(instance_maps, instance_count, target_map) &&
          !(caps->filter_native & GSHSCENE_FILTER_NATIVE_CANONICAL_SPACE)) {
        d.entry_class = GSHSCENE_ENTRY_REFUSED;
        d.reason = GSHSCENE_REASON_FILTER_MAP;
        return d;
      }
    }
  }
  /* S20, SK7, ST5 (3): a stroke of a run is one region of all its glyphs (SG13), which only a sink that says so unites. */
  if (stroked_run && !(caps->flags & GSHSCENE_CAP_STROKE_RUNS) && !draws_nothing) {
    d.entry_class = GSHSCENE_ENTRY_REFUSED;
    d.reason = GSHSCENE_REASON_STROKE_CENTERLINE;
    return d;
  }
  /* S20, SK11: the features the stroke requires and the sink does not emit, unless it expands; after every other
   * refusal and before any approximation, which would otherwise hide it. */
  if (item->kind == GSHSCENE_ITEM_STROKE) {
    uint32_t missing =
        gshscene_stroke_required(item, instance_maps, instance_count, target_map) & ~caps->stroke_native;
    /* LT5: a complex linetype's text or shape is drawn by no expansion, so a sink that expands still refuses it. */
    if (!(caps->flags & GSHSCENE_CAP_STROKE_EXPAND)) {
      /* every missing feature refuses */
    } else {
      missing &= GSHSCENE_STROKE_NATIVE_LINETYPE;
    }
    if (missing) {
      d.entry_class = GSHSCENE_ENTRY_REFUSED;
      d.reason = GSHSCENE_REASON_STROKE_STYLE;
      d.detail = missing;
      return d;
    }
  }
  /* HX14: the pen of a hatch is a stroke style's, and a sink that strokes the pieces refuses what it cannot express as SK11 does. */
  if (hatched && !(caps->flags & GSHSCENE_CAP_STROKE_EXPAND)) {
    uint32_t missing = gshscene_hatch_required(item, instance_maps, instance_count, target_map) & ~caps->stroke_native;
    if (missing) {
      d.entry_class = GSHSCENE_ENTRY_REFUSED;
      d.reason = GSHSCENE_REASON_STROKE_STYLE;
      d.detail = missing;
      return d;
    }
  }
  if (item->kind == GSHSCENE_ITEM_CLIP_PUSH && !(caps->flags & GSHSCENE_CAP_CLIP_AA)) {
    d.entry_class = GSHSCENE_ENTRY_APPROXIMATED;
    d.reason = GSHSCENE_REASON_CLIP_ALIASED;
    return d;
  }
  /* AA5: a fill or stroke that asks for no antialiasing, drawn by a sink that antialiases it. */
  if ((item->kind == GSHSCENE_ITEM_FILL || item->kind == GSHSCENE_ITEM_STROKE) &&
      ((item->antialias == (uint32_t)GSHSCENE_ANTIALIAS_NONE && !(caps->flags & GSHSCENE_CAP_ANTIALIAS_NONE)) ||
       (item->antialias == (uint32_t)GSHSCENE_ANTIALIAS_NONE_TOP_LEFT && !(caps->flags & GSHSCENE_CAP_ANTIALIAS_NONE_TOP_LEFT)))) {
    d.entry_class = GSHSCENE_ENTRY_APPROXIMATED;
    d.reason = GSHSCENE_REASON_ANTIALIAS;
    return d;
  }
  if (item->kind == GSHSCENE_ITEM_GROUP_PUSH && !(caps->flags & GSHSCENE_CAP_BLEND_SPACES) &&
      !gshscene_color_space_is_target(&item->group.blend_space) &&
      !(target_space && gshscene_space_equal(&item->group.blend_space, target_space))) {
    d.entry_class = GSHSCENE_ENTRY_APPROXIMATED;
    d.reason = GSHSCENE_REASON_BLEND_SPACE;
    return d;
  }
  if (gradient && !(caps->flags & GSHSCENE_CAP_GRADIENT_SPACES) &&
      !gshscene_color_space_is_target(&gradient->u.gradient.g.space) &&
      !(target_space && gshscene_space_equal(&gradient->u.gradient.g.space, target_space))) {
    d.entry_class = GSHSCENE_ENTRY_APPROXIMATED;
    d.reason = GSHSCENE_REASON_INTERPOLATION_SPACE;
    return d;
  }
  if (mesh && !(caps->flags & GSHSCENE_CAP_GRADIENT_SPACES) && !gshscene_color_space_is_target(&mesh->u.mesh.m.space) &&
      !(target_space && gshscene_space_equal(&mesh->u.mesh.m.space, target_space))) {
    const GSHSCENE_Reason spaces = GSHSCENE_REASON_INTERPOLATION_SPACE;
    d.entry_class = GSHSCENE_ENTRY_APPROXIMATED;
    d.reason = spaces;
    return d;
  }
  if (item->kind == GSHSCENE_ITEM_PROJECTIVE &&
      (((UINT32_C(1) << item->projective.magnify) | (UINT32_C(1) << item->projective.minify)) & ~caps->image_filters)) {
    /* PJ9: a pixel may need either filter (PJ6), so the item is judged on both. */
    d.entry_class = GSHSCENE_ENTRY_APPROXIMATED;
    d.reason = GSHSCENE_REASON_IMAGE_FILTER;
    return d;
  }
  if (image_paint) {
    /* IP15: among the approximations, the filter the item's map calls for, then the stated filter space.  A chain that cannot be
     * composed has no one filter: it is approximated when either is missing. */
    uint32_t filter = 0;
    uint32_t used;
    if (gshscene_image_filter_of(item, instance_maps, instance_count, target_map, &filter) == GSHSCENE_OK) {
      used = UINT32_C(1) << filter;
    } else {
      used = (UINT32_C(1) << image_paint->u.imagepaint.p.magnify) | (UINT32_C(1) << image_paint->u.imagepaint.p.minify);
    }
    if (used & ~caps->image_filters) {
      d.entry_class = GSHSCENE_ENTRY_APPROXIMATED;
      d.reason = GSHSCENE_REASON_IMAGE_FILTER;
      return d;
    }
    const GSHSCENE_Color_Space * fs = &image_paint->u.imagepaint.p.filter_space;
    if (!(caps->flags & GSHSCENE_CAP_IMAGE_FILTER_SPACES) && !gshscene_color_space_is_target(fs) &&
        !(target_space && gshscene_space_equal(fs, target_space))) {
      d.entry_class = GSHSCENE_ENTRY_APPROXIMATED;
      d.reason = GSHSCENE_REASON_IMAGE_FILTER_SPACE;
      return d;
    }
  }
  return d;
}

GSHSCENE_Disposition gshscene_caps_disposition(const GSHSCENE_Sink_Caps * caps, const GSHSCENE_Item * item,
    const GSHGEOM_Map * instance_maps, size_t instance_count, const GSHGEOM_Map * target_map,
    const GSHSCENE_Color_Space * target_space, const GSHSCENE_Resource * palette) {
  GSHSCENE_Disposition d =
      gshscene_caps_disposition_unit(caps, item, instance_maps, instance_count, target_map, target_space, palette);
  /* PT13: a pattern with a missing part is not the pattern, so a unit in the tile that the caps refuse refuses the unit
   * painted with it (the units in the tile are reported by the planning pass, each once). */
  if (!d.entry_class && caps && item && (item->kind == GSHSCENE_ITEM_FILL || item->kind == GSHSCENE_ITEM_STROKE) &&
      item->paint.kind == GSHSCENE_PAINT_PATTERN && item->paint.resource &&
      item->paint.resource->kind == GSHSCENE_RESOURCE_PATTERN &&
      gshscene_pattern_tile_refused(caps, item, instance_maps, instance_count, target_map, target_space, palette)) {
    d.entry_class = GSHSCENE_ENTRY_REFUSED;
    d.reason = GSHSCENE_REASON_PATTERN;
  }
  /* PT15: a pattern whose tile may draw past its cell, drawn by a sink that clips the tile to the cell, or whose extent is not known.  After the
   * refusals, which win; a tile refused whole is refused whether it overflows or not. */
  if (!d.entry_class && caps && item && (item->kind == GSHSCENE_ITEM_FILL || item->kind == GSHSCENE_ITEM_STROKE) &&
      item->paint.kind == GSHSCENE_PAINT_PATTERN && item->paint.resource &&
      item->paint.resource->kind == GSHSCENE_RESOURCE_PATTERN && item->paint.resource->u.pattern.p.overflow &&
      (!(caps->flags & GSHSCENE_CAP_PATTERN_OVERFLOW) || item->paint.resource->u.pattern.extent_state != 1)) {
    d.entry_class = GSHSCENE_ENTRY_APPROXIMATED;
    d.reason = GSHSCENE_REASON_PATTERN_OVERFLOW;
  }
  return d;
}

/* --- targets (S4) ----------------------------------------------------------------- */

int gshscene_target_kind_has_pixels(GSHSCENE_Target_Kind kind) {
  return kind == GSHSCENE_TARGET_RASTER || kind == GSHSCENE_TARGET_GPU_TEXTURE || kind == GSHSCENE_TARGET_GPU_SURFACE;
}

static int bytes_zero(const uint8_t * bytes, size_t count) {
  for (size_t i = 0; i < count; i++) {
    if (bytes[i] != 0) {
      return 0;
    }
  }
  return 1;
}

static int rect_zero(const GSHSCENE_Rect * r) {
  return r->x0 == 0 && r->y0 == 0 && r->x1 == 0 && r->y1 == 0;
}

/** A zero-filled map (dim 0, every entry zero): the target's default, the 2D identity. */
static int map_zero(const GSHGEOM_Map * map) {
  if (map->dim != 0 || map->kind != 0) {
    return 0;
  }
  for (int i = 0; i < 3; i++) {
    for (int j = 0; j < 3; j++) {
      if (map->m[i][j] != 0.0) {
        return 0;
      }
    }
    if (map->t[i] != 0.0) {
      return 0;
    }
  }
  return 1;
}

/**
 * Check a target and write its canonical copy (the map made the identity where it is zero, the extent the whole
 * surface where it is zero) and its resolved blend space.
 */
static GSHSCENE_Result target_check(const GSHSCENE_Target * target, GSHSCENE_Target * out, GSHSCENE_Color_Space * space) {
  if (!target || target->kind == 0 || target->kind >= GSHSCENE_TARGET_KIND_COUNT || !target->surface ||
      (target->flags & ~GSHSCENE_TARGET_FLAGS_ALL) || !bytes_zero(target->_reserved, sizeof target->_reserved) ||
      target->unit >= GSHSCENE_UNIT_COUNT || target->encoding >= GSHSCENE_ENCODING_COUNT) {
    return GSHSCENE_ERR_INVALID;
  }
  if (target->kind == GSHSCENE_TARGET_GPU_TEXTURE || target->kind == GSHSCENE_TARGET_GPU_SURFACE) {
    return GSHSCENE_ERR_UNSUPPORTED;
  }
  GSHSCENE_Target copy = *target;
  if (map_zero(&target->map)) {
    gshgeom_map_identity(2, &copy.map);
  } else if (target->map.dim != 2 || gshgeom_map_check(&target->map) != GSHGEOM_OK) {
    return GSHSCENE_ERR_INVALID;
  }
  GSHSCENE_Result result = gshscene_color_space_check(&target->blend_space);
  if (result != GSHSCENE_OK) {
    return result;
  }
  GSHSCENE_Color_Space resolved = target->blend_space;
  if (target->kind == GSHSCENE_TARGET_STREAM) {
    const GSHSCENE_Writer * writer = target->surface;
    if (!writer->write || target->unit == GSHSCENE_UNIT_DEFAULT || target->aa != 0 ||
        target->encoding != GSHSCENE_ENCODING_SOFTWARE || !rect_zero(&target->extent) || target->damage) {
      return GSHSCENE_ERR_INVALID;
    }
  } else {
    /* A raster: pixels, stored by the sink. */
    const GIMG_Raster * raster = target->surface;
    int64_t width = gimg_raster_width(raster);
    int64_t height = gimg_raster_height(raster);
    if ((target->unit != GSHSCENE_UNIT_DEFAULT && target->unit != GSHSCENE_UNIT_PIXEL) ||
        target->encoding != GSHSCENE_ENCODING_SOFTWARE || width <= 0 || height <= 0) {
      return GSHSCENE_ERR_INVALID;
    }
    if (target->aa != GSHSCENE_AA_BOX) {
      return GSHSCENE_ERR_UNSUPPORTED;
    }
    if (rect_zero(&target->extent)) {
      copy.extent.x1 = width; /* x0 and y0 are the zero the extent already holds */
      copy.extent.y1 = height;
    } else if (!(target->extent.x0 >= 0 && target->extent.x0 < target->extent.x1 && target->extent.x1 <= width &&
                   target->extent.y0 >= 0 && target->extent.y0 < target->extent.y1 && target->extent.y1 <= height)) {
      return GSHSCENE_ERR_INVALID;
    }
    if (gshscene_color_space_is_target(&resolved)) {
      const GCOL_Color_Info * info = gimg_raster_color_info_const(raster);
      if (info && (info->primaries_stated || info->transfer != GCOL_TRANSFER_UNKNOWN || info->icc_bytes ||
                      info->icc_size || info->icc_linked_path)) {
        result = gshscene_color_space_from_info(info, &resolved);
        if (result != GSHSCENE_OK) {
          return result;
        }
      }
    }
  }
  if (gshscene_color_space_is_target(&resolved)) {
    /* An undescribed raster, and a document that states no space: sRGB (S4). */
    resolved.primaries = GCOL_PRIMARIES_SRGB;
    resolved.transfer = GCOL_TRANSFER_SRGB; /* the gamma of the zero space is already 0 */
  }
  if (out) {
    *out = copy;
  }
  if (space) {
    *space = resolved;
  }
  return GSHSCENE_OK;
}

/* --- the sink object (S2, S3, S14) ---------------------------------------------- */

GSHSCENE_Result gshscene_sink_create(const GSHSCENE_Allocator * alloc, const GSHSCENE_Limits * limits,
    const GSHSCENE_Sink_Ops * ops, void * impl, GSHSCENE_Sink ** out) {
  if (!ops || !out || !ops->name || !ops->caps || !ops->begin || !ops->destroy) {
    return GSHSCENE_ERR_INVALID;
  }
  if (!alloc) {
    alloc = gshscene_allocator_default();
  }
  size_t max_jobs = limits && limits->max_jobs ? limits->max_jobs : GSHSCENE_LIMITS_DEFAULT_MAX_JOBS;
  GSHSCENE_Sink * sink = gshscene_calloc(alloc, 1, sizeof *sink);
  if (!sink) {
    return GSHSCENE_ERR_OOM;
  }
  sink->busy = max_jobs > SIZE_MAX / sizeof(void *) ? NULL : gshscene_calloc(alloc, max_jobs, sizeof(void *));
  if (!sink->busy) {
    gshscene_free(alloc, sink);
    return GSHSCENE_ERR_OOM;
  }
  if (GCU_MUTEX_CREATE(sink->lock) != 0) {
    gshscene_free(alloc, sink->busy);
    gshscene_free(alloc, sink);
    return GSHSCENE_ERR_OOM;
  }
  sink->alloc = *alloc;
  sink->ops = *ops;
  sink->impl = impl;
  sink->creator = gshscene_thread_token();
  sink->max_jobs = max_jobs; /* in_flight is the 0 calloc wrote */
  *out = sink;
  return GSHSCENE_OK;
}

const char * gshscene_sink_name(const GSHSCENE_Sink * sink) {
  return sink ? sink->ops.name : "";
}

/** Whether the calling thread may call @p sink, given the caps it states for @p caps' target (S14). */
static int thread_ok(const GSHSCENE_Sink * sink, const GSHSCENE_Sink_Caps * caps) {
  return !(caps->flags & GSHSCENE_CAP_THREAD_AFFINE) || gshscene_thread_token() == sink->creator;
}

/** Validate a target and ask the sink's caps for it. */
static GSHSCENE_Result caps_for(const GSHSCENE_Sink * sink, const GSHSCENE_Target * target, GSHSCENE_Target * copy,
    GSHSCENE_Color_Space * space, GSHSCENE_Sink_Caps * caps) {
  GSHSCENE_Result result = target_check(target, copy, space);
  if (result != GSHSCENE_OK) {
    return result;
  }
  GSHSCENE_Sink_Caps c;
  memset(&c, 0, sizeof c);
  result = sink->ops.caps(sink->impl, copy ? copy : target, &c);
  if (result != GSHSCENE_OK) {
    return result;
  }
  if ((c.flags & ~GSHSCENE_CAP_FLAGS_ALL) ||
      ((c.flags & GSHSCENE_CAP_CLIP_UNION_GENERAL) && !(c.flags & GSHSCENE_CAP_CLIP_UNION)) /* CU12 */ ||
      ((c.flags & GSHSCENE_CAP_CLIP_UNION_INNER) && !(c.flags & GSHSCENE_CAP_CLIP_UNION_GENERAL)) /* CI5 */ || (c.stroke_native & ~GSHSCENE_STROKE_NATIVE_ALL) ||
      (c.filter_native & ~GSHSCENE_FILTER_NATIVE_ALL) ||
      (c.image_filters & ~((UINT32_C(1) << GSHSCENE_IMAGE_FILTER_COUNT) - 1u)) ||
      (c.image_extends & ~((UINT32_C(1) << GSHSCENE_IMAGE_EXTEND_COUNT) - 1u)) || (c.image_formats & ~GSHSCENE_IMAGE_FORMAT_ALL) ||
      c.cancel_unit == 0 ||
      c.cancel_unit >= GSHSCENE_CANCEL_UNIT_COUNT ||
      !c.work_measure || !(c.flags & GSHSCENE_CAP_THREAD_AFFINE) != !sink->ops.thread_affine) {
    return GSHSCENE_ERR_INTERNAL;
  }
  *caps = c;
  return GSHSCENE_OK;
}

GSHSCENE_Result gshscene_sink_caps(
    const GSHSCENE_Sink * sink, const GSHSCENE_Target * target, GSHSCENE_Sink_Caps * out) {
  if (!sink || !target || !out) {
    return GSHSCENE_ERR_INVALID;
  }
  GSHSCENE_Target copy;
  GSHSCENE_Sink_Caps caps;
  GSHSCENE_Result result = caps_for(sink, target, &copy, NULL, &caps);
  if (result == GSHSCENE_OK) {
    *out = caps;
  }
  return result;
}

/** Validate a request's own fields (not its target). */
static GSHSCENE_Result request_check(const GSHSCENE_Render_Request * request) {
  if (!request || !request->list || !request->target || !request->report ||
      !gshscene_list_is_closed(request->list) || (request->flags & ~GSHSCENE_RENDER_FLAGS_ALL) ||
      !bytes_zero(request->_reserved, sizeof request->_reserved) ||
      (!request->workspace && request->workspace_bytes != 0)) {
    return GSHSCENE_ERR_INVALID;
  }
  return GSHSCENE_OK;
}

GSHSCENE_Result gshscene_sink_workspace_bytes(
    GSHSCENE_Sink * sink, const GSHSCENE_Render_Request * request, size_t * out) {
  if (!sink || !out) {
    return GSHSCENE_ERR_INVALID;
  }
  GSHSCENE_Result result = request_check(request);
  if (result != GSHSCENE_OK) {
    return result;
  }
  GSHSCENE_Render_Request r = *request;
  GSHSCENE_Target copy;
  GSHSCENE_Sink_Caps caps;
  result = caps_for(sink, request->target, &copy, NULL, &caps);
  if (result != GSHSCENE_OK) {
    return result;
  }
  if (!(caps.flags & GSHSCENE_CAP_CALLER_MEMORY) || !sink->ops.workspace_bytes) {
    return GSHSCENE_ERR_REFUSED;
  }
  r.target = &copy;
  size_t bytes = 0;
  /* A workspace the request brings is sized first, allocating nothing (the op as a render calls it); one too small
   * gives only a bound past it, so the exact need is then asked without one, where the sink may allocate (S9). */
  if (r.workspace) {
    r.flags |= GSHSCENE_RENDER_CALLER_MEMORY;
    result = sink->ops.workspace_bytes(sink->impl, &r, &bytes);
    if (result != GSHSCENE_OK) {
      return result;
    }
    if (bytes <= r.workspace_bytes) {
      *out = bytes;
      return GSHSCENE_OK;
    }
  }
  r.flags &= ~GSHSCENE_RENDER_CALLER_MEMORY;
  r.workspace = NULL;
  r.workspace_bytes = 0;
  result = sink->ops.workspace_bytes(sink->impl, &r, &bytes);
  if (result == GSHSCENE_OK) {
    *out = bytes;
  }
  return result;
}

/** Take @p surface for a job: refused when it is busy or the sink is full. */
static GSHSCENE_Result surface_take(GSHSCENE_Sink * sink, const void * surface) {
  GSHSCENE_Result result = GSHSCENE_OK;
  GCU_MUTEX_LOCK(sink->lock);
  size_t free_slot = sink->max_jobs;
  for (size_t i = 0; i < sink->max_jobs; i++) {
    if (sink->busy[i] == surface) {
      result = GSHSCENE_ERR_INVALID;
      break;
    }
    if (!sink->busy[i] && free_slot == sink->max_jobs) {
      free_slot = i;
    }
  }
  if (result == GSHSCENE_OK) {
    if (free_slot == sink->max_jobs) {
      result = GSHSCENE_ERR_LIMIT;
    } else {
      sink->busy[free_slot] = surface;
      sink->in_flight++;
    }
  }
  GCU_MUTEX_UNLOCK(sink->lock);
  return result;
}

static void surface_give(GSHSCENE_Sink * sink, const void * surface) {
  GCU_MUTEX_LOCK(sink->lock);
  for (size_t i = 0; i < sink->max_jobs; i++) {
    if (sink->busy[i] == surface) {
      sink->busy[i] = NULL;
      sink->in_flight--;
      break;
    }
  }
  GCU_MUTEX_UNLOCK(sink->lock);
}

/* --- the job (S3) --------------------------------------------------------------- */

const GSHSCENE_Render_Request * gshscene_job_request(const GSHSCENE_Job * job) {
  return job ? &job->request : NULL;
}

const GSHSCENE_Sink_Caps * gshscene_job_caps(const GSHSCENE_Job * job) {
  return job ? &job->caps : NULL;
}

const GSHSCENE_Color_Space * gshscene_job_target_space(const GSHSCENE_Job * job) {
  return job ? &job->target_space : NULL;
}

void * gshscene_job_impl_state(const GSHSCENE_Job * job) {
  return job ? job->impl_state : NULL;
}

void gshscene_job_set_impl_state(GSHSCENE_Job * job, void * state) {
  if (job) {
    job->impl_state = state;
  }
}

uint64_t gshscene_job_impl_value(const GSHSCENE_Job * job) {
  return job ? job->impl_value : 0;
}

void gshscene_job_set_impl_value(GSHSCENE_Job * job, uint64_t value) {
  if (job) {
    job->impl_value = value;
  }
}

void gshscene_job_work(GSHSCENE_Job * job, uint64_t amount) {
  if (job) {
    job->work = job->work > UINT64_MAX - amount ? UINT64_MAX : job->work + amount;
  }
}

int gshscene_job_checkpoint(GSHSCENE_Job * job) {
  if (!job) {
    return 0;
  }
  if (job->work > job->work_max) {
    job->work_max = job->work;
  }
  job->work = 0;
  return gshscene_cancel_is_set(job->request.cancel);
}

int gshscene_job_unit(GSHSCENE_Job * job, size_t units_processed, size_t units_done) {
  if (!job) {
    return 0;
  }
  gcu_atomic_size_store(&job->units_processed, units_processed);
  gcu_atomic_size_store(&job->units_done, units_done);
  if (job->request.progress) {
    job->request.progress(job->request.progress_ctx, job, units_processed);
  }
  if (job->caps.cancel_unit == GSHSCENE_CANCEL_BETWEEN_UNITS) {
    return gshscene_job_checkpoint(job);
  }
  return 0;
}

void gshscene_job_set_frame_bytes(GSHSCENE_Job * job, uint64_t bytes) {
  if (job && bytes > job->frame_bytes) {
    job->frame_bytes = bytes;
  }
}

GSHSCENE_Result gshscene_job_report(GSHSCENE_Job * job, GSHSCENE_Entry_Class entry_class, GSHSCENE_Reason reason,
    const size_t * chain, size_t chain_count) {
  if (!job || !job->request.report || entry_class < GSHSCENE_ENTRY_REFUSED ||
      entry_class >= GSHSCENE_ENTRY_CLASS_COUNT || reason < GSHSCENE_REASON_ITEM_KIND ||
      reason >= GSHSCENE_REASON_COUNT || (!chain && chain_count)) {
    return GSHSCENE_ERR_INVALID;
  }
  return gshscene_report_add(job->request.report, entry_class, reason, chain, chain_count, 0, 0.0);
}

GSHSCENE_Result gshscene_job_report_glyph(GSHSCENE_Job * job, GSHSCENE_Entry_Class entry_class, GSHSCENE_Reason reason,
    const size_t * chain, size_t chain_count, size_t glyph) {
  if (!job || !job->request.report || entry_class < GSHSCENE_ENTRY_REFUSED ||
      entry_class >= GSHSCENE_ENTRY_CLASS_COUNT || reason < GSHSCENE_REASON_ITEM_KIND ||
      reason >= GSHSCENE_REASON_COUNT || (!chain && chain_count)) {
    return GSHSCENE_ERR_INVALID;
  }
  return gshscene_report_add(job->request.report, entry_class, reason, chain, chain_count, glyph, 0.0);
}

GSHSCENE_Result gshscene_job_report_part(GSHSCENE_Job * job, GSHSCENE_Entry_Class entry_class, GSHSCENE_Reason reason,
    const size_t * chain, size_t chain_count, size_t glyph, size_t member) {
  if (!job || !job->request.report || entry_class < GSHSCENE_ENTRY_REFUSED ||
      entry_class >= GSHSCENE_ENTRY_CLASS_COUNT || reason < GSHSCENE_REASON_ITEM_KIND ||
      reason >= GSHSCENE_REASON_COUNT || (!chain && chain_count) || member == 0) {
    return GSHSCENE_ERR_INVALID;
  }
  return gshscene_report_add_part(job->request.report, entry_class, reason, chain, chain_count, glyph, member, 0.0);
}

void gshscene_job_complete(GSHSCENE_Job * job, GSHSCENE_Result result, const size_t * chain, size_t chain_count,
    const char * reason) {
  if (!job || gcu_atomic_int_load(&job->state) != GSHSCENE_JOB_RUNNING) {
    return;
  }
  if (job->work > job->work_max) {
    job->work_max = job->work;
  }
  GSHSCENE_Report * report = job->request.report;
  GSHSCENE_Report_Summary * s = &report->summary;
  s->units_total = job->units_total;
  s->units_processed = gcu_atomic_size_load(&job->units_processed);
  s->units_done = gcu_atomic_size_load(&job->units_done);
  s->frame_bytes = job->frame_bytes;
  s->work_max = job->work_max;
  s->static_bytes = job->sink->ops.static_bytes ? job->sink->ops.static_bytes(job->sink->impl) : 0;
  gshscene_report_seal(report, result, chain, chain_count, reason);
  result = s->result;
  job->result = (int)result;
  gcu_atomic_int_store(&report->busy, 0);
  if (job->holds_surface) {
    surface_give(job->sink, job->target.surface);
  }
  if (job->request.on_complete) {
    job->request.on_complete(job->request.on_complete_ctx, job, result);
  }
  gcu_atomic_int_store(&job->state, GSHSCENE_JOB_DONE);
}

/* --- the planning pass (S6) --------------------------------------------------------- */

/** The report reason of a tie's reason. */
static GSHSCENE_Reason tie_reason(GSHSCENE_Tie_Reason reason) {
  switch (reason) {
    case GSHSCENE_TIE_LAYER:
      return GSHSCENE_REASON_TIE_LAYER;
    case GSHSCENE_TIE_PATH:
      return GSHSCENE_REASON_TIE_PATH;
    default:
      return GSHSCENE_REASON_TIE_DECLARED;
  }
}

/** Forward the ties of @p list, whose items are keyed by @p chain with the last index replaced. */
static GSHSCENE_Result plan_ties(GSHSCENE_Report * report, const GSHSCENE_List * list, size_t * chain, size_t count) {
  size_t ties = gshscene_list_tie_count(list);
  for (size_t i = 0; i < ties; i++) {
    const GSHSCENE_Tie * tie = NULL;
    if (gshscene_list_tie(list, i, &tie) != GSHSCENE_OK) {
      return GSHSCENE_ERR_INTERNAL;
    }
    chain[count - 1] = tie->first;
    GSHSCENE_Result result = gshscene_report_add(report, GSHSCENE_ENTRY_RESOLVED_AMBIGUITY, tie_reason(tie->reason),
        chain, count, tie->second, tie->depth);
    if (result != GSHSCENE_OK) {
      return result;
    }
  }
  return GSHSCENE_OK;
}

/**
 * The route of a fill or clip push of a run from a font (glyph.h), when its map composes: the item's map goes in at
 * @p maps[count - 1], after the enclosing instances' (AD-24, as a sink composes them).  @return 1 and @p route, or 0
 * for anything else (an item that is not such a run, or a map past shape-geometry's bounds, which the sink meets as
 * its own limit).
 */
static int plan_route(const GSHSCENE_Job * job, const GSHSCENE_Item * item, GSHGEOM_Map * maps, size_t count,
    const GSHGEOM_Map * target, GSHSCENE_Glyph_Route * route) {
  GSHSCENE_Glyph_Run run;
  if ((item->kind != GSHSCENE_ITEM_FILL && item->kind != GSHSCENE_ITEM_CLIP_PUSH) ||
      gshscene_resource_glyph_run(item->resource, &run) != GSHSCENE_OK || run.source != GSHSCENE_GLYPHS_FROM_FONT) {
    return 0;
  }
  maps[count - 1] = item->map;
  GSHGEOM_Map composed;
  if (gshgeom_map_compose_chain(maps, count, target, &composed) != GSHGEOM_OK) {
    return 0;
  }
  return gshscene_glyph_route(item->resource, &composed, job->target.kind, route) == GSHSCENE_OK;
}

/**
 * CU24: the entries of the parts of a union clip push that are runs from a font, the run-level ones (a face with no provider, the hint
 * status) with the chain of the push and the part's code as `member`.  @p maps holds the enclosing levels' maps below @p count - 1.
 * @p stop is set when a part is refused: the block is skipped.
 */
static GSHSCENE_Result plan_union_parts(const GSHSCENE_Job * job, const GSHSCENE_Item * item, GSHGEOM_Map * maps, size_t count,
    const GSHGEOM_Map * target, const size_t * chain, size_t chain_count, int * stop) {
  GSHSCENE_Report * report = job->request.report;
  const size_t n = gshscene_resource_clip_union_count(item->resource);
  *stop = 0;
  for (size_t i = 0; i < n; i++) {
    GSHSCENE_Clip_Member info;
    if (gshscene_resource_clip_union_member(item->resource, i, &info) != GSHSCENE_OK) {
      return GSHSCENE_ERR_INTERNAL;
    }
    for (size_t k = 0; k <= info.inner_count; k++) {
      GSHSCENE_Item part;
      GSHSCENE_Result r = k == 0 ? gshscene_clip_union_member_item(item, i, &part) : gshscene_clip_union_inner_item(item, i, k - 1u, &part);
      if (r != GSHSCENE_OK) {
        continue; /* a map past the bounds: the sink meets it as its own limit */
      }
      GSHSCENE_Glyph_Route route;
      if (!plan_route(job, &part, maps, count, target, &route) || !route.entry_class) {
        continue;
      }
      const size_t code = k == 0 ? GSHSCENE_REPORT_MEMBER(i) : GSHSCENE_REPORT_INNER(i, k - 1u);
      r = gshscene_report_add_part(report, (GSHSCENE_Entry_Class)route.entry_class, (GSHSCENE_Reason)route.reason, chain,
          chain_count, 0, code, 0.0);
      if (r != GSHSCENE_OK) {
        return r;
      }
      if (route.entry_class == GSHSCENE_ENTRY_REFUSED) {
        *stop = 1;
      }
    }
  }
  return GSHSCENE_OK;
}

/**
 * Walk the list against the caps: every refusal and approximation the caps decide, the notice of each gradient fill
 * and each stroke that draws nothing (S17, S20), the entry of each run from a font's route (never a stroke's, SK7),
 * every tie.  @p refused is set to the refusals found.
 */
static GSHSCENE_Result plan(GSHSCENE_Job * job, size_t * refused) {
  GSHSCENE_Report * report = job->request.report;
  const GSHSCENE_List * list = job->request.list;
  size_t walk_bytes = gshscene_expansion_bytes(list);
  size_t levels = walk_levels(list);
  /* The walk's memory, then room for a chain to key the ties by, the maps each level starts after and the level of the texel
   * grid each is drawn on (PJ9), then the maps: a level adds one (an instance's or a mask's placement) or, for a unit painted with
   * a pattern, two (its map and the pattern's, so that each is tested on its own doubles, PT10); and a projective item's
   * picture a target map of its own, the translation of PJ4. */
  size_t key_bytes = gshscene_sat_mul(levels, sizeof(size_t));
  size_t at_base = gshscene_sat_add(walk_bytes, key_bytes);
  size_t at_from = gshscene_sat_add(at_base, key_bytes);
  size_t at_texl = gshscene_sat_add(at_from, key_bytes);
  /* The maps start on a 16-byte boundary of the scratch (which the allocator aligns), whatever a pointer's size. */
  size_t at_maps = gshscene_sat_add(at_texl, key_bytes + 15u) & ~(size_t)15u;
  unsigned char * memory = gshscene_report_scratch(
      report, gshscene_sat_add(at_maps, gshscene_sat_mul(gshscene_sat_mul(levels, 3u), sizeof(GSHGEOM_Map))));
  if (!memory) {
    return GSHSCENE_ERR_OOM;
  }
  size_t * key = (size_t *)(void *)(memory + walk_bytes);
  size_t * base = (size_t *)(void *)(memory + at_base); /* base[l]: the maps before the items of level l + 1 */
  size_t * from = (size_t *)(void *)(memory + at_from); /* from[l]: the first of them that applies to those items (PJ9) */
  size_t * texl = (size_t *)(void *)(memory + at_texl); /* texl[l]: 1 + the level whose texture map is their target's, or 0 */
  GSHGEOM_Map * maps = (GSHGEOM_Map *)(void *)(memory + at_maps);
  GSHGEOM_Map * tex_maps = maps + 2u * levels;
  GSHSCENE_Expansion walk;
  GSHSCENE_Result result = gshscene_expansion_init(&walk, list, memory, walk_bytes);
  if (result != GSHSCENE_OK) {
    return result;
  }
  walk.plan = 1; /* MK9, PT13, PJ9: the plan alone enters a mask's picture, a pattern's tile and a projective item's picture, so a refusal inside one is not silent */
  base[0] = 0;
  from[0] = 0;
  texl[0] = 0;
  result = plan_ties(report, list, key, 1); /* plan_ties writes key[0] */
  if (result != GSHSCENE_OK) {
    return result;
  }
  *refused = 0;
  GSHSCENE_Skip skip = {0, 0, 0};
  const GSHSCENE_Item * item;
  const size_t * chain;
  size_t count;
  while (gshscene_expansion_next(&walk, &item, &chain, &count)) {
    if (gshscene_skip_step(&skip, item, count)) {
      continue;
    }
    size_t outer = base[count - 1]; /* the maps of the enclosing levels */
    /* PJ9: inside a projective item's picture the chain is the picture's own placements and the target is its texel grid's. */
    const size_t first = from[count - 1];
    const GSHGEOM_Map * target = texl[count - 1] ? &tex_maps[texl[count - 1] - 1u] : &job->target.map;
    GSHGEOM_Map * mp = maps + first;
    const size_t no = outer - first;
    GSHSCENE_Disposition d = gshscene_caps_disposition(
        &job->caps, item, mp, no, target, &job->target_space, gshscene_list_palette(list));
    if (d.entry_class) {
      /* A stroke refused for its style names the missing features (SK11), a placeholder its source and code (PH4); every
      * other entry's second is 0. */
      const int part = d.reason == GSHSCENE_REASON_GLYPH_SOURCE; /* its detail is a union part's code (CU24), else 0 */
      result = gshscene_report_add_part(report, d.entry_class, d.reason, chain, count, part ? 0 : (size_t)d.detail,
          part ? (size_t)d.detail : 0, 0.0);
      if (result != GSHSCENE_OK) {
        return result;
      }
    }
    int pattern = (item->kind == GSHSCENE_ITEM_FILL || item->kind == GSHSCENE_ITEM_STROKE) &&
        item->paint.kind == GSHSCENE_PAINT_PATTERN && item->paint.resource &&
        item->paint.resource->kind == GSHSCENE_RESOURCE_PATTERN;
    /* PT13: a unit painted with a pattern the caps draw, refused for a unit in its tile, still has its tile walked, so that the
     * unit that is refused in it is reported with its chain; one refused for anything else (the flag, a palette tint) has not. */
    int tile_refused = pattern && d.entry_class == GSHSCENE_ENTRY_REFUSED && d.reason == GSHSCENE_REASON_PATTERN &&
        (job->caps.flags & GSHSCENE_CAP_PATTERN);
    if (d.entry_class == GSHSCENE_ENTRY_REFUSED) {
      (*refused)++;
      if (!tile_refused) {
        gshscene_skip_begin(&skip, item, count);
        continue;
      }
    }
    /* S17, S20, PT10: a gradient, image or pattern fill or a stroke that draws nothing is drawn as defined, and the report says so. */
    GSHSCENE_Reason notice = tile_refused ? (GSHSCENE_Reason)0
        : item->kind == GSHSCENE_ITEM_STROKE ? gshscene_stroke_notice(item, mp, no, target)
                                             : gshscene_paint_notice(item, mp, no, target);
    if (notice) {
      result = gshscene_report_add(report, GSHSCENE_ENTRY_NOTICE, notice, chain, count, 0, 0.0);
      if (result != GSHSCENE_OK) {
        return result;
      }
    }
    GSHSCENE_Glyph_Route route;
    maps[outer] = item->map; /* the item's own map, after the enclosing levels' (AD-24, as a sink composes them) */
    if (!tile_refused && plan_route(job, item, mp, no + 1, target, &route) && route.entry_class) {
      /* A run-level entry (D6, D7): the item's chain, second 0. */
      result = gshscene_report_add(report, (GSHSCENE_Entry_Class)route.entry_class, (GSHSCENE_Reason)route.reason,
          chain, count, 0, 0.0);
      if (result != GSHSCENE_OK) {
        return result;
      }
      if (route.entry_class == GSHSCENE_ENTRY_REFUSED) {
        (*refused)++;
        gshscene_skip_begin(&skip, item, count);
        continue;
      }
    }
    if (!tile_refused && item->kind == GSHSCENE_ITEM_CLIP_PUSH && item->resource &&
        item->resource->kind == GSHSCENE_RESOURCE_CLIP_UNION) {
      int stop = 0;
      result = plan_union_parts(job, item, mp, no + 1, target, chain, count, &stop);
      if (result != GSHSCENE_OK) {
        return result;
      }
      if (stop) {
        (*refused)++;
        gshscene_skip_begin(&skip, item, count);
        continue;
      }
    }
    if (item->kind == GSHSCENE_ITEM_INSTANCE || item->kind == GSHSCENE_ITEM_PROJECTIVE ||
        (item->kind == GSHSCENE_ITEM_GROUP_PUSH && gshscene_group_picture(item->group.soft_mask, item->group.filter))) {
      /* An instance's picture is drawn under its map, a mask's under the group's placement of it (MK6): the chain T I_1 .. I_k Q.
       * A filter's picture is placed by its instances' maps alone (FL25), so the group's level is the identity.  A projective item's
       * picture is drawn on its own texel grid (PJ4): no placement, the chain restarts at this level and the target is the
       * translation of the window. */
      int is_group = item->kind == GSHSCENE_ITEM_GROUP_PUSH;
      if (item->kind == GSHSCENE_ITEM_PROJECTIVE) {
        base[count] = outer;
        from[count] = outer;
        texl[count] = count + 1u;
        gshgeom_map_identity(2, &tex_maps[count]);
        tex_maps[count].t[0] = -(double)item->projective.window[0];
        tex_maps[count].t[1] = -(double)item->projective.window[1];
      } else {
        maps[outer] = is_group && item->group.soft_mask ? item->group.soft_mask_map : item->map; /* a group's own map is the identity */
        base[count] = outer + 1;
        from[count] = first;
        texl[count] = texl[count - 1];
      }
      const GSHSCENE_List * picture = gshscene_resource_picture(
          is_group ? gshscene_group_picture(item->group.soft_mask, item->group.filter) : item->resource);
      memcpy(key, chain, count * sizeof *chain); /* key[count] is written by plan_ties */
      result = plan_ties(report, picture, key, count + 1);
      if (result != GSHSCENE_OK) {
        return result;
      }
    } else if (pattern) {
      /* PT13: the tile is drawn under the item's map and the pattern's, so its units' chain has both (T I_1 .. I_k M G), and its
       * ties are the picture's own, keyed by the chain [... , i, j]. */
      maps[outer] = item->map;
      maps[outer + 1] = item->paint.resource->u.pattern.p.map;
      base[count] = outer + 2;
      from[count] = first;
      texl[count] = texl[count - 1];
      memcpy(key, chain, count * sizeof *chain);
      result = plan_ties(report, gshscene_resource_picture(item->paint.resource->u.pattern.tile), key, count + 1);
      if (result != GSHSCENE_OK) {
        return result;
      }
    }
  }
  return GSHSCENE_OK;
}

/* --- the reach of a list's filters ------------------------------------------------------------------------------------------ */

/** A rectangle in device pixels, or offsets from a pixel; empty when `x0 > x1`. */
typedef struct Reach {
  double x0, y0, x1, y1;
} Reach;

static const Reach kNothing = {1.0, 1.0, 0.0, 0.0};

static Reach reach_join(Reach a, Reach b) {
  if (a.x0 > a.x1) {
    return b;
  }
  if (b.x0 > b.x1) {
    return a;
  }
  a.x0 = b.x0 < a.x0 ? b.x0 : a.x0;
  a.y0 = b.y0 < a.y0 ? b.y0 : a.y0;
  a.x1 = b.x1 > a.x1 ? b.x1 : a.x1;
  a.y1 = b.y1 > a.y1 ? b.y1 : a.y1;
  return a;
}

/** The offsets of @p a, moved by (@p dx, @p dy) and grown by @p rx and @p ry on each side. */
static Reach reach_moved(Reach a, double dx, double dy, double rx, double ry) {
  if (a.x0 <= a.x1) {
    a.x0 += dx - rx;
    a.y0 += dy - ry;
    a.x1 += dx + rx;
    a.y1 += dy + ry;
  }
  return a;
}

/** Half the size of the device box round a user-space box that reaches (@p x, @p y) to each side: the map may turn it. */
static void reach_lengths(const GSHGEOM_Map * map, double x, double y, double * rx, double * ry) {
  double m[2][2];
  for (int i = 0; i < 2; i++) {
    for (int j = 0; j < 2; j++) {
      m[i][j] = map->m[i][j] < 0.0 ? -map->m[i][j] : map->m[i][j];
    }
  }
  x = x < 0.0 ? -x : x;
  y = y < 0.0 ? -y : y;
  *rx = m[0][0] * x + m[0][1] * y;
  *ry = m[1][0] * x + m[1][1] * y;
}

/**
 * Where the pixels of the source lie that a pixel of the result of @p filter is made of, as offsets from it, under @p map; empty for a filter that
 * reads no source.  @p memory has room for one ::Reach of each primitive.
 */
static Reach filter_reads(const GSHSCENE_Filter * filter, const GSHGEOM_Map * map, Reach * memory) {
  static const Reach here = {0.0, 0.0, 0.0, 0.0};
  for (size_t i = 0; i < filter->primitive_count; i++) {
    const GSHSCENE_Filter_Primitive * p = &filter->primitives[i];
    Reach all = kNothing;
    for (size_t k = 0; k < p->input_count; k++) {
      const GSHSCENE_Filter_Input * in = &p->inputs[k];
      Reach one = in->kind == (uint32_t)GSHSCENE_FILTER_INPUT_RESULT ? memory[in->index]
          : in->kind == (uint32_t)GSHSCENE_FILTER_INPUT_PREVIOUS && i ? memory[i - 1u]
                                                                      : here;
      double rx = 0.0, ry = 0.0;
      if (p->kind == (uint32_t)GSHSCENE_FILTER_DISPLACEMENT_MAP && k == 0) { /* the second input is the map, read where it lies */
        reach_lengths(map, p->scale / 2.0, p->scale_y / 2.0, &rx, &ry);
        one = reach_moved(one, 0.0, 0.0, rx + 1.0, ry + 1.0);
      }
      all = reach_join(all, one);
    }
    const double dx = map->m[0][0] * p->dx + map->m[0][1] * p->dy, dy = map->m[1][0] * p->dx + map->m[1][1] * p->dy;
    double rx, ry;
    switch ((GSHSCENE_Filter_Kind)p->kind) {
      case GSHSCENE_FILTER_OFFSET:
        all = reach_moved(all, -dx, -dy, 0.0, 0.0);
        break;
      case GSHSCENE_FILTER_GAUSSIAN_BLUR: /* D-FL9: ceil(3 s), or three boxes that reach less */
      case GSHSCENE_FILTER_DROP_SHADOW:
        reach_lengths(map, 3.0 * p->sx, 3.0 * p->sy, &rx, &ry);
        rx += p->sx > 0.0 ? 1.0 : 0.0;
        ry += p->sy > 0.0 ? 1.0 : 0.0;
        all = p->kind == (uint32_t)GSHSCENE_FILTER_GAUSSIAN_BLUR ? reach_moved(all, 0.0, 0.0, rx, ry)
                                                                 : reach_join(all, reach_moved(all, -dx, -dy, rx, ry));
        break;
      case GSHSCENE_FILTER_MORPHOLOGY:
        reach_lengths(map, p->sx, p->sy, &rx, &ry);
        all = reach_moved(all, 0.0, 0.0, rx + 1.0, ry + 1.0);
        break;
      case GSHSCENE_FILTER_CONVOLVE_MATRIX: /* a cell of the kernel is a unit of the user space, and at least a pixel */
        reach_lengths(map, (double)p->order_x, (double)p->order_y, &rx, &ry);
        all = reach_moved(all, 0.0, 0.0, rx + (double)p->order_x, ry + (double)p->order_y);
        break;
      case GSHSCENE_FILTER_DIFFUSE_LIGHTING:
      case GSHSCENE_FILTER_SPECULAR_LIGHTING: /* the normal is of the pixels beside it */
        all = reach_moved(all, 0.0, 0.0, 1.0, 1.0);
        break;
      default:
        break;
    }
    memory[i] = all;
  }
  Reach result = memory[filter->primitive_count - 1u];
  if (!gshscene_filter_axis_aligned(map)) { /* D-FL8: through a layer in the group's own axes and back, each time between four pixels */
    result = reach_moved(result, 0.0, 0.0, 3.0, 3.0);
  }
  return result;
}

/** @p r taken outward to whole pixels; 0 when it is empty or past what a rectangle can hold. */
static int reach_rect(Reach r, GSHSCENE_Rect * out) {
  if (!(r.x0 > -1e15 && r.y0 > -1e15 && r.x1 < 1e15 && r.y1 < 1e15 && r.x0 <= r.x1 && r.y0 <= r.y1)) {
    return 0;
  }
  /* by the bits: a cast of a double to int64_t is an x87 instruction on i686 (every corner is within 1e15) */
  return floor_i64(r.x0, &out->x0) && floor_i64(r.y0, &out->y0) && ceil_i64(r.x1, &out->x1) && ceil_i64(r.y1, &out->y1) && out->x1 > out->x0 &&
      out->y1 > out->y0;
}

GSHSCENE_Result gshscene_filter_reach(const GSHSCENE_List * list, const GSHGEOM_Map * target_map, const GSHSCENE_Rect * extent,
    const GSHSCENE_Allocator * allocator, GSHSCENE_Rect * out, int * found) {
  if (!list || !out || !found || !gshscene_list_is_closed(list)) {
    return GSHSCENE_ERR_INVALID;
  }
  const GSHSCENE_Allocator * alloc = allocator ? allocator : gshscene_allocator_default();
  memset(out, 0, sizeof *out);
  *found = 0;
  const size_t walk_bytes = gshscene_expansion_bytes(list);
  const size_t levels = walk_levels(list);
  const size_t at_base = (walk_bytes + 15u) & ~(size_t)15u;
  const size_t at_maps = gshscene_sat_add(at_base, (gshscene_sat_mul(levels + 1u, sizeof(size_t)) + 15u) & ~(size_t)15u);
  const size_t at_reads = gshscene_sat_add(at_maps, gshscene_sat_mul(levels + 2u, sizeof(GSHGEOM_Map)));
  const size_t total = gshscene_sat_add(at_reads, GSHSCENE_FILTER_MAX_PRIMITIVES * sizeof(Reach));
  if (total == SIZE_MAX) {
    return GSHSCENE_ERR_LIMIT;
  }
  unsigned char * memory = alloc->malloc_fn(alloc->ctx, total);
  if (!memory) {
    return GSHSCENE_ERR_OOM;
  }
  size_t * base = (size_t *)(void *)(memory + at_base); /* base[l]: the maps before the items of level l + 1 */
  GSHGEOM_Map * maps = (GSHGEOM_Map *)(void *)(memory + at_maps);
  Reach * reads = (Reach *)(void *)(memory + at_reads);
  GSHGEOM_Map identity;
  gshgeom_map_identity(2, &identity);
  Reach * wanted = NULL; /* wanted[g]: the pixels that are read of what is in the g open groups; the first is the extent */
  size_t groups = 0, room = 0;
  GSHSCENE_Expansion walk;
  GSHSCENE_Result result = gshscene_expansion_init(&walk, list, memory, walk_bytes);
  base[0] = 0;
  const GSHSCENE_Item * item;
  const size_t * chain;
  size_t count;
  while (result == GSHSCENE_OK && gshscene_expansion_next(&walk, &item, &chain, &count)) {
    const size_t outer = base[count - 1u];
    if (item->kind == GSHSCENE_ITEM_INSTANCE) {
      maps[outer] = item->map;
      base[count] = outer + 1u;
      continue;
    }
    if (item->kind == GSHSCENE_ITEM_GROUP_POP) {
      groups -= groups ? 1u : 0u;
      continue;
    }
    if (item->kind != GSHSCENE_ITEM_GROUP_PUSH) {
      continue;
    }
    if (groups + 1u >= room) {
      const size_t more = room ? room * 2u : 16u;
      Reach * grown = alloc->malloc_fn(alloc->ctx, gshscene_sat_mul(more, sizeof *grown));
      if (!grown) {
        result = GSHSCENE_ERR_OOM;
        break;
      }
      if (wanted) {
        memcpy(grown, wanted, room * sizeof *grown);
        alloc->free_fn(alloc->ctx, wanted);
      } else {
        grown[0] = kNothing;
        if (extent && extent->x1 > extent->x0 && extent->y1 > extent->y0) {
          grown[0] = (Reach){i64_to_double(extent->x0), i64_to_double(extent->y0), i64_to_double(extent->x1), i64_to_double(extent->y1)};
        }
      }
      wanted = grown;
      room = more;
    }
    const Reach around = wanted[groups];
    wanted[++groups] = around;
    GSHSCENE_Filter filter;
    GSHGEOM_Map composed;
    if (!item->group.filter || item->group.filter_mode == (uint32_t)GSHSCENE_FILTER_MODE_BACKDROP ||
        gshscene_resource_filter(item->group.filter, &filter) != GSHSCENE_OK ||
        gshgeom_map_compose_chain(maps, outer, target_map ? target_map : &identity, &composed) != GSHGEOM_OK) {
      continue; /* (a map that cannot be formed draws no filter) */
    }
    Reach of = kNothing;
    if (filter.region_mode == (uint32_t)GSHSCENE_FILTER_REGION_EXPLICIT) {
      int ok = 1;
      for (int corner = 0; corner < 4 && ok; corner++) {
        GSHGEOM_Point in = {filter.region[0] + ((corner & 1) ? filter.region[2] : 0.0), filter.region[1] + ((corner & 2) ? filter.region[3] : 0.0), 0.0}, at;
        ok = gshgeom_map_apply_point(&composed, in, &at) == GSHGEOM_OK && at.x == at.x && at.y == at.y;
        if (ok) {
          of = reach_join(of, (Reach){at.x, at.y, at.x, at.y});
        }
      }
      if (!ok) {
        continue;
      }
    } else if (around.x0 <= around.x1) {
      const Reach by = filter_reads(&filter, &composed, reads);
      if (by.x0 > by.x1) {
        continue; /* nothing of the group is seen */
      }
      of = (Reach){around.x0 + by.x0, around.y0 + by.y0, around.x1 + by.x1, around.y1 + by.y1};
    }
    GSHSCENE_Rect r;
    if (!reach_rect(of, &r)) {
      continue;
    }
    wanted[groups] = of;
    if (!*found) {
      *out = r;
      *found = 1;
    } else {
      out->x0 = r.x0 < out->x0 ? r.x0 : out->x0;
      out->y0 = r.y0 < out->y0 ? r.y0 : out->y0;
      out->x1 = r.x1 > out->x1 ? r.x1 : out->x1;
      out->y1 = r.y1 > out->y1 ? r.y1 : out->y1;
    }
  }
  if (wanted) {
    alloc->free_fn(alloc->ctx, wanted);
  }
  alloc->free_fn(alloc->ctx, memory);
  return result;
}

/* --- begin, poll, wait, render (S1, S3, S13) -------------------------------------- */

/** Mark the job begun (state, counters) without touching the sink. */
static void job_start(GSHSCENE_Job * job, GSHSCENE_Sink * sink, const GSHSCENE_Render_Request * request,
    const GSHSCENE_Target * copy, const GSHSCENE_Sink_Caps * caps, const GSHSCENE_Color_Space * space) {
  job->sink = sink;
  job->request = *request;
  job->target = *copy;
  job->request.target = &job->target;
  job->caps = *caps;
  job->target_space = *space;
  gcu_atomic_size_init(&job->units_processed, 0);
  gcu_atomic_size_init(&job->units_done, 0);
  job->units_total = gshscene_list_expansion(request->list);
  job->work = 0;
  job->work_max = 0;
  job->frame_bytes = 0;
  job->result = GSHSCENE_OK;
  job->impl_state = NULL;
  job->impl_value = 0;
  gcu_atomic_int_init(&job->state, GSHSCENE_JOB_RUNNING);
}

/** Complete a job the contract layer ended, and return its result. */
static GSHSCENE_Result end_early(GSHSCENE_Job * job, GSHSCENE_Result result, const char * reason) {
  gshscene_job_complete(job, result, NULL, 0, reason);
  return (GSHSCENE_Result)job->result;
}

GSHSCENE_Result gshscene_sink_begin(GSHSCENE_Sink * sink, const GSHSCENE_Render_Request * request, GSHSCENE_Job * job) {
  if (!sink || !job) {
    return GSHSCENE_ERR_INVALID;
  }
  GSHSCENE_Result result = request_check(request);
  if (result != GSHSCENE_OK) {
    return result;
  }
  GSHSCENE_Target copy;
  GSHSCENE_Color_Space space;
  GSHSCENE_Sink_Caps caps;
  result = caps_for(sink, request->target, &copy, &space, &caps);
  if (result != GSHSCENE_OK) {
    return result;
  }
  if (!thread_ok(sink, &caps)) {
    return GSHSCENE_ERR_INVALID;
  }
  if (gcu_atomic_int_load(&job->state) == GSHSCENE_JOB_RUNNING) {
    return GSHSCENE_ERR_INVALID;
  }
  int idle = 0;
  if (!gcu_atomic_int_compare_exchange(&request->report->busy, &idle, 1)) {
    return GSHSCENE_ERR_INVALID;
  }
  result = surface_take(sink, copy.surface);
  if (result != GSHSCENE_OK) {
    gcu_atomic_int_store(&request->report->busy, 0);
    return result;
  }
  gshscene_report_clear(request->report);
  job_start(job, sink, request, &copy, &caps, &space);
  job->holds_surface = 1;

  /* Before the first unit (S7), the flags the contract refuses itself (S8, S9), then the plan (S6). */
  if (gshscene_job_checkpoint(job)) {
    return end_early(job, GSHSCENE_ERR_CANCELLED, "cancelled before the first unit");
  }
  if (copy.flags & GSHSCENE_TARGET_SEAMLESS) {
    result = gshscene_report_add(request->report, GSHSCENE_ENTRY_REFUSED, GSHSCENE_REASON_SEAMLESS, NULL, 0, 0, 0.0);
    return end_early(job, result != GSHSCENE_OK ? result : GSHSCENE_ERR_REFUSED, "the conflation flag is reserved (AD-29)");
  }
  if (request->flags & GSHSCENE_RENDER_CALLER_MEMORY) {
    if (!(caps.flags & GSHSCENE_CAP_CALLER_MEMORY) || !sink->ops.workspace_bytes) {
      result = gshscene_report_add(request->report, GSHSCENE_ENTRY_REFUSED, GSHSCENE_REASON_CALLER_MEMORY, NULL, 0, 0, 0.0);
      return end_early(job, result != GSHSCENE_OK ? result : GSHSCENE_ERR_REFUSED, "the sink cannot take its memory from a workspace");
    }
    /* Sized in the workspace, allocating nothing (S9): a need past it may be only a bound, so a short workspace is a
     * limit with no need in the summary, and the query gives the need. */
    size_t need = 0;
    result = sink->ops.workspace_bytes(sink->impl, &job->request, &need);
    if (result != GSHSCENE_OK) {
      return end_early(job, result, "the workspace could not be sized");
    }
    if (request->workspace_bytes < need) {
      return end_early(job, GSHSCENE_ERR_LIMIT,
          "the workspace is smaller than the render needs; gshscene_sink_workspace_bytes gives the need");
    }
    request->report->summary.workspace_needed = need;
  }
  size_t refused = 0;
  result = plan(job, &refused);
  if (result != GSHSCENE_OK) {
    return end_early(job, result, "the planning pass failed");
  }
  if (refused && (request->flags & GSHSCENE_RENDER_STRICT)) {
    return end_early(job, GSHSCENE_ERR_REFUSED, "strict: the plan holds a refusal");
  }
  result = sink->ops.begin(sink->impl, job);
  if (result != GSHSCENE_OK && gcu_atomic_int_load(&job->state) == GSHSCENE_JOB_RUNNING) {
    return end_early(job, result, "the sink refused to begin");
  }
  if (gcu_atomic_int_load(&job->state) == GSHSCENE_JOB_DONE) {
    return (GSHSCENE_Result)job->result;
  }
  return GSHSCENE_OK;
}

GSHSCENE_Result gshscene_job_poll(const GSHSCENE_Job * job, GSHSCENE_Job_Status * out) {
  if (!job || !out) {
    return GSHSCENE_ERR_INVALID;
  }
  int state = gcu_atomic_int_load(&job->state);
  if (state != GSHSCENE_JOB_IDLE && job->sink && !thread_ok(job->sink, &job->caps)) {
    return GSHSCENE_ERR_INVALID;
  }
  GSHSCENE_Job_Status s = {GSHSCENE_JOB_IDLE, GSHSCENE_OK, 0, 0, 0, 0};
  s.state = (GSHSCENE_Job_State)state;
  s.result = state == GSHSCENE_JOB_DONE ? (GSHSCENE_Result)job->result : GSHSCENE_OK;
  if (state != GSHSCENE_JOB_IDLE) {
    s.units_total = job->units_total;
    s.units_processed = gcu_atomic_size_load(&job->units_processed);
    s.units_done = gcu_atomic_size_load(&job->units_done);
    s.work_max = job->work_max;
  }
  *out = s;
  return GSHSCENE_OK;
}

GSHSCENE_Result gshscene_sink_wait(GSHSCENE_Sink * sink, GSHSCENE_Job * job) {
  if (!sink || !job) {
    return GSHSCENE_ERR_INVALID;
  }
  int state = gcu_atomic_int_load(&job->state);
  if (state == GSHSCENE_JOB_IDLE || job->sink != sink) {
    return GSHSCENE_ERR_INVALID;
  }
  if (!(job->caps.flags & GSHSCENE_CAP_CAN_BLOCK)) {
    return GSHSCENE_ERR_UNSUPPORTED;
  }
  if (!thread_ok(sink, &job->caps)) {
    return GSHSCENE_ERR_INVALID;
  }
  if (state == GSHSCENE_JOB_RUNNING) {
    if (!sink->ops.wait) {
      return GSHSCENE_ERR_INTERNAL;
    }
    GSHSCENE_Result result = sink->ops.wait(sink->impl, job);
    if (result != GSHSCENE_OK && gcu_atomic_int_load(&job->state) == GSHSCENE_JOB_RUNNING) {
      gshscene_job_complete(job, result, NULL, 0, "the wait failed");
    }
  }
  return (GSHSCENE_Result)job->result;
}

GSHSCENE_Result gshscene_sink_render(GSHSCENE_Sink * sink, const GSHSCENE_Render_Request * request) {
  if (!sink || !request) {
    return GSHSCENE_ERR_INVALID;
  }
  GSHSCENE_Sink_Caps caps;
  GSHSCENE_Result result = request->target ? caps_for(sink, request->target, NULL, NULL, &caps) : GSHSCENE_ERR_INVALID;
  if (result != GSHSCENE_OK) {
    return result;
  }
  if (!(caps.flags & GSHSCENE_CAP_CAN_BLOCK)) {
    return GSHSCENE_ERR_UNSUPPORTED;
  }
  GSHSCENE_Job job;
  memset(&job, 0, sizeof job);
  result = gshscene_sink_begin(sink, request, &job);
  if (gcu_atomic_int_load(&job.state) == GSHSCENE_JOB_IDLE) {
    return result;
  }
  return gshscene_sink_wait(sink, &job);
}

/* --- readback, prepare, evict, destroy (S9, S15) ------------------------------------- */

/** Field by field: a struct comparison would read its padding. */
static int format_equal(const GIMG_Pixel_Format * a, const GIMG_Pixel_Format * b) {
  if (a->channel_model != b->channel_model || a->channel_type != b->channel_type || a->layout != b->layout ||
      a->channel_count != b->channel_count || a->alpha_form != b->alpha_form) {
    return 0;
  }
  for (int i = 0; i < 8; i++) {
    if (a->bits_per_channel[i] != b->bits_per_channel[i]) {
      return 0;
    }
  }
  return 1;
}

GSHSCENE_Result gshscene_sink_readback(GSHSCENE_Sink * sink, const GSHSCENE_Job * job, GIMG_Raster * out) {
  if (!sink || !job || !out || job->sink != sink) {
    return GSHSCENE_ERR_INVALID;
  }
  if (!(job->caps.flags & GSHSCENE_CAP_READBACK) || !sink->ops.readback) {
    return GSHSCENE_ERR_UNSUPPORTED;
  }
  if (!thread_ok(sink, &job->caps) || gcu_atomic_int_load(&job->state) != GSHSCENE_JOB_DONE ||
      !gshscene_target_kind_has_pixels((GSHSCENE_Target_Kind)job->target.kind)) {
    return GSHSCENE_ERR_INVALID;
  }
  const GSHSCENE_Rect * e = &job->target.extent;
  const GIMG_Pixel_Format * want = gimg_raster_format((const GIMG_Raster *)job->target.surface);
  const GIMG_Pixel_Format * have = gimg_raster_format(out);
  if ((int64_t)gimg_raster_width(out) != e->x1 - e->x0 || (int64_t)gimg_raster_height(out) != e->y1 - e->y0 ||
      !want || !have || !format_equal(want, have)) {
    return GSHSCENE_ERR_INVALID;
  }
  return sink->ops.readback(sink->impl, job, out);
}

GSHSCENE_Result gshscene_sink_prepare(GSHSCENE_Sink * sink, const GSHSCENE_List * list, const GSHSCENE_Target * target) {
  if (!sink || !list || !target || !gshscene_list_is_closed(list)) {
    return GSHSCENE_ERR_INVALID;
  }
  GSHSCENE_Target copy;
  GSHSCENE_Sink_Caps caps;
  GSHSCENE_Result result = caps_for(sink, target, &copy, NULL, &caps);
  if (result != GSHSCENE_OK) {
    return result;
  }
  if (!thread_ok(sink, &caps)) {
    return GSHSCENE_ERR_INVALID;
  }
  if (!(caps.flags & GSHSCENE_CAP_PREPARE) || !sink->ops.prepare) {
    return GSHSCENE_OK;
  }
  return sink->ops.prepare(sink->impl, list, &copy);
}

/** The affinity of a call that names no target: the sink's own (its caps say the same for every target). */
static int sink_affine(const GSHSCENE_Sink * sink) {
  return sink->ops.thread_affine != 0;
}

GSHSCENE_Result gshscene_sink_evict(GSHSCENE_Sink * sink, uint64_t id) {
  if (!sink) {
    return GSHSCENE_ERR_INVALID;
  }
  if (sink_affine(sink) && gshscene_thread_token() != sink->creator) {
    return GSHSCENE_ERR_INVALID;
  }
  return sink->ops.evict ? sink->ops.evict(sink->impl, id) : GSHSCENE_OK;
}

GSHSCENE_Result gshscene_sink_static_bytes(const GSHSCENE_Sink * sink, uint64_t * out) {
  if (!sink || !out) {
    return GSHSCENE_ERR_INVALID;
  }
  *out = sink->ops.static_bytes ? sink->ops.static_bytes(sink->impl) : 0;
  return GSHSCENE_OK;
}

GSHSCENE_Result gshscene_sink_destroy(GSHSCENE_Sink * sink) {
  if (!sink) {
    return GSHSCENE_OK;
  }
  if (sink_affine(sink) && gshscene_thread_token() != sink->creator) {
    return GSHSCENE_ERR_INVALID;
  }
  GCU_MUTEX_LOCK(sink->lock);
  size_t in_flight = sink->in_flight;
  GCU_MUTEX_UNLOCK(sink->lock);
  if (in_flight) {
    return GSHSCENE_ERR_INVALID;
  }
  sink->ops.destroy(sink->impl);
  GSHSCENE_Allocator alloc = sink->alloc;
  GCU_MUTEX_DESTROY(sink->lock);
  gshscene_free(&alloc, sink->busy);
  gshscene_free(&alloc, sink);
  return GSHSCENE_OK;
}
