/**
 * @file
 *
 * The sink conformance suite (story 13a, S1 to S20 of sink.h): one set of tests
 * that every sink passes, run unchanged against each configuration of the test
 * sink now, and against shape-cpu (13b) and the GPU sinks later.  It knows a
 * sink only through the contract: a fixture says how to make one, which target
 * kinds it draws and how to turn its event loop when it cannot block, and every
 * expectation is read from the sink's own caps (what it refuses, whether it can
 * block, its cancel unit and bound, its affinity, readback, caller memory,
 * prepare).  A rule a sink's caps make inapplicable is skipped, never passed.
 *
 * Use: include it in one test file, define the fixtures, and
 * `INSTANTIATE_TEST_SUITE_P(Name, SinkConformance, ::testing::Values(&fixture, ...))`.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#ifndef GHOTI_IO_GSHSCENE_TEST_SINK_CONFORMANCE_H
#define GHOTI_IO_GSHSCENE_TEST_SINK_CONFORMANCE_H

#include <gtest/gtest.h>

#include <ghoti.io/image/raster.h>
#include <ghoti.io/shape-geometry/shape-geometry.h>
#include <ghoti.io/shape-scene/shape-scene.h>

#include "alloc_tracker.h"
#include "glyph_test_provider.h"
#include "test_helpers.h"

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace sinkconf {

/* --- what a target draws on ---------------------------------------------------- */

/** FNV-1a 64 over bytes, continuing @p state. */
inline uint64_t fnv(const void * data, size_t n, uint64_t state = 0xcbf29ce484222325ull) {
  const unsigned char * p = (const unsigned char *)data;
  for (size_t i = 0; i < n; i++) {
    state = (state ^ p[i]) * 0x100000001b3ull;
  }
  return state;
}

/** A target and its surface: a raster, or a stream that keeps what is written and can fail a chosen write. */
struct Surface {
  GSHSCENE_Target target{};
  GIMG_Raster * raster = nullptr;
  GSHSCENE_Writer writer{};
  std::string bytes;
  long fail_at = -1; // the write (from 0) that fails; -1 never
  long writes = 0;
  Surface() = default;
  Surface(const Surface &) = delete;
  Surface & operator=(const Surface &) = delete;
  ~Surface() {
    gimg_raster_destroy(raster);
  }
  /** What the target holds: a raster's rows (not its stride), or the stream's bytes. */
  uint64_t snapshot() const {
    if (raster) {
      uint64_t h = 0xcbf29ce484222325ull;
      const unsigned char * px = (const unsigned char *)gimg_raster_pixels_const(raster);
      size_t stride = gimg_raster_stride_bytes(raster);
      size_t row = gimg_raster_width(raster) * gimg_raster_bytes_per_pixel(gimg_raster_format(raster));
      for (uint32_t y = 0; y < gimg_raster_height(raster); y++) {
        h = fnv(px + y * stride, row, h);
      }
      return h;
    }
    return fnv(bytes.data(), bytes.size());
  }
  /** The four bytes of pixel (x, y) of a raster, as an integer. */
  uint32_t pixel(uint32_t x, uint32_t y) const {
    const unsigned char * px = (const unsigned char *)gimg_raster_pixels_const(raster);
    uint32_t v;
    std::memcpy(&v, px + y * gimg_raster_stride_bytes(raster) + x * 4u, 4);
    return v;
  }
};

inline GSHSCENE_Result surface_write(void * ctx, const void * data, size_t count) {
  Surface * s = (Surface *)ctx;
  if (s->fail_at >= 0 && s->writes++ == s->fail_at) {
    return GSHSCENE_ERR_IO;
  }
  s->bytes.append((const char *)data, count);
  return GSHSCENE_OK;
}

/** A 64 by 64 RGBA8 raster filled with 0x5a, whole-surface target. */
inline std::unique_ptr<Surface> make_raster(uint8_t alpha_form = GIMG_ALPHA_STRAIGHT, uint32_t w = 64, uint32_t h = 64) {
  auto s = std::make_unique<Surface>();
  GIMG_Pixel_Format format = GIMG_PIXEL_RGBA8;
  format.alpha_form = alpha_form;
  if (gimg_raster_create(w, h, &format, GIMG_RASTER_OWNED, nullptr, 0, &s->raster) != GIMG_OK) {
    return nullptr;
  }
  unsigned char * px = (unsigned char *)gimg_raster_pixels(s->raster);
  for (uint32_t y = 0; y < h; y++) {
    std::memset(px + y * gimg_raster_stride_bytes(s->raster), 0x5a, (size_t)w * 4u);
  }
  s->target.kind = GSHSCENE_TARGET_RASTER;
  s->target.surface = s->raster;
  return s;
}

/** A stream target in millimetres. */
inline std::unique_ptr<Surface> make_stream(uint32_t unit = GSHSCENE_UNIT_MILLIMETER) {
  auto s = std::make_unique<Surface>();
  s->writer.write = surface_write;
  s->writer.ctx = s.get();
  s->target.kind = GSHSCENE_TARGET_STREAM;
  s->target.surface = &s->writer;
  s->target.unit = unit;
  return s;
}

inline std::unique_ptr<Surface> make_surface(uint32_t kind) {
  return kind == GSHSCENE_TARGET_RASTER ? make_raster() : make_stream();
}

/* --- the scenes ------------------------------------------------------------------- */

inline GSHGEOM_Path * square(double x, double y, double size) {
  GSHGEOM_Path * p = nullptr;
  gshgeom_path_create(nullptr, nullptr, 2, &p);
  gshgeom_path_move_to(p, GSHGEOM_Point{x, y, 0});
  gshgeom_path_line_to(p, GSHGEOM_Point{x + size, y, 0});
  gshgeom_path_line_to(p, GSHGEOM_Point{x + size, y + size, 0});
  gshgeom_path_line_to(p, GSHGEOM_Point{x, y + size, 0});
  gshgeom_path_close(p);
  return p;
}

inline GSHSCENE_Paint solid(double r, double g, double b, double a = 1.0) {
  GSHSCENE_Paint paint{};
  paint.kind = GSHSCENE_PAINT_SOLID;
  paint.rgba[0] = r;
  paint.rgba[1] = g;
  paint.rgba[2] = b;
  paint.rgba[3] = a;
  return paint;
}

/**
 * A store, the resources it holds for the test, and lists over them; everything released at the end.  Its faces are
 * the test provider's (glyph_test_provider.h): 2048 units with a hinting program.
 */
struct Scene {
  GSHSCENE_Test_Provider provider{};
  GSHSCENE_Store * store = nullptr;
  std::vector<const GSHSCENE_Resource *> held;
  std::vector<GSHSCENE_List *> lists;
  explicit Scene(const GSHSCENE_Allocator * alloc = nullptr) {
    provider.upem = 2048;
    provider.flags = GSHSCENE_FACE_HINTING;
    gshscene_store_create(alloc, nullptr, &store);
  }
  Scene(const Scene &) = delete;
  Scene & operator=(const Scene &) = delete;
  ~Scene() {
    for (GSHSCENE_List * l : lists) {
      gshscene_list_destroy(l);
    }
    for (const GSHSCENE_Resource * r : held) {
      gshscene_resource_release(r);
    }
    gshscene_store_destroy(store);
  }
  const GSHSCENE_Resource * sq(double x, double y, double size) {
    GSHGEOM_Path * p = square(x, y, size);
    const GSHSCENE_Resource * r = nullptr;
    gshscene_store_intern_path(store, p, &r);
    gshgeom_path_destroy(p);
    held.push_back(r);
    return r;
  }
  GSHSCENE_List * open() {
    GSHSCENE_List * l = nullptr;
    gshscene_list_create(nullptr, nullptr, store, &l);
    lists.push_back(l);
    return l;
  }
  /** A face: of the test provider with its fast tier or without it, or (@p bound 0) bound to nothing. */
  const GSHSCENE_Resource * face(int fast = 1, int bound = 1) {
    const GSHSCENE_Resource * r = nullptr;
    if (bound) {
      r = gshscene_tp_face(store, &provider, fast, 0x1122334455667788ull + (uint64_t)fast, 0);
    } else {
      GSHSCENE_Face_Desc desc{};
      desc.font_key = 0x99;
      gshscene_store_intern_face(store, &desc, &r);
    }
    held.push_back(r);
    return r;
  }
  /** A run from @p f of the given glyphs, 11 units apart from (x, y), at @p size, in @p mode. */
  const GSHSCENE_Resource * glyphs(const GSHSCENE_Resource * f, std::vector<uint32_t> ids, double size, uint32_t mode,
      double x = 2.0, double y = 40.0) {
    std::vector<GSHSCENE_Glyph> g;
    for (size_t i = 0; i < ids.size(); i++) {
      g.push_back(GSHSCENE_Glyph{ids[i], x + 11.0 * (double)i, y, nullptr});
    }
    GSHSCENE_Glyph_Run run{};
    run.source = GSHSCENE_GLYPHS_FROM_FONT;
    run.face = f;
    run.size = size;
    run.hint_mode = mode;
    run.glyph_count = g.size();
    run.glyphs = g.data();
    const GSHSCENE_Resource * r = nullptr;
    gshscene_store_intern_glyph_run(store, &run, &r);
    held.push_back(r);
    return r;
  }
  /** A glyph run from a font: what a sink without `GLYPHS_FROM_FONT` refuses. */
  const GSHSCENE_Resource * font_run() {
    return glyphs(face(), {1, 2}, 6.0, GSHSCENE_HINT_FONT);
  }
};

/**
 * The basic list: a fill; a clip around a fill; a depth group in a stated linear blend space around two fills of
 * equal depth (a tie, broken by layer); an instance of a picture holding a fill and a depth group with a tie broken
 * by declared order.  Everything inside 0..48 in list space.
 */
inline const GSHSCENE_List * basic(Scene & s) {
  GSHSCENE_Paint red = solid(1, 0, 0);
  GSHSCENE_Paint blue = solid(0, 0, 1, 0.5);
  GSHSCENE_Group depth{};
  depth.opacity = 1.0;
  depth.ordering = GSHSCENE_ORDER_DEPTH;
  depth.composite = GSHSCENE_COMPOSITE_SRC_OVER;

  GSHSCENE_List * pl = s.open();
  gshscene_list_fill(pl, s.sq(0, 0, 10), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  gshscene_list_group_push(pl, &depth, 0, 0.0);
  gshscene_list_fill(pl, s.sq(2, 2, 4), nullptr, GSHGEOM_FILL_NONZERO, &blue, 0, 2.0);
  gshscene_list_fill(pl, s.sq(3, 3, 4), nullptr, GSHGEOM_FILL_EVEN_ODD, &red, 0, 2.0);
  gshscene_list_group_pop(pl);
  gshscene_list_close(pl);
  const GSHSCENE_Resource * picture = nullptr;
  gshscene_store_intern_picture(s.store, pl, &picture);
  s.held.push_back(picture);

  GSHSCENE_Group linear = depth;
  linear.opacity = 0.5;
  linear.blend_space.primaries = GCOL_PRIMARIES_SRGB;
  linear.blend_space.transfer = GCOL_TRANSFER_LINEAR;

  GSHSCENE_List * l = s.open();
  gshscene_list_fill(l, s.sq(2, 2, 8), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  gshscene_list_clip_push(l, s.sq(4, 4, 20), nullptr, GSHGEOM_FILL_NONZERO, 0, 0.0);
  gshscene_list_fill(l, s.sq(0, 0, 30), nullptr, GSHGEOM_FILL_NONZERO, &blue, 0, 0.0);
  gshscene_list_clip_pop(l);
  gshscene_list_group_push(l, &linear, 0, 0.0);
  gshscene_list_fill(l, s.sq(10, 10, 6), nullptr, GSHGEOM_FILL_NONZERO, &red, 1, 1.0);
  gshscene_list_fill(l, s.sq(12, 12, 6), nullptr, GSHGEOM_FILL_NONZERO, &blue, 0, 1.0);
  gshscene_list_group_pop(l);
  GSHGEOM_Map move;
  gshgeom_map_translate(2, 30.0, 30.0, 0.0, &move);
  gshscene_list_instance(l, picture, &move, 0, 0.0);
  gshscene_list_fill(l, s.sq(40, 2, 6), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  gshscene_list_close(l);
  return l;
}

/** The basic list's ties: the root group's and the picture's (forwarded once per instance). */
inline size_t basic_ties(const GSHSCENE_List * l) {
  size_t n = gshscene_list_tie_count(l);
  for (size_t i = 0; i < gshscene_list_count(l); i++) {
    const GSHSCENE_Item * item = nullptr;
    gshscene_list_item(l, i, &item);
    if (item->kind == GSHSCENE_ITEM_INSTANCE) {
      n += gshscene_list_tie_count(gshscene_resource_picture(item->resource));
    }
  }
  return n;
}

/**
 * A list holding one item @p caps refuse at planning, between two fills, and what it is; or nullptr when the caps
 * refuse nothing the suite can build.
 */
inline const GSHSCENE_List * refusable(Scene & s, const GSHSCENE_Sink_Caps & caps, GSHSCENE_Reason * reason) {
  GSHSCENE_Paint red = solid(1, 0, 0);
  GSHSCENE_List * l = s.open();
  gshscene_list_fill(l, s.sq(1, 1, 5), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  if (!(caps.flags & GSHSCENE_CAP_GLYPHS_FROM_FONT)) {
    gshscene_list_fill(l, s.font_run(), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
    *reason = GSHSCENE_REASON_GLYPH_SOURCE;
  } else {
    uint32_t op = GSHSCENE_COMPOSITE_COUNT;
    for (uint32_t c = 0; c < GSHSCENE_COMPOSITE_COUNT; c++) {
      if (!(caps.composites & (1u << c))) {
        op = c;
        break;
      }
    }
    if (op != GSHSCENE_COMPOSITE_COUNT && (caps.item_kinds & (1u << GSHSCENE_ITEM_GROUP_PUSH))) {
      GSHSCENE_Group g{};
      g.opacity = 1.0;
      g.composite = op;
      gshscene_list_group_push(l, &g, 0, 0.0);
      gshscene_list_fill(l, s.sq(20, 20, 5), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
      gshscene_list_group_pop(l);
      *reason = GSHSCENE_REASON_COMPOSITE;
    } else if (!(caps.item_kinds & (1u << GSHSCENE_ITEM_CLIP_PUSH))) {
      gshscene_list_clip_push(l, s.sq(0, 0, 30), nullptr, GSHGEOM_FILL_NONZERO, 0, 0.0);
      gshscene_list_fill(l, s.sq(20, 20, 5), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
      gshscene_list_clip_pop(l);
      *reason = GSHSCENE_REASON_ITEM_KIND;
    } else if (!(caps.gradient_kinds & (1u << GSHSCENE_GRADIENT_LINEAR))) {
      // S17: a sink that draws no linear gradient (one written before gradients) refuses the fill.
      GSHSCENE_Gradient_Stop stops[2] = {{0.0, red}, {1.0, solid(0, 0, 1)}};
      GSHSCENE_Gradient g{};
      g.kind = GSHSCENE_GRADIENT_LINEAR;
      g.p1[0] = 10.0;
      gshgeom_map_identity(2, &g.map);
      g.stop_count = 2;
      g.stops = stops;
      const GSHSCENE_Resource * r = nullptr;
      gshscene_store_intern_gradient(s.store, &g, &r);
      s.held.push_back(r);
      GSHSCENE_Paint p{};
      p.kind = GSHSCENE_PAINT_GRADIENT;
      p.resource = r;
      p.rgba[3] = 1.0;
      gshscene_list_fill(l, s.sq(20, 20, 5), nullptr, GSHGEOM_FILL_NONZERO, &p, 0, 0.0);
      *reason = GSHSCENE_REASON_GRADIENT;
    } else {
      // N14: a palette entry the list's palette lacks (it has none) is refused by every sink, so a sink that draws
      // every kind, operator and gradient (shape-cpu since color-paint story P2) still meets a planned refusal.
      GSHSCENE_Paint entry{};
      entry.kind = GSHSCENE_PAINT_PALETTE;
      entry.entry = 3;
      entry.rgba[3] = 1.0;
      gshscene_list_fill(l, s.sq(20, 20, 5), nullptr, GSHGEOM_FILL_NONZERO, &entry, 0, 0.0);
      *reason = GSHSCENE_REASON_PALETTE_ENTRY;
    }
  }
  gshscene_list_fill(l, s.sq(30, 30, 5), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  gshscene_list_close(l);
  return l;
}

/* --- the fixtures ------------------------------------------------------------------- */

/** How to make one sink, which targets it draws, and how to turn its event loop. */
struct Fixture {
  const char * name;
  GSHSCENE_Sink * (*make)(const GSHSCENE_Allocator * alloc, const GSHSCENE_Limits * limits);
  std::vector<uint32_t> kinds;
  /** One turn of the event loop of a sink that completes later (a deferred sink); NULL for one that never needs it. */
  void (*pump)(GSHSCENE_Sink * sink);
  /**
   * The same sink with its own resource limits (S6's refusals while drawing) tightened: @p level 1 the tightest, a
   * larger level looser, in steps small enough that a limit is met by part of an item and not by the rest of it.
   * NULL for a sink with no limit of its own to tighten (S4's refusal rule is then skipped, never passed).
   */
  GSHSCENE_Sink * (*make_limited)(const GSHSCENE_Allocator * alloc, unsigned level) = nullptr;
};

inline std::ostream & operator<<(std::ostream & os, const Fixture * f) {
  return os << f->name;
}

/** A sink, destroyed at the end of the test. */
struct SinkRef {
  GSHSCENE_Sink * sink = nullptr;
  explicit SinkRef(GSHSCENE_Sink * s) : sink(s) {}
  SinkRef(const SinkRef &) = delete;
  SinkRef & operator=(const SinkRef &) = delete;
  ~SinkRef() {
    EXPECT_EQ(gshscene_sink_destroy(sink), GSHSCENE_OK);
  }
};

struct ReportRef {
  GSHSCENE_Report * report = nullptr;
  explicit ReportRef(const GSHSCENE_Allocator * alloc = nullptr, const GSHSCENE_Limits * limits = nullptr) {
    gshscene_report_create(alloc, limits, &report);
  }
  ReportRef(const ReportRef &) = delete;
  ReportRef & operator=(const ReportRef &) = delete;
  ~ReportRef() {
    gshscene_report_destroy(report);
  }
};

inline GSHSCENE_Sink_Caps caps_of(GSHSCENE_Sink * sink, const Surface & s) {
  GSHSCENE_Sink_Caps caps{};
  EXPECT_EQ(gshscene_sink_caps(sink, &s.target, &caps), GSHSCENE_OK);
  return caps;
}

/** What a render came to. */
struct Outcome {
  GSHSCENE_Result result = GSHSCENE_ERR_INTERNAL;
  GSHSCENE_Job_Status status{};
  int callbacks = 0;
  GSHSCENE_Result callback_result = GSHSCENE_ERR_INTERNAL;
};

inline void count_complete(void * ctx, GSHSCENE_Job * job, GSHSCENE_Result result) {
  Outcome * o = (Outcome *)ctx;
  o->callbacks++;
  o->callback_result = result;
  // S3: the report is sealed and the job does not read as done until this returns.
  GSHSCENE_Job_Status st{};
  EXPECT_EQ(gshscene_job_poll(job, &st), GSHSCENE_OK);
  EXPECT_EQ(st.state, GSHSCENE_JOB_RUNNING) << "on_complete ran after the job read as done";
  GSHSCENE_Report_Summary sum{};
  gshscene_report_summary(gshscene_job_request(job)->report, &sum);
  EXPECT_EQ(sum.result, result) << "on_complete ran before the report was sealed";
}

/**
 * Render through the job path: begin, then wait (a sink that can block) or turn the event loop until done (one that
 * cannot).  The request's `on_complete` is the outcome's counter.
 */
inline Outcome run(const Fixture * f, GSHSCENE_Sink * sink, GSHSCENE_Render_Request request) {
  Outcome o;
  request.on_complete = count_complete;
  request.on_complete_ctx = &o;
  GSHSCENE_Job job{};
  o.result = gshscene_sink_begin(sink, &request, &job);
  EXPECT_EQ(gshscene_job_poll(&job, &o.status), GSHSCENE_OK);
  if (o.status.state == GSHSCENE_JOB_IDLE) {
    return o;
  }
  if (o.status.state == GSHSCENE_JOB_DONE) {
    EXPECT_EQ(o.result, o.status.result) << "begin returns the result of a job it completed (S3)";
  }
  GSHSCENE_Sink_Caps caps{};
  gshscene_sink_caps(sink, request.target, &caps);
  for (long turns = 0; o.status.state == GSHSCENE_JOB_RUNNING; turns++) {
    if (caps.flags & GSHSCENE_CAP_CAN_BLOCK) {
      o.result = gshscene_sink_wait(sink, &job);
    } else {
      if (!f || !f->pump || turns > 1000000) {
        ADD_FAILURE() << "a job of a sink that cannot block is still running and nothing turns its loop";
        return o;
      }
      f->pump(sink);
    }
    gshscene_job_poll(&job, &o.status);
  }
  o.result = o.status.result;
  return o;
}

inline GSHSCENE_Render_Request request_for(const GSHSCENE_List * list, const Surface & s, GSHSCENE_Report * report) {
  GSHSCENE_Render_Request r{};
  r.list = list;
  r.target = &s.target;
  r.report = report;
  return r;
}

inline std::vector<GSHSCENE_Report_Entry> entries(const GSHSCENE_Report * report) {
  std::vector<GSHSCENE_Report_Entry> out;
  for (size_t i = 0; i < gshscene_report_count(report); i++) {
    GSHSCENE_Report_Entry e{};
    gshscene_report_entry(report, i, &e);
    out.push_back(e);
  }
  return out;
}

inline GSHSCENE_Report_Summary summary(const GSHSCENE_Report * report) {
  GSHSCENE_Report_Summary s{};
  gshscene_report_summary(report, &s);
  return s;
}

} // namespace sinkconf

/* --- the suite --------------------------------------------------------------------------------- */

class SinkConformance : public ::testing::TestWithParam<const sinkconf::Fixture *> {
 protected:
  const sinkconf::Fixture * f() const {
    return GetParam();
  }
  GSHSCENE_Sink * make(const GSHSCENE_Allocator * alloc = nullptr, const GSHSCENE_Limits * limits = nullptr) {
    return f()->make(alloc, limits);
  }
};

using namespace sinkconf;

// S1: the zeroed request with a list, a target and a report is a whole-frame best-effort render.
TEST_P(SinkConformance, S1_TheZeroedRequestRendersTheWholeList) {
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    const GSHSCENE_List * list = basic(s);
    auto surface = make_surface(kind);
    ReportRef report;
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *surface);
    Outcome o = run(f(), sink.sink, request_for(list, *surface, report.report));
    EXPECT_EQ(o.result, GSHSCENE_OK) << kind;
    EXPECT_EQ(o.callbacks, 1);
    EXPECT_EQ(o.callback_result, GSHSCENE_OK);
    GSHSCENE_Report_Summary sum = summary(report.report);
    EXPECT_EQ(sum.result, GSHSCENE_OK);
    EXPECT_EQ(sum.units_total, gshscene_list_expansion(list));
    EXPECT_EQ(sum.units_done, sum.units_total);
    EXPECT_EQ(sum.units_processed, sum.units_total);
    EXPECT_EQ(o.status.units_done, sum.units_total);
    EXPECT_EQ(sum.by_class[GSHSCENE_ENTRY_RESOLVED_AMBIGUITY], basic_ties(list));
    EXPECT_EQ(sum.by_class[GSHSCENE_ENTRY_REFUSED], 0u);
    if (caps.flags & GSHSCENE_CAP_CAN_BLOCK) {
      // The one-call path, on the same sink and a fresh target, says the same.
      auto again = make_surface(kind);
      ReportRef r2;
      GSHSCENE_Render_Request req = request_for(list, *again, r2.report);
      EXPECT_EQ(gshscene_sink_render(sink.sink, &req), GSHSCENE_OK);
      EXPECT_EQ(again->snapshot(), surface->snapshot());
      EXPECT_EQ(gshscene_report_hash(r2.report), gshscene_report_hash(report.report));
    }
  }
}

// S1: a bad request begins nothing and touches nothing.
TEST_P(SinkConformance, S1_ABadRequestBeginsNothing) {
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    const GSHSCENE_List * list = basic(s);
    GSHSCENE_List * open = s.open();
    auto surface = make_surface(kind);
    uint64_t before = surface->snapshot();
    ReportRef report;
    GSHSCENE_Render_Request good = request_for(list, *surface, report.report);
    std::vector<GSHSCENE_Render_Request> bad(7, good);
    bad[0].list = nullptr;
    bad[1].list = open;
    bad[2].target = nullptr;
    bad[3].report = nullptr;
    bad[4].flags = 1u << 7;
    bad[5]._reserved[3] = 1;
    bad[6].workspace_bytes = 16;
    for (size_t i = 0; i < bad.size(); i++) {
      GSHSCENE_Job job{};
      EXPECT_EQ(gshscene_sink_begin(sink.sink, &bad[i], &job), GSHSCENE_ERR_INVALID) << i;
      GSHSCENE_Job_Status st{};
      gshscene_job_poll(&job, &st);
      EXPECT_EQ(st.state, GSHSCENE_JOB_IDLE) << i;
    }
    EXPECT_EQ(gshscene_sink_begin(sink.sink, &good, nullptr), GSHSCENE_ERR_INVALID);
    EXPECT_EQ(gshscene_sink_begin(nullptr, &good, nullptr), GSHSCENE_ERR_INVALID);
    EXPECT_EQ(surface->snapshot(), before);
  }
}

// S2: caps are asked per target; the reserved kinds are unsupported; a kind the sink does not draw is unsupported.
TEST_P(SinkConformance, S2_CapsArePerTarget) {
  SinkRef sink(make());
  for (uint32_t kind = GSHSCENE_TARGET_RASTER; kind <= GSHSCENE_TARGET_STREAM; kind++) {
    auto surface = make_surface(kind);
    GSHSCENE_Sink_Caps caps{};
    GSHSCENE_Result r = gshscene_sink_caps(sink.sink, &surface->target, &caps);
    bool drawn = false;
    for (uint32_t k : f()->kinds) {
      drawn = drawn || k == kind;
    }
    if (drawn) {
      ASSERT_EQ(r, GSHSCENE_OK) << kind;
      EXPECT_EQ(caps.flags & ~GSHSCENE_CAP_FLAGS_ALL, 0u);
      EXPECT_TRUE(caps.cancel_unit == GSHSCENE_CANCEL_BETWEEN_UNITS || caps.cancel_unit == GSHSCENE_CANCEL_BEFORE_SUBMIT);
      EXPECT_NE(caps.work_measure, nullptr);
    } else {
      EXPECT_EQ(r, GSHSCENE_ERR_UNSUPPORTED) << kind;
    }
  }
  int token = 0;
  for (uint32_t kind : {(uint32_t)GSHSCENE_TARGET_GPU_TEXTURE, (uint32_t)GSHSCENE_TARGET_GPU_SURFACE}) {
    GSHSCENE_Target t{};
    t.kind = kind;
    t.surface = &token;
    GSHSCENE_Sink_Caps caps{};
    EXPECT_EQ(gshscene_sink_caps(sink.sink, &t, &caps), GSHSCENE_ERR_UNSUPPORTED);
  }
}

// S3: completion is observable; on_complete runs once, before the job reads as done; the job can be reused.
TEST_P(SinkConformance, S3_TheJobCompletesOnceAndCanBeReused) {
  uint32_t kind = f()->kinds[0];
  SinkRef sink(make());
  Scene s;
  const GSHSCENE_List * list = basic(s);
  auto surface = make_surface(kind);
  ReportRef report;
  for (int round = 0; round < 3; round++) {
    Outcome o = run(f(), sink.sink, request_for(list, *surface, report.report));
    EXPECT_EQ(o.result, GSHSCENE_OK);
    EXPECT_EQ(o.callbacks, 1);
    EXPECT_EQ(o.status.state, GSHSCENE_JOB_DONE);
  }
  GSHSCENE_Job_Status st{};
  EXPECT_EQ(gshscene_job_poll(nullptr, &st), GSHSCENE_ERR_INVALID);
}

namespace sinkconf {
struct Reentry {
  GSHSCENE_Sink * sink;
  GSHSCENE_Render_Request request; // on the same surface
  GSHSCENE_Result seen = GSHSCENE_OK;
  int calls = 0;
};
inline void begin_again(void * ctx, const GSHSCENE_Job *, size_t units) {
  Reentry * r = (Reentry *)ctx;
  if (units == 1) {
    r->calls++;
    GSHSCENE_Job job{};
    r->seen = gshscene_sink_begin(r->sink, &r->request, &job);
  }
}
} // namespace sinkconf

// S3: from begin until completion the surface is the sink's: a second render on it is refused.
TEST_P(SinkConformance, S3_ABusySurfaceIsRefused) {
  uint32_t kind = f()->kinds[0];
  SinkRef sink(make());
  Scene s;
  const GSHSCENE_List * list = basic(s);
  auto surface = make_surface(kind);
  ReportRef report;
  ReportRef other;
  Reentry re{sink.sink, request_for(list, *surface, other.report)};
  GSHSCENE_Render_Request req = request_for(list, *surface, report.report);
  req.progress = begin_again;
  req.progress_ctx = &re;
  Outcome o = run(f(), sink.sink, req);
  EXPECT_EQ(o.result, GSHSCENE_OK);
  ASSERT_EQ(re.calls, 1);
  EXPECT_EQ(re.seen, GSHSCENE_ERR_INVALID);
  // After completion the surface is free again.
  Outcome again = run(f(), sink.sink, request_for(list, *surface, other.report));
  EXPECT_EQ(again.result, GSHSCENE_OK);
}

// S4: target validation.
TEST_P(SinkConformance, S4_AnInvalidTargetIsRefused) {
  SinkRef sink(make());
  Scene s;
  const GSHSCENE_List * list = basic(s);
  ReportRef report;
  for (uint32_t kind : f()->kinds) {
    auto surface = make_surface(kind);
    uint64_t before = surface->snapshot();
    std::vector<std::pair<GSHSCENE_Target, GSHSCENE_Result>> cases;
    GSHSCENE_Target t = surface->target;
    GSHSCENE_Target c = t;
    c.kind = 0;
    cases.push_back({c, GSHSCENE_ERR_INVALID});
    c = t;
    c.kind = GSHSCENE_TARGET_KIND_COUNT;
    cases.push_back({c, GSHSCENE_ERR_INVALID});
    c = t;
    c.surface = nullptr;
    cases.push_back({c, GSHSCENE_ERR_INVALID});
    c = t;
    c.flags = 1u << 5;
    cases.push_back({c, GSHSCENE_ERR_INVALID});
    c = t;
    c._reserved[0] = 1;
    cases.push_back({c, GSHSCENE_ERR_INVALID});
    c = t;
    c.encoding = GSHSCENE_ENCODING_COUNT;
    cases.push_back({c, GSHSCENE_ERR_INVALID});
    c = t;
    c.encoding = GSHSCENE_ENCODING_HARDWARE_SRGB; // neither a raster nor a document is encoded by hardware
    cases.push_back({c, GSHSCENE_ERR_INVALID});
    c = t;
    c.unit = GSHSCENE_UNIT_COUNT;
    cases.push_back({c, GSHSCENE_ERR_INVALID});
    c = t;
    c.map.dim = 2; // a map that is neither zero nor valid
    c.map.m[0][0] = 1.0;
    c.map.m[1][1] = 0.0 / 1.0;
    c.map.t[0] = 1e300 * 1e300;
    cases.push_back({c, GSHSCENE_ERR_INVALID});
    c = t;
    c.blend_space.transfer = GCOL_TRANSFER_LINEAR; // a space given in part
    cases.push_back({c, GSHSCENE_ERR_INVALID});
    c = t;
    c.blend_space.primaries = GCOL_PRIMARIES_SRGB;
    c.blend_space.transfer = GCOL_TRANSFER_PQ;
    cases.push_back({c, GSHSCENE_ERR_UNSUPPORTED});
    if (kind == GSHSCENE_TARGET_RASTER) {
      c = t;
      c.aa = 1;
      cases.push_back({c, GSHSCENE_ERR_UNSUPPORTED});
      c = t;
      c.unit = GSHSCENE_UNIT_MILLIMETER;
      cases.push_back({c, GSHSCENE_ERR_INVALID});
      c = t;
      c.extent = GSHSCENE_Rect{0, 0, 65, 64};
      cases.push_back({c, GSHSCENE_ERR_INVALID});
      c = t;
      c.extent = GSHSCENE_Rect{-1, 0, 8, 8};
      cases.push_back({c, GSHSCENE_ERR_INVALID});
      c = t;
      c.extent = GSHSCENE_Rect{8, 8, 8, 9};
      cases.push_back({c, GSHSCENE_ERR_INVALID});
    } else {
      static const GSHSCENE_Rect damage{0, 0, 4, 4};
      c = t;
      c.unit = GSHSCENE_UNIT_DEFAULT; // a document states its unit
      cases.push_back({c, GSHSCENE_ERR_INVALID});
      c = t;
      c.extent = GSHSCENE_Rect{0, 0, 4, 4}; // pixel-kind fields are zero on a stream
      cases.push_back({c, GSHSCENE_ERR_INVALID});
      c = t;
      c.damage = &damage;
      cases.push_back({c, GSHSCENE_ERR_INVALID});
      c = t;
      c.aa = 1;
      cases.push_back({c, GSHSCENE_ERR_INVALID});
    }
    for (size_t i = 0; i < cases.size(); i++) {
      GSHSCENE_Render_Request req = request_for(list, *surface, report.report);
      req.target = &cases[i].first;
      GSHSCENE_Job job{};
      EXPECT_EQ(gshscene_sink_begin(sink.sink, &req, &job), cases[i].second) << kind << " case " << i;
      GSHSCENE_Sink_Caps caps{};
      EXPECT_EQ(gshscene_sink_caps(sink.sink, &cases[i].first, &caps), cases[i].second) << kind << " case " << i;
    }
    EXPECT_EQ(surface->snapshot(), before);
  }
}

// S4: inside the damage the render equals the whole render; outside nothing changes.
TEST_P(SinkConformance, S4_DamageDrawsInsideAndTouchesNothingOutside) {
  bool any = false;
  for (uint32_t kind : f()->kinds) {
    if (kind != GSHSCENE_TARGET_RASTER) {
      continue;
    }
    any = true;
    SinkRef sink(make());
    Scene s;
    const GSHSCENE_List * list = basic(s);
    auto whole = make_raster();
    auto part = make_raster();
    auto fresh = make_raster();
    ReportRef report;
    ASSERT_EQ(run(f(), sink.sink, request_for(list, *whole, report.report)).result, GSHSCENE_OK);
    const GSHSCENE_Rect damage{5, 7, 37, 41};
    part->target.damage = &damage;
    ASSERT_EQ(run(f(), sink.sink, request_for(list, *part, report.report)).result, GSHSCENE_OK);
    for (uint32_t y = 0; y < 64; y++) {
      for (uint32_t x = 0; x < 64; x++) {
        bool inside = x >= 5 && x < 37 && y >= 7 && y < 41;
        ASSERT_EQ(part->pixel(x, y), inside ? whole->pixel(x, y) : fresh->pixel(x, y)) << x << "," << y;
      }
    }
    // An extent is a damage that is also the clip of the render.
    auto ext = make_raster();
    ext->target.extent = GSHSCENE_Rect{5, 7, 37, 41};
    ASSERT_EQ(run(f(), sink.sink, request_for(list, *ext, report.report)).result, GSHSCENE_OK);
    EXPECT_EQ(ext->snapshot(), part->snapshot());
  }
  if (!any) {
    GTEST_SKIP() << "no pixel target: damage is a pixel-kind field (S4)";
  }
}

namespace sinkconf {

/** A report's entries, their chains copied (the report's own are gone with its next render). */
struct Entries {
  std::vector<std::vector<size_t>> rows; // class, reason, second, then the chain
  GSHSCENE_Result result = GSHSCENE_ERR_INTERNAL;
  std::vector<size_t> failure;
  size_t limits = 0; // refusals for the sink's own limits
  bool operator==(const Entries & o) const {
    return rows == o.rows && result == o.result && failure == o.failure;
  }
};

inline Entries entries_of(const GSHSCENE_Report * report) {
  Entries out;
  for (const GSHSCENE_Report_Entry & e : entries(report)) {
    std::vector<size_t> row{(size_t)e.entry_class, (size_t)e.reason, e.second};
    row.insert(row.end(), e.chain, e.chain + e.chain_count);
    out.rows.push_back(row);
    out.limits += e.entry_class == GSHSCENE_ENTRY_REFUSED && e.reason == GSHSCENE_REASON_RESOURCE_LIMIT;
  }
  GSHSCENE_Report_Summary sum = summary(report);
  out.result = sum.result;
  out.failure.assign(sum.failure.chain, sum.failure.chain + sum.failure.chain_count);
  return out;
}

/**
 * Items that a damage of (20, 20) to (44, 44) cuts: a fill across its corner, a fill wholly outside it, a clip across
 * its edge around a fill of the whole target, a group across it, and a fill inside it.
 */
inline const GSHSCENE_List * across_the_damage(Scene & s) {
  GSHSCENE_Paint red = solid(1, 0, 0);
  GSHSCENE_Paint blue = solid(0, 0, 1, 0.5);
  GSHSCENE_Group group{};
  group.opacity = 0.5;
  GSHSCENE_List * l = s.open();
  gshscene_list_fill(l, s.sq(4, 4, 30), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  gshscene_list_fill(l, s.sq(50, 2, 10), nullptr, GSHGEOM_FILL_NONZERO, &blue, 0, 0.0);
  gshscene_list_clip_push(l, s.sq(10, 30, 40), nullptr, GSHGEOM_FILL_NONZERO, 0, 0.0);
  gshscene_list_fill(l, s.sq(0, 0, 64), nullptr, GSHGEOM_FILL_NONZERO, &blue, 0, 0.0);
  gshscene_list_clip_pop(l);
  gshscene_list_group_push(l, &group, 0, 0.0);
  gshscene_list_fill(l, s.sq(30, 30, 20), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  gshscene_list_group_pop(l);
  gshscene_list_fill(l, s.sq(24, 24, 8), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  gshscene_list_close(l);
  return l;
}

} // namespace sinkconf

// S4 with S6: whether an item is refused for one of the sink's own limits does not depend on the damage.  At every
// tightness of the sink's limits, a damage-limited render refuses the same items as the whole render (best effort),
// stops at the same item (strict), and equals it inside the damage.
TEST_P(SinkConformance, S4_ARefusalForTheSinksOwnLimitDoesNotDependOnTheDamage) {
  if (!f()->make_limited) {
    GTEST_SKIP() << "the sink has no limit of its own to tighten";
  }
  bool any = false;
  for (uint32_t kind : f()->kinds) {
    any |= kind == GSHSCENE_TARGET_RASTER;
  }
  if (!any) {
    GTEST_SKIP() << "no pixel target: damage is a pixel-kind field (S4)";
  }
  Scene s;
  const GSHSCENE_List * list = across_the_damage(s);
  const GSHSCENE_Rect damage{20, 20, 44, 44};
  size_t refusing = 0;  // levels at which the whole render refuses an item for a limit
  size_t clean = 0;     // levels at which it refuses none
  for (unsigned level = 1; level <= 400; level++) {
    SinkRef sink(f()->make_limited(nullptr, level));
    ASSERT_NE(sink.sink, nullptr);
    for (uint32_t flags : {0u, (uint32_t)GSHSCENE_RENDER_STRICT}) {
      auto whole = make_raster();
      auto part = make_raster();
      auto fresh = make_raster();
      part->target.damage = &damage;
      ReportRef wr;
      ReportRef pr;
      GSHSCENE_Render_Request wq = request_for(list, *whole, wr.report);
      GSHSCENE_Render_Request pq = request_for(list, *part, pr.report);
      wq.flags = pq.flags = flags;
      run(f(), sink.sink, wq);
      run(f(), sink.sink, pq);
      Entries we = entries_of(wr.report);
      Entries pe = entries_of(pr.report);
      ASSERT_TRUE(we.result == GSHSCENE_OK || we.result == GSHSCENE_ERR_REFUSED) << level << " " << we.result;
      EXPECT_TRUE(we == pe) << "level " << level << (flags ? " strict" : "") << ": the whole render refused "
                            << we.limits << " item(s) for the sink's limits, the damage-limited one " << pe.limits
                            << " (results " << we.result << ", " << pe.result << ")";
      for (uint32_t y = 0; y < 64; y++) {
        for (uint32_t x = 0; x < 64; x++) {
          bool inside = x >= 20 && x < 44 && y >= 20 && y < 44;
          ASSERT_EQ(part->pixel(x, y), inside ? whole->pixel(x, y) : fresh->pixel(x, y))
              << "level " << level << (flags ? " strict" : "") << " at " << x << "," << y;
        }
      }
      if (!flags) {
        refusing += we.limits > 0;
        clean += we.limits == 0;
      }
    }
  }
  EXPECT_GT(refusing, 0u) << "no level met a limit on some items and not others: the test cannot see the rule";
  EXPECT_GT(clean, 0u) << "every level met a limit";
}

// S5: the report's order and its summary agree with its entries.
TEST_P(SinkConformance, S5_TheReportIsInOrderAndItsSummaryAgrees) {
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    const GSHSCENE_List * list = basic(s);
    auto surface = make_surface(kind);
    ReportRef report;
    ASSERT_EQ(run(f(), sink.sink, request_for(list, *surface, report.report)).result, GSHSCENE_OK);
    auto e = entries(report.report);
    GSHSCENE_Report_Summary sum = summary(report.report);
    size_t by_class[GSHSCENE_ENTRY_CLASS_COUNT] = {0, 0, 0, 0, 0};
    for (size_t i = 0; i < e.size(); i++) {
      by_class[e[i].entry_class]++;
      if (i == 0) {
        continue;
      }
      std::vector<size_t> a(e[i - 1].chain, e[i - 1].chain + e[i - 1].chain_count);
      std::vector<size_t> b(e[i].chain, e[i].chain + e[i].chain_count);
      ASSERT_TRUE(a < b || (a == b && (e[i - 1].entry_class < e[i].entry_class ||
                                          (e[i - 1].entry_class == e[i].entry_class && e[i - 1].reason <= e[i].reason))))
          << "entries " << i - 1 << " and " << i << " are out of order";
    }
    for (int c = 1; c < GSHSCENE_ENTRY_CLASS_COUNT; c++) {
      EXPECT_EQ(sum.by_class[c], by_class[c]) << c;
    }
    EXPECT_EQ(sum.counted, e.size());
    EXPECT_EQ(sum.overflowed, 0);
  }
}

// S5: past the cap the report counts, says it overflowed, and the render is ERR_LIMIT.
TEST_P(SinkConformance, S5_TheReportCapIsALimitNotATruncation) {
  uint32_t kind = f()->kinds[0];
  Scene s;
  const GSHSCENE_List * list = basic(s);
  size_t ties = basic_ties(list);
  ASSERT_GE(ties, 2u);
  for (size_t cap : {ties - 1, ties}) {
    SinkRef sink(make());
    GSHSCENE_Limits limits{};
    limits.max_report_entries = cap;
    ReportRef report(nullptr, &limits);
    auto surface = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *surface);
    size_t expected = ties;
    if (!(caps.flags & GSHSCENE_CAP_CLIP_AA)) {
      expected += 1;
    }
    if (!(caps.flags & GSHSCENE_CAP_BLEND_SPACES)) {
      expected += 1;
    }
    Outcome o = run(f(), sink.sink, request_for(list, *surface, report.report));
    GSHSCENE_Report_Summary sum = summary(report.report);
    EXPECT_EQ(sum.counted, expected);
    if (expected > cap) {
      EXPECT_EQ(o.result, GSHSCENE_ERR_LIMIT) << cap;
      EXPECT_EQ(sum.overflowed, 1);
      EXPECT_EQ(gshscene_report_count(report.report), cap);
    } else {
      EXPECT_EQ(o.result, GSHSCENE_OK) << cap;
      EXPECT_EQ(sum.overflowed, 0);
    }
  }
}

// S6: best effort skips what the caps refuse and says so; strict refuses before the target is touched.
TEST_P(SinkConformance, S6_BestEffortSkipsAndStrictRefusesBeforeDrawing) {
  bool any = false;
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    auto surface = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *surface);
    GSHSCENE_Reason reason = GSHSCENE_REASON_COUNT;
    const GSHSCENE_List * list = refusable(s, caps, &reason);
    if (!list) {
      continue;
    }
    any = true;
    ReportRef report;
    Outcome o = run(f(), sink.sink, request_for(list, *surface, report.report));
    EXPECT_EQ(o.result, GSHSCENE_OK);
    auto e = entries(report.report);
    ASSERT_EQ(summary(report.report).by_class[GSHSCENE_ENTRY_REFUSED], 1u);
    bool found = false;
    for (const auto & x : e) {
      if (x.entry_class == GSHSCENE_ENTRY_REFUSED) {
        found = true;
        EXPECT_EQ(x.reason, reason);
        ASSERT_EQ(x.chain_count, 1u);
        EXPECT_EQ(x.chain[0], 1u);
      }
    }
    EXPECT_TRUE(found);
    EXPECT_EQ(summary(report.report).units_done, gshscene_list_expansion(list));

    auto strict_surface = make_surface(kind);
    uint64_t before = strict_surface->snapshot();
    ReportRef strict_report;
    GSHSCENE_Render_Request req = request_for(list, *strict_surface, strict_report.report);
    req.flags = GSHSCENE_RENDER_STRICT;
    Outcome so = run(f(), sink.sink, req);
    EXPECT_EQ(so.result, GSHSCENE_ERR_REFUSED);
    EXPECT_EQ(so.callbacks, 1);
    EXPECT_EQ(strict_surface->snapshot(), before) << "strict with a planned refusal touched the target";
    EXPECT_EQ(summary(strict_report.report).units_processed, 0u);
    EXPECT_EQ(summary(strict_report.report).by_class[GSHSCENE_ENTRY_REFUSED], 1u);
  }
  if (!any) {
    GTEST_SKIP() << "the caps refuse nothing the suite can build";
  }
}

// S6, AD-12, AD-23: an approximation is reported and never fails a render, strict or not.
TEST_P(SinkConformance, S6_ApproximationsAreReportedAndNeverFail) {
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    const GSHSCENE_List * list = basic(s);
    auto surface = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *surface);
    size_t expected = (caps.flags & GSHSCENE_CAP_CLIP_AA ? 0u : 1u) + (caps.flags & GSHSCENE_CAP_BLEND_SPACES ? 0u : 1u);
    ReportRef report;
    GSHSCENE_Render_Request req = request_for(list, *surface, report.report);
    req.flags = GSHSCENE_RENDER_STRICT;
    EXPECT_EQ(run(f(), sink.sink, req).result, GSHSCENE_OK);
    EXPECT_EQ(summary(report.report).by_class[GSHSCENE_ENTRY_APPROXIMATED], expected);
    for (const auto & x : entries(report.report)) {
      if (x.entry_class == GSHSCENE_ENTRY_APPROXIMATED) {
        EXPECT_TRUE(x.reason == (x.chain[0] == 1 ? GSHSCENE_REASON_CLIP_ALIASED : GSHSCENE_REASON_BLEND_SPACE));
      }
    }
  }
}

namespace sinkconf {
struct CancelAt {
  GSHSCENE_Cancel * cancel;
  size_t at;
};
inline void cancel_at(void * ctx, const GSHSCENE_Job *, size_t units) {
  CancelAt * c = (CancelAt *)ctx;
  if (units == c->at) {
    gshscene_cancel_set(c->cancel);
  }
}
} // namespace sinkconf

// S7: a token set before the render begins: nothing is done.
TEST_P(SinkConformance, S7_CancelledBeforeTheFirstUnitDoesNothing) {
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    const GSHSCENE_List * list = basic(s);
    auto surface = make_surface(kind);
    uint64_t before = surface->snapshot();
    ReportRef report;
    GSHSCENE_Cancel cancel;
    gshscene_cancel_init(&cancel);
    gshscene_cancel_set(&cancel);
    GSHSCENE_Render_Request req = request_for(list, *surface, report.report);
    req.cancel = &cancel;
    Outcome o = run(f(), sink.sink, req);
    EXPECT_EQ(o.result, GSHSCENE_ERR_CANCELLED);
    EXPECT_EQ(o.callbacks, 1);
    EXPECT_EQ(o.status.units_processed, 0u);
    EXPECT_EQ(surface->snapshot(), before);
    EXPECT_TRUE(gshscene_cancel_is_set(&cancel)) << "a sink never clears the token";
  }
}

// S7: the token set in the progress call of unit k; the sink stops where its caps say, within its declared bound.
TEST_P(SinkConformance, S7_CancelStopsAtTheDeclaredUnitWithinTheDeclaredBound) {
  for (uint32_t kind : f()->kinds) {
    Scene s;
    const GSHSCENE_List * list = basic(s);
    size_t total = gshscene_list_expansion(list);
    for (size_t k = 1; k < total; k++) {
      SinkRef sink(make());
      auto surface = make_surface(kind);
      GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *surface);
      ReportRef report;
      GSHSCENE_Cancel cancel;
      gshscene_cancel_init(&cancel);
      CancelAt at{&cancel, k};
      GSHSCENE_Render_Request req = request_for(list, *surface, report.report);
      req.cancel = &cancel;
      req.progress = cancel_at;
      req.progress_ctx = &at;
      Outcome o = run(f(), sink.sink, req);
      GSHSCENE_Report_Summary sum = summary(report.report);
      EXPECT_LE(sum.work_max, caps.cancel_work_bound) << "k " << k;
      EXPECT_LE(sum.units_done, sum.units_processed);
      if (caps.cancel_unit == GSHSCENE_CANCEL_BETWEEN_UNITS) {
        EXPECT_EQ(o.result, GSHSCENE_ERR_CANCELLED) << "k " << k;
        EXPECT_EQ(sum.units_processed, k) << "a token set during unit k's progress call is seen before unit k + 1";
      } else {
        EXPECT_EQ(o.result, GSHSCENE_OK) << "a before-submit sink completes once submitted";
        EXPECT_EQ(sum.units_processed, total);
      }
    }
  }
}

// S7: a whole render keeps its declared work bound.
TEST_P(SinkConformance, S7_TheWorkBetweenChecksIsWithinTheDeclaredBound) {
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    const GSHSCENE_List * list = basic(s);
    auto surface = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *surface);
    ReportRef report;
    Outcome o = run(f(), sink.sink, request_for(list, *surface, report.report));
    ASSERT_EQ(o.result, GSHSCENE_OK);
    EXPECT_LE(summary(report.report).work_max, caps.cancel_work_bound);
    EXPECT_EQ(o.status.work_max, summary(report.report).work_max);
    EXPECT_GT(summary(report.report).work_max, 0u) << "a sink that did work states some";
  }
}

// S8: the conflation flag is refused before drawing, with and without strict.
TEST_P(SinkConformance, S8_TheConflationFlagIsRefusedBeforeDrawing) {
  for (uint32_t kind : f()->kinds) {
    for (uint32_t flags : {0u, (uint32_t)GSHSCENE_RENDER_STRICT}) {
      SinkRef sink(make());
      Scene s;
      const GSHSCENE_List * list = basic(s);
      auto surface = make_surface(kind);
      surface->target.flags = GSHSCENE_TARGET_SEAMLESS;
      uint64_t before = surface->snapshot();
      ReportRef report;
      GSHSCENE_Render_Request req = request_for(list, *surface, report.report);
      req.flags = flags;
      Outcome o = run(f(), sink.sink, req);
      EXPECT_EQ(o.result, GSHSCENE_ERR_REFUSED);
      EXPECT_EQ(surface->snapshot(), before);
      auto e = entries(report.report);
      ASSERT_EQ(e.size(), 1u);
      EXPECT_EQ(e[0].entry_class, GSHSCENE_ENTRY_REFUSED);
      EXPECT_EQ(e[0].reason, GSHSCENE_REASON_SEAMLESS);
      EXPECT_EQ(e[0].chain_count, 0u);
    }
  }
}

// S9: caller memory: the exact workspace, no allocation over a loop of frames, the same output; one byte less is a
// limit.  A sink without the cap refuses the flag.  The sink has an allocator of its own, so that what it takes is
// told from the report's growth: the sink takes nothing in any frame, the first included.
TEST_P(SinkConformance, S9_CallerMemoryAllocatesNothing) {
  for (uint32_t kind : f()->kinds) {
    tracker::Tracker t;
    tracker::Tracker ts;
    GSHSCENE_Allocator alloc = tracker::allocator_for(&t);
    GSHSCENE_Allocator sink_alloc = tracker::allocator_for(&ts);
    Scene s;
    const GSHSCENE_List * list = basic(s);
    {
      SinkRef sink(make(&sink_alloc));
      ReportRef report(&alloc);
      auto reference = make_surface(kind);
      ASSERT_EQ(run(f(), sink.sink, request_for(list, *reference, report.report)).result, GSHSCENE_OK);
      uint64_t reference_report = gshscene_report_hash(report.report);
      auto surface = make_surface(kind);
      GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *surface);
      GSHSCENE_Render_Request req = request_for(list, *surface, report.report);
      req.flags = GSHSCENE_RENDER_CALLER_MEMORY;
      size_t need = 0;
      if (!(caps.flags & GSHSCENE_CAP_CALLER_MEMORY)) {
        EXPECT_EQ(gshscene_sink_workspace_bytes(sink.sink, &req, &need), GSHSCENE_ERR_REFUSED);
        uint64_t before = surface->snapshot();
        Outcome o = run(f(), sink.sink, req);
        EXPECT_EQ(o.result, GSHSCENE_ERR_REFUSED);
        EXPECT_EQ(surface->snapshot(), before);
        auto e = entries(report.report);
        ASSERT_EQ(e.size(), 1u);
        EXPECT_EQ(e[0].reason, GSHSCENE_REASON_CALLER_MEMORY);
        continue;
      }
      ASSERT_EQ(gshscene_sink_workspace_bytes(sink.sink, &req, &need), GSHSCENE_OK);
      ASSERT_GT(need, 0u);
      // The workspace at an odd address, and 4096 bytes of canary after it: a sink writes nothing outside it.
      std::vector<unsigned char> workspace(need + 1 + 4096, 0xc5);
      // One byte less: a limit, the target untouched, nothing allocated (S9_AShortWorkspaceAllocatesNothing).
      req.workspace = workspace.data() + 1;
      req.workspace_bytes = need - 1;
      uint64_t before = surface->snapshot();
      Outcome small = run(f(), sink.sink, req);
      EXPECT_EQ(small.result, GSHSCENE_ERR_LIMIT);
      EXPECT_EQ(summary(report.report).workspace_needed, 0u);
      EXPECT_EQ(surface->snapshot(), before);
      // Exactly the need, at an odd address: the sink allocates nothing in any frame, and frames 2..n nothing
      // allocates anywhere.
      req.workspace_bytes = need;
      for (int frame = 0; frame < 5; frame++) {
        auto fresh = make_surface(kind);
        req.target = &fresh->target;
        long calls = t.calls;
        long sink_calls = ts.calls;
        Outcome o = run(f(), sink.sink, req);
        EXPECT_EQ(o.result, GSHSCENE_OK);
        EXPECT_EQ(ts.calls, sink_calls) << "frame " << frame << ": the sink allocated";
        if (frame > 0) {
          EXPECT_EQ(t.calls, calls) << "frame " << frame << " allocated";
        }
        EXPECT_EQ(fresh->snapshot(), reference->snapshot());
        for (size_t i = need + 1; i < workspace.size(); i++) {
          ASSERT_EQ(workspace[i], 0xc5) << "the sink wrote past its workspace, at byte " << i - 1;
        }
        GSHSCENE_Report_Summary sum = summary(report.report);
        EXPECT_EQ(sum.workspace_needed, need);
        // The report is the reference's but for the workspace it states.
        (void)reference_report;
      }
    }
    EXPECT_TRUE(t.live.empty());
    EXPECT_TRUE(ts.live.empty());
  }
}

// S9: a workspace too small, or none, is ERR_LIMIT with no allocation at all (S9 is absolute: the render does not
// allocate even to measure its need): the sink's and the report's allocator see no call, and one that fails every
// call changes nothing; the target is untouched, the summary states no need and the failure's reason names the
// query, which gives the exact need.
TEST_P(SinkConformance, S9_AShortWorkspaceAllocatesNothing) {
  for (uint32_t kind : f()->kinds) {
    tracker::Tracker t;
    GSHSCENE_Allocator alloc = tracker::allocator_for(&t);
    Scene s;
    const GSHSCENE_List * lists[2] = {basic(s), across_the_damage(s)};
    {
      SinkRef sink(make(&alloc));
      ReportRef report(&alloc);
      auto surface = make_surface(kind);
      GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *surface);
      if (!(caps.flags & GSHSCENE_CAP_CALLER_MEMORY)) {
        continue; // S9_CallerMemoryAllocatesNothing: the flag is refused
      }
      for (const GSHSCENE_List * list : lists) {
        GSHSCENE_Render_Request req = request_for(list, *surface, report.report);
        req.flags = GSHSCENE_RENDER_CALLER_MEMORY;
        size_t need = 0;
        ASSERT_EQ(gshscene_sink_workspace_bytes(sink.sink, &req, &need), GSHSCENE_OK);
        ASSERT_GT(need, 16u);
        std::vector<unsigned char> workspace(need + 1, 0xc5);
        for (size_t bytes : {(size_t)0, (size_t)1, (size_t)16, need / 2, need - 1}) {
          for (int failing = 0; failing < 2; failing++) {
            std::fill(workspace.begin(), workspace.end(), (unsigned char)0xc5);
            req.workspace = bytes ? workspace.data() + 1 : nullptr;
            req.workspace_bytes = bytes;
            uint64_t before = surface->snapshot();
            long calls = t.calls;
            if (failing) {
              t.fail_from = t.calls;
              t.persistent = true;
            }
            Outcome o = run(f(), sink.sink, req);
            t.fail_from = -1;
            t.persistent = false;
            EXPECT_EQ(o.result, GSHSCENE_ERR_LIMIT) << bytes << " bytes of " << need << (failing ? ", allocator failing" : "");
            EXPECT_EQ(o.callbacks, 1);
            EXPECT_EQ(t.calls, calls) << bytes << " bytes of " << need << ": a short workspace allocated";
            EXPECT_EQ(surface->snapshot(), before) << bytes;
            GSHSCENE_Report_Summary sum = summary(report.report);
            EXPECT_EQ(sum.workspace_needed, 0u) << "a render does not measure what it was not given";
            EXPECT_EQ(sum.failure.result, GSHSCENE_ERR_LIMIT);
            EXPECT_NE(std::string(sum.failure.reason).find("gshscene_sink_workspace_bytes"), std::string::npos)
                << sum.failure.reason;
            EXPECT_EQ(gshscene_report_count(report.report), 0u);
            EXPECT_EQ(workspace[0], 0xc5) << "the sink wrote before a short workspace";
            for (size_t i = 1 + bytes; i < workspace.size(); i++) {
              ASSERT_EQ(workspace[i], 0xc5) << bytes << " bytes given: the sink wrote past them, at byte " << i - 1;
            }
          }
          // The query with the same short workspace gives the exact need (it is not a render, and may allocate).
          size_t again = 0;
          EXPECT_EQ(gshscene_sink_workspace_bytes(sink.sink, &req, &again), GSHSCENE_OK);
          EXPECT_EQ(again, need) << bytes;
        }
      }
    }
    EXPECT_TRUE(t.live.empty());
  }
}

// S10: after a render the sink holds no reference; prepare holds by id until evict or destroy.
TEST_P(SinkConformance, S10_NoReferenceOutlivesTheRenderButPreparedOnes) {
  for (uint32_t kind : f()->kinds) {
    Scene s;
    const GSHSCENE_List * list = basic(s);
    std::vector<size_t> counts;
    for (const GSHSCENE_Resource * r : s.held) {
      counts.push_back(gshscene_resource_refcount(r));
    }
    auto surface = make_surface(kind);
    tracker::Tracker t;
    GSHSCENE_Allocator alloc = tracker::allocator_for(&t);
    {
      SinkRef sink(make(&alloc));
      GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *surface);
      ReportRef report;
      ASSERT_EQ(run(f(), sink.sink, request_for(list, *surface, report.report)).result, GSHSCENE_OK);
      for (size_t i = 0; i < s.held.size(); i++) {
        EXPECT_EQ(gshscene_resource_refcount(s.held[i]), counts[i]) << i;
      }
      ASSERT_EQ(gshscene_sink_prepare(sink.sink, list, &surface->target), GSHSCENE_OK);
      uint64_t bytes = 0;
      ASSERT_EQ(gshscene_sink_static_bytes(sink.sink, &bytes), GSHSCENE_OK);
      if (!(caps.flags & GSHSCENE_CAP_PREPARE)) {
        EXPECT_EQ(bytes, 0u);
        continue;
      }
      uint64_t expect = 0;
      for (size_t i = 0; i < s.held.size(); i++) {
        EXPECT_EQ(gshscene_resource_refcount(s.held[i]), counts[i] + 1) << i;
        expect += gshscene_resource_bytes(s.held[i]);
      }
      EXPECT_EQ(bytes, expect);
      ASSERT_EQ(run(f(), sink.sink, request_for(list, *surface, report.report)).result, GSHSCENE_OK);
      EXPECT_EQ(summary(report.report).static_bytes, expect);
      EXPECT_EQ(gshscene_sink_evict(sink.sink, gshscene_resource_id(s.held[0])), GSHSCENE_OK);
      EXPECT_EQ(gshscene_resource_refcount(s.held[0]), counts[0]);
      ASSERT_EQ(gshscene_sink_static_bytes(sink.sink, &bytes), GSHSCENE_OK);
      EXPECT_EQ(bytes, expect - gshscene_resource_bytes(s.held[0])) << "evict gives the bytes back";
      EXPECT_EQ(gshscene_sink_evict(sink.sink, 0), GSHSCENE_OK);
    }
    for (size_t i = 0; i < s.held.size(); i++) {
      EXPECT_EQ(gshscene_resource_refcount(s.held[i]), counts[i]) << "destroy releases what prepare held";
    }
    EXPECT_TRUE(t.live.empty()) << "the sink freed everything it took";
  }
}

// S12: the output and the report do not depend on the allocator, the instance of the sink or the workspace's address.
TEST_P(SinkConformance, S12_TheOutputDependsOnTheListTargetAndRequestOnly) {
  for (uint32_t kind : f()->kinds) {
    Scene s;
    const GSHSCENE_List * list = basic(s);
    tracker::Tracker t;
    GSHSCENE_Allocator alloc = tracker::allocator_for(&t);
    SinkRef a(make());
    SinkRef b(make(&alloc));
    auto sa = make_surface(kind);
    auto sb = make_surface(kind);
    ReportRef ra;
    ReportRef rb(&alloc);
    ASSERT_EQ(run(f(), a.sink, request_for(list, *sa, ra.report)).result, GSHSCENE_OK);
    ASSERT_EQ(run(f(), b.sink, request_for(list, *sb, rb.report)).result, GSHSCENE_OK);
    EXPECT_EQ(sa->snapshot(), sb->snapshot());
    EXPECT_EQ(gshscene_report_hash(ra.report), gshscene_report_hash(rb.report));
  }
}

// S13: a sink that cannot block refuses wait and the one call before anything begins; poll and on_complete see the end.
TEST_P(SinkConformance, S13_ASinkThatCannotBlockNeverBlocks) {
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    const GSHSCENE_List * list = basic(s);
    auto surface = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *surface);
    if (caps.flags & GSHSCENE_CAP_CAN_BLOCK) {
      continue;
    }
    uint64_t before = surface->snapshot();
    ReportRef report;
    GSHSCENE_Render_Request req = request_for(list, *surface, report.report);
    EXPECT_EQ(gshscene_sink_render(sink.sink, &req), GSHSCENE_ERR_UNSUPPORTED);
    EXPECT_EQ(surface->snapshot(), before);
    Outcome o;
    req.on_complete = count_complete;
    req.on_complete_ctx = &o;
    GSHSCENE_Job job{};
    ASSERT_EQ(gshscene_sink_begin(sink.sink, &req, &job), GSHSCENE_OK);
    EXPECT_EQ(gshscene_sink_wait(sink.sink, &job), GSHSCENE_ERR_UNSUPPORTED);
    GSHSCENE_Job_Status st{};
    for (int turns = 0; turns < 1000000; turns++) {
      gshscene_job_poll(&job, &st);
      if (st.state == GSHSCENE_JOB_DONE) {
        break;
      }
      ASSERT_NE(f()->pump, nullptr);
      f()->pump(sink.sink);
    }
    EXPECT_EQ(st.state, GSHSCENE_JOB_DONE);
    EXPECT_EQ(st.result, GSHSCENE_OK);
    EXPECT_EQ(o.callbacks, 1);
    EXPECT_EQ(gshscene_sink_wait(sink.sink, &job), GSHSCENE_ERR_UNSUPPORTED) << "even when the job is done";
  }
}

// S14: a thread-affine sink refuses calls from another thread; the cancel token works from any thread.
TEST_P(SinkConformance, S14_ThreadAffinity) {
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    const GSHSCENE_List * list = basic(s);
    auto surface = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *surface);
    ReportRef report;
    GSHSCENE_Render_Request req = request_for(list, *surface, report.report);
    GSHSCENE_Result from_other = GSHSCENE_ERR_INTERNAL;
    GSHSCENE_Job other_job{};
    std::thread th([&] { from_other = gshscene_sink_begin(sink.sink, &req, &other_job); });
    th.join();
    if (caps.flags & GSHSCENE_CAP_THREAD_AFFINE) {
      EXPECT_EQ(from_other, GSHSCENE_ERR_INVALID);
      EXPECT_EQ(surface->snapshot(), make_surface(kind)->snapshot());
      // A job begun here cannot be polled there.
      GSHSCENE_Job job{};
      GSHSCENE_Result begun = gshscene_sink_begin(sink.sink, &req, &job);
      ASSERT_TRUE(begun == GSHSCENE_OK);
      GSHSCENE_Result polled = GSHSCENE_ERR_INTERNAL;
      std::thread tp([&] {
        GSHSCENE_Job_Status st{};
        polled = gshscene_job_poll(&job, &st);
      });
      tp.join();
      EXPECT_EQ(polled, GSHSCENE_ERR_INVALID);
      if (caps.flags & GSHSCENE_CAP_CAN_BLOCK) {
        GSHSCENE_Result waited = GSHSCENE_ERR_INTERNAL;
        std::thread tw([&] { waited = gshscene_sink_wait(sink.sink, &job); });
        tw.join();
        EXPECT_EQ(waited, GSHSCENE_ERR_INVALID) << "a wait from another thread";
      }
      GSHSCENE_Job_Status st{};
      for (int turns = 0; turns < 1000000; turns++) {
        gshscene_job_poll(&job, &st);
        if (st.state == GSHSCENE_JOB_DONE) {
          break;
        }
        if (caps.flags & GSHSCENE_CAP_CAN_BLOCK) {
          gshscene_sink_wait(sink.sink, &job);
        } else {
          f()->pump(sink.sink);
        }
      }
      // destroy from another thread is refused too
      GSHSCENE_Result destroyed = GSHSCENE_ERR_INTERNAL;
      std::thread td([&] { destroyed = gshscene_sink_destroy(sink.sink); });
      td.join();
      EXPECT_EQ(destroyed, GSHSCENE_ERR_INVALID);
    } else {
      EXPECT_EQ(from_other, GSHSCENE_OK);
      GSHSCENE_Job_Status st{};
      for (int turns = 0; turns < 1000000; turns++) {
        gshscene_job_poll(&other_job, &st);
        if (st.state == GSHSCENE_JOB_DONE) {
          break;
        }
        if (caps.flags & GSHSCENE_CAP_CAN_BLOCK) {
          gshscene_sink_wait(sink.sink, &other_job);
        } else {
          f()->pump(sink.sink);
        }
      }
      EXPECT_EQ(st.result, GSHSCENE_OK);
    }
    // The token, set on another thread, is honored here.
    GSHSCENE_Cancel cancel;
    gshscene_cancel_init(&cancel);
    std::thread tc([&] { gshscene_cancel_set(&cancel); });
    tc.join();
    ReportRef r2;
    auto s2 = make_surface(kind);
    GSHSCENE_Render_Request rq = request_for(list, *s2, r2.report);
    rq.cancel = &cancel;
    EXPECT_EQ(run(f(), sink.sink, rq).result, GSHSCENE_ERR_CANCELLED);
  }
}

// S15: readback copies the extent's pixels of a completed render; a sink without it says so.
TEST_P(SinkConformance, S15_ReadbackCopiesTheExtent) {
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    const GSHSCENE_List * list = basic(s);
    auto surface = make_surface(kind);
    if (kind == GSHSCENE_TARGET_RASTER) {
      surface->target.extent = GSHSCENE_Rect{3, 5, 40, 44};
    }
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *surface);
    ReportRef report;
    GSHSCENE_Render_Request req = request_for(list, *surface, report.report);
    GSHSCENE_Job job{};
    GSHSCENE_Result begun = gshscene_sink_begin(sink.sink, &req, &job);
    ASSERT_EQ(begun, GSHSCENE_OK);
    GSHSCENE_Job_Status st{};
    for (int turns = 0; turns < 1000000; turns++) {
      gshscene_job_poll(&job, &st);
      if (st.state == GSHSCENE_JOB_DONE) {
        break;
      }
      GIMG_Raster * early = nullptr;
      if (kind == GSHSCENE_TARGET_RASTER && turns == 0 && (caps.flags & GSHSCENE_CAP_READBACK)) {
        EXPECT_EQ(gimg_raster_create(37, 39, gimg_raster_format(surface->raster), GIMG_RASTER_OWNED, nullptr, 0, &early), GIMG_OK);
        EXPECT_EQ(gshscene_sink_readback(sink.sink, &job, early), GSHSCENE_ERR_INVALID) << "not done";
        gimg_raster_destroy(early);
      }
      if (caps.flags & GSHSCENE_CAP_CAN_BLOCK) {
        gshscene_sink_wait(sink.sink, &job);
      } else {
        f()->pump(sink.sink);
      }
    }
    ASSERT_EQ(st.result, GSHSCENE_OK);
    if (kind != GSHSCENE_TARGET_RASTER) {
      auto r = make_raster();
      GSHSCENE_Result got = gshscene_sink_readback(sink.sink, &job, r->raster);
      EXPECT_TRUE(got == GSHSCENE_ERR_INVALID || got == GSHSCENE_ERR_UNSUPPORTED);
      continue;
    }
    GIMG_Raster * out = nullptr;
    ASSERT_EQ(gimg_raster_create(37, 39, gimg_raster_format(surface->raster), GIMG_RASTER_OWNED, nullptr, 0, &out), GIMG_OK);
    GSHSCENE_Result got = gshscene_sink_readback(sink.sink, &job, out);
    if (!(caps.flags & GSHSCENE_CAP_READBACK)) {
      EXPECT_EQ(got, GSHSCENE_ERR_UNSUPPORTED);
    } else {
      ASSERT_EQ(got, GSHSCENE_OK);
      for (uint32_t y = 0; y < 39; y++) {
        for (uint32_t x = 0; x < 37; x++) {
          uint32_t v;
          std::memcpy(&v, (const unsigned char *)gimg_raster_pixels_const(out) + y * gimg_raster_stride_bytes(out) + x * 4u, 4);
          ASSERT_EQ(v, surface->pixel(x + 3, y + 5));
        }
      }
      GIMG_Raster * wrong = nullptr;
      EXPECT_EQ(gimg_raster_create(36, 39, gimg_raster_format(surface->raster), GIMG_RASTER_OWNED, nullptr, 0, &wrong), GIMG_OK);
      EXPECT_EQ(gshscene_sink_readback(sink.sink, &job, wrong), GSHSCENE_ERR_INVALID);
      gimg_raster_destroy(wrong);
    }
    gimg_raster_destroy(out);
  }
}

// Allocation failure at every call of a render: ERR_OOM or OK, a consistent report, no leak.
TEST_P(SinkConformance, EveryAllocationOfARenderCanFail) {
  for (uint32_t kind : f()->kinds) {
    Scene s;
    const GSHSCENE_List * list = basic(s);
    bool reached_ok = false;
    int ooms = 0;
    for (long fail = 0; fail < 400 && !reached_ok; fail++) {
      tracker::Tracker t;
      GSHSCENE_Allocator alloc = tracker::allocator_for(&t);
      GSHSCENE_Sink * raw = make(&alloc);
      ASSERT_NE(raw, nullptr);
      {
        SinkRef sink(raw);
        GSHSCENE_Report * report = nullptr;
        ASSERT_EQ(gshscene_report_create(&alloc, nullptr, &report), GSHSCENE_OK);
        auto surface = make_surface(kind);
        t.fail_from = t.calls + fail;
        Outcome o = run(f(), sink.sink, request_for(list, *surface, report));
        t.fail_from = -1;
        if (o.result == GSHSCENE_OK) {
          reached_ok = true;
        } else {
          EXPECT_EQ(o.result, GSHSCENE_ERR_OOM) << "fail " << fail;
          EXPECT_EQ(summary(report).result, GSHSCENE_ERR_OOM);
          EXPECT_EQ(o.callbacks, 1);
          ooms++;
        }
        gshscene_report_destroy(report);
      }
      EXPECT_TRUE(t.live.empty()) << "fail " << fail << " leaked";
    }
    EXPECT_TRUE(reached_ok);
    EXPECT_GT(ooms, 0) << "no allocation of a render was failed: the sweep saw nothing";
  }
}

// A failing stream at every write: ERR_IO.
TEST_P(SinkConformance, EveryWriteToAStreamCanFail) {
  bool any = false;
  for (uint32_t kind : f()->kinds) {
    if (kind != GSHSCENE_TARGET_STREAM) {
      continue;
    }
    any = true;
    Scene s;
    const GSHSCENE_List * list = basic(s);
    SinkRef sink(make());
    long writes = 0;
    {
      auto surface = make_stream();
      ReportRef report;
      ASSERT_EQ(run(f(), sink.sink, request_for(list, *surface, report.report)).result, GSHSCENE_OK);
      writes = surface->writes;
      ASSERT_EQ(writes, 0) << "counting starts when fail_at is set";
      auto counting = make_stream();
      counting->fail_at = LONG_MAX;
      ASSERT_EQ(run(f(), sink.sink, request_for(list, *counting, report.report)).result, GSHSCENE_OK);
      writes = counting->writes;
    }
    ASSERT_GT(writes, 0);
    for (long k = 0; k < writes; k++) {
      auto surface = make_stream();
      surface->fail_at = k;
      ReportRef report;
      EXPECT_EQ(run(f(), sink.sink, request_for(list, *surface, report.report)).result, GSHSCENE_ERR_IO) << "write " << k;
    }
  }
  if (!any) {
    GTEST_SKIP() << "no stream target";
  }
}

/* --- runs from a font (story 14a, glyph.h) --------------------------------------------------------------- */

namespace sinkconf {

/** A list of one fill of @p run under @p map (NULL: the identity), between two fills of squares. */
inline const GSHSCENE_List * one_run(Scene & s, const GSHSCENE_Resource * run, const GSHGEOM_Map * map = nullptr) {
  GSHSCENE_Paint red = solid(1, 0, 0);
  GSHSCENE_List * l = s.open();
  gshscene_list_fill(l, s.sq(1, 1, 3), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  gshscene_list_fill(l, run, map, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  gshscene_list_fill(l, s.sq(50, 50, 3), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  gshscene_list_close(l);
  return l;
}

/** Whether @p sink draws runs from a font on @p surface's target. */
inline bool draws_glyphs(GSHSCENE_Sink * sink, const Surface & surface) {
  return (caps_of(sink, surface).flags & GSHSCENE_CAP_GLYPHS_FROM_FONT) != 0;
}

/** The entries of class @p c. */
inline std::vector<GSHSCENE_Report_Entry> of_class(const GSHSCENE_Report * report, GSHSCENE_Entry_Class c) {
  std::vector<GSHSCENE_Report_Entry> out;
  for (const auto & e : entries(report)) {
    if (e.entry_class == c) {
      out.push_back(e);
    }
  }
  return out;
}

inline GSHGEOM_Map rotated(double degrees, double tx, double ty) {
  GSHGEOM_Map r;
  GSHGEOM_Map t;
  gshgeom_map_rotate(GSHGEOM_ANGLE_DEGREES, degrees, &r);
  gshgeom_map_translate(2, tx, ty, 0.0, &t);
  gshgeom_map_compose(&t, &r, &r);
  return r;
}

}  // namespace sinkconf

// AD-5, AD-13: a sink calls the provider's fast tier exactly where the route says FAST (a pixel target, a map the
// predicate accepts, an integer ppem), and the general route's outline everywhere else; mode NONE reports nothing.
TEST_P(SinkConformance, Glyphs_EachGlyphGoesToTheProviderByItsRoute) {
  bool any = false;
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    auto surface = make_surface(kind);
    if (!draws_glyphs(sink.sink, *surface)) {
      continue;
    }
    any = true;
    GSHGEOM_Map place;
    gshgeom_map_translate(2, 0.40625, -2.5, 0.0, &place);
    const GSHSCENE_List * list = one_run(s, s.glyphs(s.face(), {1, 2, 3, 0}, 8.0, GSHSCENE_HINT_NONE), &place);
    gshscene_tp_reset(&s.provider);
    ReportRef report;
    EXPECT_EQ(run(f(), sink.sink, request_for(list, *surface, report.report)).result, GSHSCENE_OK);
    bool pixels = gshscene_target_kind_has_pixels((GSHSCENE_Target_Kind)kind) != 0;
    EXPECT_EQ(gcu_atomic_size_load(&s.provider.fast_calls), pixels ? 4u : 0u) << "the fast tier, taken";
    EXPECT_EQ(gcu_atomic_size_load(&s.provider.outline_calls), pixels ? 0u : 4u) << "the general route";
    EXPECT_EQ(gshscene_report_count(report.report), 0u) << "mode NONE reports nothing";
  }
  if (!any) {
    GTEST_SKIP() << "no target draws runs from a font";
  }
}

// D3, D7: a rotated run, or a size that is not an integer ppem, takes the general route, with one entry per run under
// FONT and none under NONE; a stream never has one.
TEST_P(SinkConformance, Glyphs_TheGeneralRouteOfAHintedRunIsOneEntryPerRun) {
  bool any = false;
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    auto probe = make_surface(kind);
    if (!draws_glyphs(sink.sink, *probe)) {
      continue;
    }
    any = true;
    bool pixels = gshscene_target_kind_has_pixels((GSHSCENE_Target_Kind)kind) != 0;
    struct Case {
      double degrees;
      double size;
      GSHSCENE_Reason reason;
    } cases[] = {{30.0, 8.0, GSHSCENE_REASON_HINT_ROUTE}, {0.0, 40.0 / 3.0, GSHSCENE_REASON_HINT_SIZE}};
    for (const Case & c : cases) {
      for (uint32_t mode : {(uint32_t)GSHSCENE_HINT_FONT, (uint32_t)GSHSCENE_HINT_NONE}) {
        Scene s;
        GSHGEOM_Map map = rotated(c.degrees, 8.0, 0.0);
        const GSHSCENE_List * list = one_run(s, s.glyphs(s.face(), {1, 2}, c.size, mode), &map);
        gshscene_tp_reset(&s.provider);
        auto surface = make_surface(kind);
        ReportRef report;
        EXPECT_EQ(run(f(), sink.sink, request_for(list, *surface, report.report)).result, GSHSCENE_OK);
        EXPECT_EQ(gcu_atomic_size_load(&s.provider.fast_calls), 0u);
        EXPECT_EQ(gcu_atomic_size_load(&s.provider.outline_calls), 2u);
        auto hints = of_class(report.report, GSHSCENE_ENTRY_HINT_STATUS);
        if (pixels && mode == GSHSCENE_HINT_FONT) {
          ASSERT_EQ(hints.size(), 1u) << c.reason;
          EXPECT_EQ(hints[0].reason, c.reason);
          ASSERT_EQ(hints[0].chain_count, 1u);
          EXPECT_EQ(hints[0].chain[0], 1u);
          EXPECT_EQ(hints[0].second, 0u) << "a run-level entry";
        } else {
          EXPECT_EQ(hints.size(), 0u) << "mode NONE, or a target without pixels";
        }
      }
    }
  }
  if (!any) {
    GTEST_SKIP() << "no target draws runs from a font";
  }
}

// D6: strict hinting on the general route is refused by the plan, so strict leaves the target untouched; on a stream
// hinting does not apply.
TEST_P(SinkConformance, Glyphs_StrictHintingOnTheGeneralRouteIsRefusedBeforeDrawing) {
  bool any = false;
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    auto surface = make_surface(kind);
    if (!draws_glyphs(sink.sink, *surface)) {
      continue;
    }
    any = true;
    bool pixels = gshscene_target_kind_has_pixels((GSHSCENE_Target_Kind)kind) != 0;
    GSHGEOM_Map map = rotated(30.0, 8.0, 0.0);
    const GSHSCENE_List * list = one_run(s, s.glyphs(s.face(), {1, 2}, 8.0, GSHSCENE_HINT_FONT_STRICT), &map);
    gshscene_tp_reset(&s.provider);
    uint64_t before = surface->snapshot();
    ReportRef report;
    GSHSCENE_Render_Request req = request_for(list, *surface, report.report);
    req.flags = GSHSCENE_RENDER_STRICT;
    Outcome o = run(f(), sink.sink, req);
    if (pixels) {
      EXPECT_EQ(o.result, GSHSCENE_ERR_REFUSED);
      EXPECT_EQ(surface->snapshot(), before) << "a planned refusal touched the target";
      auto refused = of_class(report.report, GSHSCENE_ENTRY_REFUSED);
      ASSERT_EQ(refused.size(), 1u);
      EXPECT_EQ(refused[0].reason, GSHSCENE_REASON_HINT_STRICT_ROUTE);
      EXPECT_EQ(gcu_atomic_size_load(&s.provider.fast_calls) + gcu_atomic_size_load(&s.provider.outline_calls), 0u);
      // Best effort skips the run and draws the rest.
      ReportRef best;
      EXPECT_EQ(run(f(), sink.sink, request_for(list, *surface, best.report)).result, GSHSCENE_OK);
      EXPECT_EQ(of_class(best.report, GSHSCENE_ENTRY_REFUSED).size(), 1u);
      EXPECT_EQ(summary(best.report).units_done, 3u);
    } else {
      EXPECT_EQ(o.result, GSHSCENE_OK) << "a document has no pixels to hint to";
      EXPECT_EQ(gshscene_report_count(report.report), 0u);
    }
  }
  if (!any) {
    GTEST_SKIP() << "no target draws runs from a font";
  }
}

// S16, AD-24: the route is decided on the composed map, the instances' maps and the target's included, as the plan
// composes it: a run in a picture instanced under a rotation, or drawn on a target whose map rotates, is general.
TEST_P(SinkConformance, Glyphs_TheRouteComposesTheInstancesAndTheTargetMap) {
  bool any = false;
  for (uint32_t kind : f()->kinds) {
    if (!gshscene_target_kind_has_pixels((GSHSCENE_Target_Kind)kind)) {
      continue;
    }
    SinkRef sink(make());
    Scene s;
    auto surface = make_surface(kind);
    if (!draws_glyphs(sink.sink, *surface)) {
      continue;
    }
    any = true;
    GSHSCENE_Paint red = solid(1, 0, 0);
    GSHSCENE_List * pl = s.open();
    gshscene_list_fill(pl, s.glyphs(s.face(), {1}, 8.0, GSHSCENE_HINT_FONT, 0.0, 10.0), nullptr, GSHGEOM_FILL_NONZERO,
        &red, 0, 0.0);
    gshscene_list_close(pl);
    const GSHSCENE_Resource * picture = nullptr;
    ASSERT_EQ(gshscene_store_intern_picture(s.store, pl, &picture), GSHSCENE_OK);
    s.held.push_back(picture);
    GSHGEOM_Map turned = rotated(30.0, 30.0, 20.0);
    GSHGEOM_Map moved;
    gshgeom_map_translate(2, 3.0, 4.0, 0.0, &moved);
    GSHSCENE_List * l = s.open();
    gshscene_list_instance(l, picture, &moved, 0, 0.0);
    gshscene_list_instance(l, picture, &turned, 0, 0.0);
    gshscene_list_close(l);
    gshscene_tp_reset(&s.provider);
    ReportRef report;
    EXPECT_EQ(run(f(), sink.sink, request_for(l, *surface, report.report)).result, GSHSCENE_OK);
    auto hints = of_class(report.report, GSHSCENE_ENTRY_HINT_STATUS);
    ASSERT_EQ(hints.size(), 1u) << "the turned instance only";
    EXPECT_EQ(hints[0].reason, GSHSCENE_REASON_HINT_ROUTE);
    ASSERT_EQ(hints[0].chain_count, 2u);
    EXPECT_EQ(hints[0].chain[0], 1u);
    EXPECT_EQ(hints[0].chain[1], 0u);
    EXPECT_EQ(gcu_atomic_size_load(&s.provider.fast_calls), 1u);
    EXPECT_EQ(gcu_atomic_size_load(&s.provider.outline_calls), 1u);
    // The target's map: a scale of 2 makes the size 16 ppem, a turn makes every run general.
    auto scaled = make_surface(kind);
    gshgeom_map_scale(2, 2.0, 2.0, 1.0, &scaled->target.map);
    gshscene_tp_reset(&s.provider);
    ReportRef scaled_report;
    EXPECT_EQ(run(f(), sink.sink, request_for(pl, *scaled, scaled_report.report)).result, GSHSCENE_OK);
    EXPECT_EQ(gshscene_report_count(scaled_report.report), 0u);
    EXPECT_EQ(gcu_atomic_size_load(&s.provider.fast_calls), 1u);
    auto turned_target = make_surface(kind);
    turned_target->target.map = rotated(30.0, 20.0, 0.0);
    ReportRef turned_report;
    EXPECT_EQ(run(f(), sink.sink, request_for(pl, *turned_target, turned_report.report)).result, GSHSCENE_OK);
    EXPECT_EQ(of_class(turned_report.report, GSHSCENE_ENTRY_HINT_STATUS).size(), 1u);
  }
  if (!any) {
    GTEST_SKIP() << "no pixel target draws runs from a font";
  }
}

// The face: an unbound face's run is refused by the plan, on every target.
TEST_P(SinkConformance, Glyphs_ARunOfAnUnboundFaceIsRefused) {
  bool any = false;
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    auto surface = make_surface(kind);
    if (!draws_glyphs(sink.sink, *surface)) {
      continue;
    }
    any = true;
    const GSHSCENE_List * list = one_run(s, s.glyphs(s.face(1, 0), {1}, 8.0, GSHSCENE_HINT_NONE));
    ReportRef report;
    EXPECT_EQ(run(f(), sink.sink, request_for(list, *surface, report.report)).result, GSHSCENE_OK);
    auto refused = of_class(report.report, GSHSCENE_ENTRY_REFUSED);
    ASSERT_EQ(refused.size(), 1u);
    EXPECT_EQ(refused[0].reason, GSHSCENE_REASON_FACE_UNBOUND);
    ReportRef strict;
    GSHSCENE_Render_Request req = request_for(list, *surface, strict.report);
    req.flags = GSHSCENE_RENDER_STRICT;
    EXPECT_EQ(run(f(), sink.sink, req).result, GSHSCENE_ERR_REFUSED);
  }
  if (!any) {
    GTEST_SKIP() << "no target draws runs from a font";
  }
}

// D7, S6: each glyph's own status is its own entry, with its index in `second`; a glyph the provider cannot give is
// refused and the rest drawn; under strict a refused glyph stops the render at its item.
TEST_P(SinkConformance, Glyphs_EachGlyphsStatusIsItsOwnEntry) {
  bool any = false;
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    auto surface = make_surface(kind);
    if (!draws_glyphs(sink.sink, *surface)) {
      continue;
    }
    any = true;
    bool pixels = gshscene_target_kind_has_pixels((GSHSCENE_Target_Kind)kind) != 0;
    // 4 corrupt, 5 a failing program, 6 hinted with errors, 7 no instructions, 1 hinted.
    const GSHSCENE_List * list = one_run(s, s.glyphs(s.face(), {4, 5, 6, 7, 1}, 8.0, GSHSCENE_HINT_FONT, 1.0, 20.0));
    ReportRef report;
    EXPECT_EQ(run(f(), sink.sink, request_for(list, *surface, report.report)).result, GSHSCENE_OK);
    auto refused = of_class(report.report, GSHSCENE_ENTRY_REFUSED);
    ASSERT_EQ(refused.size(), 1u);
    EXPECT_EQ(refused[0].reason, GSHSCENE_REASON_GLYPH_UNAVAILABLE);
    EXPECT_EQ(refused[0].second, 0u);
    auto hints = of_class(report.report, GSHSCENE_ENTRY_HINT_STATUS);
    if (pixels) {
      ASSERT_EQ(hints.size(), 3u);
      EXPECT_EQ(hints[0].reason, GSHSCENE_REASON_HINT_NO_PROGRAM);
      EXPECT_EQ(hints[0].second, 3u);
      EXPECT_EQ(hints[1].reason, GSHSCENE_REASON_HINT_PROGRAM_FAILED);
      EXPECT_EQ(hints[1].second, 1u);
      EXPECT_EQ(hints[2].reason, GSHSCENE_REASON_HINT_WITH_ERRORS);
      EXPECT_EQ(hints[2].second, 2u);
    } else {
      EXPECT_EQ(hints.size(), 0u);
    }
    EXPECT_EQ(summary(report.report).units_done, 3u) << "the rest of the run, and of the list, is drawn";
    ReportRef strict;
    GSHSCENE_Render_Request req = request_for(list, *surface, strict.report);
    req.flags = GSHSCENE_RENDER_STRICT;
    EXPECT_EQ(run(f(), sink.sink, req).result, GSHSCENE_ERR_REFUSED);
    GSHSCENE_Report_Summary sum = summary(strict.report);
    EXPECT_EQ(sum.units_done, 1u) << "the prefix: the fill before the run";
    ASSERT_EQ(sum.failure.chain_count, 1u);
    EXPECT_EQ(sum.failure.chain[0], 1u);
  }
  if (!any) {
    GTEST_SKIP() << "no target draws runs from a font";
  }
}

// N14 (story 14c): a palette fill draws its entry of the drawing list's palette, as the solid fill of that color
// does; a fill whose entry is missing (past the palette, or no palette at all), in the list or in a picture it
// instances, is refused by the plan with PALETTE_ENTRY on every sink, and strict refuses before drawing.
TEST_P(SinkConformance, N14_APaletteFillIsItsEntryAndAMissingEntryIsRefused) {
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    auto surface = make_surface(kind);
    const GSHSCENE_Color entries[2] = {{{1.0, 0.0, 0.0, 1.0}, {}}, {{0.0, 0.25, 1.0, 0.5}, {}}};
    const GSHSCENE_Resource * palette = nullptr;
    ASSERT_EQ(gshscene_store_intern_palette(s.store, 2, entries, &palette), GSHSCENE_OK);
    s.held.push_back(palette);
    auto entry = [](uint32_t index, double alpha) {
      GSHSCENE_Paint p{};
      p.kind = GSHSCENE_PAINT_PALETTE;
      p.entry = index;
      p.rgba[3] = alpha;
      return p;
    };
    // The picture: entry 1 and the missing entry 7, resolved against the list that draws it.
    GSHSCENE_List * inner = s.open();
    GSHSCENE_Paint e1 = entry(1, 1.0);
    GSHSCENE_Paint e7 = entry(7, 1.0);
    ASSERT_EQ(gshscene_list_fill(inner, s.sq(20, 20, 8), nullptr, GSHGEOM_FILL_NONZERO, &e1, 0, 0.0), GSHSCENE_OK);
    ASSERT_EQ(gshscene_list_fill(inner, s.sq(30, 20, 8), nullptr, GSHGEOM_FILL_NONZERO, &e7, 0, 0.0), GSHSCENE_OK);
    ASSERT_EQ(gshscene_list_close(inner), GSHSCENE_OK);
    const GSHSCENE_Resource * picture = nullptr;
    ASSERT_EQ(gshscene_store_intern_picture(s.store, inner, &picture), GSHSCENE_OK);
    s.held.push_back(picture);
    GSHSCENE_List * list = s.open();
    ASSERT_EQ(gshscene_list_set_palette(list, palette), GSHSCENE_OK);
    GSHSCENE_Paint e0 = entry(0, 0.5);
    GSHSCENE_Paint e5 = entry(5, 1.0);
    ASSERT_EQ(gshscene_list_fill(list, s.sq(4, 4, 8), nullptr, GSHGEOM_FILL_NONZERO, &e0, 0, 0.0), GSHSCENE_OK);
    ASSERT_EQ(gshscene_list_fill(list, s.sq(14, 4, 8), nullptr, GSHGEOM_FILL_NONZERO, &e5, 0, 0.0), GSHSCENE_OK);
    ASSERT_EQ(gshscene_list_instance(list, picture, nullptr, 0, 0.0), GSHSCENE_OK);
    ASSERT_EQ(gshscene_list_close(list), GSHSCENE_OK);
    ReportRef report;
    EXPECT_EQ(run(f(), sink.sink, request_for(list, *surface, report.report)).result, GSHSCENE_OK);
    auto refused = of_class(report.report, GSHSCENE_ENTRY_REFUSED);
    ASSERT_EQ(refused.size(), 2u);
    EXPECT_EQ(refused[0].reason, GSHSCENE_REASON_PALETTE_ENTRY);
    ASSERT_EQ(refused[0].chain_count, 1u);
    EXPECT_EQ(refused[0].chain[0], 1u);
    EXPECT_EQ(refused[1].reason, GSHSCENE_REASON_PALETTE_ENTRY);
    ASSERT_EQ(refused[1].chain_count, 2u);
    EXPECT_EQ(refused[1].chain[0], 2u);
    EXPECT_EQ(refused[1].chain[1], 1u);
    // Strict refuses before drawing; the target is untouched.
    auto strict_surface = make_surface(kind);
    uint64_t before = strict_surface->snapshot();
    ReportRef strict;
    GSHSCENE_Render_Request req = request_for(list, *strict_surface, strict.report);
    req.flags = GSHSCENE_RENDER_STRICT;
    EXPECT_EQ(run(f(), sink.sink, req).result, GSHSCENE_ERR_REFUSED);
    EXPECT_EQ(strict_surface->snapshot(), before);
    EXPECT_EQ(summary(strict.report).by_class[GSHSCENE_ENTRY_REFUSED], 2u);
    // Without a palette every palette fill is missing.
    GSHSCENE_List * bare = s.open();
    ASSERT_EQ(gshscene_list_fill(bare, s.sq(4, 4, 8), nullptr, GSHGEOM_FILL_NONZERO, &e0, 0, 0.0), GSHSCENE_OK);
    ASSERT_EQ(gshscene_list_close(bare), GSHSCENE_OK);
    ReportRef none;
    auto bare_surface = make_surface(kind);
    EXPECT_EQ(run(f(), sink.sink, request_for(bare, *bare_surface, none.report)).result, GSHSCENE_OK);
    auto gone = of_class(none.report, GSHSCENE_ENTRY_REFUSED);
    ASSERT_EQ(gone.size(), 1u);
    EXPECT_EQ(gone[0].reason, GSHSCENE_REASON_PALETTE_ENTRY);
    if (gshscene_target_kind_has_pixels((GSHSCENE_Target_Kind)kind)) {
      // The entries' pixels are the solid fills' of their colors, in the list and in a picture: one resolution,
      // whoever draws.  The two lists have one shape, so a sink that stamps units draws them alike too.
      auto draw = [&](const GSHSCENE_Paint & outer, const GSHSCENE_Paint & in_picture, bool palette_set) {
        GSHSCENE_List * pic_list = s.open();
        EXPECT_EQ(gshscene_list_fill(pic_list, s.sq(20, 20, 8), nullptr, GSHGEOM_FILL_NONZERO, &in_picture, 0, 0.0),
            GSHSCENE_OK);
        EXPECT_EQ(gshscene_list_close(pic_list), GSHSCENE_OK);
        const GSHSCENE_Resource * pic = nullptr;
        EXPECT_EQ(gshscene_store_intern_picture(s.store, pic_list, &pic), GSHSCENE_OK);
        s.held.push_back(pic);
        GSHSCENE_List * l = s.open();
        if (palette_set) {
          EXPECT_EQ(gshscene_list_set_palette(l, palette), GSHSCENE_OK);
        }
        EXPECT_EQ(gshscene_list_fill(l, s.sq(4, 4, 8), nullptr, GSHGEOM_FILL_NONZERO, &outer, 0, 0.0), GSHSCENE_OK);
        EXPECT_EQ(gshscene_list_instance(l, pic, nullptr, 0, 0.0), GSHSCENE_OK);
        EXPECT_EQ(gshscene_list_close(l), GSHSCENE_OK);
        auto out = make_surface(kind);
        ReportRef r;
        EXPECT_EQ(run(f(), sink.sink, request_for(l, *out, r.report)).result, GSHSCENE_OK);
        EXPECT_EQ(gshscene_report_count(r.report), 0u);
        return out->snapshot();
      };
      uint64_t from_palette = draw(e0, e1, true);
      uint64_t from_solids = draw(solid(1.0, 0.0, 0.0, 0.5), solid(0.0, 0.25, 1.0, 0.5), false);
      EXPECT_EQ(from_palette, from_solids) << "a palette fill draws as the solid fill of its entry";
    }
  }
}

// S17 (color-paint story P1, G10 to G13): a gradient fill of a kind the sink's caps lack is refused by the plan with
// GRADIENT, and strict refuses before drawing, so a sink without gradients never draws one wrong; without
// GRADIENT_SPACES a stated interpolation space other than the target's is approximated; a palette stop the palette
// lacks refuses the fill; and a gradient fill that draws nothing (degenerate, or a chain that is not invertible) is a
// NOTICE that never fails a render, strict or not, and changes no pixel.
TEST_P(SinkConformance, S17_GradientsAreDrawnByKindRefusedOtherwiseAndNoticedWhenTheyDrawNothing) {
  auto stop = [](double offset, GSHSCENE_Paint color) { return GSHSCENE_Gradient_Stop{offset, color}; };
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    auto probe = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *probe);
    GSHSCENE_Color_Space linear{};
    linear.primaries = GCOL_PRIMARIES_SRGB;
    linear.transfer = GCOL_TRANSFER_LINEAR;
    auto make_gradient = [&](uint32_t gk, bool degenerate, std::vector<GSHSCENE_Gradient_Stop> stops) {
      GSHSCENE_Gradient g{};
      g.kind = gk;
      gshgeom_map_identity(2, &g.map);
      g.space = linear;
      if (gk == GSHSCENE_GRADIENT_LINEAR) {
        g.p0[0] = 4;
        g.p1[0] = degenerate ? 4 : 12;
      } else if (gk == GSHSCENE_GRADIENT_RADIAL) {
        g.c0[0] = g.c1[0] = 8;
        g.c0[1] = g.c1[1] = 8;
        g.r1 = 6;
      } else {
        g.center[0] = g.center[1] = 8;
        g.a1 = 360;
        g.angle_unit = GSHGEOM_ANGLE_DEGREES;
      }
      g.stop_count = stops.size();
      g.stops = stops.data();
      const GSHSCENE_Resource * r = nullptr;
      EXPECT_EQ(gshscene_store_intern_gradient(s.store, &g, &r), GSHSCENE_OK);
      s.held.push_back(r);
      return r;
    };
    GSHSCENE_Paint red = solid(1, 0, 0);
    GSHSCENE_Paint blue = solid(0, 0, 1);
    red.space = linear;
    blue.space = linear;
    std::vector<GSHSCENE_Gradient_Stop> two = {stop(0, red), stop(1, blue)};
    auto paint_of = [](const GSHSCENE_Resource * g) {
      GSHSCENE_Paint p{};
      p.kind = GSHSCENE_PAINT_GRADIENT;
      p.resource = g;
      p.rgba[3] = 1.0;
      return p;
    };
    bool spaces = (caps.flags & GSHSCENE_CAP_GRADIENT_SPACES) != 0;
    // One fill of each kind: drawn, approximated or refused, as the caps say.
    GSHSCENE_List * list = s.open();
    for (uint32_t gk = GSHSCENE_GRADIENT_LINEAR; gk < GSHSCENE_GRADIENT_KIND_COUNT; gk++) {
      GSHSCENE_Paint p = paint_of(make_gradient(gk, false, two));
      ASSERT_EQ(gshscene_list_fill(list, s.sq(4.0 * gk, 4, 8), nullptr, GSHGEOM_FILL_NONZERO, &p, 0, 0.0), GSHSCENE_OK);
    }
    ASSERT_EQ(gshscene_list_close(list), GSHSCENE_OK);
    ReportRef report;
    auto surface = make_surface(kind);
    EXPECT_EQ(run(f(), sink.sink, request_for(list, *surface, report.report)).result, GSHSCENE_OK);
    size_t refusals = 0;
    for (const GSHSCENE_Report_Entry & e : entries(report.report)) {
      ASSERT_EQ(e.chain_count, 1u);
      uint32_t gk = (uint32_t)e.chain[0] + GSHSCENE_GRADIENT_LINEAR;
      bool drawn = (caps.gradient_kinds & (1u << gk)) != 0;
      if (e.entry_class == GSHSCENE_ENTRY_REFUSED) {
        EXPECT_FALSE(drawn) << "kind " << gk;
        EXPECT_EQ(e.reason, GSHSCENE_REASON_GRADIENT);
        refusals++;
      } else {
        EXPECT_EQ(e.entry_class, GSHSCENE_ENTRY_APPROXIMATED);
        EXPECT_EQ(e.reason, GSHSCENE_REASON_INTERPOLATION_SPACE);
        EXPECT_TRUE(drawn && !spaces);
      }
    }
    size_t lacking = 0;
    for (uint32_t gk = GSHSCENE_GRADIENT_LINEAR; gk < GSHSCENE_GRADIENT_KIND_COUNT; gk++) {
      lacking += (caps.gradient_kinds & (1u << gk)) ? 0u : 1u;
    }
    EXPECT_EQ(refusals, lacking) << "every kind the sink lacks, and only those";
    EXPECT_EQ(summary(report.report).by_class[GSHSCENE_ENTRY_APPROXIMATED], spaces ? 0u : 3u - lacking);
    // Strict: a refused kind fails before drawing and the target is untouched.
    auto strict_surface = make_surface(kind);
    uint64_t before = strict_surface->snapshot();
    ReportRef strict;
    GSHSCENE_Render_Request req = request_for(list, *strict_surface, strict.report);
    req.flags = GSHSCENE_RENDER_STRICT;
    EXPECT_EQ(run(f(), sink.sink, req).result, lacking ? GSHSCENE_ERR_REFUSED : GSHSCENE_OK);
    if (lacking) {
      EXPECT_EQ(strict_surface->snapshot(), before);
    }
    // What draws nothing: a solid fill, then a gradient fill that is degenerate or under a singular map, last.
    bool linear_drawn = (caps.gradient_kinds & (1u << GSHSCENE_GRADIENT_LINEAR)) != 0;
    GSHGEOM_Map flat;
    const double m[4] = {1, 0, 0, 0};
    const double t[2] = {0, 0};
    ASSERT_EQ(gshgeom_map_from_matrix(2, m, t, &flat), GSHGEOM_OK);
    const GSHSCENE_Resource * degenerate = make_gradient(GSHSCENE_GRADIENT_LINEAR, true, two);
    const GSHSCENE_Resource * fine = make_gradient(GSHSCENE_GRADIENT_LINEAR, false, two);
    GSHSCENE_Paint green = solid(0, 1, 0);
    GSHSCENE_List * alone = s.open();
    ASSERT_EQ(gshscene_list_fill(alone, s.sq(2, 2, 10), nullptr, GSHGEOM_FILL_NONZERO, &green, 0, 0.0), GSHSCENE_OK);
    ASSERT_EQ(gshscene_list_close(alone), GSHSCENE_OK);
    auto blank = make_surface(kind);
    ReportRef alone_report;
    EXPECT_EQ(run(f(), sink.sink, request_for(alone, *blank, alone_report.report)).result, GSHSCENE_OK);
    struct Nothing {
      const GSHSCENE_Resource * gradient;
      const GSHGEOM_Map * map;
      GSHSCENE_Reason reason;
    };
    for (const Nothing & n : {Nothing{degenerate, nullptr, GSHSCENE_REASON_GRADIENT_DEGENERATE},
             Nothing{fine, &flat, GSHSCENE_REASON_MAP_NOT_INVERTIBLE}}) {
      GSHSCENE_List * l = s.open();
      GSHSCENE_Paint p = paint_of(n.gradient);
      ASSERT_EQ(gshscene_list_fill(l, s.sq(2, 2, 10), nullptr, GSHGEOM_FILL_NONZERO, &green, 0, 0.0), GSHSCENE_OK);
      ASSERT_EQ(gshscene_list_fill(l, s.sq(20, 20, 10), n.map, GSHGEOM_FILL_NONZERO, &p, 0, 0.0), GSHSCENE_OK);
      ASSERT_EQ(gshscene_list_close(l), GSHSCENE_OK);
      auto out = make_surface(kind);
      ReportRef r;
      GSHSCENE_Render_Request rq = request_for(l, *out, r.report);
      rq.flags = linear_drawn ? GSHSCENE_RENDER_STRICT : 0;
      EXPECT_EQ(run(f(), sink.sink, rq).result, GSHSCENE_OK) << "a notice never fails strict";
      // The entry that says so (an approximation of the space may stand beside a notice).
      auto said = of_class(r.report, linear_drawn ? GSHSCENE_ENTRY_NOTICE : GSHSCENE_ENTRY_REFUSED);
      ASSERT_EQ(said.size(), 1u);
      ASSERT_EQ(said[0].chain_count, 1u);
      EXPECT_EQ(said[0].chain[0], 1u);
      EXPECT_EQ(said[0].reason, linear_drawn ? n.reason : GSHSCENE_REASON_GRADIENT);
      if (gshscene_target_kind_has_pixels((GSHSCENE_Target_Kind)kind)) {
        EXPECT_EQ(out->snapshot(), blank->snapshot()) << "a fill that draws nothing changes no pixel";
      }
    }
    // A palette stop the list's palette lacks (there is none) refuses the fill.
    GSHSCENE_Paint entry{};
    entry.kind = GSHSCENE_PAINT_PALETTE;
    entry.entry = 5;
    entry.rgba[3] = 1.0;
    GSHSCENE_List * pl = s.open();
    GSHSCENE_Paint pp = paint_of(make_gradient(GSHSCENE_GRADIENT_LINEAR, false, {stop(0, entry), stop(1, blue)}));
    ASSERT_EQ(gshscene_list_fill(pl, s.sq(4, 4, 8), nullptr, GSHGEOM_FILL_NONZERO, &pp, 0, 0.0), GSHSCENE_OK);
    ASSERT_EQ(gshscene_list_close(pl), GSHSCENE_OK);
    ReportRef pr;
    auto ps = make_surface(kind);
    EXPECT_EQ(run(f(), sink.sink, request_for(pl, *ps, pr.report)).result, GSHSCENE_OK);
    auto refused = of_class(pr.report, GSHSCENE_ENTRY_REFUSED);
    ASSERT_EQ(refused.size(), 1u);
    EXPECT_EQ(refused[0].reason, linear_drawn ? GSHSCENE_REASON_PALETTE_ENTRY : GSHSCENE_REASON_GRADIENT);
  }
}

// N1's saturation (Corey, 2026-10-21), on every sink alike: a value past 2^64 is clamped to 2^64 after each decode,
// matrix and encode of a conversion and after each apply.  Each case is a list whose values reach the saturation and
// then cancel exactly under PLUS (to black, or to a half-red that only the saturated sum leaves), beside a list of the
// same units whose colors are zero: they draw alike on a sink that saturates where the definition says, and differ on
// one that leaves a step unsaturated (that one draws red where the other draws black).  Every square lies on whole
// pixels, so no coverage is partial.  A sink that approximates a group's blend space (no BLEND_SPACES: the render
// reports it) is skipped, never passed.
TEST_P(SinkConformance, N1_ValuesPastTheSaturationMeanTheSameOnEverySink) {
  const double k16 = 65536.0;
  auto space = [](GCOL_Primaries p, GCOL_Transfer t, double g) {
    GSHSCENE_Color_Space sp{};
    sp.primaries = p;
    sp.transfer = t;
    sp.gamma = g;
    return sp;
  };
  const GSHSCENE_Color_Space lin = space(GCOL_PRIMARIES_SRGB, GCOL_TRANSFER_LINEAR, 0.0);
  const GSHSCENE_Color_Space g10 = space(GCOL_PRIMARIES_SRGB, GCOL_TRANSFER_GAMMA, 10.0);
  const GSHSCENE_Color_Space g8 = space(GCOL_PRIMARIES_SRGB, GCOL_TRANSFER_GAMMA, 8.0);
  const GSHSCENE_Color_Space g0125 = space(GCOL_PRIMARIES_SRGB, GCOL_TRANSFER_GAMMA, 0.125);
  const GSHSCENE_Color_Space bt2020_g10 = space(GCOL_PRIMARIES_BT2020, GCOL_TRANSFER_GAMMA, 10.0);
  struct Fill {
    double r, g, b, alpha;
    GSHSCENE_Color_Space space;
  };
  struct Case {
    const char * name;
    GSHSCENE_Color_Space blend;
    std::vector<Fill> past;  // the first fill in the group, each other in a PLUS group of its own inside it
    std::vector<Fill> plain; // the same units, colors that give the same answer without reaching the saturation
  };
  const Case cases[] = {
      // A linear 2^16 into a gamma-1/8 group encodes to 2^128, saturated to 2^64 (then halved by the alpha); -2^8
      // encodes to exactly -2^64.  Unsaturated, the sum is 2^127 - 2^63, which PLUS clamps to 1: red.
      {"the encode", g0125, {{k16, 0, 0, 0.5, lin}, {-256.0, 0, 0, 0.5, lin}}, {{0, 0, 0, 0.5, lin}, {0, 0, 0, 0.5, lin}}},
      // A gamma-10 2^16 decodes to 2^160, saturated to 2^64; a gamma-8 -2^8 decodes to exactly -2^64.
      {"the decode", lin, {{k16, 0, 0, 0.5, g10}, {-256.0, 0, 0, 0.5, g8}}, {{0, 0, 0, 0.5, g10}, {0, 0, 0, 0.5, g8}}},
      // A gamma-10 BT.2020 (2^16, -2^16, -2^16) decodes to the saturation, and the matrix to sRGB takes red to 2.32 *
      // 2^64 and green and blue past -2^64: each saturates, and the gamma-8 (-2^8, 2^8, 2^8) cancels them.
      {"the matrix", lin, {{k16, -k16, -k16, 0.5, bt2020_g10}, {-256.0, 256.0, 256.0, 0.5, g8}},
       {{0, 0, 0, 0.5, bt2020_g10}, {0, 0, 0, 0.5, g8}}},
      // Two -2^64 under PLUS are -2^65, saturated by the apply to -2^64; +2^64 cancels it and a linear 1/2 is left.
      // Unsaturated, -2^64 + 1/2 is left: black where the definition draws half red.
      {"the apply", lin,
       {{-256.0, 0, 0, 1.0, g8}, {-256.0, 0, 0, 1.0, g8}, {256.0, 0, 0, 1.0, g8}, {0.5, 0, 0, 1.0, lin}},
       {{0, 0, 0, 1.0, g8}, {0, 0, 0, 1.0, g8}, {0, 0, 0, 1.0, g8}, {0.5, 0, 0, 1.0, lin}}},
  };
  int compared = 0;
  for (uint32_t kind : f()->kinds) {
    if (!gshscene_target_kind_has_pixels((GSHSCENE_Target_Kind)kind)) {
      continue;
    }
    SinkRef sink(make());
    Scene s;
    for (const Case & c : cases) {
      auto draw = [&](const std::vector<Fill> & fills, bool * clean) {
        GSHSCENE_List * l = s.open();
        GSHSCENE_Group outer{};
        outer.opacity = 1.0;
        outer.blend_space = c.blend;
        GSHSCENE_Group plus{};
        plus.opacity = 1.0;
        plus.composite = GSHSCENE_COMPOSITE_PLUS;
        EXPECT_EQ(gshscene_list_group_push(l, &outer, 0, 0.0), GSHSCENE_OK);
        for (size_t i = 0; i < fills.size(); i++) {
          GSHSCENE_Paint p = solid(fills[i].r, fills[i].g, fills[i].b, fills[i].alpha);
          p.space = fills[i].space;
          if (i > 0) {
            EXPECT_EQ(gshscene_list_group_push(l, &plus, 0, 0.0), GSHSCENE_OK);
          }
          EXPECT_EQ(gshscene_list_fill(l, s.sq(8, 8, 16), nullptr, GSHGEOM_FILL_NONZERO, &p, 0, 0.0), GSHSCENE_OK)
              << c.name;
          if (i > 0) {
            EXPECT_EQ(gshscene_list_group_pop(l), GSHSCENE_OK);
          }
        }
        EXPECT_EQ(gshscene_list_group_pop(l), GSHSCENE_OK);
        EXPECT_EQ(gshscene_list_close(l), GSHSCENE_OK);
        auto out = make_surface(kind);
        ReportRef r;
        EXPECT_EQ(run(f(), sink.sink, request_for(l, *out, r.report)).result, GSHSCENE_OK) << c.name;
        *clean = gshscene_report_count(r.report) == 0;
        return out->snapshot();
      };
      bool clean_past = false;
      bool clean_plain = false;
      uint64_t past = draw(c.past, &clean_past);
      uint64_t plain = draw(c.plain, &clean_plain);
      if (!clean_past || !clean_plain) {
        continue; // approximated: by its caps, the definition's value is not what this sink draws
      }
      EXPECT_EQ(past, plain) << c.name << ": a value past 2^64 is saturated there, on every sink";
      compared++;
    }
  }
  if (compared == 0) {
    GTEST_SKIP() << "no pixel target, or every case approximated by the sink's caps";
  }
}

// B13 (color-paint story P3): a blend mode the caps claim is composited with no entry; one they do not is refused by the
// planning pass (COMPOSITE), and strict leaves the target untouched.  Never drawn as another mode.
TEST_P(SinkConformance, B13_EachBlendModeIsCompositedOrRefusedBeforeDrawing) {
  int claimed = 0, refused = 0;
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    auto probe = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *probe);
    if (!(caps.item_kinds & (1u << GSHSCENE_ITEM_GROUP_PUSH))) {
      continue;
    }
    for (uint32_t mode = GSHSCENE_COMPOSITE_SCREEN; mode <= GSHSCENE_COMPOSITE_LUMINOSITY; mode++) {
      GSHSCENE_List * l = s.open();
      GSHSCENE_Paint back = solid(0.25, 0.5, 0.75, 1.0);
      GSHSCENE_Paint src = solid(1.0, 0.25, 0.5, 0.75);
      GSHSCENE_Group g{};
      g.opacity = 1.0;
      g.composite = mode;
      EXPECT_EQ(gshscene_list_fill(l, s.sq(2, 2, 12), nullptr, GSHGEOM_FILL_NONZERO, &back, 0, 0.0), GSHSCENE_OK);
      EXPECT_EQ(gshscene_list_group_push(l, &g, 0, 0.0), GSHSCENE_OK);
      EXPECT_EQ(gshscene_list_fill(l, s.sq(6, 6, 12), nullptr, GSHGEOM_FILL_NONZERO, &src, 0, 0.0), GSHSCENE_OK);
      EXPECT_EQ(gshscene_list_group_pop(l), GSHSCENE_OK);
      EXPECT_EQ(gshscene_list_close(l), GSHSCENE_OK);
      bool claims = (caps.composites >> mode) & 1u;
      auto out = make_surface(kind);
      ReportRef r;
      EXPECT_EQ(run(f(), sink.sink, request_for(l, *out, r.report)).result, GSHSCENE_OK) << mode;
      int composite_refusals = 0;
      for (const auto & x : entries(r.report)) {
        if (x.entry_class == GSHSCENE_ENTRY_REFUSED && x.reason == GSHSCENE_REASON_COMPOSITE) {
          composite_refusals++;
          ASSERT_EQ(x.chain_count, 1u);
          EXPECT_EQ(x.chain[0], 1u) << "the group push is refused";
        }
      }
      EXPECT_EQ(composite_refusals, claims ? 0 : 1) << gshscene_composite_string((GSHSCENE_Composite)mode);
      if (claims) {
        claimed++;
        continue;
      }
      refused++;
      auto strict = make_surface(kind);
      uint64_t before = strict->snapshot();
      ReportRef sr;
      GSHSCENE_Render_Request req = request_for(l, *strict, sr.report);
      req.flags = GSHSCENE_RENDER_STRICT;
      EXPECT_EQ(run(f(), sink.sink, req).result, GSHSCENE_ERR_REFUSED) << mode;
      EXPECT_EQ(strict->snapshot(), before) << "strict with an unclaimed blend mode touched the target";
    }
  }
  if (claimed + refused == 0) {
    GTEST_SKIP() << "the sink draws no group";
  }
}

// B7, B8, B3 on every sink: pairs of lists of one structure that mean the same exactly (opaque inputs over one region,
// whole pixels), so a sink that claims the modes draws the same pixels for each pair.
TEST_P(SinkConformance, B7_TheIdentitiesOfTheModesHoldOnEverySink) {
  struct Pair {
    const char * name;
    uint32_t mode_a;
    double back_a[3], src_a[4];
    uint32_t mode_b;
    double back_b[3], src_b[4];
  };
  const double A[3] = {0.25, 0.5, 0.75}, B[3] = {0.875, 0.125, 0.5};
  const Pair pairs[] = {
      {"multiply by white is the backdrop", GSHSCENE_COMPOSITE_MULTIPLY, {A[0], A[1], A[2]}, {1, 1, 1, 1},
       GSHSCENE_COMPOSITE_SRC_OVER, {A[0], A[1], A[2]}, {0, 0, 0, 0}},
      {"screen by black is the backdrop", GSHSCENE_COMPOSITE_SCREEN, {A[0], A[1], A[2]}, {0, 0, 0, 1},
       GSHSCENE_COMPOSITE_SRC_OVER, {A[0], A[1], A[2]}, {0, 0, 0, 0}},
      {"darken by white is the backdrop", GSHSCENE_COMPOSITE_DARKEN, {A[0], A[1], A[2]}, {1, 1, 1, 1},
       GSHSCENE_COMPOSITE_SRC_OVER, {A[0], A[1], A[2]}, {0, 0, 0, 0}},
      {"lighten by black is the backdrop", GSHSCENE_COMPOSITE_LIGHTEN, {A[0], A[1], A[2]}, {0, 0, 0, 1},
       GSHSCENE_COMPOSITE_SRC_OVER, {A[0], A[1], A[2]}, {0, 0, 0, 0}},
      {"difference with black is the backdrop", GSHSCENE_COMPOSITE_DIFFERENCE, {A[0], A[1], A[2]}, {0, 0, 0, 1},
       GSHSCENE_COMPOSITE_SRC_OVER, {A[0], A[1], A[2]}, {0, 0, 0, 0}},
      {"exclusion with black is the backdrop", GSHSCENE_COMPOSITE_EXCLUSION, {A[0], A[1], A[2]}, {0, 0, 0, 1},
       GSHSCENE_COMPOSITE_SRC_OVER, {A[0], A[1], A[2]}, {0, 0, 0, 0}},
      {"overlay is hard-light exchanged", GSHSCENE_COMPOSITE_OVERLAY, {A[0], A[1], A[2]}, {B[0], B[1], B[2], 1},
       GSHSCENE_COMPOSITE_HARD_LIGHT, {B[0], B[1], B[2]}, {A[0], A[1], A[2], 1}},
      {"luminosity is color exchanged", GSHSCENE_COMPOSITE_LUMINOSITY, {A[0], A[1], A[2]}, {B[0], B[1], B[2], 1},
       GSHSCENE_COMPOSITE_COLOR, {B[0], B[1], B[2]}, {A[0], A[1], A[2], 1}},
      {"an empty source leaves the backdrop (B3)", GSHSCENE_COMPOSITE_COLOR_BURN, {A[0], A[1], A[2]}, {B[0], B[1], B[2], 0},
       GSHSCENE_COMPOSITE_SRC_OVER, {A[0], A[1], A[2]}, {0, 0, 0, 0}},
  };
  int compared = 0;
  for (uint32_t kind : f()->kinds) {
    if (!gshscene_target_kind_has_pixels((GSHSCENE_Target_Kind)kind)) {
      continue;
    }
    SinkRef sink(make());
    Scene s;
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *make_surface(kind));
    for (const Pair & p : pairs) {
      if (!((caps.composites >> p.mode_a) & (caps.composites >> p.mode_b) & 1u)) {
        continue;
      }
      auto draw = [&](uint32_t mode, const double * back, const double * src, bool * clean) {
        GSHSCENE_List * l = s.open();
        GSHSCENE_Paint pb = solid(back[0], back[1], back[2], 1.0);
        GSHSCENE_Paint ps = solid(src[0], src[1], src[2], src[3]);
        GSHSCENE_Group g{};
        g.opacity = 1.0;
        g.composite = mode;
        // The source covers exactly the backdrop's region: the identities hold where both are opaque, and outside it
        // neither list draws.
        EXPECT_EQ(gshscene_list_fill(l, s.sq(2, 2, 16), nullptr, GSHGEOM_FILL_NONZERO, &pb, 0, 0.0), GSHSCENE_OK);
        EXPECT_EQ(gshscene_list_group_push(l, &g, 0, 0.0), GSHSCENE_OK);
        EXPECT_EQ(gshscene_list_fill(l, s.sq(2, 2, 16), nullptr, GSHGEOM_FILL_NONZERO, &ps, 0, 0.0), GSHSCENE_OK);
        EXPECT_EQ(gshscene_list_group_pop(l), GSHSCENE_OK);
        EXPECT_EQ(gshscene_list_close(l), GSHSCENE_OK);
        auto out = make_surface(kind);
        ReportRef r;
        EXPECT_EQ(run(f(), sink.sink, request_for(l, *out, r.report)).result, GSHSCENE_OK) << p.name;
        *clean = gshscene_report_count(r.report) == 0;
        return out->snapshot();
      };
      bool ca = false, cb = false;
      uint64_t a = draw(p.mode_a, p.back_a, p.src_a, &ca);
      uint64_t b = draw(p.mode_b, p.back_b, p.src_b, &cb);
      if (!ca || !cb) {
        continue;
      }
      EXPECT_EQ(a, b) << p.name;
      compared++;
    }
  }
  if (compared == 0) {
    GTEST_SKIP() << "no pixel target, or no blend mode claimed";
  }
}

// S19 (color-paint story P3, T1): a non-isolated group, a knockout group and a group with a soft mask are refused by
// the planning pass of a sink whose caps lack them, each with its reason; strict leaves the target untouched; a sink
// whose caps claim one draws it with no entry.
/**
 * PL2, PL4, PL6, PL7: a fill of the plane covers what the clips in force allow and nothing else, whole where no clip is
 * in force and inside the damage where there is one, and no sink refuses it for an extent of its own (a plane has no
 * box).  The clip is a square on whole pixels, so its coverage is exactly 1 and 0 and the test reads the pixels.
 */
TEST_P(SinkConformance, PL2_APlaneFillCoversTheClipRegionAndNothingElse) {
  bool any = false;
  for (uint32_t kind : f()->kinds) {
    if (kind != GSHSCENE_TARGET_RASTER) {
      continue;
    }
    any = true;
    SinkRef sink(make());
    Scene s;
    const GSHSCENE_Resource * plane = nullptr;
    ASSERT_EQ(gshscene_store_intern_plane(s.store, &plane), GSHSCENE_OK);
    s.held.push_back(plane);
    const GSHSCENE_Resource * box = s.sq(8, 12, 16);
    GSHSCENE_List * clipped = s.open();
    GSHSCENE_Paint red = solid(1, 0, 0, 1.0);
    ASSERT_EQ(gshscene_list_clip_push(clipped, box, nullptr, GSHGEOM_FILL_NONZERO, 0, 0.0), GSHSCENE_OK);
    ASSERT_EQ(gshscene_list_fill(clipped, plane, nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0), GSHSCENE_OK);
    ASSERT_EQ(gshscene_list_clip_pop(clipped), GSHSCENE_OK);
    ASSERT_EQ(gshscene_list_close(clipped), GSHSCENE_OK);
    GSHSCENE_List * open_plane = s.open();
    ASSERT_EQ(gshscene_list_fill(open_plane, plane, nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0), GSHSCENE_OK);
    ASSERT_EQ(gshscene_list_close(open_plane), GSHSCENE_OK);
    auto fresh = make_raster();
    ReportRef report;
    // Clipped: the square's pixels differ from a fresh target and every other pixel is untouched.
    auto a = make_raster();
    ASSERT_EQ(run(f(), sink.sink, request_for(clipped, *a, report.report)).result, GSHSCENE_OK);
    EXPECT_TRUE(of_class(report.report, GSHSCENE_ENTRY_REFUSED).empty()) << "a plane is never refused";
    for (uint32_t y = 0; y < 64; y++) {
      for (uint32_t x = 0; x < 64; x++) {
        bool inside = x >= 8 && x < 24 && y >= 12 && y < 28;
        if (inside) {
          ASSERT_NE(a->pixel(x, y), fresh->pixel(x, y)) << "the clip region is covered: " << x << "," << y;
        } else {
          ASSERT_EQ(a->pixel(x, y), fresh->pixel(x, y)) << "outside the clip is untouched: " << x << "," << y;
        }
      }
    }
    // Unclipped: the whole extent; and inside a damage, exactly the damage.
    auto b = make_raster();
    ASSERT_EQ(run(f(), sink.sink, request_for(open_plane, *b, report.report)).result, GSHSCENE_OK);
    for (uint32_t y = 0; y < 64; y++) {
      for (uint32_t x = 0; x < 64; x++) {
        ASSERT_NE(b->pixel(x, y), fresh->pixel(x, y)) << x << "," << y;
      }
    }
    auto c = make_raster();
    const GSHSCENE_Rect damage{5, 7, 37, 41};
    c->target.damage = &damage;
    ASSERT_EQ(run(f(), sink.sink, request_for(open_plane, *c, report.report)).result, GSHSCENE_OK);
    for (uint32_t y = 0; y < 64; y++) {
      for (uint32_t x = 0; x < 64; x++) {
        bool inside = x >= 5 && x < 37 && y >= 7 && y < 41;
        ASSERT_EQ(c->pixel(x, y), inside ? b->pixel(x, y) : fresh->pixel(x, y)) << x << "," << y;
      }
    }
    EXPECT_TRUE(of_class(report.report, GSHSCENE_ENTRY_REFUSED).empty()) << "a plane is never refused, for an extent or otherwise";
  }
  if (!any) {
    GTEST_SKIP() << "no pixel target: the plane's coverage is read from pixels";
  }
}

TEST_P(SinkConformance, S19_PdfGroupFieldsAreRefusedWithoutTheirCaps) {
  int checked = 0;
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    auto probe = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *probe);
    if (!(caps.item_kinds & (1u << GSHSCENE_ITEM_GROUP_PUSH)) || !(caps.composites & 1u)) {
      continue;
    }
    // A soft mask: a picture of one fill.
    GSHSCENE_List * mask_list = s.open();
    GSHSCENE_Paint white = solid(1.0, 1.0, 1.0, 1.0);
    EXPECT_EQ(gshscene_list_fill(mask_list, s.sq(0, 0, 30), nullptr, GSHGEOM_FILL_NONZERO, &white, 0, 0.0), GSHSCENE_OK);
    EXPECT_EQ(gshscene_list_close(mask_list), GSHSCENE_OK);
    const GSHSCENE_Resource * mask_picture = nullptr;
    ASSERT_EQ(gshscene_store_intern_picture(s.store, mask_list, &mask_picture), GSHSCENE_OK);
    s.held.push_back(mask_picture);
    GSHSCENE_Mask mask_content{};
    mask_content.picture = mask_picture;
    mask_content.mode = GSHSCENE_MASK_ALPHA;
    const GSHSCENE_Resource * mask = nullptr;
    ASSERT_EQ(gshscene_store_intern_mask(s.store, &mask_content, &mask), GSHSCENE_OK);
    s.held.push_back(mask);
    struct Field {
      const char * name;
      uint32_t isolation, knockout;
      bool masked;
      uint32_t cap;
      GSHSCENE_Reason reason;
    };
    const Field fields[] = {
        {"non-isolated", GSHSCENE_ISOLATION_NON_ISOLATED, 0, false, GSHSCENE_CAP_GROUP_NON_ISOLATED, GSHSCENE_REASON_GROUP_ISOLATION},
        {"knockout", GSHSCENE_ISOLATION_ISOLATED, 1, false, GSHSCENE_CAP_GROUP_KNOCKOUT, GSHSCENE_REASON_GROUP_KNOCKOUT},
        {"soft mask", GSHSCENE_ISOLATION_ISOLATED, 0, true, GSHSCENE_CAP_GROUP_SOFT_MASK, GSHSCENE_REASON_SOFT_MASK},
    };
    for (const Field & fd : fields) {
      GSHSCENE_List * l = s.open();
      GSHSCENE_Paint red = solid(1, 0, 0), blue = solid(0, 0, 1, 0.5);
      GSHSCENE_Group g{};
      g.opacity = 1.0;
      g.isolation = fd.isolation;
      g.knockout = fd.knockout;
      g.soft_mask = fd.masked ? mask : nullptr;
      EXPECT_EQ(gshscene_list_fill(l, s.sq(2, 2, 12), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0), GSHSCENE_OK);
      EXPECT_EQ(gshscene_list_group_push(l, &g, 0, 0.0), GSHSCENE_OK) << fd.name;
      EXPECT_EQ(gshscene_list_fill(l, s.sq(6, 6, 12), nullptr, GSHGEOM_FILL_NONZERO, &blue, 0, 0.0), GSHSCENE_OK);
      EXPECT_EQ(gshscene_list_group_pop(l), GSHSCENE_OK);
      EXPECT_EQ(gshscene_list_close(l), GSHSCENE_OK);
      auto out = make_surface(kind);
      ReportRef r;
      EXPECT_EQ(run(f(), sink.sink, request_for(l, *out, r.report)).result, GSHSCENE_OK) << fd.name;
      int refusals = 0;
      for (const auto & x : entries(r.report)) {
        if (x.entry_class == GSHSCENE_ENTRY_REFUSED && x.reason == fd.reason) {
          refusals++;
          ASSERT_EQ(x.chain_count, 1u);
          EXPECT_EQ(x.chain[0], 1u) << fd.name << ": the group push is refused";
        }
      }
      bool claims = (caps.flags & fd.cap) != 0;
      EXPECT_EQ(refusals, claims ? 0 : 1) << fd.name;
      if (!claims) {
        auto strict = make_surface(kind);
        uint64_t before = strict->snapshot();
        ReportRef sr;
        GSHSCENE_Render_Request req = request_for(l, *strict, sr.report);
        req.flags = GSHSCENE_RENDER_STRICT;
        EXPECT_EQ(run(f(), sink.sink, req).result, GSHSCENE_ERR_REFUSED) << fd.name;
        EXPECT_EQ(strict->snapshot(), before) << fd.name << ": strict touched the target";
      }
      checked++;
    }
  }
  if (checked == 0) {
    GTEST_SKIP() << "the sink draws no source-over group";
  }
}

/* --- M1: masks (mask.h, MK9, MK14; masks-images-patterns story M1) ---------------------------------------------- */

namespace sinkconf {

/** A mask over @p picture with the given mode, acting on and transfer kind (a three-sample table for TABLE). */
inline const GSHSCENE_Resource * make_mask(Scene & s, const GSHSCENE_Resource * picture, uint32_t mode = GSHSCENE_MASK_ALPHA,
    uint32_t acts_on = GSHSCENE_MASK_ACTS_ON_OPACITY, uint32_t transfer = GSHSCENE_TRANSFER_IDENTITY) {
  static const double samples[3] = {0.0, 0.5, 1.0};
  GSHSCENE_Mask m{};
  m.picture = picture;
  m.mode = mode;
  m.acts_on = acts_on;
  m.transfer.kind = transfer;
  if (transfer == GSHSCENE_TRANSFER_TABLE) {
    m.transfer.sample_count = 3;
    m.transfer.samples = samples;
  }
  const GSHSCENE_Resource * r = nullptr;
  EXPECT_EQ(gshscene_store_intern_mask(s.store, &m, &r), GSHSCENE_OK);
  s.held.push_back(r);
  return r;
}

/** A picture of the list @p l (closed here), held by the scene. */
inline const GSHSCENE_Resource * picture_of(Scene & s, GSHSCENE_List * l) {
  EXPECT_EQ(gshscene_list_close(l), GSHSCENE_OK);
  const GSHSCENE_Resource * r = nullptr;
  EXPECT_EQ(gshscene_store_intern_picture(s.store, l, &r), GSHSCENE_OK);
  s.held.push_back(r);
  return r;
}

/** A placeholder no sink draws and none approximates: `REFUSED` `PLACEHOLDER` wherever it is planned (PH3). */
inline void refused_placeholder(GSHSCENE_List * l) {
  const double box[4] = {1.0, 2.0, 9.0, 8.0};
  EXPECT_EQ(gshscene_list_placeholder(
                l, GSHSCENE_PLACEHOLDER_SOURCE_COLR, GSHSCENE_PLACEHOLDER_COLR_UNBOUNDED, 0, box, nullptr, 0, 0.0),
      GSHSCENE_OK);
}

/** Whether a sink with @p caps applies an alpha mask at all. */
inline bool applies_alpha_masks(const GSHSCENE_Sink_Caps & caps) {
  return (caps.flags & GSHSCENE_CAP_GROUP_SOFT_MASK) && (caps.mask_native & GSHSCENE_MASK_NATIVE_ALPHA) &&
      (caps.item_kinds & (1u << GSHSCENE_ITEM_GROUP_PUSH)) && (caps.composites & 1u);
}

/** A masked source-over group of one fill after a fill: items 0 fill, 1 group push, 2 fill, 3 pop. */
inline GSHSCENE_List * masked_list(Scene & s, const GSHSCENE_Resource * mask, const GSHGEOM_Map * placement = nullptr,
    const GSHSCENE_Group * base = nullptr) {
  GSHSCENE_Paint red = solid(1, 0, 0), blue = solid(0, 0, 1, 0.5);
  GSHSCENE_List * l = s.open();
  EXPECT_EQ(gshscene_list_fill(l, s.sq(2, 2, 12), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0), GSHSCENE_OK);
  GSHSCENE_Group g{};
  if (base) {
    g = *base;
  }
  g.opacity = 1.0;
  g.soft_mask = mask;
  if (placement) {
    g.soft_mask_map = *placement;
  }
  EXPECT_EQ(gshscene_list_group_push(l, &g, 0, 0.0), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_fill(l, s.sq(6, 6, 12), nullptr, GSHGEOM_FILL_NONZERO, &blue, 0, 0.0), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_group_pop(l), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_close(l), GSHSCENE_OK);
  return l;
}

} // namespace sinkconf

// MK9, MK14: a masked group is refused without the flag (`SOFT_MASK`) and, with it, for each feature its mask needs that
// `mask_native` lacks (`MASK_FEATURE`, the missing bits in `second`), found by the plan so that strict leaves the target alone.
TEST_P(SinkConformance, MK9_AMaskedGroupIsRefusedForTheFlagThenForTheFeaturesItNeeds) {
  int checked = 0;
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    auto probe = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *probe);
    if (!(caps.item_kinds & (1u << GSHSCENE_ITEM_GROUP_PUSH)) || !(caps.composites & 1u)) {
      continue;
    }
    GSHSCENE_List * pl = s.open();
    GSHSCENE_Paint white = solid(1, 1, 1);
    EXPECT_EQ(gshscene_list_fill(pl, s.sq(0, 0, 30), nullptr, GSHGEOM_FILL_NONZERO, &white, 0, 0.0), GSHSCENE_OK);
    const GSHSCENE_Resource * picture = picture_of(s, pl);
    struct Variant {
      const char * name;
      const GSHSCENE_Resource * mask;
    };
    const Variant variants[] = {
        {"alpha", make_mask(s, picture)},
        {"alpha, table transfer", make_mask(s, picture, GSHSCENE_MASK_ALPHA, GSHSCENE_MASK_ACTS_ON_OPACITY, GSHSCENE_TRANSFER_TABLE)},
        {"alpha, acting on the shape", make_mask(s, picture, GSHSCENE_MASK_ALPHA, GSHSCENE_MASK_ACTS_ON_SHAPE)},
        {"luminance", make_mask(s, picture, GSHSCENE_MASK_LUMINANCE)},
        {"luminance, shape, table", make_mask(s, picture, GSHSCENE_MASK_LUMINANCE, GSHSCENE_MASK_ACTS_ON_SHAPE, GSHSCENE_TRANSFER_TABLE)},
    };
    for (const Variant & v : variants) {
      GSHSCENE_List * l = masked_list(s, v.mask);
      auto out = make_surface(kind);
      ReportRef r;
      EXPECT_EQ(run(f(), sink.sink, request_for(l, *out, r.report)).result, GSHSCENE_OK) << v.name;
      uint32_t missing = gshscene_mask_required(v.mask) & ~caps.mask_native;
      bool claims = (caps.flags & GSHSCENE_CAP_GROUP_SOFT_MASK) != 0;
      auto got = entries(r.report);
      if (!claims || missing) {
        ASSERT_EQ(got.size(), 1u) << v.name << ": the group's push alone, the block skipped with it";
        EXPECT_EQ(got[0].entry_class, GSHSCENE_ENTRY_REFUSED) << v.name;
        EXPECT_EQ(got[0].reason, claims ? GSHSCENE_REASON_MASK_FEATURE : GSHSCENE_REASON_SOFT_MASK) << v.name;
        EXPECT_EQ(got[0].second, claims ? (size_t)missing : 0u) << v.name << ": the missing bits, or none";
        ASSERT_EQ(got[0].chain_count, 1u);
        EXPECT_EQ(got[0].chain[0], 1u) << v.name;
        auto strict = make_surface(kind);
        uint64_t before = strict->snapshot();
        ReportRef sr;
        GSHSCENE_Render_Request req = request_for(l, *strict, sr.report);
        req.flags = GSHSCENE_RENDER_STRICT;
        EXPECT_EQ(run(f(), sink.sink, req).result, GSHSCENE_ERR_REFUSED) << v.name;
        EXPECT_EQ(strict->snapshot(), before) << v.name << ": strict touched the target";
      } else {
        for (const auto & e : got) {
          EXPECT_NE(e.entry_class, GSHSCENE_ENTRY_REFUSED) << v.name << ": a sink with every feature the mask needs draws it";
        }
      }
      checked++;
    }
  }
  if (checked == 0) {
    GTEST_SKIP() << "the sink draws no source-over group";
  }
}

// MK9: the reasons of a masked group come in the stated order, whatever else it sets, and never draw it as another mode.
TEST_P(SinkConformance, MK9_TheReasonsOfAMaskedGroupComeInTheStatedOrder) {
  int checked = 0;
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    auto probe = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *probe);
    if (!(caps.item_kinds & (1u << GSHSCENE_ITEM_GROUP_PUSH))) {
      continue;
    }
    GSHSCENE_List * pl = s.open();
    GSHSCENE_Paint white = solid(1, 1, 1);
    EXPECT_EQ(gshscene_list_fill(pl, s.sq(0, 0, 30), nullptr, GSHGEOM_FILL_NONZERO, &white, 0, 0.0), GSHSCENE_OK);
    const GSHSCENE_Resource * mask =
        make_mask(s, picture_of(s, pl), GSHSCENE_MASK_LUMINANCE, GSHSCENE_MASK_ACTS_ON_SHAPE, GSHSCENE_TRANSFER_TABLE);
    uint32_t missing = gshscene_mask_required(mask) & ~caps.mask_native;
    for (uint32_t composite : {(uint32_t)GSHSCENE_COMPOSITE_SRC_OVER, (uint32_t)GSHSCENE_COMPOSITE_XOR}) {
      for (uint32_t isolation : {(uint32_t)GSHSCENE_ISOLATION_ISOLATED, (uint32_t)GSHSCENE_ISOLATION_NON_ISOLATED}) {
        for (uint32_t knockout : {0u, 1u}) {
          GSHSCENE_Group base{};
          base.composite = composite;
          base.isolation = isolation;
          base.knockout = knockout;
          GSHSCENE_List * l = masked_list(s, mask, nullptr, &base);
          GSHSCENE_Reason want = (GSHSCENE_Reason)0;
          if (!(caps.composites & (1u << composite))) {
            want = GSHSCENE_REASON_COMPOSITE;
          } else if (isolation != GSHSCENE_ISOLATION_ISOLATED && !(caps.flags & GSHSCENE_CAP_GROUP_NON_ISOLATED)) {
            want = GSHSCENE_REASON_GROUP_ISOLATION;
          } else if (knockout && !(caps.flags & GSHSCENE_CAP_GROUP_KNOCKOUT)) {
            want = GSHSCENE_REASON_GROUP_KNOCKOUT;
          } else if (!(caps.flags & GSHSCENE_CAP_GROUP_SOFT_MASK)) {
            want = GSHSCENE_REASON_SOFT_MASK;
          } else if (missing) {
            want = GSHSCENE_REASON_MASK_FEATURE;
          }
          auto out = make_surface(kind);
          ReportRef r;
          EXPECT_EQ(run(f(), sink.sink, request_for(l, *out, r.report)).result, GSHSCENE_OK);
          std::vector<GSHSCENE_Report_Entry> refused;
          for (const auto & e : entries(r.report)) {
            if (e.entry_class == GSHSCENE_ENTRY_REFUSED) {
              refused.push_back(e);
            }
          }
          if (want) {
            ASSERT_EQ(refused.size(), 1u) << "composite " << composite << " isolation " << isolation << " knockout " << knockout;
            EXPECT_EQ(refused[0].reason, want) << "composite " << composite << " isolation " << isolation << " knockout " << knockout;
          } else {
            EXPECT_TRUE(refused.empty());
          }
          checked++;
        }
      }
    }
  }
  if (checked == 0) {
    GTEST_SKIP() << "the sink draws no group";
  }
}

// MK9: the plan enters a mask's picture. An item refused inside it is reported with the chain [group push, item] (and
// deeper through an instance in it), its entries sort before the group's content's, strict fails before the target is
// touched, and the expansion's units are the list's own.
TEST_P(SinkConformance, MK9_ARefusedItemInsideAMaskPictureIsReportedWithItsChain) {
  int checked = 0;
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    auto probe = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *probe);
    if (!applies_alpha_masks(caps)) {
      continue;
    }
    GSHSCENE_Paint white = solid(1, 1, 1);
    GSHSCENE_List * inner = s.open();
    refused_placeholder(inner);
    const GSHSCENE_Resource * inner_picture = picture_of(s, inner);
    GSHSCENE_List * pl = s.open();
    EXPECT_EQ(gshscene_list_fill(pl, s.sq(0, 0, 30), nullptr, GSHGEOM_FILL_NONZERO, &white, 0, 0.0), GSHSCENE_OK);  // 0
    refused_placeholder(pl);                                                                                      // 1
    EXPECT_EQ(gshscene_list_instance(pl, inner_picture, nullptr, 0, 0.0), GSHSCENE_OK);                          // 2
    const GSHSCENE_Resource * mask = make_mask(s, picture_of(s, pl));
    // The group's content holds a refused placeholder of its own, after the group's push.
    GSHSCENE_Paint red = solid(1, 0, 0);
    GSHSCENE_List * l = s.open();
    EXPECT_EQ(gshscene_list_fill(l, s.sq(2, 2, 12), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0), GSHSCENE_OK);  // 0
    GSHSCENE_Group g{};
    g.opacity = 1.0;
    g.soft_mask = mask;
    EXPECT_EQ(gshscene_list_group_push(l, &g, 0, 0.0), GSHSCENE_OK);                                              // 1
    refused_placeholder(l);                                                                                       // 2
    EXPECT_EQ(gshscene_list_group_pop(l), GSHSCENE_OK);                                                           // 3
    EXPECT_EQ(gshscene_list_close(l), GSHSCENE_OK);
    auto out = make_surface(kind);
    ReportRef r;
    Outcome o = run(f(), sink.sink, request_for(l, *out, r.report));
    EXPECT_EQ(o.result, GSHSCENE_OK);
    EXPECT_EQ(o.status.units_total, gshscene_list_count(l)) << "a mask's items are not units of the render (MK9)";
    std::vector<std::vector<size_t>> chains;
    for (const auto & e : entries(r.report)) {
      if (e.entry_class == GSHSCENE_ENTRY_REFUSED && e.reason == GSHSCENE_REASON_PLACEHOLDER) {
        chains.emplace_back(e.chain, e.chain + e.chain_count);
      }
    }
    // The mask's items first ([1, 1], then through the instance [1, 2, 0]), then the group's content ([2]).
    const std::vector<std::vector<size_t>> want = {{1, 1}, {1, 2, 0}, {2}};
    EXPECT_EQ(chains, want);
    auto strict = make_surface(kind);
    uint64_t before = strict->snapshot();
    ReportRef sr;
    GSHSCENE_Render_Request req = request_for(l, *strict, sr.report);
    req.flags = GSHSCENE_RENDER_STRICT;
    EXPECT_EQ(run(f(), sink.sink, req).result, GSHSCENE_ERR_REFUSED);
    EXPECT_EQ(strict->snapshot(), before) << "strict touched the target";
    // The same list with the mask's picture clean has no entry for it: the entries above are the mask's items'.
    checked++;
  }
  if (checked == 0) {
    GTEST_SKIP() << "the sink applies no alpha mask";
  }
}

// MK9: a masked group inside a mask picture is planned to the depth, with a chain of one more element per level.
TEST_P(SinkConformance, MK9_AMaskOfAMaskIsPlannedToTheDepth) {
  int checked = 0;
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    auto probe = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *probe);
    if (!applies_alpha_masks(caps)) {
      continue;
    }
    GSHSCENE_Paint white = solid(1, 1, 1);
    GSHSCENE_List * bottom = s.open();
    refused_placeholder(bottom);
    const GSHSCENE_Resource * picture = picture_of(s, bottom);
    for (int level = 0; level < 3; level++) {  // three masks one inside the other
      const GSHSCENE_Resource * mask = make_mask(s, picture);
      GSHSCENE_List * up = s.open();
      GSHSCENE_Group g{};
      g.opacity = 1.0;
      g.soft_mask = mask;
      EXPECT_EQ(gshscene_list_group_push(up, &g, 0, 0.0), GSHSCENE_OK);
      EXPECT_EQ(gshscene_list_fill(up, s.sq(0, 0, 30), nullptr, GSHGEOM_FILL_NONZERO, &white, 0, 0.0), GSHSCENE_OK);
      EXPECT_EQ(gshscene_list_group_pop(up), GSHSCENE_OK);
      picture = picture_of(s, up);
    }
    GSHSCENE_List * l = masked_list(s, make_mask(s, picture));  // the fourth, outermost
    auto out = make_surface(kind);
    ReportRef r;
    EXPECT_EQ(run(f(), sink.sink, request_for(l, *out, r.report)).result, GSHSCENE_OK);
    std::vector<std::vector<size_t>> chains;
    for (const auto & e : entries(r.report)) {
      if (e.entry_class == GSHSCENE_ENTRY_REFUSED) {
        chains.emplace_back(e.chain, e.chain + e.chain_count);
      }
    }
    const std::vector<std::vector<size_t>> want = {{1, 0, 0, 0, 0}};
    EXPECT_EQ(chains, want) << "outer push 1, then each mask's group at 0, the placeholder at 0";
    checked++;
  }
  if (checked == 0) {
    GTEST_SKIP() << "the sink applies no alpha mask";
  }
}

// MK9, MK6: the chain of maps a mask's items are planned under ends in the group's placement, so a gradient in the
// picture is noticed when the placement is singular, and not otherwise.
TEST_P(SinkConformance, MK9_TheMasksItemsArePlannedUnderThePlacement) {
  int checked = 0;
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    auto probe = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *probe);
    if (!applies_alpha_masks(caps) || !(caps.gradient_kinds & (1u << GSHSCENE_GRADIENT_LINEAR))) {
      continue;
    }
    GSHSCENE_Color_Space linear{};
    linear.primaries = GCOL_PRIMARIES_SRGB;
    linear.transfer = GCOL_TRANSFER_LINEAR;
    GSHSCENE_Paint a = solid(1, 0, 0), b = solid(0, 0, 1);
    a.space = linear;
    b.space = linear;
    GSHSCENE_Gradient_Stop stops[2] = {{0.0, a}, {1.0, b}};
    GSHSCENE_Gradient grad{};
    grad.kind = GSHSCENE_GRADIENT_LINEAR;
    gshgeom_map_identity(2, &grad.map);
    grad.space = linear;
    grad.p0[0] = 4;
    grad.p1[0] = 12;
    grad.stop_count = 2;
    grad.stops = stops;
    const GSHSCENE_Resource * gradient = nullptr;
    ASSERT_EQ(gshscene_store_intern_gradient(s.store, &grad, &gradient), GSHSCENE_OK);
    s.held.push_back(gradient);
    GSHSCENE_Paint gp{};
    gp.kind = GSHSCENE_PAINT_GRADIENT;
    gp.resource = gradient;
    gp.rgba[3] = 1.0;
    GSHSCENE_List * pl = s.open();
    EXPECT_EQ(gshscene_list_fill(pl, s.sq(0, 0, 30), nullptr, GSHGEOM_FILL_NONZERO, &gp, 0, 0.0), GSHSCENE_OK);
    const GSHSCENE_Resource * mask = make_mask(s, picture_of(s, pl));
    GSHGEOM_Map singular;
    ASSERT_EQ(gshgeom_map_scale(2, 0.0, 1.0, 1.0, &singular), GSHGEOM_OK);
    GSHGEOM_Map moved;
    ASSERT_EQ(gshgeom_map_translate(2, 3.0, 4.0, 0.0, &moved), GSHGEOM_OK);
    for (int placed = 0; placed < 3; placed++) {
      GSHSCENE_List * l = masked_list(s, mask, placed == 1 ? &singular : placed == 2 ? &moved : nullptr);
      auto out = make_surface(kind);
      ReportRef r;
      EXPECT_EQ(run(f(), sink.sink, request_for(l, *out, r.report)).result, GSHSCENE_OK) << placed;
      size_t notices = 0;
      for (const auto & e : entries(r.report)) {
        if (e.entry_class == GSHSCENE_ENTRY_NOTICE) {
          notices++;
          EXPECT_EQ(e.reason, GSHSCENE_REASON_MAP_NOT_INVERTIBLE);
          ASSERT_EQ(e.chain_count, 2u);
          EXPECT_EQ(e.chain[0], 1u);
          EXPECT_EQ(e.chain[1], 0u);
        }
      }
      EXPECT_EQ(notices, placed == 1 ? 1u : 0u) << "placement " << placed << ": only the singular one draws nothing";
    }
    checked++;
  }
  if (checked == 0) {
    GTEST_SKIP() << "the sink applies no alpha mask or draws no linear gradient";
  }
}

// MK14: a sink that claims no mask refuses every masked group, whatever the mask; one that claims the flag claims
// features too, and a mask feature it lacks is named.
TEST_P(SinkConformance, MK14_TheCapsAreConsistent) {
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    auto probe = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *probe);
    EXPECT_EQ(caps.mask_native & ~(uint32_t)GSHSCENE_MASK_NATIVE_ALL, 0u) << "only bits that are defined";
    if (!(caps.flags & GSHSCENE_CAP_GROUP_SOFT_MASK)) {
      EXPECT_EQ(caps.mask_native, 0u) << "a sink that applies no mask names no mask feature";
    } else {
      EXPECT_NE(caps.mask_native & (GSHSCENE_MASK_NATIVE_ALPHA | GSHSCENE_MASK_NATIVE_LUMINANCE), 0u)
          << "a sink that applies masks applies at least one mode";
    }
  }
}

// MK9, MK3: a space is needed of a sink only where it differs from the space the group composites in.  A mask rendered in
// the group's own blend space needs no `SPACES`, one rendered in another does, and the missing bits are named in either case.
TEST_P(SinkConformance, MK9_ASpaceIsNeededOnlyWhereItDiffersFromTheGroupsOwn) {
  int checked = 0;
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    auto probe = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *probe);
    if (!applies_alpha_masks(caps) || !(caps.flags & GSHSCENE_CAP_BLEND_SPACES)) {
      continue;
    }
    GSHSCENE_Paint white = solid(1, 1, 1);
    GSHSCENE_List * pl = s.open();
    EXPECT_EQ(gshscene_list_fill(pl, s.sq(0, 0, 30), nullptr, GSHGEOM_FILL_NONZERO, &white, 0, 0.0), GSHSCENE_OK);
    const GSHSCENE_Resource * picture = picture_of(s, pl);
    GSHSCENE_Color_Space linear{}, p3{};
    linear.primaries = GCOL_PRIMARIES_SRGB;
    linear.transfer = GCOL_TRANSFER_LINEAR;
    p3.primaries = GCOL_PRIMARIES_DISPLAY_P3;
    p3.transfer = GCOL_TRANSFER_LINEAR;
    for (int same = 1; same >= 0; same--) {
      GSHSCENE_Mask m{};
      m.picture = picture;
      m.mode = GSHSCENE_MASK_ALPHA;
      m.render_space = same ? linear : p3;
      const GSHSCENE_Resource * mask = nullptr;
      ASSERT_EQ(gshscene_store_intern_mask(s.store, &m, &mask), GSHSCENE_OK);
      s.held.push_back(mask);
      GSHSCENE_Group base{};
      base.blend_space = linear;
      GSHSCENE_List * l = masked_list(s, mask, nullptr, &base);
      auto out = make_surface(kind);
      ReportRef r;
      EXPECT_EQ(run(f(), sink.sink, request_for(l, *out, r.report)).result, GSHSCENE_OK);
      uint32_t need = gshscene_mask_required(mask);
      EXPECT_NE(need & GSHSCENE_MASK_NATIVE_SPACES, 0u) << "a mask with a render space names the feature before the plan refines it";
      uint32_t missing = (same ? need & ~(uint32_t)GSHSCENE_MASK_NATIVE_SPACES : need) & ~caps.mask_native;
      std::vector<size_t> refused;
      for (const auto & e : entries(r.report)) {
        if (e.entry_class == GSHSCENE_ENTRY_REFUSED) {
          EXPECT_EQ(e.reason, GSHSCENE_REASON_MASK_FEATURE) << "the only thing refused is the mask";
          EXPECT_EQ(e.second, (size_t)missing) << (same ? "a space of the group's own" : "another space");
          refused.push_back(e.chain_count ? e.chain[0] : 0);
        }
      }
      EXPECT_EQ(refused.size(), missing ? 1u : 0u) << (same ? "a space of the group's own" : "another space");
      checked++;
    }
  }
  if (checked == 0) {
    GTEST_SKIP() << "the sink applies no alpha mask in a blend space";
  }
}

// MK8: a clip is not a mask.  The two halves of a region, as the pieces of a union clip, are clips to every sink: planned as
// clips and never refused for a mask reason, whatever the sink says of masks.  A masked group beside them is the control: a sink
// without the soft-mask flag names it, so the check can fail.
TEST_P(SinkConformance, MK8_AClipIsNeverPlannedAsAMask) {
  int checked = 0;
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    auto probe = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *probe);
    if (!(caps.item_kinds & (1u << GSHSCENE_ITEM_CLIP_PUSH))) {
      continue;
    }
    GSHSCENE_Paint red = solid(1, 0, 0);
    GSHSCENE_List * l = s.open();
    for (int piece = 0; piece < 2; piece++) {  // two regions that share the edge x = 16
      EXPECT_EQ(gshscene_list_clip_push(l, s.sq(piece ? 16 : 0, 0, 16), nullptr, GSHGEOM_FILL_NONZERO, 0, 0.0), GSHSCENE_OK);
      EXPECT_EQ(gshscene_list_fill(l, s.sq(0, 0, 32), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0), GSHSCENE_OK);
      EXPECT_EQ(gshscene_list_clip_pop(l), GSHSCENE_OK);
    }
    EXPECT_EQ(gshscene_list_close(l), GSHSCENE_OK);
    auto out = make_surface(kind);
    ReportRef r;
    Outcome o = run(f(), sink.sink, request_for(l, *out, r.report));
    EXPECT_EQ(o.result, GSHSCENE_OK);
    for (const auto & e : entries(r.report)) {
      EXPECT_NE(e.reason, GSHSCENE_REASON_SOFT_MASK) << "a clip is not a mask (MK8)";
      EXPECT_NE(e.reason, GSHSCENE_REASON_MASK_FEATURE) << "a clip is not a mask (MK8)";
    }
    if ((caps.item_kinds & (1u << GSHSCENE_ITEM_GROUP_PUSH)) && (caps.composites & 1u) && !(caps.flags & GSHSCENE_CAP_GROUP_SOFT_MASK)) {
      GSHSCENE_Paint white = solid(1, 1, 1);
      GSHSCENE_List * pl = s.open();
      EXPECT_EQ(gshscene_list_fill(pl, s.sq(0, 0, 30), nullptr, GSHGEOM_FILL_NONZERO, &white, 0, 0.0), GSHSCENE_OK);
      GSHSCENE_List * masked = masked_list(s, make_mask(s, picture_of(s, pl)));
      auto out2 = make_surface(kind);
      ReportRef r2;
      EXPECT_EQ(run(f(), sink.sink, request_for(masked, *out2, r2.report)).result, GSHSCENE_OK);
      int named = 0;
      for (const auto & e : entries(r2.report)) {
        named += e.reason == GSHSCENE_REASON_SOFT_MASK;
      }
      EXPECT_EQ(named, 1) << "the control: a sink without the flag names a masked group";
    }
    checked++;
  }
  if (checked == 0) {
    GTEST_SKIP() << "the sink draws no clips";
  }
}

/* --- S20: strokes (stroke.h, SK1 to SK14; strokes story S1) ------------------------------------------------------ */

namespace sinkconf {

/** One stroke case of the suite: what it is, its style and map, and the features SK11 says it requires. */
struct StrokeCase {
  const char * name;
  GSHSCENE_Stroke_Style style;
  std::vector<double> dashes;
  GSHGEOM_Map map;
  uint32_t required;      // the features it requires, stated by the suite from SK11's text
  GSHSCENE_Reason notice; // what draws nothing (SK8, SK9), or 0
};

inline GSHGEOM_Map stroke_map(double a, double b, double c, double d) {
  const double m[4] = {a, b, c, d};
  const double t[2] = {0.0, 0.0};
  GSHGEOM_Map out;
  EXPECT_EQ(gshgeom_map_from_matrix(2, m, t, &out), GSHGEOM_OK);
  return out;
}

/** The suite's stroke cases: each feature of SK11 alone, the maps of the anisotropy test, and what draws nothing. */
inline std::vector<StrokeCase> stroke_cases() {
  const uint32_t J_MITER = GSHSCENE_STROKE_NATIVE_JOIN_MITER, J_ROUND = GSHSCENE_STROKE_NATIVE_JOIN_ROUND,
                 J_BEVEL = GSHSCENE_STROKE_NATIVE_JOIN_BEVEL, J_CLIP = GSHSCENE_STROKE_NATIVE_JOIN_MITER_CLIP,
                 J_ARCS = GSHSCENE_STROKE_NATIVE_JOIN_ARCS, C_BUTT = GSHSCENE_STROKE_NATIVE_CAP_BUTT,
                 C_ROUND = GSHSCENE_STROKE_NATIVE_CAP_ROUND, C_SQUARE = GSHSCENE_STROKE_NATIVE_CAP_SQUARE,
                 LOCAL = GSHSCENE_STROKE_NATIVE_WIDTH_LOCAL, ANISO = GSHSCENE_STROKE_NATIVE_WIDTH_LOCAL_ANISOTROPIC,
                 DEVICE = GSHSCENE_STROKE_NATIVE_WIDTH_DEVICE, DASH = GSHSCENE_STROKE_NATIVE_DASH,
                 PATH = GSHSCENE_STROKE_NATIVE_DASH_PATH_SCOPE, ALIGN = GSHSCENE_STROKE_NATIVE_ALIGN,
                 EVEN_ODD = GSHSCENE_STROKE_NATIVE_ALIGN_EVEN_ODD, DOT = GSHSCENE_STROKE_NATIVE_DEGENERATE_DRAW;
  GSHSCENE_Stroke_Style base;
  gshscene_stroke_style_init(&base);
  base.width = 2.0;
  GSHGEOM_Map id = stroke_map(1, 0, 0, 1);
  std::vector<StrokeCase> out;
  auto add = [&](const char * name, auto set, uint32_t required, GSHGEOM_Map map, std::vector<double> dashes = {},
                 GSHSCENE_Reason notice = (GSHSCENE_Reason)0) {
    StrokeCase c{name, base, dashes, map, required, notice};
    set(c.style);
    out.push_back(c);
  };
  auto none = [](GSHSCENE_Stroke_Style &) {};
  add("the default: a miter join, a butt cap", none, J_MITER | C_BUTT | LOCAL, id);
  add("a round join and cap", [](GSHSCENE_Stroke_Style & s) {
    s.join = GSHSCENE_STROKE_JOIN_ROUND;
    s.cap = GSHSCENE_STROKE_CAP_ROUND;
  }, J_ROUND | C_ROUND | LOCAL | DOT, id);
  add("a round join and cap, degenerate subpaths omitted", [](GSHSCENE_Stroke_Style & s) {
    s.join = GSHSCENE_STROKE_JOIN_ROUND;
    s.cap = GSHSCENE_STROKE_CAP_ROUND;
    s.degenerate = GSHSCENE_STROKE_DEGENERATE_OMIT;
  }, J_ROUND | C_ROUND | LOCAL, id);
  add("a bevel join, a square cap", [](GSHSCENE_Stroke_Style & s) {
    s.join = GSHSCENE_STROKE_JOIN_BEVEL;
    s.cap = GSHSCENE_STROKE_CAP_SQUARE;
  }, J_BEVEL | C_SQUARE | LOCAL | DOT, id);
  add("a miter-clip join", [](GSHSCENE_Stroke_Style & s) { s.join = GSHSCENE_STROKE_JOIN_MITER_CLIP; },
      J_CLIP | C_BUTT | LOCAL, id);
  add("an arcs join", [](GSHSCENE_Stroke_Style & s) { s.join = GSHSCENE_STROKE_JOIN_ARCS; }, J_ARCS | C_BUTT | LOCAL, id);
  add("a device width", [](GSHSCENE_Stroke_Style & s) { s.width_space = GSHSCENE_STROKE_WIDTH_DEVICE; },
      J_MITER | C_BUTT | DEVICE, id);
  add("a device width under scale(2, 1): no anisotropy", [](GSHSCENE_Stroke_Style & s) {
    s.width_space = GSHSCENE_STROKE_WIDTH_DEVICE;
  }, J_MITER | C_BUTT | DEVICE, stroke_map(2, 0, 0, 1));
  add("a local width under scale(2, 1): the elliptical pen", none, J_MITER | C_BUTT | LOCAL | ANISO,
      stroke_map(2, 0, 0, 1));
  add("a local width under a rotation", none, J_MITER | C_BUTT | LOCAL, stroke_map(0, -1, 1, 0));
  add("a local width under a reflection", none, J_MITER | C_BUTT | LOCAL, stroke_map(-1, 0, 0, 1));
  add("a local width under a uniform scale", none, J_MITER | C_BUTT | LOCAL, stroke_map(3, 0, 0, 3));
  add("a local width under a skew", none, J_MITER | C_BUTT | LOCAL | ANISO, stroke_map(1, 1, 0, 1));
  add("dashes", none, J_MITER | C_BUTT | LOCAL | DASH, id, {3.0, 2.0});
  add("dashes along the path", [](GSHSCENE_Stroke_Style & s) { s.dash_scope = GSHSCENE_STROKE_DASH_PATH; },
      J_MITER | C_BUTT | LOCAL | DASH | PATH, id, {3.0, 2.0});
  add("an all-zero dash array: solid, its scope unread", [](GSHSCENE_Stroke_Style & s) {
    s.dash_scope = GSHSCENE_STROKE_DASH_PATH;
  }, J_MITER | C_BUTT | LOCAL, id, {0.0, 0.0});
  add("inside", [](GSHSCENE_Stroke_Style & s) { s.alignment = GSHSCENE_STROKE_ALIGN_INSIDE; },
      J_MITER | C_BUTT | LOCAL | ALIGN, id);
  add("outside by even-odd", [](GSHSCENE_Stroke_Style & s) {
    s.alignment = GSHSCENE_STROKE_ALIGN_OUTSIDE;
    s.alignment_rule = GSHGEOM_FILL_EVEN_ODD;
  }, J_MITER | C_BUTT | LOCAL | ALIGN | EVEN_ODD, id);
  add("centered by even-odd: the rule unread", [](GSHSCENE_Stroke_Style & s) { s.alignment_rule = GSHGEOM_FILL_EVEN_ODD; },
      J_MITER | C_BUTT | LOCAL, id);
  add("width 0 (SK8)", [](GSHSCENE_Stroke_Style & s) { s.width = 0.0; }, 0, id, {}, GSHSCENE_REASON_STROKE_ZERO_WIDTH);
  add("a map of zero scale (SK9)", none, 0, stroke_map(0, 0, 0, 1), {}, GSHSCENE_REASON_MAP_NOT_INVERTIBLE);
  add("a device width under a map of zero scale (SK9)", [](GSHSCENE_Stroke_Style & s) {
    s.width_space = GSHSCENE_STROKE_WIDTH_DEVICE;
  }, 0, stroke_map(1, 2, 2, 4), {}, GSHSCENE_REASON_MAP_NOT_INVERTIBLE);
  return out;
}

/** The disposition the suite expects of a stroke case on a sink with @p caps, from the caps and SK11 alone. */
inline void expect_stroke_entries(const GSHSCENE_Sink_Caps & caps, const StrokeCase & c,
    const std::vector<GSHSCENE_Report_Entry> & got, bool * refused) {
  bool drawn_kind = (caps.item_kinds & (1u << GSHSCENE_ITEM_STROKE)) != 0;
  uint32_t missing = c.required & ~caps.stroke_native;
  bool expands = (caps.flags & GSHSCENE_CAP_STROKE_EXPAND) != 0;
  *refused = false;
  if (!drawn_kind) {
    ASSERT_EQ(got.size(), 1u) << c.name << ": a sink without the stroke kind refuses every stroke";
    EXPECT_EQ(got[0].entry_class, GSHSCENE_ENTRY_REFUSED) << c.name;
    EXPECT_EQ(got[0].reason, GSHSCENE_REASON_ITEM_KIND) << c.name;
    *refused = true;
    return;
  }
  if (c.notice) {
    ASSERT_EQ(got.size(), 1u) << c.name << ": a stroke that draws nothing is noticed, never refused";
    EXPECT_EQ(got[0].entry_class, GSHSCENE_ENTRY_NOTICE) << c.name;
    EXPECT_EQ(got[0].reason, c.notice) << c.name;
    return;
  }
  if (missing && !expands) {
    ASSERT_EQ(got.size(), 1u) << c.name;
    EXPECT_EQ(got[0].entry_class, GSHSCENE_ENTRY_REFUSED) << c.name;
    EXPECT_EQ(got[0].reason, GSHSCENE_REASON_STROKE_STYLE) << c.name;
    EXPECT_EQ(got[0].second, (size_t)missing) << c.name << ": the entry names the features the sink lacks";
    *refused = true;
    return;
  }
  EXPECT_EQ(got.size(), 0u) << c.name << ": drawn as a stroke, or expanded and drawn as defined";
}

} // namespace sinkconf

// S20: each stroke is drawn as a stroke, expanded or refused as the caps say, and what draws nothing is noticed.
TEST_P(SinkConformance, S20_EachStrokeIsDrawnExpandedOrRefusedAsTheCapsSay) {
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    auto probe = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *probe);
    for (const StrokeCase & c : stroke_cases()) {
      GSHSCENE_Stroke_Style st = c.style;
      st.dash_count = c.dashes.size();
      st.dashes = c.dashes.empty() ? nullptr : c.dashes.data();
      const GSHSCENE_Resource * style = nullptr;
      ASSERT_EQ(gshscene_store_intern_stroke_style(s.store, &st, &style), GSHSCENE_OK) << c.name;
      s.held.push_back(style);
      // Its required features as the library states them agree with the suite's reading of SK11.
      GSHSCENE_List * l = s.open();
      GSHSCENE_Paint red = solid(1, 0, 0);
      ASSERT_EQ(gshscene_list_stroke(l, s.sq(4, 4, 10), style, &c.map, &red, 0, 0.0), GSHSCENE_OK) << c.name;
      ASSERT_EQ(gshscene_list_close(l), GSHSCENE_OK);
      const GSHSCENE_Item * item = nullptr;
      ASSERT_EQ(gshscene_list_item(l, 0, &item), GSHSCENE_OK);
      EXPECT_EQ(gshscene_stroke_required(item, nullptr, 0, nullptr), c.required) << c.name;
      EXPECT_EQ(gshscene_stroke_notice(item, nullptr, 0, nullptr), c.notice) << c.name;
      auto out = make_surface(kind);
      ReportRef r;
      EXPECT_EQ(run(f(), sink.sink, request_for(l, *out, r.report)).result, GSHSCENE_OK) << c.name;
      bool refused = false;
      expect_stroke_entries(caps, c, entries(r.report), &refused);
      // Strict fails before the sink is called exactly where a refusal is planned; a notice never fails it (SK8, SK9).
      auto strict = make_surface(kind);
      uint64_t before = strict->snapshot();
      ReportRef sr;
      GSHSCENE_Render_Request req = request_for(l, *strict, sr.report);
      req.flags = GSHSCENE_RENDER_STRICT;
      Outcome o = run(f(), sink.sink, req);
      EXPECT_EQ(o.result, refused ? GSHSCENE_ERR_REFUSED : GSHSCENE_OK) << c.name;
      if (refused) {
        EXPECT_EQ(strict->snapshot(), before) << c.name << ": strict touched the target";
      }
    }
  }
}

// SK7, S20: a stroke of a run takes no route, so a strict-hinted run at a hinting size gets no hint entry and is
// never refused for hinting; a run from a font still needs GLYPHS_FROM_FONT.
TEST_P(SinkConformance, S20_AStrokedRunIsNeverRefusedForHinting) {
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    auto probe = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *probe);
    GSHSCENE_Stroke_Style st;
    gshscene_stroke_style_init(&st);
    st.join = GSHSCENE_STROKE_JOIN_ROUND;
    st.cap = GSHSCENE_STROKE_CAP_ROUND;
    st.degenerate = GSHSCENE_STROKE_DEGENERATE_OMIT;
    const GSHSCENE_Resource * style = nullptr;
    ASSERT_EQ(gshscene_store_intern_stroke_style(s.store, &st, &style), GSHSCENE_OK);
    s.held.push_back(style);
    // A strict run at 16 ppem under the identity: a fill of it would take the fast tier or be refused (D6).
    const GSHSCENE_Resource * run_res = s.glyphs(s.face(), {1, 2}, 16.0, GSHSCENE_HINT_FONT_STRICT);
    GSHSCENE_Paint red = solid(1, 0, 0);
    GSHSCENE_List * l = s.open();
    GSHGEOM_Map quarter = rotated(90.0, 60.0, 0.0); // a map that sends a fill of the run to the general route
    ASSERT_EQ(gshscene_list_stroke(l, run_res, style, &quarter, &red, 0, 0.0), GSHSCENE_OK);
    ASSERT_EQ(gshscene_list_close(l), GSHSCENE_OK);
    auto out = make_surface(kind);
    ReportRef r;
    EXPECT_EQ(run(f(), sink.sink, request_for(l, *out, r.report)).result, GSHSCENE_OK);
    auto got = entries(r.report);
    for (const GSHSCENE_Report_Entry & e : got) {
      EXPECT_NE(e.entry_class, GSHSCENE_ENTRY_HINT_STATUS) << "a stroke has no hint status";
      EXPECT_NE(e.reason, GSHSCENE_REASON_HINT_STRICT_ROUTE) << "a stroke is never refused for hinting";
    }
    bool drawn_kind = (caps.item_kinds & (1u << GSHSCENE_ITEM_STROKE)) != 0;
    uint32_t need = GSHSCENE_STROKE_NATIVE_JOIN_ROUND | GSHSCENE_STROKE_NATIVE_CAP_ROUND |
        GSHSCENE_STROKE_NATIVE_WIDTH_LOCAL;
    bool styled = (need & ~caps.stroke_native) == 0 || (caps.flags & GSHSCENE_CAP_STROKE_EXPAND);
    if (!drawn_kind) {
      ASSERT_EQ(got.size(), 1u);
      EXPECT_EQ(got[0].reason, GSHSCENE_REASON_ITEM_KIND);
    } else if (!(caps.flags & GSHSCENE_CAP_GLYPHS_FROM_FONT)) {
      ASSERT_EQ(got.size(), 1u);
      EXPECT_EQ(got[0].reason, GSHSCENE_REASON_GLYPH_SOURCE) << "a run from a font needs the provider, stroked or not";
    } else if (!(caps.flags & GSHSCENE_CAP_STROKE_RUNS)) {
      // S20 (strokes story S4): a sink that does not stroke runs refuses the stroke for its centerline, whatever its
      // style, before the style is looked at: found by the plan, so strict fails before the target is touched.
      ASSERT_EQ(got.size(), 1u);
      EXPECT_EQ(got[0].reason, GSHSCENE_REASON_STROKE_CENTERLINE);
      EXPECT_EQ(got[0].entry_class, GSHSCENE_ENTRY_REFUSED);
      ReportRef sr;
      auto strict = make_surface(kind);
      GSHSCENE_Render_Request req = request_for(l, *strict, sr.report);
      req.flags = GSHSCENE_RENDER_STRICT;
      EXPECT_EQ(run(f(), sink.sink, req).result, GSHSCENE_ERR_REFUSED) << "strict stops before the target is touched";
    } else if (styled) {
      EXPECT_EQ(got.size(), 0u);
      ReportRef sr;
      auto strict = make_surface(kind);
      GSHSCENE_Render_Request req = request_for(l, *strict, sr.report);
      req.flags = GSHSCENE_RENDER_STRICT;
      EXPECT_EQ(run(f(), sink.sink, req).result, GSHSCENE_OK) << "strict hinting does not apply to a stroke (D7)";
    }
  }
}


// ST5, ST1 (strokes story S5): a stroke of a run is refused by the plan for an unbound face, for a sink without the
// provider, and for a sink without runs, in that order; a sink that draws it reports a glyph the provider cannot give as
// a fill's glyph is reported (a refusal, `second` the glyph's index), strict stops there, and the rest is drawn.
TEST_P(SinkConformance, S20_AStrokedRunIsPlannedByItsFaceAndNotedByItsGlyphs) {
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    auto probe = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *probe);
    if (!(caps.item_kinds & (1u << GSHSCENE_ITEM_STROKE))) {
      continue;
    }
    GSHSCENE_Stroke_Style st;
    gshscene_stroke_style_init(&st);
    st.join = GSHSCENE_STROKE_JOIN_ROUND;
    st.cap = GSHSCENE_STROKE_CAP_ROUND;
    st.degenerate = GSHSCENE_STROKE_DEGENERATE_OMIT;
    const GSHSCENE_Resource * style = nullptr;
    ASSERT_EQ(gshscene_store_intern_stroke_style(s.store, &st, &style), GSHSCENE_OK);
    s.held.push_back(style);
    GSHSCENE_Paint red = solid(1, 0, 0);
    uint32_t need = GSHSCENE_STROKE_NATIVE_JOIN_ROUND | GSHSCENE_STROKE_NATIVE_CAP_ROUND | GSHSCENE_STROKE_NATIVE_WIDTH_LOCAL;
    bool styled = (need & ~caps.stroke_native) == 0 || (caps.flags & GSHSCENE_CAP_STROKE_EXPAND);
    auto stroke_of = [&](const GSHSCENE_Resource * run_res) {
      GSHSCENE_List * l = s.open();
      EXPECT_EQ(gshscene_list_stroke(l, run_res, style, nullptr, &red, 0, 0.0), GSHSCENE_OK);
      EXPECT_EQ(gshscene_list_close(l), GSHSCENE_OK);
      return l;
    };
    // (1) an unbound face is refused by the plan, whatever else the sink lacks, and strict stops before the target.
    const GSHSCENE_Resource * unbound = s.glyphs(s.face(1, 0), {1, 2}, 8.0, GSHSCENE_HINT_FONT_STRICT);
    const GSHSCENE_List * lu = stroke_of(unbound);
    auto out = make_surface(kind);
    ReportRef r;
    EXPECT_EQ(run(f(), sink.sink, request_for(lu, *out, r.report)).result, GSHSCENE_OK);
    auto got = entries(r.report);
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0].entry_class, GSHSCENE_ENTRY_REFUSED);
    EXPECT_EQ(got[0].reason, GSHSCENE_REASON_FACE_UNBOUND);
    auto strict = make_surface(kind);
    uint64_t before = strict->snapshot();
    ReportRef sr;
    GSHSCENE_Render_Request req = request_for(lu, *strict, sr.report);
    req.flags = GSHSCENE_RENDER_STRICT;
    EXPECT_EQ(run(f(), sink.sink, req).result, GSHSCENE_ERR_REFUSED);
    EXPECT_EQ(strict->snapshot(), before) << "strict touched the target";
    // A sink that cannot stroke this run says why; one that can reports the corrupt glyph (the third of four).
    if (!(caps.flags & GSHSCENE_CAP_GLYPHS_FROM_FONT) || !(caps.flags & GSHSCENE_CAP_STROKE_RUNS) || !styled) {
      continue;
    }
    const GSHSCENE_List * lg = stroke_of(s.glyphs(s.face(), {1, 2, 4, 3}, 8.0, GSHSCENE_HINT_FONT_STRICT));
    auto out2 = make_surface(kind);
    ReportRef r2;
    EXPECT_EQ(run(f(), sink.sink, request_for(lg, *out2, r2.report)).result, GSHSCENE_OK);
    auto notes = entries(r2.report);
    ASSERT_EQ(notes.size(), 1u) << "the note of the glyph, and no hint entry";
    EXPECT_EQ(notes[0].entry_class, GSHSCENE_ENTRY_REFUSED);
    EXPECT_EQ(notes[0].reason, GSHSCENE_REASON_GLYPH_UNAVAILABLE);
    EXPECT_EQ(notes[0].second, 2u);
    auto strict2 = make_surface(kind);
    ReportRef sr2;
    GSHSCENE_Render_Request req2 = request_for(lg, *strict2, sr2.report);
    req2.flags = GSHSCENE_RENDER_STRICT;
    EXPECT_EQ(run(f(), sink.sink, req2).result, GSHSCENE_ERR_REFUSED) << "a refused glyph stops a strict render at the item";
    // A run of spaces draws nothing and is no error, in either mode.
    const GSHSCENE_List * ls = stroke_of(s.glyphs(s.face(), {0, 0}, 8.0, GSHSCENE_HINT_NONE));
    auto out3 = make_surface(kind);
    ReportRef r3;
    EXPECT_EQ(run(f(), sink.sink, request_for(ls, *out3, r3.report)).result, GSHSCENE_OK);
    EXPECT_EQ(entries(r3.report).size(), 0u);
  }
}

/* --- placeholders (list.h, PH1; sink.h, PH3 to PH6; color-paint story P5) ---------------------------------------- */

namespace sinkconf {

/** One placeholder the suite recorded and what the report must say of it. */
struct PlaceholderWant {
  std::vector<size_t> chain;
  GSHSCENE_Entry_Class entry_class;
  size_t second;
};

inline size_t pair_of(unsigned source, unsigned code) {
  return ((size_t)source << 16) | (size_t)code;
}

/**
 * A list with placeholders in every position a placeholder may stand, and nothing drawn by them: a clip block, a flat
 * group, a picture the list instances, a group a sink without soft masks refuses (its placeholder is skipped with the
 * block), and the end of the list.  With @p with 0 the same list without them, which draws exactly the same: every
 * placeholder is the last item of its block, so no drawn item changes its chain.  @p want gets the entries a sink with
 * @p caps must write for the placeholders (the group's own entry is not among them).
 */
inline const GSHSCENE_List * with_placeholders(Scene & s, const GSHSCENE_Sink_Caps & caps, int with,
    std::vector<PlaceholderWant> * want, size_t * blocks_refused) {
  GSHSCENE_Paint red = solid(1, 0, 0);
  GSHSCENE_Paint blue = solid(0, 0, 1, 0.5);
  const uint16_t colr = GSHSCENE_PLACEHOLDER_SOURCE_COLR;
  const double box[4] = {1.0, 2.0, 9.0, 8.0};
  want->clear();
  *blocks_refused = 0;
  // Without the placeholders the same list holds, where each stood, a fill of a point: it takes the index and draws
  // nothing, so every drawn item keeps its chain and the two lists are comparable pixel for pixel.
  auto stand_in = [&](GSHSCENE_List * list) {
    gshscene_list_fill(list, s.sq(0, 0, 0), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  };
  GSHSCENE_List * pl = s.open();
  gshscene_list_fill(pl, s.sq(0, 0, 6), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  size_t in_picture = gshscene_list_count(pl);
  if (with) {
    EXPECT_EQ(gshscene_list_placeholder(pl, colr, GSHSCENE_PLACEHOLDER_COLR_WALK_LIMIT, 1, box, nullptr, 0, 0.0), GSHSCENE_OK);
  } else {
    stand_in(pl);
  }
  gshscene_list_close(pl);
  const GSHSCENE_Resource * picture = nullptr;
  gshscene_store_intern_picture(s.store, pl, &picture);
  s.held.push_back(picture);

  GSHSCENE_List * l = s.open();
  gshscene_list_fill(l, s.sq(2, 2, 8), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  gshscene_list_clip_push(l, s.sq(4, 4, 20), nullptr, GSHGEOM_FILL_NONZERO, 0, 0.0);
  gshscene_list_fill(l, s.sq(0, 0, 30), nullptr, GSHGEOM_FILL_NONZERO, &blue, 0, 0.0);
  if (with) {
    want->push_back({{gshscene_list_count(l)}, GSHSCENE_ENTRY_REFUSED, pair_of(colr, GSHSCENE_PLACEHOLDER_COLR_UNBOUNDED)});
    gshscene_list_placeholder(l, colr, GSHSCENE_PLACEHOLDER_COLR_UNBOUNDED, 0, box, nullptr, 0, 0.0);
  } else {
    stand_in(l);
  }
  gshscene_list_clip_pop(l);
  GSHSCENE_Group group{};
  group.opacity = 0.5;
  gshscene_list_group_push(l, &group, 0, 0.0);
  gshscene_list_fill(l, s.sq(10, 10, 6), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  if (with) {
    want->push_back({{gshscene_list_count(l)}, GSHSCENE_ENTRY_APPROXIMATED, pair_of(colr, GSHSCENE_PLACEHOLDER_COLR_NO_RECORD)});
    gshscene_list_placeholder(l, colr, GSHSCENE_PLACEHOLDER_COLR_NO_RECORD, 1, nullptr, nullptr, 0, 0.0);
  } else {
    stand_in(l);
  }
  gshscene_list_group_pop(l);
  GSHGEOM_Map move;
  gshgeom_map_translate(2, 30.0, 30.0, 0.0, &move);
  size_t instance_at = gshscene_list_count(l);
  gshscene_list_instance(l, picture, &move, 0, 0.0);
  if (with) {
    want->push_back({{instance_at, in_picture}, GSHSCENE_ENTRY_APPROXIMATED,
        pair_of(colr, GSHSCENE_PLACEHOLDER_COLR_WALK_LIMIT)});
  }
  // A group with a soft mask: a sink that does not apply masks refuses the block (S19), and the placeholder inside it
  // is skipped with the block (PH3); one that does reports it.
  GSHSCENE_Mask mask_content{};
  mask_content.picture = picture;
  mask_content.mode = GSHSCENE_MASK_ALPHA;
  const GSHSCENE_Resource * mask = nullptr;
  EXPECT_EQ(gshscene_store_intern_mask(s.store, &mask_content, &mask), GSHSCENE_OK);
  s.held.push_back(mask);
  GSHSCENE_Group masked{};
  masked.opacity = 1.0;
  masked.soft_mask = mask;
  // MK9: the plan enters the mask's picture, so the placeholder in it is reported at [push, item] by a sink that applies the mask.
  bool applies_mask = (caps.flags & GSHSCENE_CAP_GROUP_SOFT_MASK) && (caps.mask_native & GSHSCENE_MASK_NATIVE_ALPHA);
  if (with && applies_mask) {
    want->push_back({{gshscene_list_count(l), in_picture}, GSHSCENE_ENTRY_APPROXIMATED,
        pair_of(colr, GSHSCENE_PLACEHOLDER_COLR_WALK_LIMIT)});
  }
  gshscene_list_group_push(l, &masked, 0, 0.0);
  gshscene_list_fill(l, s.sq(40, 40, 6), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  if (with) {
    if (applies_mask) {
      want->push_back({{gshscene_list_count(l)}, GSHSCENE_ENTRY_REFUSED, pair_of(colr, GSHSCENE_PLACEHOLDER_COLR_UNBOUNDED)});
    }
    gshscene_list_placeholder(l, colr, GSHSCENE_PLACEHOLDER_COLR_UNBOUNDED, 0, box, nullptr, 0, 0.0);
  } else {
    stand_in(l);
  }
  gshscene_list_group_pop(l);
  *blocks_refused = applies_mask ? 0 : 1;
  if (with) {
    want->push_back({{gshscene_list_count(l)}, GSHSCENE_ENTRY_REFUSED, pair_of(colr, GSHSCENE_PLACEHOLDER_COLR_NO_RECORD)});
    gshscene_list_placeholder(l, colr, GSHSCENE_PLACEHOLDER_COLR_NO_RECORD, 0, nullptr, nullptr, 0, 0.0);
  } else {
    stand_in(l);
  }
  EXPECT_EQ(gshscene_list_close(l), GSHSCENE_OK);
  return l;
}

/** The placeholder entries of a report, sorted as the report is. */
inline std::vector<PlaceholderWant> placeholder_entries(const GSHSCENE_Report * report) {
  std::vector<PlaceholderWant> out;
  for (const GSHSCENE_Report_Entry & e : entries(report)) {
    if (e.reason == GSHSCENE_REASON_PLACEHOLDER) {
      out.push_back({std::vector<size_t>(e.chain, e.chain + e.chain_count), e.entry_class, e.second});
    }
  }
  return out;
}

inline bool same_placeholders(std::vector<PlaceholderWant> a, std::vector<PlaceholderWant> b) {
  auto less = [](const PlaceholderWant & x, const PlaceholderWant & y) {
    return x.chain < y.chain;
  };
  std::sort(a.begin(), a.end(), less);
  std::sort(b.begin(), b.end(), less);
  if (a.size() != b.size()) {
    return false;
  }
  for (size_t i = 0; i < a.size(); i++) {
    if (a[i].chain != b[i].chain || a[i].entry_class != b[i].entry_class || a[i].second != b[i].second) {
      return false;
    }
  }
  return true;
}

} // namespace sinkconf

// PH3, PH4, PH6: every placeholder is one entry written by the planning pass from the list alone, at its chain, whatever
// the sink claims; the sink draws nothing for it (a raster equals the render of the list without it); the unit counts
// are the list's.
TEST_P(SinkConformance, PH3_EveryPlaceholderIsReportedAtItsChainAndNeverDrawn) {
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    auto probe = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *probe);
    std::vector<PlaceholderWant> want;
    size_t blocks = 0;
    const GSHSCENE_List * list = with_placeholders(s, caps, 1, &want, &blocks);
    std::vector<PlaceholderWant> ignored;
    const GSHSCENE_List * bare = with_placeholders(s, caps, 0, &ignored, &blocks);
    ASSERT_FALSE(want.empty());
    auto out = make_surface(kind);
    ReportRef report;
    Outcome o = run(f(), sink.sink, request_for(list, *out, report.report));
    EXPECT_EQ(o.result, GSHSCENE_OK) << "best effort draws everything else";
    auto got = placeholder_entries(report.report);
    EXPECT_TRUE(same_placeholders(got, want)) << got.size() << " entries for " << want.size() << " placeholders";
    for (const GSHSCENE_Report_Entry & e : entries(report.report)) {
      if (e.reason == GSHSCENE_REASON_PLACEHOLDER) {
        EXPECT_TRUE(e.entry_class == GSHSCENE_ENTRY_REFUSED || e.entry_class == GSHSCENE_ENTRY_APPROXIMATED);
        EXPECT_EQ(e.depth, 0.0);
      }
    }
    GSHSCENE_Report_Summary sum = summary(report.report);
    EXPECT_EQ(sum.units_total, gshscene_list_expansion(list)) << "a placeholder is a unit";
    EXPECT_EQ(sum.units_done, sum.units_total);
    EXPECT_EQ(sum.result, GSHSCENE_OK);
    // The report of the list without them has no placeholder entry, and (a raster) the same pixels.
    auto out2 = make_surface(kind);
    ReportRef report2;
    EXPECT_EQ(run(f(), sink.sink, request_for(bare, *out2, report2.report)).result, GSHSCENE_OK);
    EXPECT_TRUE(placeholder_entries(report2.report).empty());
    if (kind == GSHSCENE_TARGET_RASTER) {
      EXPECT_EQ(out->snapshot(), out2->snapshot()) << "PH6: a placeholder draws nothing";
    }
    EXPECT_EQ(gshscene_list_expansion(list), gshscene_list_expansion(bare)) << "an item stands where each placeholder does";
  }
}

// PH5: a refused placeholder is ERR_REFUSED before the sink is called, with the target untouched; an approximated one
// alone never fails a render, strict or not.
TEST_P(SinkConformance, PH5_StrictFailsOnARefusedPlaceholderBeforeDrawingAndNeverOnAnApproximatedOne) {
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    GSHSCENE_Paint red = solid(1, 0, 0);
    const unsigned colr = GSHSCENE_PLACEHOLDER_SOURCE_COLR;
    for (int refused = 0; refused < 2; refused++) {
      GSHSCENE_List * l = s.open();
      gshscene_list_fill(l, s.sq(2, 2, 8), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
      ASSERT_EQ(gshscene_list_placeholder(l, colr, GSHSCENE_PLACEHOLDER_COLR_UNBOUNDED, refused ? 0 : 1, nullptr, nullptr, 0, 0.0),
          GSHSCENE_OK);
      ASSERT_EQ(gshscene_list_close(l), GSHSCENE_OK);
      auto strict = make_surface(kind);
      uint64_t before = strict->snapshot();
      ReportRef report;
      GSHSCENE_Render_Request req = request_for(l, *strict, report.report);
      req.flags = GSHSCENE_RENDER_STRICT;
      Outcome o = run(f(), sink.sink, req);
      GSHSCENE_Report_Summary sum = summary(report.report);
      if (refused) {
        EXPECT_EQ(o.result, GSHSCENE_ERR_REFUSED);
        EXPECT_EQ(strict->snapshot(), before) << "strict touched the target";
        EXPECT_EQ(sum.units_processed, 0u) << "before the sink is called";
        EXPECT_EQ(sum.by_class[GSHSCENE_ENTRY_REFUSED], 1u);
      } else {
        EXPECT_EQ(o.result, GSHSCENE_OK);
        EXPECT_EQ(sum.by_class[GSHSCENE_ENTRY_APPROXIMATED], 1u);
        EXPECT_EQ(sum.by_class[GSHSCENE_ENTRY_REFUSED], 0u);
      }
      // Best effort says the same entry and returns OK.
      auto best = make_surface(kind);
      ReportRef best_report;
      EXPECT_EQ(run(f(), sink.sink, request_for(l, *best, best_report.report)).result, GSHSCENE_OK);
      auto e = placeholder_entries(best_report.report);
      ASSERT_EQ(e.size(), 1u);
      EXPECT_EQ(e[0].entry_class, refused ? GSHSCENE_ENTRY_REFUSED : GSHSCENE_ENTRY_APPROXIMATED);
      EXPECT_EQ(e[0].chain, (std::vector<size_t>{1}));
      EXPECT_EQ(e[0].second, pair_of(colr, GSHSCENE_PLACEHOLDER_COLR_UNBOUNDED));
    }
  }
}

// PH6: a placeholder outside the damage rectangle is reported exactly as one inside it is.
TEST_P(SinkConformance, PH6_DamageDoesNotChangeWhetherAPlaceholderIsReported) {
  bool any = false;
  for (uint32_t kind : f()->kinds) {
    if (kind != GSHSCENE_TARGET_RASTER) {
      continue;
    }
    any = true;
    SinkRef sink(make());
    Scene s;
    auto probe = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *probe);
    std::vector<PlaceholderWant> want;
    size_t blocks = 0;
    const GSHSCENE_List * list = with_placeholders(s, caps, 1, &want, &blocks);
    auto whole = make_raster();
    ReportRef whole_report;
    ASSERT_EQ(run(f(), sink.sink, request_for(list, *whole, whole_report.report)).result, GSHSCENE_OK);
    for (const GSHSCENE_Rect damage : {GSHSCENE_Rect{0, 0, 1, 1}, GSHSCENE_Rect{50, 50, 64, 64}, GSHSCENE_Rect{3, 3, 40, 40}}) {
      auto part = make_raster();
      part->target.damage = &damage;
      ReportRef part_report;
      ASSERT_EQ(run(f(), sink.sink, request_for(list, *part, part_report.report)).result, GSHSCENE_OK);
      EXPECT_TRUE(same_placeholders(placeholder_entries(part_report.report), want));
      EXPECT_EQ(entries_of(part_report.report).rows, entries_of(whole_report.report).rows)
          << "the damage render's entries equal the whole render's";
    }
  }
  if (!any) {
    GTEST_SKIP() << "no pixel target: damage is a pixel-kind field (S4)";
  }
}

// PH5, S5: the entry cap and the counters apply to a placeholder as to any entry.
TEST_P(SinkConformance, PH5_TheReportCapKeepsTheFirstPlaceholdersAndCountsTheRest) {
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    GSHSCENE_List * l = s.open();
    for (int i = 0; i < 5; i++) {
      ASSERT_EQ(gshscene_list_placeholder(l, GSHSCENE_PLACEHOLDER_SOURCE_COLR, (uint16_t)(1 + i % 3), 0, nullptr, nullptr, 0, 0.0),
          GSHSCENE_OK);
    }
    ASSERT_EQ(gshscene_list_close(l), GSHSCENE_OK);
    GSHSCENE_Limits limits{};
    limits.max_report_entries = 2;
    ReportRef report(nullptr, &limits);
    auto out = make_surface(kind);
    Outcome o = run(f(), sink.sink, request_for(l, *out, report.report));
    EXPECT_EQ(o.result, GSHSCENE_ERR_LIMIT) << "a render that would have returned OK past the cap says so";
    GSHSCENE_Report_Summary sum = summary(report.report);
    EXPECT_EQ(sum.counted, 5u);
    EXPECT_EQ(sum.by_class[GSHSCENE_ENTRY_REFUSED], 5u);
    EXPECT_NE(sum.overflowed, 0);
    auto got = placeholder_entries(report.report);
    ASSERT_EQ(got.size(), 2u);
    EXPECT_EQ(got[0].chain, (std::vector<size_t>{0}));
    EXPECT_EQ(got[1].chain, (std::vector<size_t>{1}));
  }
}

// S21, IP15: an image fill is drawn, approximated or refused as the sink's own caps say, never drawn wrong.  The suite builds
// fills that need each thing a sink may lack (an edge mode, a sample format, a filter, a filter space) and reads what the
// caps of this sink say each must come to: a missing edge mode or format refuses, naming what is missing in `second`; a
// missing filter (the one the map calls for) or a stated filter space the sink does not honor approximates.  Strict fails
// before drawing exactly where there is a refusal.  A fill whose chain has a singular map is noticed where drawn, and refused
// where the sink does not draw images.
TEST_P(SinkConformance, S21_EachImageFillIsDrawnApproximatedOrRefusedAsTheCapsSay) {
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    auto probe = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *probe);
    auto make_image = [&](uint32_t layout, bool floating, bool stencil) {
      GIMG_Pixel_Format format{};
      format.channel_model = layout == 1 ? GIMG_CHANNEL_GRAY : layout == 3 ? GIMG_CHANNEL_RGB : GIMG_CHANNEL_RGBA;
      format.channel_type = floating ? GIMG_CHANNEL_FLOAT : GIMG_CHANNEL_UNORM;
      format.layout = GIMG_LAYOUT_INTERLEAVED;
      format.channel_count = (uint8_t)layout;
      for (uint32_t c = 0; c < layout; c++) {
        format.bits_per_channel[c] = floating ? 32 : 8;
      }
      format.alignment = 1;
      format.alpha_form = (uint8_t)(layout == 4 ? GIMG_ALPHA_STRAIGHT : GIMG_ALPHA_NONE);
      GIMG_Raster * raster = nullptr;
      EXPECT_EQ(gimg_raster_create(7, 7, &format, GIMG_RASTER_OWNED, nullptr, 0, &raster), GIMG_OK);
      unsigned char * px = (unsigned char *)gimg_raster_pixels(raster);
      size_t bytes = 7u * 7u * layout * (floating ? 4u : 1u);
      for (size_t i = 0; i < bytes; i++) {
        px[i] = floating ? (unsigned char)(i % 4 == 3 ? 0x3E : (i * 31u) & 0xFF) : (unsigned char)((i * 37u) & 0xFF);
      }
      if (floating) {
        float * f32 = (float *)px;
        for (size_t i = 0; i < bytes / 4; i++) {
          f32[i] = (float)(i % 5) / 4.0f;
        }
      }
      GSHSCENE_Image_Params params{};
      params.flags = stencil ? GSHSCENE_IMAGE_ALPHA_ONLY : 0;
      const GSHSCENE_Resource * image = nullptr;
      EXPECT_EQ(gshscene_store_intern_image(s.store, raster, &params, &image), GSHSCENE_OK);
      gimg_raster_destroy(raster);
      s.held.push_back(image);
      return image;
    };
    const GSHSCENE_Resource * color = make_image(4, false, false);
    const GSHSCENE_Resource * rgb_float = make_image(3, true, false);
    const GSHSCENE_Resource * stencil = make_image(1, false, true);
    GSHSCENE_Color_Space linear{};
    linear.primaries = GCOL_PRIMARIES_SRGB;
    linear.transfer = GCOL_TRANSFER_LINEAR;
    struct Case {
      const char * name;
      const GSHSCENE_Resource * image;
      uint32_t ex, ey, magnify, minify;
      GSHSCENE_Color_Space space;
      double scale;
    };
    const Case cases[] = {
        {"pad, linear", color, GSHSCENE_IMAGE_EXTEND_PAD, GSHSCENE_IMAGE_EXTEND_PAD, GSHSCENE_IMAGE_FILTER_LINEAR, GSHSCENE_IMAGE_FILTER_LINEAR, {}, 1.0},
        {"reflect, nearest", color, GSHSCENE_IMAGE_EXTEND_REFLECT, GSHSCENE_IMAGE_EXTEND_PAD, GSHSCENE_IMAGE_FILTER_NEAREST, GSHSCENE_IMAGE_FILTER_NEAREST, {}, 1.0},
        {"cubic magnified", color, GSHSCENE_IMAGE_EXTEND_PAD, GSHSCENE_IMAGE_EXTEND_PAD, GSHSCENE_IMAGE_FILTER_CUBIC, GSHSCENE_IMAGE_FILTER_AREA, {}, 3.0},
        {"area minified", color, GSHSCENE_IMAGE_EXTEND_REPEAT, GSHSCENE_IMAGE_EXTEND_PAD, GSHSCENE_IMAGE_FILTER_CUBIC, GSHSCENE_IMAGE_FILTER_AREA, {}, 1.0},
        {"a stated filter space", color, GSHSCENE_IMAGE_EXTEND_PAD, GSHSCENE_IMAGE_EXTEND_PAD, GSHSCENE_IMAGE_FILTER_LINEAR, GSHSCENE_IMAGE_FILTER_LINEAR, linear, 1.0},
        {"float rgb, none", rgb_float, GSHSCENE_IMAGE_EXTEND_NONE, GSHSCENE_IMAGE_EXTEND_NONE, GSHSCENE_IMAGE_FILTER_LINEAR, GSHSCENE_IMAGE_FILTER_LINEAR, {}, 1.0},
        {"a stencil", stencil, GSHSCENE_IMAGE_EXTEND_REPEAT, GSHSCENE_IMAGE_EXTEND_REFLECT, GSHSCENE_IMAGE_FILTER_NEAREST, GSHSCENE_IMAGE_FILTER_AREA, {}, 1.0},
    };
    GSHSCENE_Paint tint = solid(0, 0, 1);
    GSHSCENE_List * list = s.open();
    size_t count = 0;
    for (const Case & c : cases) {
      GSHSCENE_Image_Paint ip;
      gshscene_image_paint_init(&ip);
      ip.image = c.image;
      ip.extend_x = c.ex;
      ip.extend_y = c.ey;
      ip.magnify = c.magnify;
      ip.minify = c.minify;
      ip.filter_space = c.space;
      GSHGEOM_Map map;
      gshgeom_map_scale(2, c.scale, c.scale, 1.0, &ip.map);
      (void)map;
      GSHSCENE_Image_Info info;
      gshscene_resource_image(c.image, &info);
      ip.tint = info.alpha_only ? &tint : nullptr;
      const GSHSCENE_Resource * paint = nullptr;
      ASSERT_EQ(gshscene_store_intern_image_paint(s.store, &ip, &paint), GSHSCENE_OK) << c.name;
      s.held.push_back(paint);
      GSHSCENE_Paint p = solid(0, 0, 0, 1);
      p.kind = GSHSCENE_PAINT_IMAGE;
      p.resource = paint;
      ASSERT_EQ(gshscene_list_fill(list, s.sq(2.0 + 8.0 * (double)count, 4, 6), nullptr, GSHGEOM_FILL_NONZERO, &p, 0, 0.0),
          GSHSCENE_OK) << c.name;
      count++;
    }
    ASSERT_EQ(gshscene_list_close(list), GSHSCENE_OK);
    ReportRef report;
    auto surface = make_surface(kind);
    EXPECT_EQ(run(f(), sink.sink, request_for(list, *surface, report.report)).result, GSHSCENE_OK);
    size_t refusals = 0;
    std::vector<GSHSCENE_Report_Entry> seen = entries(report.report);
    for (size_t i = 0; i < count; i++) {
      const Case & c = cases[i];
      const GSHSCENE_Item * item = nullptr;
      ASSERT_EQ(gshscene_list_item(list, i, &item), GSHSCENE_OK);
      uint32_t required = gshscene_image_required(item);
      uint32_t have = (caps.image_extends & 0xFu) | (caps.image_formats << GSHSCENE_IMAGE_REQUIRED_FORMAT_SHIFT);
      uint32_t missing = required & ~have;
      uint32_t used = c.scale > 1.0 ? c.magnify : c.minify;
      bool refused = missing != 0;
      bool filter_missing = !refused && !(caps.image_filters & (1u << used));
      bool space_missing = !refused && !filter_missing && c.space.primaries != 0 && !(caps.flags & GSHSCENE_CAP_IMAGE_FILTER_SPACES);
      std::vector<GSHSCENE_Report_Entry> mine;
      for (const GSHSCENE_Report_Entry & e : seen) {
        ASSERT_GE(e.chain_count, 1u);
        if (e.chain[0] == i) {
          mine.push_back(e);
        }
      }
      if (refused) {
        refusals++;
        ASSERT_EQ(mine.size(), 1u) << c.name;
        EXPECT_EQ(mine[0].entry_class, GSHSCENE_ENTRY_REFUSED) << c.name;
        EXPECT_EQ(mine[0].reason, GSHSCENE_REASON_IMAGE) << c.name;
        EXPECT_EQ(mine[0].second, (size_t)missing) << c.name << ": the missing features are named";
      } else if (filter_missing || space_missing) {
        ASSERT_EQ(mine.size(), 1u) << c.name;
        EXPECT_EQ(mine[0].entry_class, GSHSCENE_ENTRY_APPROXIMATED) << c.name;
        EXPECT_EQ(mine[0].reason, filter_missing ? GSHSCENE_REASON_IMAGE_FILTER : GSHSCENE_REASON_IMAGE_FILTER_SPACE) << c.name;
      } else {
        EXPECT_TRUE(mine.empty()) << c.name << ": drawn as the paint says, with nothing to report";
      }
    }
    // Strict fails before drawing exactly where there is a refusal, and an approximation never fails it.
    auto strict_surface = make_surface(kind);
    uint64_t before = strict_surface->snapshot();
    ReportRef strict;
    GSHSCENE_Render_Request req = request_for(list, *strict_surface, strict.report);
    req.flags = GSHSCENE_RENDER_STRICT;
    EXPECT_EQ(run(f(), sink.sink, req).result, refusals ? GSHSCENE_ERR_REFUSED : GSHSCENE_OK);
    if (refusals) {
      EXPECT_EQ(strict_surface->snapshot(), before) << "strict touched the target";
    }
    // What draws nothing: a fill whose paint's map is singular is noticed where images are drawn, refused where they are not.
    GSHSCENE_Image_Paint flat;
    gshscene_image_paint_init(&flat);
    flat.image = color;
    const double zero[4] = {1, 0, 0, 0};
    const double t0[2] = {0, 0};
    ASSERT_EQ(gshgeom_map_from_matrix(2, zero, t0, &flat.map), GSHGEOM_OK);
    const GSHSCENE_Resource * flat_paint = nullptr;
    ASSERT_EQ(gshscene_store_intern_image_paint(s.store, &flat, &flat_paint), GSHSCENE_OK);
    s.held.push_back(flat_paint);
    GSHSCENE_Paint fp = solid(0, 0, 0, 1);
    fp.kind = GSHSCENE_PAINT_IMAGE;
    fp.resource = flat_paint;
    GSHSCENE_List * l = s.open();
    ASSERT_EQ(gshscene_list_fill(l, s.sq(2, 2, 10), nullptr, GSHGEOM_FILL_NONZERO, &fp, 0, 0.0), GSHSCENE_OK);
    ASSERT_EQ(gshscene_list_close(l), GSHSCENE_OK);
    bool draws_images = (caps.image_extends & (1u << GSHSCENE_IMAGE_EXTEND_PAD)) &&
        (caps.image_formats & GSHSCENE_IMAGE_FORMAT_UNORM8) && (caps.image_formats & GSHSCENE_IMAGE_FORMAT_RGBA);
    auto out = make_surface(kind);
    ReportRef r;
    GSHSCENE_Render_Request rq = request_for(l, *out, r.report);
    rq.flags = draws_images ? GSHSCENE_RENDER_STRICT : 0;
    EXPECT_EQ(run(f(), sink.sink, rq).result, GSHSCENE_OK) << "a notice never fails strict";
    auto said = of_class(r.report, draws_images ? GSHSCENE_ENTRY_NOTICE : GSHSCENE_ENTRY_REFUSED);
    ASSERT_EQ(said.size(), 1u);
    EXPECT_EQ(said[0].reason, draws_images ? GSHSCENE_REASON_MAP_NOT_INVERTIBLE : GSHSCENE_REASON_IMAGE);
  }
}


/* --- S22: patterns (pattern.h, PT13) ------------------------------------------------------------- */

namespace sinkconf {

/** A pattern over @p tile with the defaults, @p mutate applied to the content first; held by @p s. */
template <typename Mutate>
inline const GSHSCENE_Resource * make_pattern(Scene & s, const GSHSCENE_Resource * tile, Mutate mutate) {
  GSHSCENE_Pattern p;
  gshscene_pattern_init(&p);
  p.tile = tile;
  p.w = 4.0;
  p.h = 4.0;
  p.x_step = 4.0;
  p.y_step = 4.0;
  mutate(p);
  const GSHSCENE_Resource * r = nullptr;
  EXPECT_EQ(gshscene_store_intern_pattern(s.store, &p, &r), GSHSCENE_OK);
  s.held.push_back(r);
  return r;
}

inline const GSHSCENE_Resource * make_pattern(Scene & s, const GSHSCENE_Resource * tile) {
  return make_pattern(s, tile, [](GSHSCENE_Pattern &) {});
}

/** A tile of one fill. */
inline const GSHSCENE_Resource * plain_tile(Scene & s) {
  GSHSCENE_Paint red = solid(1, 0, 0);
  GSHSCENE_List * l = s.open();
  EXPECT_EQ(gshscene_list_fill(l, s.sq(0, 0, 4), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0), GSHSCENE_OK);
  return picture_of(s, l);
}

/** A list of three fills: items 0 and 2 plain, item 1 painted with @p pattern. */
inline GSHSCENE_List * patterned_list(Scene & s, const GSHSCENE_Resource * pattern) {
  GSHSCENE_Paint red = solid(1, 0, 0);
  GSHSCENE_Paint p = solid(0, 0, 0, 1);
  p.kind = GSHSCENE_PAINT_PATTERN;
  p.resource = pattern;
  GSHSCENE_List * l = s.open();
  EXPECT_EQ(gshscene_list_fill(l, s.sq(1, 1, 6), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_fill(l, s.sq(10, 10, 30), nullptr, GSHGEOM_FILL_NONZERO, &p, 0, 0.0), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_fill(l, s.sq(40, 1, 6), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_close(l), GSHSCENE_OK);
  return l;
}

/** One entry of a report with its chain. */
struct ChainEntry {
  GSHSCENE_Entry_Class entry_class;
  GSHSCENE_Reason reason;
  std::vector<size_t> chain;
};

inline std::vector<ChainEntry> chain_entries(const GSHSCENE_Report * report) {
  std::vector<ChainEntry> out;
  for (const auto & e : entries(report)) {
    out.push_back({e.entry_class, e.reason, std::vector<size_t>(e.chain, e.chain + e.chain_count)});
  }
  return out;
}

}  // namespace sinkconf

// S22: a unit painted with a pattern is drawn by a sink that says so and refused, `PATTERN`, by one that does not: with its
// own chain alone, the tile never entered, strict failing before the target is touched, and every other unit drawn.
TEST_P(SinkConformance, S22_AUnitPaintedWithAPatternIsDrawnOrRefusedAsTheFlagSays) {
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    auto probe = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *probe);
    GSHSCENE_List * l = patterned_list(s, make_pattern(s, plain_tile(s)));
    auto out = make_surface(kind);
    ReportRef r;
    Outcome o = run(f(), sink.sink, request_for(l, *out, r.report));
    EXPECT_EQ(o.result, GSHSCENE_OK);
    auto got = chain_entries(r.report);
    bool draws = (caps.flags & GSHSCENE_CAP_PATTERN) != 0;
    if (draws) {
      for (const auto & e : got) {
        EXPECT_NE(e.reason, GSHSCENE_REASON_PATTERN) << "a sink with the flag draws a whole pattern";
      }
    } else {
      ASSERT_EQ(got.size(), 1u);
      EXPECT_EQ(got[0].entry_class, GSHSCENE_ENTRY_REFUSED);
      EXPECT_EQ(got[0].reason, GSHSCENE_REASON_PATTERN);
      EXPECT_EQ(got[0].chain, std::vector<size_t>{1}) << "the unit itself: the tile is not entered";
    }
    EXPECT_EQ(o.status.units_total, gshscene_list_expansion(l)) << "the tile's units are not units of the render";
    auto strict = make_surface(kind);
    uint64_t before = strict->snapshot();
    ReportRef sr;
    GSHSCENE_Render_Request req = request_for(l, *strict, sr.report);
    req.flags = GSHSCENE_RENDER_STRICT;
    EXPECT_EQ(run(f(), sink.sink, req).result, draws ? GSHSCENE_OK : GSHSCENE_ERR_REFUSED);
    if (!draws) {
      EXPECT_EQ(strict->snapshot(), before) << "strict touched the target";
    }
  }
}

// S22, PT13: with the flag, a unit in the tile that the sink refuses is reported with the chain extended by its index in the tile,
// once however many copies there would be, and refuses the unit painted with the pattern as well; the entries sort the unit
// before its tile's.  A tile nested in a tile extends the chain once more.
TEST_P(SinkConformance, S22_AUnitRefusedInATileIsReportedWithItsChainAndRefusesThePattern) {
  int checked = 0;
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    auto probe = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *probe);
    if (!(caps.flags & GSHSCENE_CAP_PATTERN)) {
      continue;
    }
    // The tile: a fill, a placeholder no sink draws, and a fill.
    GSHSCENE_Paint red = solid(1, 0, 0);
    GSHSCENE_List * tl = s.open();
    EXPECT_EQ(gshscene_list_fill(tl, s.sq(0, 0, 4), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0), GSHSCENE_OK);  // 0
    refused_placeholder(tl);                                                                                       // 1
    EXPECT_EQ(gshscene_list_fill(tl, s.sq(1, 1, 2), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0), GSHSCENE_OK);  // 2
    const GSHSCENE_Resource * pattern = make_pattern(s, picture_of(s, tl));
    GSHSCENE_List * l = patterned_list(s, pattern);
    auto out = make_surface(kind);
    ReportRef r;
    EXPECT_EQ(run(f(), sink.sink, request_for(l, *out, r.report)).result, GSHSCENE_OK);
    auto got = chain_entries(r.report);
    ASSERT_EQ(got.size(), 2u);
    EXPECT_EQ(got[0].chain, std::vector<size_t>({1})) << "the unit before its tile's units";
    EXPECT_EQ(got[0].entry_class, GSHSCENE_ENTRY_REFUSED);
    EXPECT_EQ(got[0].reason, GSHSCENE_REASON_PATTERN);
    EXPECT_EQ(got[1].chain, std::vector<size_t>({1, 1}));
    EXPECT_EQ(got[1].entry_class, GSHSCENE_ENTRY_REFUSED);
    EXPECT_EQ(got[1].reason, GSHSCENE_REASON_PLACEHOLDER);
    auto strict = make_surface(kind);
    uint64_t before = strict->snapshot();
    ReportRef sr;
    GSHSCENE_Render_Request req = request_for(l, *strict, sr.report);
    req.flags = GSHSCENE_RENDER_STRICT;
    EXPECT_EQ(run(f(), sink.sink, req).result, GSHSCENE_ERR_REFUSED);
    EXPECT_EQ(strict->snapshot(), before) << "strict touched the target";
    // A pattern in the tile of a pattern: the inner refusal has a chain of one more element, and both patterns are refused.
    GSHSCENE_Paint inner_paint = solid(0, 0, 0, 1);
    inner_paint.kind = GSHSCENE_PAINT_PATTERN;
    inner_paint.resource = pattern;
    GSHSCENE_List * outer_tile = s.open();
    EXPECT_EQ(gshscene_list_fill(outer_tile, s.sq(0, 0, 4), nullptr, GSHGEOM_FILL_NONZERO, &inner_paint, 0, 0.0), GSHSCENE_OK);
    GSHSCENE_List * nested = patterned_list(s, make_pattern(s, picture_of(s, outer_tile)));
    auto out2 = make_surface(kind);
    ReportRef r2;
    EXPECT_EQ(run(f(), sink.sink, request_for(nested, *out2, r2.report)).result, GSHSCENE_OK);
    std::vector<std::vector<size_t>> refused;
    for (const auto & e : chain_entries(r2.report)) {
      if (e.entry_class == GSHSCENE_ENTRY_REFUSED) {
        refused.push_back(e.chain);
      }
    }
    const std::vector<std::vector<size_t>> want = {{1}, {1, 0}, {1, 0, 1}};
    EXPECT_EQ(refused, want);
    checked++;
  }
  if (checked == 0) {
    GTEST_SKIP() << "the sink draws no pattern";
  }
}

// S22, PT13: the caps a tile's unit needs decide the pattern: a knockout group in the tile for a sink without the cap is
// reported at its chain, and the pattern is refused; a sink with the cap draws both.
TEST_P(SinkConformance, S22_ATilesKnockoutGroupIsRefusedExactlyWhereTheSinkLacksTheCap) {
  int checked = 0;
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    auto probe = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *probe);
    if (!(caps.flags & GSHSCENE_CAP_PATTERN) || !(caps.item_kinds & (1u << GSHSCENE_ITEM_GROUP_PUSH)) ||
        !(caps.composites & 1u)) {
      continue;
    }
    GSHSCENE_Paint red = solid(1, 0, 0);
    GSHSCENE_Group g{};
    g.opacity = 1.0;
    g.knockout = 1;
    GSHSCENE_List * tl = s.open();
    EXPECT_EQ(gshscene_list_fill(tl, s.sq(0, 0, 4), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0), GSHSCENE_OK);  // 0
    EXPECT_EQ(gshscene_list_group_push(tl, &g, 0, 0.0), GSHSCENE_OK);                                              // 1
    EXPECT_EQ(gshscene_list_fill(tl, s.sq(1, 1, 2), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0), GSHSCENE_OK);  // 2
    EXPECT_EQ(gshscene_list_group_pop(tl), GSHSCENE_OK);                                                           // 3
    GSHSCENE_List * l = patterned_list(s, make_pattern(s, picture_of(s, tl)));
    auto out = make_surface(kind);
    ReportRef r;
    EXPECT_EQ(run(f(), sink.sink, request_for(l, *out, r.report)).result, GSHSCENE_OK);
    auto got = chain_entries(r.report);
    if (caps.flags & GSHSCENE_CAP_GROUP_KNOCKOUT) {
      EXPECT_TRUE(got.empty());
    } else {
      ASSERT_EQ(got.size(), 2u);
      EXPECT_EQ(got[0].chain, std::vector<size_t>({1}));
      EXPECT_EQ(got[0].reason, GSHSCENE_REASON_PATTERN);
      EXPECT_EQ(got[1].chain, std::vector<size_t>({1, 1}));
      EXPECT_EQ(got[1].reason, GSHSCENE_REASON_GROUP_KNOCKOUT);
    }
    checked++;
  }
  if (checked == 0) {
    GTEST_SKIP() << "the sink draws no pattern or no group";
  }
}

// S22, PT10: a pattern that draws nothing (a size or a step of 0, or a map of the chain that is not invertible) is noticed where
// patterns are drawn, one entry a unit, which never fails strict, and refused where they are not; an empty tile is no notice.
TEST_P(SinkConformance, S22_APatternThatDrawsNothingIsNoticedWhereItIsDrawnAndRefusedWhereItIsNot) {
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    auto probe = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *probe);
    bool draws = (caps.flags & GSHSCENE_CAP_PATTERN) != 0;
    const GSHSCENE_Resource * tile = plain_tile(s);
    struct Case {
      const char * name;
      GSHSCENE_Reason reason;
      const GSHSCENE_Resource * pattern;
    };
    const double zero[4] = {1, 0, 0, 0};
    const double t0[2] = {0, 0};
    const Case cases[] = {
        {"a zero width", GSHSCENE_REASON_PATTERN_DEGENERATE, make_pattern(s, tile, [](GSHSCENE_Pattern & p) { p.w = 0.0; })},
        {"a zero height", GSHSCENE_REASON_PATTERN_DEGENERATE, make_pattern(s, tile, [](GSHSCENE_Pattern & p) { p.h = 0.0; })},
        {"a zero x step", GSHSCENE_REASON_PATTERN_DEGENERATE, make_pattern(s, tile, [](GSHSCENE_Pattern & p) { p.x_step = 0.0; })},
        {"a zero y step", GSHSCENE_REASON_PATTERN_DEGENERATE, make_pattern(s, tile, [](GSHSCENE_Pattern & p) { p.y_step = 0.0; })},
        {"a singular map", GSHSCENE_REASON_MAP_NOT_INVERTIBLE, make_pattern(s, tile, [&](GSHSCENE_Pattern & p) {
           EXPECT_EQ(gshgeom_map_from_matrix(2, zero, t0, &p.map), GSHGEOM_OK);
         })},
    };
    for (const Case & c : cases) {
      GSHSCENE_List * l = patterned_list(s, c.pattern);
      auto out = make_surface(kind);
      ReportRef r;
      GSHSCENE_Render_Request req = request_for(l, *out, r.report);
      req.flags = draws ? GSHSCENE_RENDER_STRICT : 0;
      EXPECT_EQ(run(f(), sink.sink, req).result, GSHSCENE_OK) << c.name << ": a notice never fails strict";
      auto got = chain_entries(r.report);
      ASSERT_EQ(got.size(), 1u) << c.name;
      EXPECT_EQ(got[0].chain, std::vector<size_t>{1}) << c.name;
      EXPECT_EQ(got[0].entry_class, draws ? GSHSCENE_ENTRY_NOTICE : GSHSCENE_ENTRY_REFUSED) << c.name;
      EXPECT_EQ(got[0].reason, draws ? c.reason : GSHSCENE_REASON_PATTERN) << c.name;
    }
    GSHSCENE_List * empty_list = s.open();
    const GSHSCENE_Resource * empty_tile = picture_of(s, empty_list);
    GSHSCENE_List * l = patterned_list(s, make_pattern(s, empty_tile));
    auto out = make_surface(kind);
    ReportRef r;
    EXPECT_EQ(run(f(), sink.sink, request_for(l, *out, r.report)).result, GSHSCENE_OK);
    auto got = chain_entries(r.report);
    if (draws) {
      EXPECT_TRUE(got.empty());
    } else {
      ASSERT_EQ(got.size(), 1u);
      EXPECT_EQ(got[0].reason, GSHSCENE_REASON_PATTERN);
    }
  }
}

// S22, PT8, N14: a palette paint in a tile resolves against the list that draws the pattern: where the palette in force lacks the
// entry, the unit in the tile is refused at its chain (`PALETTE_ENTRY`) and so is the pattern.
TEST_P(SinkConformance, S22_APaletteEntryTheDrawingListLacksRefusesTheTilesUnitAndThePattern) {
  int checked = 0;
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    auto probe = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *probe);
    if (!(caps.flags & GSHSCENE_CAP_PATTERN)) {
      continue;
    }
    GSHSCENE_Paint entry = solid(0, 0, 0, 1);
    entry.kind = GSHSCENE_PAINT_PALETTE;
    entry.entry = 1;
    GSHSCENE_List * tl = s.open();
    EXPECT_EQ(gshscene_list_fill(tl, s.sq(0, 0, 4), nullptr, GSHGEOM_FILL_NONZERO, &entry, 0, 0.0), GSHSCENE_OK);
    const GSHSCENE_Resource * pattern = make_pattern(s, picture_of(s, tl));
    GSHSCENE_Color colors[2] = {{{1, 0, 0, 1}, {}}, {{0, 1, 0, 1}, {}}};
    const GSHSCENE_Resource * two = nullptr;
    ASSERT_EQ(gshscene_store_intern_palette(s.store, 2, colors, &two), GSHSCENE_OK);
    s.held.push_back(two);
    const GSHSCENE_Resource * one = nullptr;
    ASSERT_EQ(gshscene_store_intern_palette(s.store, 1, colors, &one), GSHSCENE_OK);
    s.held.push_back(one);
    for (const GSHSCENE_Resource * palette : {two, one}) {
      GSHSCENE_Paint p = solid(0, 0, 0, 1);
      p.kind = GSHSCENE_PAINT_PATTERN;
      p.resource = pattern;
      GSHSCENE_List * l = s.open();
      EXPECT_EQ(gshscene_list_set_palette(l, palette), GSHSCENE_OK);
      EXPECT_EQ(gshscene_list_fill(l, s.sq(10, 10, 30), nullptr, GSHGEOM_FILL_NONZERO, &p, 0, 0.0), GSHSCENE_OK);
      EXPECT_EQ(gshscene_list_close(l), GSHSCENE_OK);
      auto out = make_surface(kind);
      ReportRef r;
      EXPECT_EQ(run(f(), sink.sink, request_for(l, *out, r.report)).result, GSHSCENE_OK);
      auto got = chain_entries(r.report);
      if (palette == two) {
        EXPECT_TRUE(got.empty());
      } else {
        ASSERT_EQ(got.size(), 2u);
        EXPECT_EQ(got[0].chain, std::vector<size_t>({0}));
        EXPECT_EQ(got[0].reason, GSHSCENE_REASON_PATTERN);
        EXPECT_EQ(got[1].chain, std::vector<size_t>({0, 0}));
        EXPECT_EQ(got[1].reason, GSHSCENE_REASON_PALETTE_ENTRY);
      }
    }
    checked++;
  }
  if (checked == 0) {
    GTEST_SKIP() << "the sink draws no pattern";
  }
}


// S22: the tile is entered only for a pattern the sink draws: where the flag is missing the unit is refused alone, however many
// units in its tile would be refused too; and a unit refused for its tint's palette entry is refused for that alone.
TEST_P(SinkConformance, S22_TheTileIsEnteredOnlyForAPatternTheSinkDrawsAndTheFirstRefusalWins) {
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    auto probe = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *probe);
    GSHSCENE_Paint red = solid(1, 0, 0);
    GSHSCENE_List * tl = s.open();
    EXPECT_EQ(gshscene_list_fill(tl, s.sq(0, 0, 4), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0), GSHSCENE_OK);
    refused_placeholder(tl);
    const GSHSCENE_Resource * tile = picture_of(s, tl);
    bool draws = (caps.flags & GSHSCENE_CAP_PATTERN) != 0;
    // (1) A tile with a refused unit: one entry without the flag, the unit's and the pattern's with it.
    GSHSCENE_List * l = patterned_list(s, make_pattern(s, tile));
    auto out = make_surface(kind);
    ReportRef r;
    EXPECT_EQ(run(f(), sink.sink, request_for(l, *out, r.report)).result, GSHSCENE_OK);
    EXPECT_EQ(chain_entries(r.report).size(), draws ? 2u : 1u);
    if (!draws) {
      continue;
    }
    // (2) A palette tint the list lacks refuses the unit for the entry, and the tile is not entered.
    const GSHSCENE_Resource * tinted = make_pattern(s, tile, [](GSHSCENE_Pattern & p) {
      p.has_tint = 1;
      p.tint.kind = GSHSCENE_PAINT_PALETTE;
      p.tint.rgba[3] = 1.0;
      p.tint.entry = 3;
    });
    GSHSCENE_List * l2 = patterned_list(s, tinted);
    auto out2 = make_surface(kind);
    ReportRef r2;
    EXPECT_EQ(run(f(), sink.sink, request_for(l2, *out2, r2.report)).result, GSHSCENE_OK);
    auto got = chain_entries(r2.report);
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0].chain, std::vector<size_t>{1});
    EXPECT_EQ(got[0].reason, GSHSCENE_REASON_PALETTE_ENTRY);
    // (3) A pattern that draws nothing and whose tile is refused: the refusals only, no notice.
    GSHSCENE_List * l3 = patterned_list(s, make_pattern(s, tile, [](GSHSCENE_Pattern & p) { p.w = 0.0; }));
    auto out3 = make_surface(kind);
    ReportRef r3;
    EXPECT_EQ(run(f(), sink.sink, request_for(l3, *out3, r3.report)).result, GSHSCENE_OK);
    got = chain_entries(r3.report);
    ASSERT_EQ(got.size(), 2u);
    for (const auto & e : got) {
      EXPECT_EQ(e.entry_class, GSHSCENE_ENTRY_REFUSED);
    }
  }
}

// S22, PT11: the ties of a tile's list are reported once, with the chain of the unit painted with the pattern and the tie's first
// item; and the maps of the chain, the pattern's among them, reach a unit in the tile: a gradient fill in the tile of a pattern
// whose map is not invertible is noticed at its chain, as is the pattern's own unit.
TEST_P(SinkConformance, S22_ATilesTiesAndNoticesAreReportedAtTheirChains) {
  int checked = 0;
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    auto probe = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *probe);
    if (!(caps.flags & GSHSCENE_CAP_PATTERN) || !(caps.item_kinds & (1u << GSHSCENE_ITEM_GROUP_PUSH)) || !(caps.composites & 1u)) {
      continue;
    }
    GSHSCENE_Paint red = solid(1, 0, 0);
    GSHSCENE_Group g{};
    g.opacity = 1.0;
    g.ordering = GSHSCENE_ORDER_DEPTH;
    GSHSCENE_List * tl = s.open();
    EXPECT_EQ(gshscene_list_group_push(tl, &g, 0, 0.0), GSHSCENE_OK);                                             // 0
    EXPECT_EQ(gshscene_list_fill(tl, s.sq(0, 0, 4), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 1.0), GSHSCENE_OK);  // 1
    EXPECT_EQ(gshscene_list_fill(tl, s.sq(1, 1, 2), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 1.0), GSHSCENE_OK);  // 2
    EXPECT_EQ(gshscene_list_group_pop(tl), GSHSCENE_OK);                                                           // 3
    GSHSCENE_List * l = patterned_list(s, make_pattern(s, picture_of(s, tl)));
    auto out = make_surface(kind);
    ReportRef r;
    EXPECT_EQ(run(f(), sink.sink, request_for(l, *out, r.report)).result, GSHSCENE_OK);
    auto got = chain_entries(r.report);
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0].entry_class, GSHSCENE_ENTRY_RESOLVED_AMBIGUITY);
    EXPECT_EQ(got[0].chain, std::vector<size_t>({1, 1})) << "the unit painted with the pattern, then the tie's first item";
    // A gradient fill in the tile of a pattern whose map is singular.
    if (!(caps.gradient_kinds & (1u << GSHSCENE_GRADIENT_LINEAR))) {
      continue;
    }
    GSHSCENE_Gradient_Stop stops[2];
    stops[0].offset = 0.0;
    stops[0].color = solid(1, 0, 0, 1);
    stops[1].offset = 1.0;
    stops[1].color = solid(0, 0, 1, 1);
    GSHSCENE_Gradient grad;
    std::memset(&grad, 0, sizeof grad);
    grad.kind = GSHSCENE_GRADIENT_LINEAR;
    grad.p1[0] = 4.0;
    gshgeom_map_identity(2, &grad.map);
    grad.stop_count = 2;
    grad.stops = stops;
    const GSHSCENE_Resource * gradient = nullptr;
    ASSERT_EQ(gshscene_store_intern_gradient(s.store, &grad, &gradient), GSHSCENE_OK);
    s.held.push_back(gradient);
    GSHSCENE_Paint gp = solid(0, 0, 0, 1);
    gp.kind = GSHSCENE_PAINT_GRADIENT;
    gp.resource = gradient;
    GSHSCENE_List * gl = s.open();
    EXPECT_EQ(gshscene_list_fill(gl, s.sq(0, 0, 4), nullptr, GSHGEOM_FILL_NONZERO, &gp, 0, 0.0), GSHSCENE_OK);
    const double flat[4] = {1, 0, 0, 0};
    const double none[2] = {0, 0};
    const GSHSCENE_Resource * singular = make_pattern(s, picture_of(s, gl), [&](GSHSCENE_Pattern & p) {
      EXPECT_EQ(gshgeom_map_from_matrix(2, flat, none, &p.map), GSHGEOM_OK);
    });
    GSHSCENE_List * l2 = patterned_list(s, singular);
    auto out2 = make_surface(kind);
    ReportRef r2;
    EXPECT_EQ(run(f(), sink.sink, request_for(l2, *out2, r2.report)).result, GSHSCENE_OK);
    got = chain_entries(r2.report);
    ASSERT_EQ(got.size(), 2u);
    EXPECT_EQ(got[0].chain, std::vector<size_t>({1}));
    EXPECT_EQ(got[0].entry_class, GSHSCENE_ENTRY_NOTICE);
    EXPECT_EQ(got[0].reason, GSHSCENE_REASON_MAP_NOT_INVERTIBLE);
    EXPECT_EQ(got[1].chain, std::vector<size_t>({1, 0})) << "the pattern's map is in the chain of the unit in its tile";
    EXPECT_EQ(got[1].entry_class, GSHSCENE_ENTRY_NOTICE);
    EXPECT_EQ(got[1].reason, GSHSCENE_REASON_MAP_NOT_INVERTIBLE);
    checked++;
  }
  if (checked == 0) {
    GTEST_SKIP() << "the sink draws no pattern, no group or no gradient";
  }
}

// S22: a stroke painted with a pattern is planned as a fill is: its tile entered, the unit refused in it reported at its chain.
TEST_P(SinkConformance, S22_AStrokePaintedWithAPatternHasItsTilePlannedToo) {
  int checked = 0;
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    auto probe = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *probe);
    if (!(caps.item_kinds & (1u << GSHSCENE_ITEM_STROKE))) {
      continue;
    }
    bool draws = (caps.flags & GSHSCENE_CAP_PATTERN) != 0;
    GSHSCENE_Paint red = solid(1, 0, 0);
    GSHSCENE_List * tl = s.open();
    refused_placeholder(tl);
    const GSHSCENE_Resource * pattern = make_pattern(s, picture_of(s, tl));
    GSHSCENE_Stroke_Style st;
    gshscene_stroke_style_init(&st);
    const GSHSCENE_Resource * style = nullptr;
    ASSERT_EQ(gshscene_store_intern_stroke_style(s.store, &st, &style), GSHSCENE_OK);
    s.held.push_back(style);
    GSHSCENE_Paint p = solid(0, 0, 0, 1);
    p.kind = GSHSCENE_PAINT_PATTERN;
    p.resource = pattern;
    GSHSCENE_List * l = s.open();
    EXPECT_EQ(gshscene_list_fill(l, s.sq(1, 1, 6), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0), GSHSCENE_OK);
    EXPECT_EQ(gshscene_list_stroke(l, s.sq(10, 10, 30), style, nullptr, &p, 0, 0.0), GSHSCENE_OK);
    EXPECT_EQ(gshscene_list_close(l), GSHSCENE_OK);
    auto out = make_surface(kind);
    ReportRef r;
    EXPECT_EQ(run(f(), sink.sink, request_for(l, *out, r.report)).result, GSHSCENE_OK);
    std::vector<std::vector<size_t>> refused;
    for (const auto & e : chain_entries(r.report)) {
      if (e.entry_class == GSHSCENE_ENTRY_REFUSED && (e.reason == GSHSCENE_REASON_PATTERN || e.reason == GSHSCENE_REASON_PLACEHOLDER)) {
        refused.push_back(e.chain);
      }
    }
    // The stroke may also be refused for its style by a sink that neither draws nor expands it; the pattern's own entries are these.
    // Without the flag the stroke is refused alone and its tile is not entered.
    const std::vector<std::vector<size_t>> want = draws ? std::vector<std::vector<size_t>>{{1}, {1, 0}} : std::vector<std::vector<size_t>>{{1}};
    EXPECT_EQ(refused, want);
    checked++;
  }
  if (checked == 0) {
    GTEST_SKIP() << "the sink draws no stroke";
  }
}

// S24, CU13: a union clip is drawn, or refused as the caps say, and a refused one skips its block.  A union of members the predicate shows
// disjoint is refused `CLIP_UNION` where the sink lacks the flag and drawn otherwise; an overlapping one is refused `UNION_OVERLAP` where the
// sink has the flag and not the general one, with the first pair in `second`; where a sink has neither, `CLIP_UNION`.  The fill inside is not
// reported: it is skipped with its block, and strict fails at the clip.  A sink that skips draws nothing: the target is as it was.
TEST_P(SinkConformance, S24_AUnionClipIsDrawnOrRefusedAsTheCapsSayAndItsBlockIsSkippedWhenRefused) {
  for (uint32_t kind : f()->kinds) {
    for (int overlapping = 0; overlapping < 2; overlapping++) {
      SinkRef sink(make());
      Scene s;
      auto probe = make_surface(kind);
      GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *probe);
      GSHSCENE_Clip_Member m[2];
      std::memset(m, 0, sizeof m);
      m[0].resource = s.sq(1, 1, 8);
      m[1].resource = overlapping ? s.sq(5, 5, 8) : s.sq(11, 1, 8);
      const GSHSCENE_Resource * u = nullptr;
      ASSERT_EQ(gshscene_store_intern_clip_union(s.store, m, 2, &u), GSHSCENE_OK);
      s.held.push_back(u);
      GSHSCENE_List * l = s.open();
      GSHSCENE_Paint paint = solid(1, 0, 0, 1);
      ASSERT_EQ(gshscene_list_clip_push(l, u, nullptr, GSHGEOM_FILL_NONZERO, 0, 0.0), GSHSCENE_OK);
      ASSERT_EQ(gshscene_list_fill(l, s.sq(0, 0, 30), nullptr, GSHGEOM_FILL_NONZERO, &paint, 0, 0.0), GSHSCENE_OK);
      ASSERT_EQ(gshscene_list_clip_pop(l), GSHSCENE_OK);
      ASSERT_EQ(gshscene_list_close(l), GSHSCENE_OK);
      auto out = make_surface(kind);
      ReportRef r;
      Outcome o = run(f(), sink.sink, request_for(l, *out, r.report));
      EXPECT_EQ(o.result, GSHSCENE_OK);
      auto got = chain_entries(r.report);
      const bool has = (caps.flags & GSHSCENE_CAP_CLIP_UNION) != 0;
      const bool general = (caps.flags & GSHSCENE_CAP_CLIP_UNION_GENERAL) != 0;
      GSHSCENE_Reason want = (GSHSCENE_Reason)0;
      if (!has) {
        want = GSHSCENE_REASON_CLIP_UNION;
      } else if (overlapping && !general) {
        want = GSHSCENE_REASON_UNION_OVERLAP;
      }
      size_t refusals = 0;
      for (const auto & e : got) {
        if (e.reason == GSHSCENE_REASON_CLIP_UNION || e.reason == GSHSCENE_REASON_UNION_OVERLAP) {
          refusals++;
          EXPECT_EQ(e.reason, want);
          EXPECT_EQ(e.entry_class, GSHSCENE_ENTRY_REFUSED);
          EXPECT_EQ(e.chain, std::vector<size_t>{0}) << "the clip push itself";
        }
      }
      EXPECT_EQ(refusals, want ? 1u : 0u) << "kind " << kind << " overlapping " << overlapping;
      if (want) {
        for (const auto & e : got) {
          EXPECT_NE(e.chain, std::vector<size_t>{1}) << "the fill inside a refused block is skipped, not reported";
        }
      }
      auto strict = make_surface(kind);
      ReportRef sr;
      GSHSCENE_Render_Request req = request_for(l, *strict, sr.report);
      req.flags = GSHSCENE_RENDER_STRICT;
      EXPECT_EQ(run(f(), sink.sink, req).result, want ? GSHSCENE_ERR_REFUSED : GSHSCENE_OK);
    }
  }
}

/* --- S23: hatches (hatch.h, HX14) ------------------------------------------------------------------ */

namespace sinkconf {

/** A hatch of two families (a solid one and a dashed one with a dot) over the stroke style @p style, held by @p s. */
inline const GSHSCENE_Resource * make_hatch(Scene & s, const GSHSCENE_Resource * style, uint32_t nesting = 0) {
  static const double dashes[3] = {3.0, -1.0, 0.0};
  GSHSCENE_Hatch_Family fam[2];
  fam[0] = {45.0, 0.0, 0.0, 0.0, 3.0, 0, nullptr};
  fam[1] = {0.0, 0.0, 0.0, 0.5, 4.0, 3, dashes};
  GSHSCENE_Hatch h;
  gshscene_hatch_init(&h);
  h.style = style;
  h.family_count = 2;
  h.families = fam;
  h.nesting = nesting;
  const GSHSCENE_Resource * r = nullptr;
  EXPECT_EQ(gshscene_store_intern_hatch(s.store, &h, &r), GSHSCENE_OK);
  s.held.push_back(r);
  return r;
}

inline const GSHSCENE_Resource * make_pen(Scene & s, uint32_t cap, uint32_t space = GSHSCENE_STROKE_WIDTH_LOCAL) {
  GSHSCENE_Stroke_Style st;
  gshscene_stroke_style_init(&st);
  st.width = 0.5;
  st.cap = cap;
  st.width_space = space;
  const GSHSCENE_Resource * r = nullptr;
  EXPECT_EQ(gshscene_store_intern_stroke_style(s.store, &st, &r), GSHSCENE_OK);
  s.held.push_back(r);
  return r;
}

/** A list of three fills: items 0 and 2 plain, item 1 painted with @p hatch. */
inline GSHSCENE_List * hatched_list(Scene & s, const GSHSCENE_Resource * hatch) {
  GSHSCENE_Paint red = solid(1, 0, 0);
  GSHSCENE_Paint p = solid(0, 0, 0, 1);
  p.kind = GSHSCENE_PAINT_HATCH;
  p.resource = hatch;
  GSHSCENE_List * l = s.open();
  EXPECT_EQ(gshscene_list_fill(l, s.sq(1, 1, 6), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_fill(l, s.sq(10, 10, 30), nullptr, GSHGEOM_FILL_NONZERO, &p, 0, 0.0), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_fill(l, s.sq(40, 1, 6), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_close(l), GSHSCENE_OK);
  return l;
}

}  // namespace sinkconf

// S23, HX14: a fill painted with a hatch is drawn by a sink that says so and refused, `HATCH`, by one that does not: alone, strict
// failing before the target is touched, and every other unit drawn.  A sink that draws it is refused for its pen only as a stroke is.
TEST_P(SinkConformance, S23_AFillPaintedWithAHatchIsDrawnOrRefusedAsTheFlagSays) {
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    auto probe = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *probe);
    GSHSCENE_List * l = hatched_list(s, make_hatch(s, make_pen(s, GSHSCENE_STROKE_CAP_BUTT)));
    auto out = make_surface(kind);
    ReportRef r;
    Outcome o = run(f(), sink.sink, request_for(l, *out, r.report));
    EXPECT_EQ(o.result, GSHSCENE_OK);
    auto got = chain_entries(r.report);
    bool draws = (caps.flags & GSHSCENE_CAP_HATCH) != 0;
    size_t hatch_entries = 0;
    for (const auto & e : got) {
      if (e.reason == GSHSCENE_REASON_HATCH) {
        hatch_entries++;
        EXPECT_EQ(e.entry_class, GSHSCENE_ENTRY_REFUSED);
        EXPECT_EQ(e.chain, std::vector<size_t>{1}) << "the unit itself";
      }
    }
    EXPECT_EQ(hatch_entries, draws ? 0u : 1u);
    EXPECT_EQ(o.status.units_total, gshscene_list_expansion(l));
    auto strict = make_surface(kind);
    uint64_t before = strict->snapshot();
    ReportRef sr;
    GSHSCENE_Render_Request req = request_for(l, *strict, sr.report);
    req.flags = GSHSCENE_RENDER_STRICT;
    GSHSCENE_Result want = draws ? (got.empty() ? GSHSCENE_OK : GSHSCENE_ERR_REFUSED) : GSHSCENE_ERR_REFUSED;
    EXPECT_EQ(run(f(), sink.sink, req).result, want);
    if (!draws) {
      EXPECT_EQ(strict->snapshot(), before) << "strict touched the target";
    }
  }
}

// S23, HX9: a hatch fill that draws nothing (a spacing of zero, a width of zero, a singular map) is noticed and is no refusal, whatever
// the sink; strict is satisfied.
TEST_P(SinkConformance, S23_AHatchFillThatDrawsNothingIsNoticedAndNeverRefused) {
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    auto probe = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *probe);
    if (!(caps.flags & GSHSCENE_CAP_HATCH)) {
      continue;
    }
    GSHSCENE_Hatch_Family fam = {0.0, 0.0, 0.0, 0.0, 0.0, 0, nullptr};
    GSHSCENE_Hatch h;
    gshscene_hatch_init(&h);
    h.style = make_pen(s, GSHSCENE_STROKE_CAP_BUTT);
    h.family_count = 1;
    h.families = &fam;
    const GSHSCENE_Resource * degenerate = nullptr;
    ASSERT_EQ(gshscene_store_intern_hatch(s.store, &h, &degenerate), GSHSCENE_OK);
    s.held.push_back(degenerate);
    GSHSCENE_List * l = hatched_list(s, degenerate);
    auto out = make_surface(kind);
    ReportRef r;
    EXPECT_EQ(run(f(), sink.sink, request_for(l, *out, r.report)).result, GSHSCENE_OK);
    size_t notices = 0;
    for (const auto & e : chain_entries(r.report)) {
      if (e.entry_class == GSHSCENE_ENTRY_NOTICE) {
        notices++;
        EXPECT_EQ(e.reason, GSHSCENE_REASON_HATCH_DEGENERATE);
      }
      EXPECT_NE(e.entry_class, GSHSCENE_ENTRY_REFUSED);
    }
    EXPECT_EQ(notices, 1u);
    auto strict = make_surface(kind);
    ReportRef sr;
    GSHSCENE_Render_Request req = request_for(l, *strict, sr.report);
    req.flags = GSHSCENE_RENDER_STRICT;
    EXPECT_EQ(run(f(), sink.sink, req).result, GSHSCENE_OK) << "a notice is not a refusal";
  }
}

// S23, HX14: a sink that strokes the pieces and cannot express the pen (a square cap it lacks) refuses the fill, `STROKE_STYLE`, naming
// the missing feature; a sink that expands needs nothing of it.  Either way the refusal is the stroke's, never `HATCH`.
TEST_P(SinkConformance, S23_ThePenOfAHatchIsRefusedAsAStrokesIsAndNeverAsAHatch) {
  int checked = 0;
  for (uint32_t kind : f()->kinds) {
    SinkRef sink(make());
    Scene s;
    auto probe = make_surface(kind);
    GSHSCENE_Sink_Caps caps = caps_of(sink.sink, *probe);
    if (!(caps.flags & GSHSCENE_CAP_HATCH)) {
      continue;
    }
    GSHSCENE_List * l = hatched_list(s, make_hatch(s, make_pen(s, GSHSCENE_STROKE_CAP_SQUARE, GSHSCENE_STROKE_WIDTH_DEVICE)));
    auto out = make_surface(kind);
    ReportRef r;
    EXPECT_EQ(run(f(), sink.sink, request_for(l, *out, r.report)).result, GSHSCENE_OK);
    const uint32_t need = GSHSCENE_STROKE_NATIVE_CAP_SQUARE | GSHSCENE_STROKE_NATIVE_WIDTH_DEVICE | GSHSCENE_STROKE_NATIVE_DEGENERATE_DRAW;
    const bool lacks = !(caps.flags & GSHSCENE_CAP_STROKE_EXPAND) && (need & ~caps.stroke_native) != 0;
    size_t stroke_style = 0;
    for (const auto & e : entries(r.report)) {
      EXPECT_NE(e.reason, GSHSCENE_REASON_HATCH);
      if (e.entry_class == GSHSCENE_ENTRY_REFUSED && e.reason == GSHSCENE_REASON_STROKE_STYLE) {
        stroke_style++;
        EXPECT_EQ((uint32_t)e.second, need & ~caps.stroke_native) << "the missing features, named";
      }
    }
    EXPECT_EQ(stroke_style, lacks ? 1u : 0u);
    checked++;
  }
  if (checked == 0) {
    GTEST_SKIP() << "the sink draws no hatch";
  }
}


#endif /* GHOTI_IO_GSHSCENE_TEST_SINK_CONFORMANCE_H */
