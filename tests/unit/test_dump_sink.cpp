/**
 * @file
 *
 * The test sink (dump_sink.h, story 13a): the conformance suite run against
 * each of its configurations, and what only the test sink does: its dump text
 * and output hash, its stamps, its resource limit, deferred completion, the
 * jobs in flight, its configuration's validation.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include "../test_capture.h"
#include "sink_conformance.h"
#include "../alloc_tracker.h"
#include <ghoti.io/shape-geometry/hash.h>

#include <ghoti.io/shape-scene/shape-scene.h>

#include <atomic>
#include <cerrno>
#ifndef _WIN32
#include <dlfcn.h>
#include <pthread.h>
#endif
#include <set>
#include <deque>

using namespace sinkconf;

static GSHGEOM_Map hatch_translate(double tx, double ty) {
  GSHGEOM_Map m;
  gshgeom_map_translate(2, tx, ty, 0.0, &m);
  return m;
}

namespace {

GSHSCENE_Sink * make_with(const GSHSCENE_Dump_Sink_Config & c, const GSHSCENE_Allocator * alloc,
    const GSHSCENE_Limits * limits) {
  GSHSCENE_Sink * sink = nullptr;
  GSHSCENE_Result r = gshscene_dump_sink_create(alloc, limits, &c, &sink);
  EXPECT_EQ(r, GSHSCENE_OK);
  return sink;
}

GSHSCENE_Dump_Sink_Config config_default() {
  GSHSCENE_Dump_Sink_Config c;
  gshscene_dump_sink_config_default(&c);
  return c;
}

/** Every flag on: the default. */
GSHSCENE_Sink * make_full(const GSHSCENE_Allocator * alloc, const GSHSCENE_Limits * limits) {
  return make_with(config_default(), alloc, limits);
}

/** The default with its one resource limit, `max_extent`, at @p level target units (S4's refusal rule). */
GSHSCENE_Sink * make_full_limited(const GSHSCENE_Allocator * alloc, unsigned level) {
  GSHSCENE_Dump_Sink_Config c = config_default();
  c.max_extent = (double)level / 4.0;
  return make_with(c, alloc, nullptr);
}

/** A sink that refuses glyphs from a font, XOR, the non-separable blend modes and radial gradients, clips without
 *  antialiasing, blends and interpolates only in the target's space, has no readback, no caller memory and no prepare. */
GSHSCENE_Dump_Sink_Config config_narrow() {
  GSHSCENE_Dump_Sink_Config c = config_default();
  for (GSHSCENE_Sink_Caps * caps : {&c.raster_caps, &c.stream_caps}) {
    caps->flags = GSHSCENE_CAP_CAN_BLOCK;
    caps->mask_native = 0; /* no GROUP_SOFT_MASK: it applies no mask (MK14) */
    caps->composites &= ~(1u << GSHSCENE_COMPOSITE_XOR);
    for (uint32_t mode = GSHSCENE_COMPOSITE_HUE; mode <= GSHSCENE_COMPOSITE_LUMINOSITY; mode++) {
      caps->composites &= ~(1u << mode); /* B13: a sink of the separable modes only refuses the other four */
    }
    caps->gradient_kinds &= ~(1u << GSHSCENE_GRADIENT_RADIAL);
  }
  return c;
}
GSHSCENE_Sink * make_narrow(const GSHSCENE_Allocator * alloc, const GSHSCENE_Limits * limits) {
  return make_with(config_narrow(), alloc, limits);
}

/** Refuses XOR but draws glyphs from a font: the suite's refusal is then the operator. */
GSHSCENE_Sink * make_no_xor(const GSHSCENE_Allocator * alloc, const GSHSCENE_Limits * limits) {
  GSHSCENE_Dump_Sink_Config c = config_default();
  c.raster_caps.composites &= ~(1u << GSHSCENE_COMPOSITE_XOR);
  c.stream_caps.composites &= ~(1u << GSHSCENE_COMPOSITE_XOR);
  return make_with(c, alloc, limits);
}

/** A browser's sink: cannot block, completes when its loop turns, a few units a turn. */
GSHSCENE_Dump_Sink_Config config_deferred() {
  GSHSCENE_Dump_Sink_Config c = config_default();
  c.raster_caps.flags &= ~GSHSCENE_CAP_CAN_BLOCK;
  c.stream_caps.flags &= ~GSHSCENE_CAP_CAN_BLOCK;
  c.completion = GSHSCENE_DUMP_SINK_DEFERRED;
  c.step_units = 3;
  return c;
}
GSHSCENE_Sink * make_deferred(const GSHSCENE_Allocator * alloc, const GSHSCENE_Limits * limits) {
  return make_with(config_deferred(), alloc, limits);
}

/** A GL context's sink: thread-affine, deferred, and it can block (it steps when waited for). */
GSHSCENE_Sink * make_affine(const GSHSCENE_Allocator * alloc, const GSHSCENE_Limits * limits) {
  GSHSCENE_Dump_Sink_Config c = config_default();
  c.raster_caps.flags |= GSHSCENE_CAP_THREAD_AFFINE;
  c.stream_caps.flags |= GSHSCENE_CAP_THREAD_AFFINE;
  c.completion = GSHSCENE_DUMP_SINK_DEFERRED;
  c.step_units = 2;
  return make_with(c, alloc, limits);
}

/** A non-blocking, thread-affine sink: WebGL on a browser's main thread. */
GSHSCENE_Sink * make_affine_deferred(const GSHSCENE_Allocator * alloc, const GSHSCENE_Limits * limits) {
  GSHSCENE_Dump_Sink_Config c = config_deferred();
  c.raster_caps.flags |= GSHSCENE_CAP_THREAD_AFFINE;
  c.stream_caps.flags |= GSHSCENE_CAP_THREAD_AFFINE;
  c.step_units = 1;
  c.targets = 1u << GSHSCENE_TARGET_RASTER;
  return make_with(c, alloc, limits);
}

/** A GPU sink's cancel: only before submission. */
GSHSCENE_Sink * make_before_submit(const GSHSCENE_Allocator * alloc, const GSHSCENE_Limits * limits) {
  GSHSCENE_Dump_Sink_Config c = config_default();
  for (GSHSCENE_Sink_Caps * caps : {&c.raster_caps, &c.stream_caps}) {
    caps->cancel_unit = GSHSCENE_CANCEL_BEFORE_SUBMIT;
    caps->cancel_work_bound = UINT64_MAX;
    caps->work_measure = "units (one check, before submission)";
  }
  return make_with(c, alloc, limits);
}

/** A writer: stream targets only. */
GSHSCENE_Sink * make_writer(const GSHSCENE_Allocator * alloc, const GSHSCENE_Limits * limits) {
  GSHSCENE_Dump_Sink_Config c = config_default();
  c.targets = 1u << GSHSCENE_TARGET_STREAM;
  return make_with(c, alloc, limits);
}

/**
 * A writer's stroke caps (S20, strokes story S1; the SVG 1.1 set): miter, round and bevel joins, every cap, a local
 * width under any map (SVG transforms a stroke), dashes restarting per subpath, natively; everything else expanded.
 */
GSHSCENE_Dump_Sink_Config config_writer_like() {
  GSHSCENE_Dump_Sink_Config c = config_default();
  c.records = GSHSCENE_DUMP_RECORD_PRIMITIVES | GSHSCENE_DUMP_RECORD_CLIP_UNION; // PR10: a writer emits <circle>, <ellipse>, <rect> or re from the tag; CU23: and a <clipPath> of the members of a union
  for (GSHSCENE_Sink_Caps * caps : {&c.raster_caps, &c.stream_caps}) {
    caps->flags |= GSHSCENE_CAP_STROKE_EXPAND;
    caps->stroke_native = GSHSCENE_STROKE_NATIVE_JOIN_MITER | GSHSCENE_STROKE_NATIVE_JOIN_ROUND |
        GSHSCENE_STROKE_NATIVE_JOIN_BEVEL | GSHSCENE_STROKE_NATIVE_CAP_BUTT | GSHSCENE_STROKE_NATIVE_CAP_ROUND |
        GSHSCENE_STROKE_NATIVE_CAP_SQUARE | GSHSCENE_STROKE_NATIVE_WIDTH_LOCAL |
        GSHSCENE_STROKE_NATIVE_WIDTH_LOCAL_ANISOTROPIC | GSHSCENE_STROKE_NATIVE_DASH;
    // An image (S21): kept by handle and emitted once; a nearest and a bilinear filter (SVG's image-rendering, PDF's /Interpolate),
    // no cubic and no area average, no reflection, and no filtering in a stated space.
    caps->image_filters = (1u << GSHSCENE_IMAGE_FILTER_NEAREST) | (1u << GSHSCENE_IMAGE_FILTER_LINEAR);
    caps->image_extends = (1u << GSHSCENE_IMAGE_EXTEND_PAD) | (1u << GSHSCENE_IMAGE_EXTEND_REPEAT) | (1u << GSHSCENE_IMAGE_EXTEND_NONE);
    caps->flags &= ~GSHSCENE_CAP_IMAGE_FILTER_SPACES;
    // A mask (MK14): kept by handle and emitted once, as SVG's <mask> is: an alpha and a luminance mask in the two web
    // coefficient sets and in a stated space, no transfer function, no backdrop, no acting on the shape.
    caps->mask_native = GSHSCENE_MASK_NATIVE_ALPHA | GSHSCENE_MASK_NATIVE_LUMINANCE | GSHSCENE_MASK_NATIVE_COEFF_W3C |
        GSHSCENE_MASK_NATIVE_COEFF_REC709 | GSHSCENE_MASK_NATIVE_SPACES;
    // A pattern (S22): kept by handle, its tile emitted once, as a PDF tiling pattern or an SVG <pattern> is; it keeps the flag
    // of the default configuration.
  }
  return c;
}
GSHSCENE_Sink * make_writer_like(const GSHSCENE_Allocator * alloc, const GSHSCENE_Limits * limits) {
  return make_with(config_writer_like(), alloc, limits);
}

/**
 * A toolpath's stroke caps (S20; a pen or a needle follows the centerline): a round join, round and butt caps, a
 * local width under a similarity and a device width, dashes; no expansion, so anything else is refused.
 */
GSHSCENE_Dump_Sink_Config config_toolpath_like() {
  GSHSCENE_Dump_Sink_Config c = config_default();
  c.records = GSHSCENE_DUMP_RECORD_ARCS; // PR10: a pen follows an arc as G2 or G3, never its chord
  for (GSHSCENE_Sink_Caps * caps : {&c.raster_caps, &c.stream_caps}) {
    // A pen follows a run's centerline (ST1's path): it claims STROKE_RUNS like every configuration here (ST10).
    caps->stroke_native = GSHSCENE_STROKE_NATIVE_JOIN_ROUND | GSHSCENE_STROKE_NATIVE_CAP_ROUND |
        GSHSCENE_STROKE_NATIVE_CAP_BUTT | GSHSCENE_STROKE_NATIVE_WIDTH_LOCAL | GSHSCENE_STROKE_NATIVE_WIDTH_DEVICE |
        GSHSCENE_STROKE_NATIVE_DASH;
    // A pen draws no raster (S21): every image paint is refused, naming what it needs.
    caps->image_filters = 0;
    caps->image_extends = 0;
    caps->image_formats = 0;
    caps->flags &= ~GSHSCENE_CAP_IMAGE_FILTER_SPACES;
    // A pen has no pixels to read a mask from (AD-8, MK14): it claims neither the flag nor a feature, so a masked group is
    // refused, `SOFT_MASK`.
    caps->flags &= ~GSHSCENE_CAP_GROUP_SOFT_MASK;
    caps->mask_native = 0;
    // A pen has no pixels to tile a picture on (S22): every unit painted with a pattern is refused, `PATTERN`.
    caps->flags &= ~GSHSCENE_CAP_PATTERN;
    // A pen cannot follow a clip region (CU24): a union is refused, `CLIP_UNION`.
    caps->flags &= ~(GSHSCENE_CAP_CLIP_UNION | GSHSCENE_CAP_CLIP_UNION_GENERAL | GSHSCENE_CAP_CLIP_UNION_INNER);
  }
  return c;
}
GSHSCENE_Sink * make_toolpath_like(const GSHSCENE_Allocator * alloc, const GSHSCENE_Limits * limits) {
  return make_with(config_toolpath_like(), alloc, limits);
}

/**
 * A GPU's image caps (S21): every filter and edge mode through its samplers, no 12-bit and no float samples (no native
 * texture format), and hardware filtering in linear light or the encoded space only, never a stated one.
 */
GSHSCENE_Sink * make_gpu_like(const GSHSCENE_Allocator * alloc, const GSHSCENE_Limits * limits) {
  GSHSCENE_Dump_Sink_Config c = config_default();
  for (GSHSCENE_Sink_Caps * caps : {&c.raster_caps, &c.stream_caps}) {
    caps->image_formats &= ~(GSHSCENE_IMAGE_FORMAT_UNORM12 | GSHSCENE_IMAGE_FORMAT_FLOAT32);
    caps->image_filters &= ~(1u << GSHSCENE_IMAGE_FILTER_AREA);
    caps->flags &= ~GSHSCENE_CAP_IMAGE_FILTER_SPACES;
  }
  return make_with(c, alloc, limits);
}

/** A sink that draws everything but a stroke of a run: it does not unite a run's glyphs (ST5). */
GSHSCENE_Dump_Sink_Config config_no_run_strokes() {
  GSHSCENE_Dump_Sink_Config c = config_default();
  for (GSHSCENE_Sink_Caps * caps : {&c.raster_caps, &c.stream_caps}) {
    caps->flags &= ~GSHSCENE_CAP_STROKE_RUNS;
  }
  return c;
}

void step(GSHSCENE_Sink * sink) {
  EXPECT_EQ(gshscene_dump_sink_step(sink, nullptr), GSHSCENE_OK);
}

const Fixture kFull{"full", make_full, {GSHSCENE_TARGET_RASTER, GSHSCENE_TARGET_STREAM}, nullptr, make_full_limited};
const Fixture kNarrow{"narrow", make_narrow, {GSHSCENE_TARGET_RASTER, GSHSCENE_TARGET_STREAM}, nullptr};
const Fixture kNoXor{"no_xor", make_no_xor, {GSHSCENE_TARGET_RASTER, GSHSCENE_TARGET_STREAM}, nullptr};
const Fixture kDeferred{"deferred", make_deferred, {GSHSCENE_TARGET_RASTER, GSHSCENE_TARGET_STREAM}, step};
const Fixture kAffine{"affine", make_affine, {GSHSCENE_TARGET_RASTER, GSHSCENE_TARGET_STREAM}, step};
const Fixture kAffineDeferred{"affine_deferred", make_affine_deferred, {GSHSCENE_TARGET_RASTER}, step};
const Fixture kBeforeSubmit{"before_submit", make_before_submit, {GSHSCENE_TARGET_RASTER, GSHSCENE_TARGET_STREAM}, nullptr};
const Fixture kWriter{"writer", make_writer, {GSHSCENE_TARGET_STREAM}, nullptr};
const Fixture kWriterLike{"writer_like", make_writer_like, {GSHSCENE_TARGET_RASTER, GSHSCENE_TARGET_STREAM}, nullptr};
const Fixture kToolpathLike{"toolpath_like", make_toolpath_like, {GSHSCENE_TARGET_RASTER, GSHSCENE_TARGET_STREAM}, nullptr};
const Fixture kGpuLike{"gpu_like", make_gpu_like, {GSHSCENE_TARGET_RASTER, GSHSCENE_TARGET_STREAM}, nullptr};

} // namespace

INSTANTIATE_TEST_SUITE_P(DumpSink, SinkConformance,
    ::testing::Values(&kFull, &kNarrow, &kNoXor, &kDeferred, &kAffine, &kAffineDeferred, &kBeforeSubmit, &kWriter,
        &kWriterLike, &kToolpathLike, &kGpuLike),
    [](const ::testing::TestParamInfo<const Fixture *> & info) { return std::string(info.param->name); });

/* --- the fixture of tools/gen-sink-vectors.py ----------------------------------------------------------- */

#include "../sink_answers.h"

#include <cmath>
#include <cstdio>
#include <functional>
#include <thread>

namespace {

const GSHSCENE_List * answer_list(Scene & s) {
  GSHSCENE_Paint red = solid(1, 0, 0);
  GSHSCENE_Paint blue = solid(0, 0, 1, 0.5);
  GSHSCENE_List * pl = s.open();
  gshscene_list_fill(pl, s.sq(0, 0, 10), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  gshscene_list_fill(pl, s.sq(2, 2, 4), nullptr, GSHGEOM_FILL_NONZERO, &blue, 0, 0.0);
  gshscene_list_close(pl);
  const GSHSCENE_Resource * picture = nullptr;
  gshscene_store_intern_picture(s.store, pl, &picture);
  s.held.push_back(picture);
  GSHSCENE_Group g{};
  g.opacity = 0.5;
  g.blend_space.primaries = GCOL_PRIMARIES_SRGB;
  g.blend_space.transfer = GCOL_TRANSFER_LINEAR;
  g.ordering = GSHSCENE_ORDER_DEPTH;
  GSHSCENE_List * l = s.open();
  gshscene_list_fill(l, s.sq(2, 2, 8), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  gshscene_list_clip_push(l, s.sq(4, 4, 20), nullptr, GSHGEOM_FILL_NONZERO, 0, 0.0);
  gshscene_list_fill(l, s.sq(0, 0, 30), nullptr, GSHGEOM_FILL_NONZERO, &blue, 0, 0.0);
  gshscene_list_clip_pop(l);
  gshscene_list_group_push(l, &g, 0, 0.0);
  gshscene_list_fill(l, s.sq(10, 10, 6), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 1.0);
  gshscene_list_fill(l, s.sq(12, 12, 6), nullptr, GSHGEOM_FILL_NONZERO, &blue, 0, 1.0);
  gshscene_list_group_pop(l);
  GSHGEOM_Map move;
  gshgeom_map_translate(2, 30.0, 30.0, 0.0, &move);
  gshscene_list_instance(l, picture, &move, 0, 0.0);
  gshscene_list_fill(l, s.sq(40, 2, 6), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  GSHSCENE_Group empty{};
  empty.opacity = 0.0;
  gshscene_list_group_push(l, &empty, 0, 0.0);
  gshscene_list_group_pop(l);
  gshscene_list_fill(l, s.sq(-6, -6, 6), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  EXPECT_EQ(gshscene_list_close(l), GSHSCENE_OK);
  return l;
}

/** A writer that keeps what it is given. */
struct Log {
  std::string text;
  GSHSCENE_Writer writer{};
  Log() {
    writer.write = [](void * ctx, const void * b, size_t n) {
      ((Log *)ctx)->text.append((const char *)b, n);
      return GSHSCENE_OK;
    };
    writer.ctx = this;
  }
};

std::string report_dump(const GSHSCENE_Report * report) {
  capture::Stream captured;
  EXPECT_EQ(gshscene_report_dump(report, captured.get()), GSHSCENE_OK);
  std::string out = captured.finish();
  return out;
}

/** The generator's report text with the host's frame and workspace bytes put in. */
std::string with_bytes(std::string text, const GSHSCENE_Report * report) {
  GSHSCENE_Report_Summary sum = summary(report);
  auto put = [&](const std::string & key, uint64_t value) {
    size_t at = text.find(key);
    if (at != std::string::npos) {
      text.replace(at, key.size(), std::to_string(value));
    }
  };
  put("%FRAME%", sum.frame_bytes);
  put("%WORKSPACE%", sum.workspace_needed);
  return text;
}

struct Rendered {
  GSHSCENE_Result result;
  uint64_t output;
};

Rendered render_job(GSHSCENE_Sink * sink, GSHSCENE_Render_Request req) {
  GSHSCENE_Job job{};
  Rendered r{gshscene_sink_begin(sink, &req, &job), 0};
  GSHSCENE_Job_Status st{};
  gshscene_job_poll(&job, &st);
  while (st.state == GSHSCENE_JOB_RUNNING) {
    gshscene_dump_sink_step(sink, nullptr);
    gshscene_job_poll(&job, &st);
  }
  if (st.state == GSHSCENE_JOB_DONE) {
    r.result = st.result;
    EXPECT_EQ(gshscene_dump_sink_output_hash(&job, &r.output), GSHSCENE_OK);
  }
  return r;
}

} // namespace

TEST(DumpSink, TheRasterDumpStampsAndOutputHashAreTheGenerators) {
  Scene s;
  const GSHSCENE_List * list = answer_list(s);
  EXPECT_EQ(gshscene_list_hash(list), sink_known::kListHash);
  Log log;
  GSHSCENE_Dump_Sink_Config c = config_default();
  c.log = &log.writer;
  SinkRef sink(make_with(c, nullptr, nullptr));
  auto raster = make_raster();
  ReportRef report;
  Rendered r = render_job(sink.sink, request_for(list, *raster, report.report));
  ASSERT_EQ(r.result, GSHSCENE_OK);
  EXPECT_EQ(log.text, sink_known::kRasterDump);
  EXPECT_EQ(r.output, sink_known::kRasterOutputHash);
  EXPECT_EQ(fnv(log.text.data(), log.text.size()), sink_known::kRasterOutputHash);
  EXPECT_EQ(raster->snapshot(), sink_known::kRasterPixelsHash);
}

TEST(DumpSink, AConfigurationThatClaimsPdfsGroupFieldsRecordsThem) {
  // T1, S19: the default caps claim none of the three, so the planning pass refuses each; a configuration that claims
  // them has the group drawn, and its record names the fields (the default group's record is as before).
  Scene s;
  GSHSCENE_List * l = s.open();
  GSHSCENE_Paint red = solid(1, 0, 0);
  GSHSCENE_Group knockout{};
  knockout.opacity = 1.0;
  knockout.knockout = 1;
  knockout.isolation = GSHSCENE_ISOLATION_NON_ISOLATED;
  ASSERT_EQ(gshscene_list_group_push(l, &knockout, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_fill(l, s.sq(2, 2, 6), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_group_pop(l), GSHSCENE_OK);
  GSHSCENE_Group plain{};
  plain.opacity = 0.5;
  ASSERT_EQ(gshscene_list_group_push(l, &plain, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_group_pop(l), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_close(l), GSHSCENE_OK);
  for (int claims = 0; claims < 2; claims++) {
    Log log;
    GSHSCENE_Dump_Sink_Config c = config_default();
    c.log = &log.writer;
    if (claims) {
      c.raster_caps.flags |= GSHSCENE_CAP_GROUP_NON_ISOLATED | GSHSCENE_CAP_GROUP_KNOCKOUT | GSHSCENE_CAP_GROUP_SOFT_MASK;
    }
    SinkRef sink(make_with(c, nullptr, nullptr));
    auto raster = make_raster();
    ReportRef report;
    Rendered r = render_job(sink.sink, request_for(l, *raster, report.report));
    ASSERT_EQ(r.result, GSHSCENE_OK);
    bool recorded = log.text.find(" isolation=1 knockout=1 mask=0000000000000000\n") != std::string::npos;
    EXPECT_EQ(recorded, claims == 1) << log.text;
    EXPECT_EQ(gshscene_report_count(report.report), claims ? 0u : 1u) << "refused (GROUP_ISOLATION) without the caps";
    EXPECT_NE(log.text.find(" G opacity=3fe0000000000000 composite=0\n"), std::string::npos) << "the default record";
  }
}

TEST(DumpSink, TheStreamDumpInMillimetresUnderAMapIsTheGenerators) {
  Scene s;
  const GSHSCENE_List * list = answer_list(s);
  SinkRef sink(make_full(nullptr, nullptr));
  auto stream = make_stream(GSHSCENE_UNIT_MILLIMETER);
  gshgeom_map_scale(2, 0.5, 0.5, 1.0, &stream->target.map);
  ReportRef report;
  Rendered r = render_job(sink.sink, request_for(list, *stream, report.report));
  ASSERT_EQ(r.result, GSHSCENE_OK);
  EXPECT_EQ(stream->bytes, sink_known::kStreamDump);
  EXPECT_EQ(r.output, sink_known::kStreamOutputHash);
}

TEST(DumpSink, TheNarrowSinksReportIsTheGenerators) {
  Scene s;
  const GSHSCENE_List * list = answer_list(s);
  SinkRef sink(make_narrow(nullptr, nullptr));
  auto raster = make_raster();
  ReportRef report;
  ASSERT_EQ(render_job(sink.sink, request_for(list, *raster, report.report)).result, GSHSCENE_OK);
  EXPECT_EQ(gshscene_report_hash(report.report), sink_known::kNarrowReportHash);
  EXPECT_EQ(report_dump(report.report), with_bytes(sink_known::kNarrowReportDump, report.report));
  EXPECT_EQ(raster->snapshot(), sink_known::kRasterPixelsHash) << "approximations change nothing a marker shows";
}

/* --- the glyph fixture of tools/gen-sink-vectors.py (story 14a) -------------------------------------------- */

namespace {

/** Two fills of one run from the test provider's 2048-unit face with a program: the identity and a quarter turn. */
const GSHSCENE_List * glyph_list(Scene & s) {
  const GSHSCENE_Resource * face = gshscene_tp_face(s.store, &s.provider, 1, 0x51, 0);
  s.held.push_back(face);
  std::vector<GSHSCENE_Glyph> g = {{1, 2.0, 30.0, nullptr}, {2, 13.25, 30.5, nullptr}, {4, 24.0, 30.0, nullptr},
      {3, 30.0, 30.0, nullptr}};
  GSHSCENE_Glyph_Run run{};
  run.source = GSHSCENE_GLYPHS_FROM_FONT;
  run.face = face;
  run.size = 16.0;
  run.hint_mode = GSHSCENE_HINT_FONT;
  run.glyph_count = g.size();
  run.glyphs = g.data();
  const GSHSCENE_Resource * r = nullptr;
  EXPECT_EQ(gshscene_store_intern_glyph_run(s.store, &run, &r), GSHSCENE_OK);
  s.held.push_back(r);
  GSHGEOM_Map quarter;
  GSHGEOM_Map move;
  gshgeom_map_rotate(GSHGEOM_ANGLE_DEGREES, 90.0, &quarter);
  gshgeom_map_translate(2, 60.0, 0.0, 0.0, &move);
  gshgeom_map_compose(&move, &quarter, &quarter);
  GSHSCENE_Paint red = solid(1, 0, 0);
  GSHSCENE_List * l = s.open();
  gshscene_list_fill(l, r, nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  gshscene_list_fill(l, r, &quarter, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  EXPECT_EQ(gshscene_list_close(l), GSHSCENE_OK);
  return l;
}

}  // namespace

TEST(DumpSink, TheGlyphRecordsOnARasterAreTheGenerators) {
  Scene s;
  const GSHSCENE_List * list = glyph_list(s);
  EXPECT_EQ(gshscene_list_hash(list), sink_known::kGlyphListHash);
  const GSHSCENE_Item * item = nullptr;
  ASSERT_EQ(gshscene_list_item(list, 0, &item), GSHSCENE_OK);
  EXPECT_EQ(gshscene_resource_hash(item->resource), sink_known::kGlyphRunHash);
  Log log;
  GSHSCENE_Dump_Sink_Config c = config_default();
  c.log = &log.writer;
  SinkRef sink(make_with(c, nullptr, nullptr));
  auto raster = make_raster();
  ReportRef report;
  gshscene_tp_reset(&s.provider);
  Rendered r = render_job(sink.sink, request_for(list, *raster, report.report));
  ASSERT_EQ(r.result, GSHSCENE_OK);
  EXPECT_EQ(log.text, sink_known::kGlyphRasterDump);
  EXPECT_EQ(r.output, sink_known::kGlyphRasterOutputHash);
  EXPECT_EQ(raster->snapshot(), sink_known::kGlyphRasterPixelsHash);
  EXPECT_EQ(gshscene_report_hash(report.report), sink_known::kGlyphRasterReportHash);
  EXPECT_EQ(report_dump(report.report), with_bytes(sink_known::kGlyphRasterReportDump, report.report));
  EXPECT_EQ(gcu_atomic_size_load(&s.provider.fast_calls), 4u) << "the first item's glyphs, by the fast tier";
  EXPECT_EQ(gcu_atomic_size_load(&s.provider.outline_calls), 4u) << "the second's, by the general route";
}

TEST(DumpSink, TheGlyphRecordsOnAStreamAreTheGenerators) {
  Scene s;
  const GSHSCENE_List * list = glyph_list(s);
  SinkRef sink(make_full(nullptr, nullptr));
  auto stream = make_stream(GSHSCENE_UNIT_MILLIMETER);
  gshgeom_map_scale(2, 0.5, 0.5, 1.0, &stream->target.map);
  ReportRef report;
  Rendered r = render_job(sink.sink, request_for(list, *stream, report.report));
  ASSERT_EQ(r.result, GSHSCENE_OK);
  EXPECT_EQ(stream->bytes, sink_known::kGlyphStreamDump);
  EXPECT_EQ(r.output, sink_known::kGlyphStreamOutputHash);
  EXPECT_EQ(gshscene_report_hash(report.report), sink_known::kGlyphStreamReportHash);
}

// Color-paint story P2: the gradient records, restated by tools/gen-sink-vectors.py.  The fixture interns, into a
// fresh store and in this order, the palette and gradients A, B and D, so that their ids are the generator's.
TEST(DumpSink, TheGradientRecordsOnAStreamAreTheGenerators) {
  Scene s;
  GSHSCENE_Color_Space srgb{};
  srgb.primaries = GCOL_PRIMARIES_SRGB;
  srgb.transfer = GCOL_TRANSFER_SRGB;
  GSHSCENE_Color_Space linear{};
  linear.primaries = GCOL_PRIMARIES_SRGB;
  linear.transfer = GCOL_TRANSFER_LINEAR;
  GSHSCENE_Color entry{{0.03125, 0.0, 0.0390625, 1.0}, srgb};
  const GSHSCENE_Resource * palette = nullptr;
  ASSERT_EQ(gshscene_store_intern_palette(s.store, 1, &entry, &palette), GSHSCENE_OK);
  s.held.push_back(palette);
  auto intern = [&](GSHSCENE_Gradient g, std::vector<GSHSCENE_Gradient_Stop> stops) {
    gshgeom_map_identity(2, &g.map);
    g.stops = stops.data();
    g.stop_count = stops.size();
    const GSHSCENE_Resource * r = nullptr;
    EXPECT_EQ(gshscene_store_intern_gradient(s.store, &g, &r), GSHSCENE_OK);
    s.held.push_back(r);
    return r;
  };
  GSHSCENE_Paint fg{};
  fg.kind = GSHSCENE_PAINT_FOREGROUND;
  fg.rgba[3] = 0.5;
  GSHSCENE_Paint pal{};
  pal.kind = GSHSCENE_PAINT_PALETTE;
  pal.entry = 0;
  pal.rgba[3] = 0.75;
  GSHSCENE_Paint first = solid(0.25, 0.5, 1.0);
  first.space = linear;
  GSHSCENE_Gradient a{};
  a.kind = GSHSCENE_GRADIENT_LINEAR;
  a.p1[0] = 10.0;
  a.space = linear;
  GSHSCENE_Gradient b{};
  b.kind = GSHSCENE_GRADIENT_RADIAL;
  b.c0[0] = b.c0[1] = b.c1[0] = b.c1[1] = 1.0;
  b.r1 = 5.0;
  GSHSCENE_Gradient d{};
  d.kind = GSHSCENE_GRADIENT_LINEAR;
  d.p0[0] = d.p0[1] = d.p1[0] = d.p1[1] = 5.0;
  const GSHSCENE_Resource * ga = intern(a, {{0.0, first}, {0.5, fg}, {1.0, pal}});
  const GSHSCENE_Resource * gb = intern(b, {{0.0, solid(1, 0, 0)}, {1.0, solid(0, 0, 1, 0.5)}});
  const GSHSCENE_Resource * gd = intern(d, {{0.0, solid(1, 0, 0)}, {1.0, solid(0, 0, 1)}});
  ASSERT_EQ(dump_id(ga), 2u) << "the generator's ids: a fresh store, in this order";
  ASSERT_EQ(dump_id(gb), 3u);
  ASSERT_EQ(dump_id(gd), 4u);
  EXPECT_EQ(gshscene_resource_hash(ga), sink_known::kGradientAHash);
  EXPECT_EQ(gshscene_resource_hash(gb), sink_known::kGradientBHash);
  GSHSCENE_List * l = s.open();
  GSHSCENE_Color fgc{{0.02, 0.03125, 0.0, 1.0}, srgb};
  ASSERT_EQ(gshscene_list_set_foreground(l, &fgc), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_set_palette(l, palette), GSHSCENE_OK);
  struct F {
    double x, y, size;
    const GSHSCENE_Resource * g;
    double alpha;
  };
  for (const F & f : {F{2, 2, 8, ga, 1.0}, F{10, 4, 6, ga, 0.5}, F{20, 20, 6, gb, 1.0}, F{30, 2, 4, gd, 1.0}}) {
    GSHSCENE_Paint p{};
    p.kind = GSHSCENE_PAINT_GRADIENT;
    p.resource = f.g;
    p.rgba[3] = f.alpha;
    ASSERT_EQ(gshscene_list_fill(l, s.sq(f.x, f.y, f.size), nullptr, GSHGEOM_FILL_NONZERO, &p, 0, 0.0), GSHSCENE_OK);
  }
  ASSERT_EQ(gshscene_list_close(l), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_hash(l), sink_known::kGradientListHash);
  SinkRef sink(make_full(nullptr, nullptr));
  auto stream = make_stream(GSHSCENE_UNIT_MILLIMETER);
  gshgeom_map_scale(2, 0.5, 0.5, 1.0, &stream->target.map);
  ReportRef report;
  Rendered r = render_job(sink.sink, request_for(l, *stream, report.report));
  ASSERT_EQ(r.result, GSHSCENE_OK);
  EXPECT_EQ(stream->bytes, sink_known::kGradientStreamDump);
  EXPECT_EQ(r.output, sink_known::kGradientStreamOutputHash);
  EXPECT_EQ(gshscene_report_hash(report.report), sink_known::kGradientStreamReportHash);
  EXPECT_EQ(report_dump(report.report), with_bytes(sink_known::kGradientStreamReportDump, report.report));
}

// Strokes story S1 (S20): the stroke records in the test sink's three configurations, restated by
// tools/gen-sink-vectors.py.  The fixture interns, into a fresh store and in this order, styles A, B, Z and C, so that
// their ids are the generator's.
namespace {

const GSHSCENE_List * stroke_list(Scene & s) {
  auto intern_style = [&](GSHSCENE_Stroke_Style st, std::vector<double> dashes = {}) {
    st.dash_count = dashes.size();
    st.dashes = dashes.empty() ? nullptr : dashes.data();
    const GSHSCENE_Resource * r = nullptr;
    EXPECT_EQ(gshscene_store_intern_stroke_style(s.store, &st, &r), GSHSCENE_OK);
    s.held.push_back(r);
    return r;
  };
  GSHSCENE_Stroke_Style a;
  gshscene_stroke_style_init(&a);
  GSHSCENE_Stroke_Style b = a;
  b.width = 2.0;
  b.width_space = GSHSCENE_STROKE_WIDTH_DEVICE;
  b.join = GSHSCENE_STROKE_JOIN_ROUND;
  b.cap = GSHSCENE_STROKE_CAP_ROUND;
  GSHSCENE_Stroke_Style z = a;
  z.width = 0.0;
  GSHSCENE_Stroke_Style c = a;
  c.width = 1.5;
  c.join = GSHSCENE_STROKE_JOIN_BEVEL;
  c.cap = GSHSCENE_STROKE_CAP_SQUARE;
  c.degenerate = GSHSCENE_STROKE_DEGENERATE_OMIT;
  c.dash_offset = -0.5;
  c.dash_scope = GSHSCENE_STROKE_DASH_PATH;
  c.alignment = GSHSCENE_STROKE_ALIGN_INSIDE;
  c.alignment_rule = GSHGEOM_FILL_EVEN_ODD;
  const GSHSCENE_Resource * sa = intern_style(a);
  const GSHSCENE_Resource * sb = intern_style(b);
  const GSHSCENE_Resource * sz = intern_style(z);
  const GSHSCENE_Resource * sc = intern_style(c, {1.0, 2.0, 3.0});
  EXPECT_EQ(dump_id(sa), 1u) << "the generator's ids: a fresh store, in this order";
  EXPECT_EQ(dump_id(sc), 4u);
  GSHSCENE_Paint red = solid(1, 0, 0);
  GSHSCENE_Paint blue = solid(0, 0, 1, 0.5);
  GSHSCENE_List * l = s.open();
  EXPECT_EQ(gshscene_list_stroke(l, s.sq(2, 2, 8), sa, nullptr, &red, 0, 0.0), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_stroke(l, s.sq(10, 4, 6), sb, nullptr, &blue, 0, 0.0), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_stroke(l, s.sq(20, 20, 6), sa, nullptr, &red, 0, 0.0), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_stroke(l, s.sq(30, 2, 4), sz, nullptr, &red, 0, 0.0), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_stroke(l, s.sq(40, 40, 4), sc, nullptr, &red, 0, 0.0), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_close(l), GSHSCENE_OK);
  return l;
}

}  // namespace

TEST(DumpSink, TheStrokeRecordsAreTheGeneratorsInEachConfiguration) {
  struct Case {
    const char * what;
    GSHSCENE_Dump_Sink_Config config;
    const char * dump;
    uint64_t output;
    uint64_t report;
  } cases[] = {
      {"every feature native", config_default(), sink_known::kStrokeStreamDump, sink_known::kStrokeStreamOutputHash,
          sink_known::kStrokeStreamReportHash},
      {"a writer's set, the rest expanded", config_writer_like(), sink_known::kStrokeWriterDump,
          sink_known::kStrokeWriterOutputHash, sink_known::kStrokeWriterReportHash},
      {"a toolpath's set, the rest refused", config_toolpath_like(), sink_known::kStrokeToolpathDump,
          sink_known::kStrokeToolpathOutputHash, sink_known::kStrokeToolpathReportHash},
  };
  EXPECT_EQ(config_writer_like().stream_caps.stroke_native, sink_known::kStrokeWriterNative);
  EXPECT_EQ(config_toolpath_like().stream_caps.stroke_native, sink_known::kStrokeToolpathNative);
  for (const Case & c : cases) {
    Scene s;
    const GSHSCENE_List * list = stroke_list(s);
    EXPECT_EQ(gshscene_list_hash(list), sink_known::kStrokeListHash) << c.what;
    SinkRef sink(make_with(c.config, nullptr, nullptr));
    auto stream = make_stream(GSHSCENE_UNIT_MILLIMETER);
    gshgeom_map_scale(2, 0.5, 0.5, 1.0, &stream->target.map);
    ReportRef report;
    Rendered r = render_job(sink.sink, request_for(list, *stream, report.report));
    ASSERT_EQ(r.result, GSHSCENE_OK) << c.what;
    EXPECT_EQ(stream->bytes, c.dump) << c.what;
    EXPECT_EQ(r.output, c.output) << c.what;
    EXPECT_EQ(gshscene_report_hash(report.report), c.report) << c.what;
  }
  // The toolpath's report, in full: each refusal names the features the pen lacks.
  Scene s;
  const GSHSCENE_List * list = stroke_list(s);
  SinkRef sink(make_with(config_toolpath_like(), nullptr, nullptr));
  auto stream = make_stream(GSHSCENE_UNIT_MILLIMETER);
  gshgeom_map_scale(2, 0.5, 0.5, 1.0, &stream->target.map);
  ReportRef report;
  ASSERT_EQ(render_job(sink.sink, request_for(list, *stream, report.report)).result, GSHSCENE_OK);
  EXPECT_EQ(report_dump(report.report), with_bytes(sink_known::kStrokeToolpathReportDump, report.report));
  // Under strict the toolpath's planned refusals fail the render before the sink is called.
  auto strict_stream = make_stream(GSHSCENE_UNIT_MILLIMETER);
  GSHSCENE_Render_Request strict = request_for(list, *strict_stream, report.report);
  strict.flags = GSHSCENE_RENDER_STRICT;
  EXPECT_EQ(render_job(sink.sink, strict).result, GSHSCENE_ERR_REFUSED);
  EXPECT_TRUE(strict_stream->bytes.empty()) << "the target is untouched";
}

TEST(DumpSink, TheStrokeRecordsOnARasterAreTheGenerators) {
  Scene s;
  const GSHSCENE_List * list = stroke_list(s);
  Log log;
  GSHSCENE_Dump_Sink_Config c = config_default();
  c.log = &log.writer;
  SinkRef sink(make_with(c, nullptr, nullptr));
  auto raster = make_raster();
  ReportRef report;
  Rendered r = render_job(sink.sink, request_for(list, *raster, report.report));
  ASSERT_EQ(r.result, GSHSCENE_OK);
  EXPECT_EQ(log.text, sink_known::kStrokeRasterDump);
  EXPECT_EQ(r.output, sink_known::kStrokeRasterOutputHash);
  EXPECT_EQ(raster->snapshot(), sink_known::kStrokeRasterPixelsHash);
}

// Color-paint story P5 (PH3, PH6, PH8): the placeholder records and the report entries in the test sink's configurations,
// restated by tools/gen-sink-vectors.py.  Every configuration says the same, whatever its caps claim.
namespace {

const GSHSCENE_List * placeholder_list(Scene & s) {
  GSHSCENE_Paint red = solid(1, 0, 0);
  GSHSCENE_Paint blue = solid(0, 0, 1, 0.5);
  GSHGEOM_Map move;
  gshgeom_map_translate(2, 3.0, 4.0, 0.0, &move);
  const double box_a[4] = {0.0, 0.0, 5.0, 5.0};
  const double box_c[4] = {-1.0, -2.0, 3.0, 4.0};
  const uint16_t colr = GSHSCENE_PLACEHOLDER_SOURCE_COLR;
  GSHSCENE_List * l = s.open();
  EXPECT_EQ(gshscene_list_fill(l, s.sq(2, 2, 8), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_placeholder(l, colr, GSHSCENE_PLACEHOLDER_COLR_UNBOUNDED, 0, box_a, &move, 0, 0.0), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_placeholder(l, colr, GSHSCENE_PLACEHOLDER_COLR_WALK_LIMIT, 1, nullptr, nullptr, 2, 0.0), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_fill(l, s.sq(20, 20, 6), nullptr, GSHGEOM_FILL_NONZERO, &blue, 0, 0.0), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_placeholder(l, colr, GSHSCENE_PLACEHOLDER_COLR_NO_RECORD, 0, box_c, nullptr, 0, 0.0), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_close(l), GSHSCENE_OK);
  return l;
}

}  // namespace

TEST(DumpSink, ThePlaceholderRecordsAndEntriesAreTheGeneratorsInEveryConfiguration) {
  const GSHSCENE_Dump_Sink_Config configs[] = {config_default(), config_writer_like(), config_toolpath_like(), config_narrow()};
  for (const GSHSCENE_Dump_Sink_Config & config : configs) {
    Scene s;
    const GSHSCENE_List * list = placeholder_list(s);
    EXPECT_EQ(gshscene_list_hash(list), sink_known::kPlaceholderListHash);
    SinkRef sink(make_with(config, nullptr, nullptr));
    auto stream = make_stream(GSHSCENE_UNIT_MILLIMETER);
    gshgeom_map_scale(2, 0.5, 0.5, 1.0, &stream->target.map);
    ReportRef report;
    Rendered r = render_job(sink.sink, request_for(list, *stream, report.report));
    ASSERT_EQ(r.result, GSHSCENE_OK);
    EXPECT_EQ(stream->bytes, sink_known::kPlaceholderStreamDump);
    EXPECT_EQ(r.output, sink_known::kPlaceholderStreamOutputHash);
    EXPECT_EQ(gshscene_report_hash(report.report), sink_known::kPlaceholderReportHash);
    EXPECT_EQ(report_dump(report.report), with_bytes(sink_known::kPlaceholderReportDump, report.report));
    // Strict stops before the sink is called: the refused ones are planned.
    auto strict_stream = make_stream(GSHSCENE_UNIT_MILLIMETER);
    ReportRef strict_report;
    GSHSCENE_Render_Request strict = request_for(list, *strict_stream, strict_report.report);
    strict.flags = GSHSCENE_RENDER_STRICT;
    EXPECT_EQ(render_job(sink.sink, strict).result, GSHSCENE_ERR_REFUSED);
    EXPECT_TRUE(strict_stream->bytes.empty()) << "the target is untouched";
  }
}

TEST(DumpSink, ThePlaceholderRecordsOnARasterAreTheGenerators) {
  Scene s;
  const GSHSCENE_List * list = placeholder_list(s);
  Log log;
  GSHSCENE_Dump_Sink_Config c = config_default();
  c.log = &log.writer;
  SinkRef sink(make_with(c, nullptr, nullptr));
  auto raster = make_raster();
  ReportRef report;
  Rendered r = render_job(sink.sink, request_for(list, *raster, report.report));
  ASSERT_EQ(r.result, GSHSCENE_OK);
  EXPECT_EQ(log.text, sink_known::kPlaceholderRasterDump);
  EXPECT_EQ(r.output, sink_known::kPlaceholderRasterOutputHash);
  EXPECT_EQ(raster->snapshot(), sink_known::kPlaceholderRasterPixelsHash) << "a placeholder stamps nothing";
  EXPECT_EQ(gshscene_report_hash(report.report), sink_known::kPlaceholderReportHash);
}

TEST(DumpSink, ASinkThatClaimsEveryKindAndOneThatClaimsNoneReportAPlaceholderAlike) {
  // PH3: no item_kinds bit is needed or consulted.  A list of placeholders alone is all a sink that draws nothing can
  // be given and not refuse for its kinds.
  auto entries_of_config = [&](const GSHSCENE_Dump_Sink_Config & config, std::vector<std::vector<size_t>> * rows) {
    Scene s;
    GSHSCENE_List * l = s.open();
    const double box[4] = {0.0, 0.0, 1.0, 1.0};
    EXPECT_EQ(gshscene_list_placeholder(l, 1, 1, 0, box, nullptr, 0, 0.0), GSHSCENE_OK);
    EXPECT_EQ(gshscene_list_placeholder(l, 1, 2, 1, nullptr, nullptr, 0, 0.0), GSHSCENE_OK);
    EXPECT_EQ(gshscene_list_close(l), GSHSCENE_OK);
    SinkRef sink(make_with(config, nullptr, nullptr));
    auto stream = make_stream(GSHSCENE_UNIT_MILLIMETER);
    ReportRef report;
    EXPECT_EQ(render_job(sink.sink, request_for(l, *stream, report.report)).result, GSHSCENE_OK);
    for (size_t i = 0; i < gshscene_report_count(report.report); i++) {
      GSHSCENE_Report_Entry e{};
      EXPECT_EQ(gshscene_report_entry(report.report, i, &e), GSHSCENE_OK);
      rows->push_back({(size_t)e.entry_class, (size_t)e.reason, e.second, e.chain_count ? e.chain[0] : 99});
    }
  };
  GSHSCENE_Dump_Sink_Config all = config_default();
  all.stream_caps.item_kinds = 0xffffffffu;
  GSHSCENE_Dump_Sink_Config none = config_default();
  none.stream_caps.item_kinds = 0;
  std::vector<std::vector<size_t>> a, b;
  entries_of_config(all, &a);
  entries_of_config(none, &b);
  ASSERT_EQ(a.size(), 2u);
  EXPECT_EQ(a, b);
  EXPECT_EQ(a[0], (std::vector<size_t>{GSHSCENE_ENTRY_REFUSED, GSHSCENE_REASON_PLACEHOLDER, (size_t)65537, 0}));
  EXPECT_EQ(a[1], (std::vector<size_t>{GSHSCENE_ENTRY_APPROXIMATED, GSHSCENE_REASON_PLACEHOLDER, (size_t)65538, 1}));
}

namespace {

/** The outline hash of a square's stroke as shape-geometry gives it, called directly: the style copied field by field. */
uint64_t direct_outline(double x, double y, double size, const GSHSCENE_Stroke_Style & st, const std::vector<double> & dashes,
    double scale, const GSHGEOM_Map * pixels_map = nullptr) {
  GSHGEOM_Stroke g;
  gshgeom_stroke_init(&g);
  g.width = st.width;
  g.width_space = st.width_space;
  g.join = st.join;
  g.miter_limit = st.miter_limit;
  g.cap = st.cap;
  g.degenerate = st.degenerate;
  g.dash_count = dashes.size();
  g.dashes = dashes.empty() ? nullptr : dashes.data();
  g.dash_offset = st.dash_offset;
  g.dash_scope = st.dash_scope;
  g.alignment = st.alignment;
  g.alignment_rule = st.alignment_rule;
  // The canonical stroke's canonical form (SK3) for the style the fixture interns: a butt cap resets nothing here.
  GSHGEOM_Map map;
  gshgeom_map_scale(2, scale, scale, 1.0, &map);
  if (pixels_map) {
    map = *pixels_map;
  }
  GSHGEOM_Map canon;
  int64_t sx = 0;
  int64_t sy = 0;
  EXPECT_EQ(gshgeom_stroke_canonical_map(&map, &canon, &sx, &sy), GSHGEOM_OK);
  GSHGEOM_Path * p = nullptr;
  EXPECT_EQ(gshgeom_path_create(nullptr, nullptr, 2, &p), GSHGEOM_OK);
  GSHGEOM_Point a = {x, y, 0.0};
  GSHGEOM_Point b = {x + size, y, 0.0};
  GSHGEOM_Point c = {x + size, y + size, 0.0};
  GSHGEOM_Point d = {x, y + size, 0.0};
  gshgeom_path_move_to(p, a);
  gshgeom_path_line_to(p, b);
  gshgeom_path_line_to(p, c);
  gshgeom_path_line_to(p, d);
  gshgeom_path_close(p);
  GSHGEOM_Stroke_Outline * o = nullptr;
  EXPECT_EQ(gshgeom_stroke_expand(p, &g, &canon, nullptr, nullptr, &o), GSHGEOM_OK);
  uint64_t h = gshgeom_stroke_outline_hash(o);
  gshgeom_stroke_outline_destroy(o);
  gshgeom_path_destroy(p);
  return h;
}

}  // namespace

TEST(DumpSink, TheOutlineFieldIsShapeGeometrysHashOfTheCanonicalExpansion) {
  // SC10: the field is gshgeom_stroke_outline_hash of the expansion at the canonical map of the composed map in pixels,
  // checked here against shape-geometry called directly, whatever the generator's committed values say.
  Scene s;
  const GSHSCENE_List * list = stroke_list(s);
  GSHSCENE_Stroke_Style a;
  gshscene_stroke_style_init(&a);
  GSHSCENE_Stroke_Style b = a;
  b.width = 2.0;
  b.width_space = GSHSCENE_STROKE_WIDTH_DEVICE;
  b.join = GSHSCENE_STROKE_JOIN_ROUND;
  b.cap = GSHSCENE_STROKE_CAP_ROUND;
  GSHSCENE_Stroke_Style c = a;
  c.width = 1.5;
  c.join = GSHSCENE_STROKE_JOIN_BEVEL;
  c.cap = GSHSCENE_STROKE_CAP_SQUARE;
  c.degenerate = GSHSCENE_STROKE_DEGENERATE_OMIT;
  c.dash_offset = -0.5;
  c.dash_scope = GSHSCENE_STROKE_DASH_PATH;
  c.alignment = GSHSCENE_STROKE_ALIGN_INSIDE;
  c.alignment_rule = GSHGEOM_FILL_EVEN_ODD;
  struct Want {
    int index;
    double x, y, size;
    const GSHSCENE_Stroke_Style * style;
    std::vector<double> dashes;
  } wants[] = {{0, 2, 2, 8, &a, {}}, {1, 10, 4, 6, &b, {}}, {2, 20, 20, 6, &a, {}},
      {4, 40, 40, 4, &c, {1.0, 2.0, 3.0, 1.0, 2.0, 3.0}}};
  for (int kind : {0, 1}) {
    SinkRef sink(make_with(config_default(), nullptr, nullptr));
    ReportRef report;
    Log log;
    GSHSCENE_Dump_Sink_Config cfg = config_default();
    cfg.log = &log.writer;
    SinkRef raster_sink(make_with(cfg, nullptr, nullptr));
    std::string text;
    double scale = 1.0;
    if (kind == 0) {
      auto raster = make_raster();
      ASSERT_EQ(render_job(raster_sink.sink, request_for(list, *raster, report.report)).result, GSHSCENE_OK);
      text = log.text;
    } else {
      auto stream = make_stream(GSHSCENE_UNIT_MILLIMETER);
      gshgeom_map_scale(2, 0.5, 0.5, 1.0, &stream->target.map);
      ASSERT_EQ(render_job(sink.sink, request_for(list, *stream, report.report)).result, GSHSCENE_OK);
      text = stream->bytes;
      scale = 0.5 / gshscene_stroke_pixel_size(GSHSCENE_UNIT_MILLIMETER);
    }
    for (const Want & w : wants) {
      char want[40];
      std::snprintf(want, sizeof want, "outline=%016llx",
          (unsigned long long)direct_outline(w.x, w.y, w.size, *w.style, w.dashes, scale));
      std::string line = "U " + std::to_string(w.index) + " K ";
      size_t at = text.find(line);
      ASSERT_NE(at, std::string::npos) << text;
      size_t end = text.find('\n', at);
      EXPECT_NE(text.substr(at, end - at).find(want), std::string::npos)
          << "unit " << w.index << " kind " << kind << ": " << text.substr(at, end - at) << " wants " << want;
    }
  }
}

TEST(DumpSink, TheOutlineFieldFollowsAPixelTargetsMapAndTheCanonicalSplitOfItsTranslation) {
  // The same square strokes under a pixel target whose map scales and moves by a whole and a fractional part: the field
  // is the hash of the expansion at the canonical map of that map (the whole part of the move is split off), not of
  // the identity and not of the map as it stands.
  Scene s;
  const GSHSCENE_List * list = stroke_list(s);
  GSHSCENE_Stroke_Style a;
  gshscene_stroke_style_init(&a);
  GSHGEOM_Map scale;
  gshgeom_map_scale(2, 1.5, 1.5, 1.0, &scale);
  GSHGEOM_Map move;
  gshgeom_map_translate(2, 37.25, -11.5, 0.0, &move);
  GSHGEOM_Map target;
  ASSERT_EQ(gshgeom_map_compose(&move, &scale, &target), GSHGEOM_OK);
  SinkRef sink(make_with(config_default(), nullptr, nullptr));
  auto stream = make_stream(GSHSCENE_UNIT_PIXEL);
  stream->target.map = target;
  ReportRef report;
  ASSERT_EQ(render_job(sink.sink, request_for(list, *stream, report.report)).result, GSHSCENE_OK);
  char want[40];
  std::snprintf(want, sizeof want, "outline=%016llx", (unsigned long long)direct_outline(2, 2, 8, a, {}, 1.0, &target));
  const std::string line = "U 0 K ";
  const size_t at = stream->bytes.find(line);
  ASSERT_NE(at, std::string::npos) << stream->bytes;
  const size_t end = stream->bytes.find('\n', at);
  EXPECT_NE(stream->bytes.substr(at, end - at).find(want), std::string::npos)
      << stream->bytes.substr(at, end - at) << " wants " << want;
  // The map matters: the identity's and the scale-only map's hashes are other numbers.
  EXPECT_NE(direct_outline(2, 2, 8, a, {}, 1.0, &target), direct_outline(2, 2, 8, a, {}, 1.0));
  EXPECT_NE(direct_outline(2, 2, 8, a, {}, 1.0, &target), direct_outline(2, 2, 8, a, {}, 1.5));
}

namespace {

/** The `outline=` field of the first stroke record of @p text, or empty. */
std::string outline_field(const std::string & text) {
  size_t at = text.find(" outline=");
  if (at == std::string::npos) {
    return "";
  }
  size_t end = text.find('\n', at);
  return text.substr(at + 9, end - at - 9);
}

/** The hash of the expansion of the path @p p under @p style at the identity map in pixels, shape-geometry called directly. */
uint64_t direct_path_outline(const GSHGEOM_Path * p, const GSHSCENE_Resource * style) {
  GSHGEOM_Stroke g;
  EXPECT_EQ(gshscene_resource_stroke_geometry(style, &g), GSHSCENE_OK);
  GSHGEOM_Map id;
  gshgeom_map_identity(2, &id);
  GSHGEOM_Map canon;
  int64_t sx = 0;
  int64_t sy = 0;
  EXPECT_EQ(gshgeom_stroke_canonical_map(&id, &canon, &sx, &sy), GSHGEOM_OK);
  GSHGEOM_Stroke_Outline * o = nullptr;
  EXPECT_EQ(gshgeom_stroke_expand(p, &g, &canon, nullptr, nullptr, &o), GSHGEOM_OK);
  uint64_t h = gshgeom_stroke_outline_hash(o);
  gshgeom_stroke_outline_destroy(o);
  return h;
}

}  // namespace

TEST(DumpSink, AStrokeOfARunRecordsTheHashOfTheExpansionOfItsCenterlineAndAnotherConfigurationMayNotStrokeRuns) {
  // ST10: `outline=` is the hash of the expansion of ST1's path at the canonical map, exactly as for a path; a
  // configuration that does not say STROKE_RUNS refuses the stroke in the plan, for its centerline (ST5).
  Scene s;
  GSHSCENE_Stroke_Style st;
  gshscene_stroke_style_init(&st);
  st.width = 1.5;
  st.join = GSHSCENE_STROKE_JOIN_ROUND; // a pen follows it: round join and butt cap are native there
  const GSHSCENE_Resource * style = nullptr;
  ASSERT_EQ(gshscene_store_intern_stroke_style(s.store, &st, &style), GSHSCENE_OK);
  s.held.push_back(style);
  GSHSCENE_Paint red = solid(1, 0, 0);
  const GSHSCENE_Resource * text = s.glyphs(s.face(), {1, 2}, 8.0, GSHSCENE_HINT_NONE);
  GSHSCENE_List * l = s.open();
  ASSERT_EQ(gshscene_list_stroke(l, text, style, nullptr, &red, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_close(l), GSHSCENE_OK);
  // The centerline is ST1's path, interned as a path of its own: a stroke of it is the same stroke (ST11).
  GSHGEOM_Path * centerline = nullptr;
  ASSERT_EQ(gshscene_glyph_run_centerline(text, nullptr, nullptr, &centerline, nullptr), GSHSCENE_OK);
  const GSHSCENE_Resource * as_path = nullptr;
  ASSERT_EQ(gshscene_store_intern_path(s.store, centerline, &as_path), GSHSCENE_OK);
  s.held.push_back(as_path);
  GSHSCENE_List * lp = s.open();
  ASSERT_EQ(gshscene_list_stroke(lp, as_path, style, nullptr, &red, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_close(lp), GSHSCENE_OK);
  char want[40];
  std::snprintf(want, sizeof want, "%016llx", (unsigned long long)direct_path_outline(centerline, style));
  gshgeom_path_destroy(centerline);
  for (const GSHSCENE_Dump_Sink_Config & config : {config_default(), config_writer_like(), config_toolpath_like()}) {
    SinkRef sink(make_with(config, nullptr, nullptr));
    auto stream = make_stream(GSHSCENE_UNIT_PIXEL);
    ReportRef report;
    ASSERT_EQ(render_job(sink.sink, request_for(l, *stream, report.report)).result, GSHSCENE_OK);
    EXPECT_NE(stream->bytes.find(" K res=glyph-run:"), std::string::npos) << stream->bytes;
    EXPECT_EQ(outline_field(stream->bytes), want) << stream->bytes;
    EXPECT_EQ(stream->bytes.find(" Y "), std::string::npos) << "a stroke takes no route: no glyph record (ST10)";
    EXPECT_EQ(entries(report.report).size(), 0u);
    auto stream_p = make_stream(GSHSCENE_UNIT_PIXEL);
    ReportRef report_p;
    ASSERT_EQ(render_job(sink.sink, request_for(lp, *stream_p, report_p.report)).result, GSHSCENE_OK);
    EXPECT_EQ(outline_field(stream_p->bytes), want) << "the stroke of the run is the stroke of its path";
  }
  SinkRef pen(make_with(config_no_run_strokes(), nullptr, nullptr));
  auto stream2 = make_stream(GSHSCENE_UNIT_PIXEL);
  ReportRef report2;
  ASSERT_EQ(render_job(pen.sink, request_for(l, *stream2, report2.report)).result, GSHSCENE_OK);
  EXPECT_EQ(stream2->bytes.find(" K res="), std::string::npos) << "refused in the plan, never recorded";
  GSHSCENE_Report_Summary sum2{};
  ASSERT_EQ(gshscene_report_summary(report2.report, &sum2), GSHSCENE_OK);
  ASSERT_EQ(sum2.by_class[GSHSCENE_ENTRY_REFUSED], 1u);
  GSHSCENE_Report_Entry e;
  ASSERT_EQ(gshscene_report_entry(report2.report, 0, &e), GSHSCENE_OK);
  EXPECT_EQ(e.reason, GSHSCENE_REASON_STROKE_CENTERLINE);
  // A run from outlines is a centerline too.
  GSHSCENE_Glyph oglyphs[2] = {{1, 0.0, 0.0, s.sq(0, 0, 4)}, {2, 7.0, 1.0, s.sq(0, 0, 3)}};
  GSHSCENE_Glyph_Run orun{};
  orun.source = GSHSCENE_GLYPHS_FROM_OUTLINES;
  orun.glyph_count = 2;
  orun.glyphs = oglyphs;
  const GSHSCENE_Resource * otext = nullptr;
  ASSERT_EQ(gshscene_store_intern_glyph_run(s.store, &orun, &otext), GSHSCENE_OK);
  s.held.push_back(otext);
  GSHSCENE_List * lo = s.open();
  ASSERT_EQ(gshscene_list_stroke(lo, otext, style, nullptr, &red, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_close(lo), GSHSCENE_OK);
  SinkRef full(make_with(config_default(), nullptr, nullptr));
  auto stream3 = make_stream(GSHSCENE_UNIT_PIXEL);
  ReportRef report3;
  ASSERT_EQ(render_job(full.sink, request_for(lo, *stream3, report3.report)).result, GSHSCENE_OK);
  EXPECT_EQ(outline_field(stream3->bytes).size(), 16u) << stream3->bytes;
}

TEST(DumpSink, AGlyphOfAStrokedRunTheProviderCannotGiveIsANoteAndAnUnboundFaceIsRefusedByThePlan) {
  Scene s;
  GSHSCENE_Stroke_Style st;
  gshscene_stroke_style_init(&st);
  st.width = 1.0;
  const GSHSCENE_Resource * style = nullptr;
  ASSERT_EQ(gshscene_store_intern_stroke_style(s.store, &st, &style), GSHSCENE_OK);
  s.held.push_back(style);
  GSHSCENE_Paint red = solid(1, 0, 0);
  // Glyph 4 is corrupt: its note (second = 1) is reported; the others are stroked, as in the path of the two.
  const GSHSCENE_Resource * face = s.face();
  auto make_run = [&](const GSHSCENE_Resource * f, std::vector<GSHSCENE_Glyph> g, uint32_t mode) {
    GSHSCENE_Glyph_Run run{};
    run.source = GSHSCENE_GLYPHS_FROM_FONT;
    run.face = f;
    run.size = 8.0;
    run.hint_mode = mode;
    run.glyph_count = g.size();
    run.glyphs = g.data();
    const GSHSCENE_Resource * r = nullptr;
    EXPECT_EQ(gshscene_store_intern_glyph_run(s.store, &run, &r), GSHSCENE_OK);
    s.held.push_back(r);
    return r;
  };
  const GSHSCENE_Resource * three =
      make_run(face, {{1, 2.0, 40.0, nullptr}, {4, 13.0, 40.0, nullptr}, {2, 24.0, 40.0, nullptr}}, GSHSCENE_HINT_NONE);
  const GSHSCENE_Resource * two =
      make_run(face, {{1, 2.0, 40.0, nullptr}, {2, 24.0, 40.0, nullptr}}, GSHSCENE_HINT_NONE);
  GSHSCENE_List * la = s.open();
  ASSERT_EQ(gshscene_list_stroke(la, three, style, nullptr, &red, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_close(la), GSHSCENE_OK);
  GSHSCENE_List * lb = s.open();
  ASSERT_EQ(gshscene_list_stroke(lb, two, style, nullptr, &red, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_close(lb), GSHSCENE_OK);
  SinkRef sink(make_with(config_default(), nullptr, nullptr));
  auto sa = make_stream(GSHSCENE_UNIT_PIXEL);
  ReportRef ra;
  ASSERT_EQ(render_job(sink.sink, request_for(la, *sa, ra.report)).result, GSHSCENE_OK);
  auto sb = make_stream(GSHSCENE_UNIT_PIXEL);
  ReportRef rb;
  ASSERT_EQ(render_job(sink.sink, request_for(lb, *sb, rb.report)).result, GSHSCENE_OK);
  EXPECT_EQ(outline_field(sa->bytes), outline_field(sb->bytes)) << "the corrupt glyph adds nothing";
  auto got = entries(ra.report);
  ASSERT_EQ(got.size(), 1u);
  EXPECT_EQ(got[0].entry_class, GSHSCENE_ENTRY_REFUSED);
  EXPECT_EQ(got[0].reason, GSHSCENE_REASON_GLYPH_UNAVAILABLE);
  EXPECT_EQ(got[0].second, 1u);
  EXPECT_EQ(entries(rb.report).size(), 0u);
  // Under strict a refused glyph stops the render at the item, before it is recorded.
  auto ss = make_stream(GSHSCENE_UNIT_PIXEL);
  ReportRef rs;
  GSHSCENE_Render_Request req = request_for(la, *ss, rs.report);
  req.flags = GSHSCENE_RENDER_STRICT;
  EXPECT_EQ(render_job(sink.sink, req).result, GSHSCENE_ERR_REFUSED);
  EXPECT_EQ(ss->bytes.find(" K res="), std::string::npos);
  // An unbound face: the plan refuses (ST5), whatever the hint mode; strict fails before the sink is called.
  const GSHSCENE_Resource * unbound = make_run(s.face(1, 0), {{1, 2.0, 40.0, nullptr}}, GSHSCENE_HINT_FONT_STRICT);
  GSHSCENE_List * lu = s.open();
  ASSERT_EQ(gshscene_list_stroke(lu, unbound, style, nullptr, &red, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_close(lu), GSHSCENE_OK);
  auto su = make_stream(GSHSCENE_UNIT_PIXEL);
  ReportRef ru;
  EXPECT_EQ(render_job(sink.sink, request_for(lu, *su, ru.report)).result, GSHSCENE_OK);
  auto gu = entries(ru.report);
  ASSERT_EQ(gu.size(), 1u);
  EXPECT_EQ(gu[0].entry_class, GSHSCENE_ENTRY_REFUSED);
  EXPECT_EQ(gu[0].reason, GSHSCENE_REASON_FACE_UNBOUND);
  EXPECT_EQ(su->bytes.find(" K res="), std::string::npos);
  auto su2 = make_stream(GSHSCENE_UNIT_PIXEL);
  ReportRef ru2;
  GSHSCENE_Render_Request req2 = request_for(lu, *su2, ru2.report);
  req2.flags = GSHSCENE_RENDER_STRICT;
  EXPECT_EQ(render_job(sink.sink, req2).result, GSHSCENE_ERR_REFUSED);
  EXPECT_EQ(su2->bytes.size(), 0u) << "strict failed before the target was touched";
}

TEST(DumpSink, AStrokeOfARunNeedsNoHintStatusAndMakesNoFastTierCall) {
  // ST3: a strict-hinted run at a hinting size on a grid-aligned map is stroked on the general route alone.
  Scene s;
  GSHSCENE_Stroke_Style st;
  gshscene_stroke_style_init(&st);
  st.width = 1.0;
  const GSHSCENE_Resource * style = nullptr;
  ASSERT_EQ(gshscene_store_intern_stroke_style(s.store, &st, &style), GSHSCENE_OK);
  s.held.push_back(style);
  GSHSCENE_Paint red = solid(1, 0, 0);
  const GSHSCENE_Resource * text = s.glyphs(s.face(), {1, 2}, 16.0, GSHSCENE_HINT_FONT_STRICT);
  GSHSCENE_List * l = s.open();
  ASSERT_EQ(gshscene_list_stroke(l, text, style, nullptr, &red, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_close(l), GSHSCENE_OK);
  SinkRef sink(make_with(config_default(), nullptr, nullptr));
  auto stream = make_stream(GSHSCENE_UNIT_PIXEL);
  ReportRef report;
  ASSERT_EQ(render_job(sink.sink, request_for(l, *stream, report.report)).result, GSHSCENE_OK);
  EXPECT_EQ(entries(report.report).size(), 0u);
  EXPECT_EQ(gcu_atomic_size_load(&s.provider.fast_calls), 0u);
  EXPECT_GT(gcu_atomic_size_load(&s.provider.outline_calls), 0u);
}

TEST(DumpSink, AStrokeOfARunHasNoCenterlineForAHostilePathAndOneOfItIsRefusedAsTheSinksLimit) {
  // A zigzag of 60000 segments under a wide round-join stroke expands past the sink's cap of points: the sink's own limit.
  {
    Scene s;
    GSHGEOM_Path * p = nullptr;
    ASSERT_EQ(gshgeom_path_create(nullptr, nullptr, 2, &p), GSHGEOM_OK);
    gshgeom_path_move_to(p, GSHGEOM_Point{0, 0, 0});
    for (int i = 1; i <= 60000; i++) {
      gshgeom_path_line_to(p, GSHGEOM_Point{(double)i * 0.01, (i % 2) ? 5.0 : 0.0, 0});
    }
    const GSHSCENE_Resource * path = nullptr;
    ASSERT_EQ(gshscene_store_intern_path(s.store, p, &path), GSHSCENE_OK);
    gshgeom_path_destroy(p);
    s.held.push_back(path);
    GSHSCENE_Stroke_Style st;
    gshscene_stroke_style_init(&st);
    st.width = 3.0;
    st.join = GSHSCENE_STROKE_JOIN_ROUND;
    st.cap = GSHSCENE_STROKE_CAP_ROUND;
    const GSHSCENE_Resource * style = nullptr;
    ASSERT_EQ(gshscene_store_intern_stroke_style(s.store, &st, &style), GSHSCENE_OK);
    s.held.push_back(style);
    GSHSCENE_Paint red = solid(1, 0, 0);
    GSHSCENE_List * l = s.open();
    ASSERT_EQ(gshscene_list_stroke(l, path, style, nullptr, &red, 0, 0.0), GSHSCENE_OK);
    ASSERT_EQ(gshscene_list_close(l), GSHSCENE_OK);
    SinkRef sink(make_with(config_default(), nullptr, nullptr));
    auto stream = make_stream(GSHSCENE_UNIT_PIXEL);
    ReportRef report;
    ASSERT_EQ(render_job(sink.sink, request_for(l, *stream, report.report)).result, GSHSCENE_OK);
    EXPECT_NE(stream->bytes.find(" X class=" + std::to_string((int)GSHSCENE_ENTRY_REFUSED) + " reason=" +
                  std::to_string((int)GSHSCENE_REASON_RESOURCE_LIMIT)),
        std::string::npos)
        << stream->bytes;
    EXPECT_EQ(stream->bytes.find(" K res="), std::string::npos);
    // Under strict the refusal stops the render there.
    auto strict_stream = make_stream(GSHSCENE_UNIT_PIXEL);
    ReportRef strict_report;
    GSHSCENE_Render_Request strict = request_for(l, *strict_stream, strict_report.report);
    strict.flags = GSHSCENE_RENDER_STRICT;
    EXPECT_EQ(render_job(sink.sink, strict).result, GSHSCENE_ERR_REFUSED);
  }
}

// A zigzag of @p segments under a wide round-join stroke, rendered to a stream by a sink whose cap of stroke points is
// @p max_stroke_points (0 is the default).  True when the stroke was drawn, false when it was refused as the sink's limit.
static bool zigzag_stroke_drawn(int segments, size_t max_stroke_points) {
  Scene s;
  GSHGEOM_Path * p = nullptr;
  EXPECT_EQ(gshgeom_path_create(nullptr, nullptr, 2, &p), GSHGEOM_OK);
  gshgeom_path_move_to(p, GSHGEOM_Point{0, 0, 0});
  for (int i = 1; i <= segments; i++) {
    gshgeom_path_line_to(p, GSHGEOM_Point{(double)i * 0.01, (i % 2) ? 5.0 : 0.0, 0});
  }
  const GSHSCENE_Resource * path = nullptr;
  EXPECT_EQ(gshscene_store_intern_path(s.store, p, &path), GSHSCENE_OK);
  gshgeom_path_destroy(p);
  s.held.push_back(path);
  GSHSCENE_Stroke_Style st;
  gshscene_stroke_style_init(&st);
  st.width = 3.0;
  st.join = GSHSCENE_STROKE_JOIN_ROUND;
  st.cap = GSHSCENE_STROKE_CAP_ROUND;
  const GSHSCENE_Resource * style = nullptr;
  EXPECT_EQ(gshscene_store_intern_stroke_style(s.store, &st, &style), GSHSCENE_OK);
  s.held.push_back(style);
  GSHSCENE_Paint red = solid(1, 0, 0);
  GSHSCENE_List * l = s.open();
  EXPECT_EQ(gshscene_list_stroke(l, path, style, nullptr, &red, 0, 0.0), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_close(l), GSHSCENE_OK);
  GSHSCENE_Dump_Sink_Config c = config_default();
  c.max_stroke_points = max_stroke_points;
  SinkRef sink(make_with(c, nullptr, nullptr));
  auto stream = make_stream(GSHSCENE_UNIT_PIXEL);
  ReportRef report;
  EXPECT_EQ(render_job(sink.sink, request_for(l, *stream, report.report)).result, GSHSCENE_OK);
  bool refused = stream->bytes.find(" reason=" + std::to_string((int)GSHSCENE_REASON_RESOURCE_LIMIT)) != std::string::npos;
  bool drawn = stream->bytes.find(" K res=") != std::string::npos;
  EXPECT_NE(refused, drawn) << stream->bytes;
  return drawn;
}

TEST(DumpSink, AStrokeIsRefusedByItsCapOfPointsAndNotByTheBytesItTakes) {
  // The cap is a count of points, which is the same on every target; the bytes an expansion takes differ with the word size
  // and decide nothing.  200 segments are drawn by default and refused under a cap of 1000 points; 8000 are refused by
  // default (past 131072 points) and drawn under a cap of eight times that.
  EXPECT_TRUE(zigzag_stroke_drawn(200, 0));
  EXPECT_TRUE(zigzag_stroke_drawn(200, 131072)) << "0 is the default, 131072";
  EXPECT_FALSE(zigzag_stroke_drawn(200, 1000));
  EXPECT_FALSE(zigzag_stroke_drawn(8000, 0));
  EXPECT_TRUE(zigzag_stroke_drawn(8000, 1048576));
}

TEST(DumpSink, ACapOfStrokePointsTooLargeToGiveScratchIsRefusedAtCreation) {
  GSHSCENE_Dump_Sink_Config c = config_default();
  c.max_stroke_points = SIZE_MAX / 256;
  GSHSCENE_Sink * sink = nullptr;
  EXPECT_EQ(gshscene_dump_sink_create(nullptr, nullptr, &c, &sink), GSHSCENE_ERR_INVALID);
  EXPECT_EQ(sink, nullptr);
}

TEST(DumpSink, AStrokePastTheExtentAndAStrokeOfAnUnboundFaceAreRefusedWhileDrawing) {
  Scene s;
  const GSHSCENE_List * list = stroke_list(s);
  GSHSCENE_Dump_Sink_Config c = config_default();
  c.max_extent = 9.0; // the first stroke's box is about 12 wide; the second's (device, round) is about 7
  Log log;
  c.log = &log.writer;
  SinkRef sink(make_with(c, nullptr, nullptr));
  auto raster = make_raster();
  ReportRef report;
  ASSERT_EQ(render_job(sink.sink, request_for(list, *raster, report.report)).result, GSHSCENE_OK);
  auto refused_record = [](GSHSCENE_Reason reason) {
    return " X class=" + std::to_string((int)GSHSCENE_ENTRY_REFUSED) + " reason=" + std::to_string((int)reason) + "\n";
  };
  EXPECT_NE(log.text.find(refused_record(GSHSCENE_REASON_RESOURCE_LIMIT)), std::string::npos)
      << "the refusal is recorded where it happened";
  // Under strict the refusal while drawing stops the render there (S6).
  auto strict_raster = make_raster();
  ReportRef strict_report;
  GSHSCENE_Render_Request strict = request_for(list, *strict_raster, strict_report.report);
  strict.flags = GSHSCENE_RENDER_STRICT;
  EXPECT_EQ(render_job(sink.sink, strict).result, GSHSCENE_ERR_REFUSED);
  auto es = entries(report.report);
  ASSERT_GE(es.size(), 1u);
  EXPECT_EQ(es[0].entry_class, GSHSCENE_ENTRY_REFUSED);
  EXPECT_EQ(es[0].reason, GSHSCENE_REASON_RESOURCE_LIMIT);
  EXPECT_EQ(es[0].chain[0], 0u);
  bool second_refused = false;
  for (const GSHSCENE_Report_Entry & e : es) {
    second_refused = second_refused || (e.chain[0] == 1u && e.entry_class == GSHSCENE_ENTRY_REFUSED);
  }
  EXPECT_FALSE(second_refused);
  // A run from an unbound face: the plan routes no stroke (SK7), so the sink refuses it, FACE_UNBOUND.
  Scene t;
  GSHSCENE_Stroke_Style st;
  gshscene_stroke_style_init(&st);
  st.join = GSHSCENE_STROKE_JOIN_ROUND;
  const GSHSCENE_Resource * style = nullptr;
  ASSERT_EQ(gshscene_store_intern_stroke_style(t.store, &st, &style), GSHSCENE_OK);
  t.held.push_back(style);
  GSHSCENE_List * l = t.open();
  GSHSCENE_Paint red = solid(1, 0, 0);
  ASSERT_EQ(gshscene_list_stroke(l, t.glyphs(t.face(1, 0), {1}, 8.0, GSHSCENE_HINT_FONT), style, nullptr, &red, 0, 0.0),
      GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_close(l), GSHSCENE_OK);
  Log log2;
  GSHSCENE_Dump_Sink_Config c2 = config_default();
  c2.log = &log2.writer;
  SinkRef full(make_with(c2, nullptr, nullptr));
  auto r2 = make_raster();
  ReportRef rep2;
  ASSERT_EQ(render_job(full.sink, request_for(l, *r2, rep2.report)).result, GSHSCENE_OK);
  auto e2 = entries(rep2.report);
  ASSERT_EQ(e2.size(), 1u);
  EXPECT_EQ(e2[0].entry_class, GSHSCENE_ENTRY_REFUSED);
  EXPECT_EQ(e2[0].reason, GSHSCENE_REASON_FACE_UNBOUND);
  EXPECT_NE(log2.text.find(refused_record(GSHSCENE_REASON_FACE_UNBOUND)), std::string::npos);
}

TEST(DumpSink, AStrokePastTheExtentInOneDirectionAloneIsRefused) {
  Scene s;
  GSHSCENE_Stroke_Style st;
  gshscene_stroke_style_init(&st);
  st.join = GSHSCENE_STROKE_JOIN_ROUND;
  const GSHSCENE_Resource * style = nullptr;
  ASSERT_EQ(gshscene_store_intern_stroke_style(s.store, &st, &style), GSHSCENE_OK);
  s.held.push_back(style);
  // A wide, flat rectangle: 20 by 2 (with the pen 21 by 3), against an extent of 10; and its transpose.
  for (bool tall : {false, true}) {
    GSHGEOM_Path * p = nullptr;
    ASSERT_EQ(gshgeom_path_create(nullptr, nullptr, 2, &p), GSHGEOM_OK);
    double w = tall ? 2 : 20, h = tall ? 20 : 2;
    gshgeom_path_move_to(p, GSHGEOM_Point{4, 4, 0});
    gshgeom_path_line_to(p, GSHGEOM_Point{4 + w, 4, 0});
    gshgeom_path_line_to(p, GSHGEOM_Point{4 + w, 4 + h, 0});
    gshgeom_path_close(p);
    const GSHSCENE_Resource * line = nullptr;
    ASSERT_EQ(gshscene_store_intern_path(s.store, p, &line), GSHSCENE_OK);
    gshgeom_path_destroy(p);
    s.held.push_back(line);
    GSHSCENE_List * l = s.open();
    GSHSCENE_Paint red = solid(1, 0, 0);
    ASSERT_EQ(gshscene_list_stroke(l, line, style, nullptr, &red, 0, 0.0), GSHSCENE_OK);
    ASSERT_EQ(gshscene_list_close(l), GSHSCENE_OK);
    GSHSCENE_Dump_Sink_Config c = config_default();
    c.max_extent = 10.0;
    SinkRef sink(make_with(c, nullptr, nullptr));
    auto raster = make_raster();
    ReportRef report;
    ASSERT_EQ(render_job(sink.sink, request_for(l, *raster, report.report)).result, GSHSCENE_OK);
    auto es = entries(report.report);
    ASSERT_EQ(es.size(), 1u) << (tall ? "tall" : "wide");
    EXPECT_EQ(es[0].reason, GSHSCENE_REASON_RESOURCE_LIMIT) << (tall ? "tall" : "wide");
  }
}

TEST(DumpSink, AStyleIsRecordedOncePerRenderAndAnEmptyOrGradientStrokeIsSpelledAsDefined) {
  Scene s;
  GSHSCENE_Stroke_Style st;
  gshscene_stroke_style_init(&st);
  st.join = GSHSCENE_STROKE_JOIN_ROUND;
  const double dashes[2] = {0.0, 2.0}; // a zero dash among others is kept, its bits all zero digits
  st.dash_count = 2;
  st.dashes = dashes;
  const GSHSCENE_Resource * style = nullptr;
  ASSERT_EQ(gshscene_store_intern_stroke_style(s.store, &st, &style), GSHSCENE_OK);
  s.held.push_back(style);
  GSHGEOM_Path * nothing = nullptr;
  ASSERT_EQ(gshgeom_path_create(nullptr, nullptr, 2, &nothing), GSHGEOM_OK);
  const GSHSCENE_Resource * empty = nullptr;
  ASSERT_EQ(gshscene_store_intern_path(s.store, nothing, &empty), GSHSCENE_OK);
  gshgeom_path_destroy(nothing);
  s.held.push_back(empty);
  GSHSCENE_Gradient g{};
  g.kind = GSHSCENE_GRADIENT_LINEAR;
  g.p1[0] = 10.0;
  gshgeom_map_identity(2, &g.map);
  GSHSCENE_Gradient_Stop stops[2] = {{0.0, solid(1, 0, 0)}, {1.0, solid(0, 0, 1)}};
  g.stops = stops;
  g.stop_count = 2;
  const GSHSCENE_Resource * gradient = nullptr;
  ASSERT_EQ(gshscene_store_intern_gradient(s.store, &g, &gradient), GSHSCENE_OK);
  s.held.push_back(gradient);
  GSHSCENE_List * l = s.open();
  GSHSCENE_Paint red = solid(1, 0, 0);
  GSHSCENE_Paint shaded{};
  shaded.kind = GSHSCENE_PAINT_GRADIENT;
  shaded.resource = gradient;
  shaded.rgba[3] = 1.0;
  ASSERT_EQ(gshscene_list_stroke(l, s.sq(2, 2, 6), style, nullptr, &red, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_stroke(l, s.sq(12, 2, 6), style, nullptr, &shaded, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_stroke(l, empty, style, nullptr, &red, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_close(l), GSHSCENE_OK);
  SinkRef sink(make_full(nullptr, nullptr));
  auto stream = make_stream(GSHSCENE_UNIT_PIXEL);
  ReportRef report;
  ASSERT_EQ(render_job(sink.sink, request_for(l, *stream, report.report)).result, GSHSCENE_OK);
  const std::string & out = stream->bytes;
  auto count = [&](const std::string & what) {
    size_t n = 0;
    for (size_t at = out.find(what); at != std::string::npos; at = out.find(what, at + 1)) {
      n++;
    }
    return n;
  };
  EXPECT_EQ(count("\nQ "), 1u) << "one style, three strokes: one record (S20)\n" << out;
  EXPECT_EQ(count(" K res="), 3u) << out;
  EXPECT_EQ(count(" grad=" + std::to_string(dump_id(gradient)) + " box="), 1u) << out;
  EXPECT_EQ(count("\nR " + std::to_string(dump_id(gradient)) + " "), 1u) << "the gradient's record" << out;
  EXPECT_EQ(count(" box=- expand=0 outline="), 1u) << "an empty centerline has an empty box" << out;
  EXPECT_EQ(count("\nd 0000000000000000\nd 4000000000000000\n"), 1u) << "the dashes in sixteen digits" << out;
}

TEST(DumpSink, AGlyphPastTheScratchIsRefusedAsTheSinksOwnLimit) {
  // Glyph 8's 3000 lines do not fit the 64 KiB of a glyph's scratch, on either route: refused, the rest drawn.
  for (uint32_t kind : {(uint32_t)GSHSCENE_TARGET_RASTER, (uint32_t)GSHSCENE_TARGET_STREAM}) {
    Scene s;
    const GSHSCENE_List * list = one_run(s, s.glyphs(s.face(), {8, 1}, 8.0, GSHSCENE_HINT_NONE));
    SinkRef sink(make_full(nullptr, nullptr));
    auto surface = make_surface(kind);
    ReportRef report;
    ASSERT_EQ(render_job(sink.sink, request_for(list, *surface, report.report)).result, GSHSCENE_OK);
    auto refused = of_class(report.report, GSHSCENE_ENTRY_REFUSED);
    ASSERT_EQ(refused.size(), 1u) << kind;
    EXPECT_EQ(refused[0].reason, GSHSCENE_REASON_RESOURCE_LIMIT);
    EXPECT_EQ(refused[0].second, 0u);
  }
}

TEST(DumpSink, TheScratchIsEachGlyphsAlone) {
  // 300 rings: together far past 64 KiB, each well inside it, so none is refused.
  Scene s;
  std::vector<uint32_t> ids(300, 2u);
  const GSHSCENE_List * list = one_run(s, s.glyphs(s.face(), ids, 8.0, GSHSCENE_HINT_NONE, 0.0, 30.0));
  SinkRef sink(make_full(nullptr, nullptr));
  for (uint32_t kind : {(uint32_t)GSHSCENE_TARGET_RASTER, (uint32_t)GSHSCENE_TARGET_STREAM}) {
    auto surface = make_surface(kind);
    ReportRef report;
    ASSERT_EQ(render_job(sink.sink, request_for(list, *surface, report.report)).result, GSHSCENE_OK);
    EXPECT_EQ(gshscene_report_count(report.report), 0u) << kind;
  }
}

// A glyph whose paths grow inside the scratch: shape-geometry grows its element and point arrays in turn, so
// each array is regrown while the other is the scratch's last block and the copy that moves it is the one that
// carries its contents.  The record's hash is the one the glyph's paths have from the C library's allocator.
TEST(DumpSink, AGlyphGrownInsideTheScratchIsTheSameGlyph) {
  for (uint32_t lines : {14u, 15u, 40u, 333u, 510u}) {
    for (bool fast : {true, false}) {
      Scene s;
      s.provider.zigzag = lines;
      const GSHSCENE_Resource * run = s.glyphs(s.face(), {8u}, 8.0, GSHSCENE_HINT_NONE);
      GSHGEOM_Map map;
      gshgeom_map_identity(2, &map);
      if (!fast) {
        gshgeom_map_rotate(GSHGEOM_ANGLE_DEGREES, 30.0, &map);
      }
      const GSHSCENE_List * list = one_run(s, run, &map);
      Log log;
      GSHSCENE_Dump_Sink_Config c = config_default();
      c.log = &log.writer;
      SinkRef sink(make_with(c, nullptr, nullptr));
      auto raster = make_raster();
      ReportRef report;
      ASSERT_EQ(render_job(sink.sink, request_for(list, *raster, report.report)).result, GSHSCENE_OK) << lines;
      // The expected record, from the C library's allocator.
      GSHSCENE_Glyph_Route route;
      ASSERT_EQ(gshscene_glyph_route(run, &map, GSHSCENE_TARGET_RASTER, &route), GSHSCENE_OK);
      ASSERT_EQ(route.route, fast ? (uint32_t)GSHSCENE_GLYPH_FAST : (uint32_t)GSHSCENE_GLYPH_GENERAL);
      GSHSCENE_Glyph_Note note;
      uint64_t hash = 0;
      if (fast) {
        GSHSCENE_Glyph_Origin o;
        GSHGEOM_Device_Path * p = nullptr;
        ASSERT_EQ(gshscene_glyph_origin(run, &map, 0, &o), GSHSCENE_OK);
        ASSERT_EQ(gshscene_glyph_device_path(run, &route, 0, &o, nullptr, nullptr, &p, &note), GSHSCENE_OK);
        ASSERT_NE(p, nullptr);
        hash = gshgeom_device_path_hash(p);
        gshgeom_device_path_destroy(p);
      } else {
        GSHGEOM_Map glyph_map;
        GSHGEOM_Path * p = nullptr;
        ASSERT_EQ(gshscene_glyph_map(run, &map, 0, &glyph_map), GSHSCENE_OK);
        ASSERT_EQ(gshscene_glyph_outline(run, 0, nullptr, nullptr, &p, &note), GSHSCENE_OK);
        ASSERT_NE(p, nullptr);
        GSHGEOM_Hash h;
        gshgeom_hash_init(&h);
        gshgeom_hash_u64(&h, gshgeom_path_hash(p));
        gshgeom_hash_u64(&h, gshgeom_map_hash(&glyph_map));
        hash = gshgeom_hash_value(&h);
        gshgeom_path_destroy(p);
      }
      char want[64];
      std::snprintf(want, sizeof want, "\nY 0 %c %016llx status=%d\n", fast ? 'f' : 'g', (unsigned long long)hash,
          fast ? 1 : 0); // under NONE the fast tier answers NO_PROGRAM; the general route has no status
      EXPECT_NE(log.text.find(want), std::string::npos) << lines << (fast ? " fast" : " general") << "\n" << log.text;
      EXPECT_EQ(gshscene_report_count(report.report), 0u) << lines;
    }
  }
}

TEST(DumpSink, UnderCallerMemoryTheGlyphScratchIsTheWorkspaces) {
  // Under caller memory the glyph scratch is the workspace's: the run's paths fit, and the render allocates nothing.
  Scene s;
  const GSHSCENE_List * list = glyph_list(s);
  tracker::Tracker t;
  GSHSCENE_Allocator a = tracker::allocator_for(&t);
  SinkRef sink(make_full(&a, nullptr));
  auto raster = make_raster();
  ReportRef report;
  GSHSCENE_Render_Request req = request_for(list, *raster, report.report);
  req.flags = GSHSCENE_RENDER_CALLER_MEMORY;
  size_t need = 0;
  ASSERT_EQ(gshscene_sink_workspace_bytes(sink.sink, &req, &need), GSHSCENE_OK);
  EXPECT_GE(need, (size_t)65536) << "the glyph scratch is part of the workspace";
  std::vector<unsigned char> workspace(need);
  req.workspace = workspace.data();
  req.workspace_bytes = need;
  long calls = t.calls;
  ASSERT_EQ(render_job(sink.sink, req).result, GSHSCENE_OK);
  EXPECT_EQ(t.calls, calls) << "caller memory: nothing allocated for the glyphs";
  EXPECT_EQ(gshscene_report_hash(report.report), sink_known::kGlyphRasterReportHash);
}

TEST(DumpSink, AStrictRefusalWhileDrawingKeepsThePrefixAndNamesTheUnit) {
  Scene s;
  const GSHSCENE_List * list = answer_list(s);
  GSHSCENE_Dump_Sink_Config c = config_default();
  c.max_extent = 7.0;
  SinkRef sink(make_with(c, nullptr, nullptr));
  auto raster = make_raster();
  uint64_t before = raster->snapshot();
  ReportRef report;
  GSHSCENE_Render_Request req = request_for(list, *raster, report.report);
  req.flags = GSHSCENE_RENDER_STRICT;
  ASSERT_EQ(render_job(sink.sink, req).result, GSHSCENE_ERR_REFUSED);
  EXPECT_EQ(gshscene_report_hash(report.report), sink_known::kStrictReportHash);
  EXPECT_EQ(report_dump(report.report), with_bytes(sink_known::kStrictReportDump, report.report));
  EXPECT_EQ(raster->snapshot(), before) << "the prefix before unit 0 is empty";
  GSHSCENE_Report_Summary sum = summary(report.report);
  ASSERT_EQ(sum.failure.chain_count, 1u);
  EXPECT_EQ(sum.failure.chain[0], 0u);
}

// The resource limit at its bound and one past it, best effort: the bound passes, past it the unit is skipped.
TEST(DumpSink, TheExtentLimitPassesAtItsBoundAndRefusesPastIt) {
  for (double limit : {8.0, 7.999999999999999}) {
    Scene s;
    GSHSCENE_Paint red = solid(1, 0, 0);
    GSHSCENE_List * l = s.open();
    gshscene_list_fill(l, s.sq(2, 2, 8), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
    gshscene_list_clip_push(l, s.sq(0, 0, 8), nullptr, GSHGEOM_FILL_NONZERO, 0, 0.0);
    gshscene_list_fill(l, s.sq(1, 1, 3), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
    gshscene_list_clip_pop(l);
    gshscene_list_close(l);
    GSHSCENE_Dump_Sink_Config c = config_default();
    c.max_extent = limit;
    SinkRef sink(make_with(c, nullptr, nullptr));
    auto stream = make_stream();
    ReportRef report;
    ASSERT_EQ(render_job(sink.sink, request_for(l, *stream, report.report)).result, GSHSCENE_OK);
    auto e = entries(report.report);
    if (limit == 8.0) {
      EXPECT_TRUE(e.empty());
      EXPECT_EQ(stream->bytes.find(" X "), std::string::npos);
    } else {
      // The fill and the clip are refused; the clip's block (its fill and its pop) is skipped with it.
      ASSERT_EQ(e.size(), 2u);
      EXPECT_EQ(e[0].reason, GSHSCENE_REASON_RESOURCE_LIMIT);
      EXPECT_EQ(e[0].chain[0], 0u);
      EXPECT_EQ(e[1].chain[0], 1u);
      EXPECT_NE(stream->bytes.find("U 2 X class=1 reason=6\nU 3 X class=1 reason=6\n"), std::string::npos) << stream->bytes;
    }
  }
}

// S7: a cancel at unit k leaves the dump's prefix of k units, and a group still open is never stamped.
TEST(DumpSink, ACancelledRenderIsAPrefixWithNoHalfBuiltGroup) {
  Scene s;
  const GSHSCENE_List * list = answer_list(s);
  Log whole_log;
  GSHSCENE_Dump_Sink_Config c = config_default();
  c.log = &whole_log.writer;
  {
    SinkRef sink(make_with(c, nullptr, nullptr));
    auto raster = make_raster();
    ReportRef report;
    ASSERT_EQ(render_job(sink.sink, request_for(list, *raster, report.report)).result, GSHSCENE_OK);
  }
  std::vector<std::string> whole;
  for (size_t at = 0, next; at < whole_log.text.size(); at = next + 1) {
    next = whole_log.text.find('\n', at);
    whole.push_back(whole_log.text.substr(at, next - at + 1));
  }
  for (size_t k = 1; k < 15; k++) {
    Log log;
    c.log = &log.writer;
    SinkRef sink(make_with(c, nullptr, nullptr));
    auto raster = make_raster();
    ReportRef report;
    GSHSCENE_Cancel cancel;
    gshscene_cancel_init(&cancel);
    CancelAt at{&cancel, k};
    GSHSCENE_Render_Request req = request_for(list, *raster, report.report);
    req.cancel = &cancel;
    req.progress = cancel_at;
    req.progress_ctx = &at;
    ASSERT_EQ(render_job(sink.sink, req).result, GSHSCENE_ERR_CANCELLED);
    // The dump is the whole render's first k units, then its end.
    std::string expect;
    size_t units = 0;
    size_t i = 0;
    expect += whole[i++];
    for (; i < whole.size() && whole[i][0] != 'E'; i++) {
      if (whole[i][0] == 'U' && units++ == k) {
        break;
      }
      expect += whole[i];
    }
    GSHSCENE_Report_Summary sum = summary(report.report);
    // Units 5 and 6 are inside the group pushed at 4 and popped at 7: done stops at 4 for k in 5..7.
    size_t done = (k >= 5 && k <= 7) ? 4 : (k == 13 ? 12 : k); // unit 13 is the push of the empty group at 10
    EXPECT_EQ(sum.units_done, done) << k;
    expect += "E result=10 processed=" + std::to_string(k) + " done=" + std::to_string(done) + "\n";
    EXPECT_EQ(log.text, expect) << k;
    if (k >= 5 && k <= 7) {
      EXPECT_EQ(log.text.find("S 10 10 18 18"), std::string::npos) << "a group still open was stamped";
    }
  }
}

// S3: at most max_jobs renders in flight on one sink; a report is used by one render at a time; a running job is
// not begun again; a sink with a job in flight is not destroyed.
TEST(DumpSink, JobsInFlightAreBounded) {
  Scene s;
  const GSHSCENE_List * list = answer_list(s);
  GSHSCENE_Limits limits{};
  limits.max_jobs = 2;
  GSHSCENE_Sink * sink = make_deferred(nullptr, &limits);
  std::unique_ptr<Surface> surfaces[3] = {make_raster(), make_raster(), make_raster()};
  ReportRef reports[3];
  GSHSCENE_Job jobs[3] = {};
  for (int i = 0; i < 2; i++) {
    GSHSCENE_Render_Request req = request_for(list, *surfaces[i], reports[i].report);
    ASSERT_EQ(gshscene_sink_begin(sink, &req, &jobs[i]), GSHSCENE_OK) << i;
  }
  GSHSCENE_Render_Request third = request_for(list, *surfaces[2], reports[2].report);
  EXPECT_EQ(gshscene_sink_begin(sink, &third, &jobs[2]), GSHSCENE_ERR_LIMIT);
  GSHSCENE_Render_Request same_report = request_for(list, *surfaces[2], reports[0].report);
  EXPECT_EQ(gshscene_sink_begin(sink, &same_report, &jobs[2]), GSHSCENE_ERR_INVALID);
  GSHSCENE_Render_Request again = request_for(list, *surfaces[2], reports[2].report);
  EXPECT_EQ(gshscene_sink_begin(sink, &again, &jobs[0]), GSHSCENE_ERR_INVALID) << "a running job is not begun again";
  EXPECT_EQ(gshscene_report_reset(reports[0].report), GSHSCENE_ERR_INVALID) << "a report in use is not reset";
  EXPECT_EQ(gshscene_sink_destroy(sink), GSHSCENE_ERR_INVALID);
  uint64_t hash = 0;
  EXPECT_EQ(gshscene_dump_sink_output_hash(&jobs[0], &hash), GSHSCENE_ERR_INVALID) << "not done";
  size_t running = 9;
  for (int turns = 0; turns < 100 && running; turns++) {
    ASSERT_EQ(gshscene_dump_sink_step(sink, &running), GSHSCENE_OK);
  }
  EXPECT_EQ(running, 0u);
  EXPECT_EQ(gshscene_sink_begin(sink, &third, &jobs[2]), GSHSCENE_OK) << "the bound counts jobs in flight";
  while (running == 0) {
    gshscene_dump_sink_step(sink, &running);
    break;
  }
  for (int turns = 0; turns < 100; turns++) {
    gshscene_dump_sink_step(sink, &running);
  }
  EXPECT_EQ(running, 0u);
  EXPECT_EQ(gshscene_sink_destroy(sink), GSHSCENE_OK);
}

TEST(DumpSink, TheConfigurationIsValidated) {
  GSHSCENE_Sink * sink = nullptr;
  std::vector<std::function<void(GSHSCENE_Dump_Sink_Config &)>> bad = {
      [](GSHSCENE_Dump_Sink_Config & c) { c.raster_caps.flags |= 1u << 25; },
      [](GSHSCENE_Dump_Sink_Config & c) { c.stream_caps.cancel_unit = 0; },
      [](GSHSCENE_Dump_Sink_Config & c) { c.stream_caps.cancel_unit = GSHSCENE_CANCEL_UNIT_COUNT; },
      [](GSHSCENE_Dump_Sink_Config & c) { c.raster_caps.work_measure = nullptr; },
      [](GSHSCENE_Dump_Sink_Config & c) { c.raster_caps._reserved[2] = 1; },
      [](GSHSCENE_Dump_Sink_Config & c) { c.stream_caps.stroke_native |= 1u << 18; },
      [](GSHSCENE_Dump_Sink_Config & c) { c.raster_caps.mask_native |= 1u << 12; },
      [](GSHSCENE_Dump_Sink_Config & c) { c.stream_caps.mask_native |= 1u << 20; },
      [](GSHSCENE_Dump_Sink_Config & c) { c.raster_caps.flags |= GSHSCENE_CAP_THREAD_AFFINE; },
      [](GSHSCENE_Dump_Sink_Config & c) { c.stream_caps.flags &= ~GSHSCENE_CAP_CAN_BLOCK; },
      [](GSHSCENE_Dump_Sink_Config & c) { c.targets |= 1u << GSHSCENE_TARGET_GPU_TEXTURE; },
      [](GSHSCENE_Dump_Sink_Config & c) { c.completion = GSHSCENE_DUMP_SINK_COMPLETION_COUNT; },
      [](GSHSCENE_Dump_Sink_Config & c) { c.max_extent = -1.0; },
      [](GSHSCENE_Dump_Sink_Config & c) { c.max_extent = 1e300 * 1e300; },
      [](GSHSCENE_Dump_Sink_Config & c) { c._reserved[0] = 1; },
      [](GSHSCENE_Dump_Sink_Config & c) { c.records = 8; },
      [](GSHSCENE_Dump_Sink_Config & c) { c.records = 0x80000000u; },
      [](GSHSCENE_Dump_Sink_Config & c) {
        c.raster_caps.flags &= ~GSHSCENE_CAP_CAN_BLOCK;
        c.stream_caps.flags &= ~GSHSCENE_CAP_CAN_BLOCK; // an in-line sink completes in begin: it can block
      },
      [](GSHSCENE_Dump_Sink_Config & c) {
        static const GSHSCENE_Writer no_write{nullptr, nullptr};
        c.log = &no_write;
      },
  };
  for (size_t i = 0; i < bad.size(); i++) {
    GSHSCENE_Dump_Sink_Config c = config_default();
    bad[i](c);
    EXPECT_EQ(gshscene_dump_sink_create(nullptr, nullptr, &c, &sink), GSHSCENE_ERR_INVALID) << i;
  }
  EXPECT_EQ(gshscene_dump_sink_create(nullptr, nullptr, nullptr, nullptr), GSHSCENE_ERR_INVALID);
  ASSERT_EQ(gshscene_dump_sink_create(nullptr, nullptr, nullptr, &sink), GSHSCENE_OK);
  EXPECT_STREQ(gshscene_sink_name(sink), "dump");
  EXPECT_EQ(gshscene_sink_destroy(sink), GSHSCENE_OK);
  gshscene_dump_sink_config_default(nullptr);
  GSHSCENE_Dump_Sink_Config d;
  std::memset(&d, 0xab, sizeof d);
  gshscene_dump_sink_config_default(&d);
  EXPECT_EQ(d.targets, (1u << GSHSCENE_TARGET_RASTER) | (1u << GSHSCENE_TARGET_STREAM));
  EXPECT_EQ(d.completion, (uint32_t)GSHSCENE_DUMP_SINK_INLINE);
  EXPECT_EQ(d.step_units, 0u);
  EXPECT_EQ(d.max_extent, 0.0);
  EXPECT_EQ(d.log, nullptr);
  for (unsigned char b : d._reserved) {
    EXPECT_EQ(b, 0);
  }
  for (const GSHSCENE_Sink_Caps * caps : {&d.raster_caps, &d.stream_caps}) {
    EXPECT_EQ(caps->item_kinds, 0x3feu) << "every kind, the stroke (S20), the placeholder (PH1) and the projective (PJ1) included";
    EXPECT_EQ(caps->stroke_native, (uint32_t)GSHSCENE_STROKE_NATIVE_ALL) << "every stroke feature, as a stroke";
    EXPECT_EQ(caps->composites, 0x0fffffffu) << "every operator and blend mode: it records the number (B13)";
    EXPECT_EQ(caps->cancel_unit, (uint32_t)GSHSCENE_CANCEL_BETWEEN_UNITS);
    EXPECT_EQ(caps->cancel_work_bound, 1u);
    EXPECT_STREQ(caps->work_measure, "units");
    EXPECT_EQ(caps->gradient_kinds, 0xeu) << "linear, radial and sweep (S17)";
    EXPECT_EQ(caps->gradient_extends, GSHSCENE_GRADIENT_EXTENDS_ALL) << "every mode, and ends that differ";
    EXPECT_EQ(caps->gradient_extends, GSHSCENE_GRADIENT_EXTENDS_ALL) << "every mode, and ends that differ";
    EXPECT_EQ(caps->image_filters, 0xfu) << "every image filter (S21)";
    EXPECT_EQ(caps->image_extends, 0xfu) << "every edge mode";
    EXPECT_EQ(caps->image_formats, 0xffu) << "every sample type, layout and the alpha-only mark";
    EXPECT_EQ(caps->mask_native, (uint32_t)GSHSCENE_MASK_NATIVE_ALL) << "every mask feature, kept by handle (MK14)";
    EXPECT_EQ(caps->filter_native, (uint32_t)GSHSCENE_FILTER_NATIVE_ALL) << "every filter primitive and feature, kept by handle (D-FL11)";
    for (unsigned char b : caps->_reserved) {
      EXPECT_EQ(b, 0);
    }
  }
  uint32_t common = GSHSCENE_CAP_CAN_BLOCK | GSHSCENE_CAP_CALLER_MEMORY | GSHSCENE_CAP_GLYPHS_FROM_FONT |
      GSHSCENE_CAP_CLIP_AA | GSHSCENE_CAP_BLEND_SPACES | GSHSCENE_CAP_GRADIENT_SPACES | GSHSCENE_CAP_PREPARE |
      GSHSCENE_CAP_STROKE_RUNS | GSHSCENE_CAP_IMAGE_FILTER_SPACES | GSHSCENE_CAP_GROUP_SOFT_MASK | GSHSCENE_CAP_PATTERN |
      GSHSCENE_CAP_CLIP_UNION | GSHSCENE_CAP_CLIP_UNION_GENERAL | GSHSCENE_CAP_CLIP_UNION_INNER | GSHSCENE_CAP_HATCH | GSHSCENE_CAP_ANTIALIAS_NONE | GSHSCENE_CAP_ANTIALIAS_NONE_TOP_LEFT | GSHSCENE_CAP_PATTERN_OVERFLOW |
      GSHSCENE_CAP_GROUP_FILTER | GSHSCENE_CAP_PROJECTIVE;
  EXPECT_EQ(d.raster_caps.flags, common | GSHSCENE_CAP_READBACK);
  EXPECT_EQ(d.stream_caps.flags, common);
  // Not a test sink, not a test sink's job.
  EXPECT_EQ(gshscene_dump_sink_step(nullptr, nullptr), GSHSCENE_ERR_INVALID);
  uint64_t h = 0;
  EXPECT_EQ(gshscene_dump_sink_output_hash(nullptr, &h), GSHSCENE_ERR_INVALID);
  struct Other {
    static GSHSCENE_Result caps(void *, const GSHSCENE_Target *, GSHSCENE_Sink_Caps * out) {
      GSHSCENE_Dump_Sink_Config c;
      gshscene_dump_sink_config_default(&c);
      *out = c.stream_caps;
      return GSHSCENE_OK;
    }
    static GSHSCENE_Result begin(void *, GSHSCENE_Job * job) {
      gshscene_job_set_impl_value(job, 77);
      gshscene_job_complete(job, GSHSCENE_OK, nullptr, 0, nullptr);
      return GSHSCENE_OK;
    }
    static void destroy(void *) {}
  };
  GSHSCENE_Sink_Ops ops{};
  ops.name = "other";
  ops.caps = Other::caps;
  ops.begin = Other::begin;
  ops.destroy = Other::destroy;
  GSHSCENE_Sink * other = nullptr;
  ASSERT_EQ(gshscene_sink_create(nullptr, nullptr, &ops, nullptr, &other), GSHSCENE_OK);
  EXPECT_EQ(gshscene_dump_sink_step(other, nullptr), GSHSCENE_ERR_INVALID);
  Scene s;
  const GSHSCENE_List * list = basic(s);
  auto stream = make_stream();
  ReportRef report;
  GSHSCENE_Render_Request req = request_for(list, *stream, report.report);
  GSHSCENE_Job job{};
  ASSERT_EQ(gshscene_sink_begin(other, &req, &job), GSHSCENE_OK);
  EXPECT_EQ(gshscene_dump_sink_output_hash(&job, &h), GSHSCENE_ERR_INVALID);
  EXPECT_EQ(gshscene_sink_destroy(other), GSHSCENE_OK);
}

// A raster the test sink does not stamp (not RGBA8, not interleaved) is unsupported; so is a kind it does not take.
TEST(DumpSink, ItDrawsRgba8RastersAndStreamsOnly) {
  SinkRef sink(make_full(nullptr, nullptr));
  for (const GIMG_Pixel_Format * f : {&GIMG_PIXEL_RGBA16, &GIMG_PIXEL_GRAY8, &GIMG_PIXEL_RGBAF32}) {
    GIMG_Raster * r = nullptr;
    ASSERT_EQ(gimg_raster_create(8, 8, f, GIMG_RASTER_OWNED, nullptr, 0, &r), GIMG_OK);
    GSHSCENE_Target t{};
    t.kind = GSHSCENE_TARGET_RASTER;
    t.surface = r;
    GSHSCENE_Sink_Caps caps{};
    EXPECT_EQ(gshscene_sink_caps(sink.sink, &t, &caps), GSHSCENE_ERR_UNSUPPORTED);
    gimg_raster_destroy(r);
  }
  for (uint8_t form : {(uint8_t)GIMG_ALPHA_STRAIGHT, (uint8_t)GIMG_ALPHA_PREMULTIPLIED}) {
    auto r = make_raster(form);
    GSHSCENE_Sink_Caps caps{};
    EXPECT_EQ(gshscene_sink_caps(sink.sink, &r->target, &caps), GSHSCENE_OK);
  }
  SinkRef writer(make_writer(nullptr, nullptr));
  auto r = make_raster();
  GSHSCENE_Sink_Caps caps{};
  EXPECT_EQ(gshscene_sink_caps(writer.sink, &r->target, &caps), GSHSCENE_ERR_UNSUPPORTED);
}

// A refused instance skips its picture; a refused group skips its block (S6), in the plan and in the dump alike.
TEST(DumpSink, ARefusedBlockIsSkippedWhole) {
  Scene s;
  GSHSCENE_Paint red = solid(1, 0, 0);
  GSHSCENE_List * pl = s.open();
  gshscene_list_fill(pl, s.font_run(), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  gshscene_list_fill(pl, s.sq(0, 0, 3), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  gshscene_list_close(pl);
  const GSHSCENE_Resource * picture = nullptr;
  gshscene_store_intern_picture(s.store, pl, &picture);
  s.held.push_back(picture);
  GSHSCENE_Group x{};
  x.opacity = 1.0;
  x.composite = GSHSCENE_COMPOSITE_XOR;
  GSHSCENE_List * l = s.open();
  gshscene_list_group_push(l, &x, 0, 0.0);
  gshscene_list_clip_push(l, s.sq(0, 0, 9), nullptr, GSHGEOM_FILL_NONZERO, 0, 0.0);
  gshscene_list_instance(l, picture, nullptr, 0, 0.0);
  gshscene_list_clip_pop(l);
  gshscene_list_group_pop(l);
  gshscene_list_instance(l, picture, nullptr, 0, 0.0);
  gshscene_list_fill(l, s.sq(5, 5, 3), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  gshscene_list_close(l);
  SinkRef sink(make_narrow(nullptr, nullptr));
  auto stream = make_stream();
  ReportRef report;
  ASSERT_EQ(render_job(sink.sink, request_for(l, *stream, report.report)).result, GSHSCENE_OK);
  auto e = entries(report.report);
  // The XOR group (the clip and the instance inside it are not reported), and the font run in the second instance.
  ASSERT_EQ(e.size(), 2u);
  EXPECT_EQ(e[0].reason, GSHSCENE_REASON_COMPOSITE);
  ASSERT_EQ(e[0].chain_count, 1u);
  EXPECT_EQ(e[0].chain[0], 0u);
  EXPECT_EQ(e[1].reason, GSHSCENE_REASON_GLYPH_SOURCE);
  ASSERT_EQ(e[1].chain_count, 2u);
  EXPECT_EQ(e[1].chain[0], 5u);
  EXPECT_EQ(e[1].chain[1], 0u);
  const char * expect_lines[] = {"U 0 X class=1 reason=2\n", "U 1 X class=1 reason=2\n", "U 2 X class=1 reason=2\n",
      "U 2.0 X class=1 reason=2\n", "U 2.1 X class=1 reason=2\n", "U 3 X class=1 reason=2\n",
      "U 4 X class=1 reason=2\n", "U 5 I res=picture:", "U 5.0 X class=1 reason=3\n", "U 5.1 F res=path:", "U 6 F res=path:"};
  size_t at = 0;
  for (const char * line : expect_lines) {
    size_t found = stream->bytes.find(line, at);
    ASSERT_NE(found, std::string::npos) << line << "\n" << stream->bytes;
    at = found + 1;
  }
  EXPECT_EQ(summary(report.report).units_total, 11u);
  EXPECT_EQ(summary(report.report).units_done, 11u);
}

// SS-1, PJ9: a projective item's picture is planned with its own placements (the texel grid), so a refusal inside it is reported at the
// chain [item, unit]; a sink without the flag refuses the item alone, and its picture's units are skipped.
TEST(DumpSink, AProjectiveItemsPictureIsPlannedAndARefusalInsideItIsReportedAtItsChain) {
  Scene s;
  GSHSCENE_Paint red = solid(1, 0, 0);
  GSHSCENE_List * pl = s.open();
  const double box[4] = {0.0, 0.0, 4.0, 4.0};
  ASSERT_EQ(gshscene_list_placeholder(pl, GSHSCENE_PLACEHOLDER_SOURCE_COLR, GSHSCENE_PLACEHOLDER_COLR_UNBOUNDED, 0, box, nullptr, 0, 0.0),
      GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_fill(pl, s.sq(0, 0, 3), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_close(pl), GSHSCENE_OK);
  const GSHSCENE_Resource * picture = nullptr;
  ASSERT_EQ(gshscene_store_intern_picture(s.store, pl, &picture), GSHSCENE_OK);
  s.held.push_back(picture);
  const int32_t window[4] = {0, 0, 8, 8};
  const double h[9] = {1, 0, 4, 0, 1, 4, 0.01, 0, 1};
  const double poly[8] = {0, 0, 8, 0, 8, 8, 0, 8};
  GSHSCENE_List * l = s.open();
  ASSERT_EQ(gshscene_list_projective(l, picture, window, h, poly, 4, GSHSCENE_IMAGE_FILTER_LINEAR, GSHSCENE_IMAGE_FILTER_AREA, 0, 0.0),
      GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_fill(l, s.sq(5, 5, 3), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_close(l), GSHSCENE_OK);
  for (int claims = 0; claims < 2; claims++) {
    GSHSCENE_Dump_Sink_Config c = config_default();
    if (!claims) {
      c.stream_caps.flags &= ~GSHSCENE_CAP_PROJECTIVE;
    }
    SinkRef sink(make_with(c, nullptr, nullptr));
    auto stream = make_stream();
    ReportRef report;
    ASSERT_EQ(render_job(sink.sink, request_for(l, *stream, report.report)).result, GSHSCENE_OK);
    auto e = entries(report.report);
    ASSERT_EQ(e.size(), 1u) << claims;
    if (claims) {
      EXPECT_EQ(e[0].reason, GSHSCENE_REASON_PLACEHOLDER);
      ASSERT_EQ(e[0].chain_count, 2u);
      EXPECT_EQ(e[0].chain[0], 0u);
      EXPECT_EQ(e[0].chain[1], 0u);
      EXPECT_NE(stream->bytes.find("U 0 J res=picture:"), std::string::npos) << stream->bytes;
    } else {
      EXPECT_EQ(e[0].reason, GSHSCENE_REASON_PROJECTIVE);
      ASSERT_EQ(e[0].chain_count, 1u);
      EXPECT_EQ(e[0].chain[0], 0u);
      EXPECT_NE(stream->bytes.find("U 0 X class=1 reason=51"), std::string::npos) << stream->bytes;
    }
    EXPECT_NE(stream->bytes.find("U 1 F res=path:"), std::string::npos) << "the fill after it is drawn: " << stream->bytes;
  }
}

// S4: the target's blend space: an undescribed raster is sRGB; a described one is its description; a stream's is sRGB.
TEST(DumpSink, TheTargetsBlendSpaceIsResolved) {
  struct Case {
    GSHSCENE_Color_Space group;
    bool described_linear;
    size_t approximated;
  } cases[] = {
      {{GCOL_PRIMARIES_SRGB, GCOL_TRANSFER_SRGB, 0.0}, false, 0},
      {{GCOL_PRIMARIES_SRGB, GCOL_TRANSFER_LINEAR, 0.0}, false, 1},
      {{GCOL_PRIMARIES_SRGB, GCOL_TRANSFER_LINEAR, 0.0}, true, 0},
      {{GCOL_PRIMARIES_SRGB, GCOL_TRANSFER_SRGB, 0.0}, true, 1},
      {{GCOL_PRIMARIES_UNKNOWN, GCOL_TRANSFER_UNKNOWN, 0.0}, true, 0},
  };
  for (const Case & c : cases) {
    Scene s;
    GSHSCENE_Group g{};
    g.opacity = 1.0;
    g.blend_space = c.group;
    GSHSCENE_List * l = s.open();
    gshscene_list_group_push(l, &g, 0, 0.0);
    gshscene_list_group_pop(l);
    gshscene_list_close(l);
    SinkRef sink(make_narrow(nullptr, nullptr));
    auto raster = make_raster();
    if (c.described_linear) {
      GCOL_Color_Info info;
      gcol_color_info_default(&info);
      gcol_color_info_set_gamut(&info, GCOL_PRIMARIES_SRGB);
      info.transfer = GCOL_TRANSFER_LINEAR;
      ASSERT_EQ(gimg_raster_set_color_info(raster->raster, &info), GIMG_OK);
    }
    ReportRef report;
    ASSERT_EQ(render_job(sink.sink, request_for(l, *raster, report.report)).result, GSHSCENE_OK);
    EXPECT_EQ(summary(report.report).by_class[GSHSCENE_ENTRY_APPROXIMATED], c.approximated);
  }
  // A raster described in part is refused; one whose gamut matches no name is unsupported.
  Scene s;
  GSHSCENE_List * l = s.open();
  gshscene_list_close(l);
  SinkRef sink(make_full(nullptr, nullptr));
  auto raster = make_raster();
  GCOL_Color_Info info;
  gcol_color_info_default(&info);
  info.transfer = GCOL_TRANSFER_LINEAR;
  ASSERT_EQ(gimg_raster_set_color_info(raster->raster, &info), GIMG_OK);
  GSHSCENE_Sink_Caps caps{};
  ReportRef report;
  GSHSCENE_Render_Request req = request_for(l, *raster, report.report);
  GSHSCENE_Job job{};
  EXPECT_EQ(gshscene_sink_begin(sink.sink, &req, &job), GSHSCENE_ERR_INVALID);
  (void)caps;
}

// A failing log writer on a raster render: ERR_IO.
TEST(DumpSink, AFailingLogIsAnIOError) {
  Scene s;
  const GSHSCENE_List * list = answer_list(s);
  struct Fail {
    static GSHSCENE_Result write(void *, const void *, size_t) {
      return GSHSCENE_ERR_IO;
    }
  };
  GSHSCENE_Writer w{Fail::write, nullptr};
  GSHSCENE_Dump_Sink_Config c = config_default();
  c.log = &w;
  SinkRef sink(make_with(c, nullptr, nullptr));
  auto raster = make_raster();
  ReportRef report;
  EXPECT_EQ(render_job(sink.sink, request_for(list, *raster, report.report)).result, GSHSCENE_ERR_IO);
}

namespace {

/** A list of one fill of @p resource under @p map. */
const GSHSCENE_List * one_fill(Scene & s, const GSHSCENE_Resource * r, const GSHGEOM_Map * map = nullptr) {
  GSHSCENE_Paint red = solid(1, 0, 0);
  GSHSCENE_List * l = s.open();
  gshscene_list_fill(l, r, map, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  gshscene_list_close(l);
  return l;
}

const GSHSCENE_Resource * rect(Scene & s, double x0, double y0, double x1, double y1) {
  GSHGEOM_Path * p = nullptr;
  gshgeom_path_create(nullptr, nullptr, 2, &p);
  gshgeom_path_move_to(p, GSHGEOM_Point{x0, y0, 0});
  gshgeom_path_line_to(p, GSHGEOM_Point{x1, y0, 0});
  gshgeom_path_line_to(p, GSHGEOM_Point{x1, y1, 0});
  gshgeom_path_line_to(p, GSHGEOM_Point{x0, y1, 0});
  gshgeom_path_close(p);
  const GSHSCENE_Resource * r = nullptr;
  gshscene_store_intern_path(s.store, p, &r);
  gshgeom_path_destroy(p);
  s.held.push_back(r);
  return r;
}

/** The pixels a render of @p list stamps on a fresh 64 by 64 raster, as the set of stamped rows' spans of x. */
std::string stamped(const GSHSCENE_List * list) {
  SinkRef sink(make_full(nullptr, nullptr));
  auto raster = make_raster();
  ReportRef report;
  EXPECT_EQ(render_job(sink.sink, request_for(list, *raster, report.report)).result, GSHSCENE_OK);
  std::string out;
  for (uint32_t y = 0; y < 64; y++) {
    int first = -1;
    int last = -1;
    for (uint32_t x = 0; x < 64; x++) {
      if (raster->pixel(x, y) != 0x5a5a5a5au) {
        first = first < 0 ? (int)x : first;
        last = (int)x;
      }
    }
    if (first >= 0) {
      out += std::to_string(y) + ":" + std::to_string(first) + "-" + std::to_string(last) + " ";
    }
  }
  return out;
}

} // namespace

// Boxes are rounded out to whole pixels: floor of the low edges, ceiling of the high ones, of either sign.
TEST(DumpSink, ABoxIsRoundedOutToWholePixels) {
  Scene s;
  EXPECT_EQ(stamped(one_fill(s, rect(s, 2.25, 3.75, 4.5, 5.0))), "3:2-4 4:2-4 ");
  GSHGEOM_Map move;
  gshgeom_map_translate(2, -0.5, -0.25, 0.0, &move);
  EXPECT_EQ(stamped(one_fill(s, rect(s, 1.0, 1.0, 2.0, 2.0), &move)), "0:0-1 1:0-1 ");
  gshgeom_map_translate(2, -2.5, 0.0, 0.0, &move);
  EXPECT_EQ(stamped(one_fill(s, rect(s, 0.0, 0.0, 3.0, 1.0), &move)), "0:0-0 ");
}

// A box past the range of a whole pixel is clamped before it is made one, and stamps the area it covers.
TEST(DumpSink, AHugeBoxIsClampedAndStampsTheArea) {
  Scene s;
  GSHGEOM_Map huge;
  gshgeom_map_scale(2, 0x1p80, 0x1p80, 1.0, &huge);
  std::string whole;
  for (int y = 0; y < 64; y++) {
    whole += std::to_string(y) + ":0-63 ";
  }
  EXPECT_EQ(stamped(one_fill(s, rect(s, -1.0, -1.0, 1.0, 1.0), &huge)), whole);
}

// A box that only touches the area, or the clip, stamps nothing and writes no stamp line.
TEST(DumpSink, ATouchingBoxStampsNothing) {
  Scene s;
  EXPECT_EQ(stamped(one_fill(s, rect(s, 64.0, 10.0, 70.0, 12.0))), "");
  EXPECT_EQ(stamped(one_fill(s, rect(s, -3.0, 0.0, 0.0, 9.0))), "");
  GSHSCENE_Paint red = solid(1, 0, 0);
  GSHSCENE_List * l = s.open();
  gshscene_list_clip_push(l, rect(s, 0, 0, 10, 10), nullptr, GSHGEOM_FILL_NONZERO, 0, 0.0);
  gshscene_list_fill(l, rect(s, 10, 0, 20, 10), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  gshscene_list_clip_pop(l);
  gshscene_list_close(l);
  Log log;
  GSHSCENE_Dump_Sink_Config c = config_default();
  c.log = &log.writer;
  SinkRef sink(make_with(c, nullptr, nullptr));
  auto raster = make_raster();
  ReportRef report;
  ASSERT_EQ(render_job(sink.sink, request_for(l, *raster, report.report)).result, GSHSCENE_OK);
  EXPECT_EQ(log.text.find("\nS "), std::string::npos) << log.text;
}

// The extent limit is on either side: a box too tall is refused like one too wide, and the dump names the unit.
TEST(DumpSink, TheExtentLimitIsOnEitherSide) {
  for (bool tall : {false, true}) {
    Scene s;
    const GSHSCENE_List * l = one_fill(s, tall ? rect(s, 0, 0, 2, 20) : rect(s, 0, 0, 20, 2));
    GSHSCENE_Dump_Sink_Config c = config_default();
    c.max_extent = 10.0;
    SinkRef sink(make_with(c, nullptr, nullptr));
    auto stream = make_stream();
    ReportRef report;
    ASSERT_EQ(render_job(sink.sink, request_for(l, *stream, report.report)).result, GSHSCENE_OK);
    EXPECT_EQ(summary(report.report).by_class[GSHSCENE_ENTRY_REFUSED], 1u) << tall;
    EXPECT_NE(stream->bytes.find("U 0 X class=1 reason=6\n"), std::string::npos) << stream->bytes;
  }
}

// A strict refusal deep in a picture names the whole chain.
TEST(DumpSink, AStrictRefusalInAPictureNamesItsChain) {
  Scene s;
  GSHSCENE_Paint red = solid(1, 0, 0);
  GSHSCENE_List * pl = s.open();
  gshscene_list_fill(pl, s.sq(0, 0, 2), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  gshscene_list_fill(pl, s.sq(0, 0, 30), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  gshscene_list_close(pl);
  const GSHSCENE_Resource * picture = nullptr;
  gshscene_store_intern_picture(s.store, pl, &picture);
  s.held.push_back(picture);
  GSHSCENE_List * l = s.open();
  gshscene_list_fill(l, s.sq(0, 0, 3), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  gshscene_list_fill(l, s.sq(5, 5, 3), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  gshscene_list_instance(l, picture, nullptr, 0, 0.0);
  gshscene_list_close(l);
  GSHSCENE_Dump_Sink_Config c = config_default();
  c.max_extent = 10.0;
  SinkRef sink(make_with(c, nullptr, nullptr));
  auto stream = make_stream();
  ReportRef report;
  GSHSCENE_Render_Request req = request_for(l, *stream, report.report);
  req.flags = GSHSCENE_RENDER_STRICT;
  ASSERT_EQ(render_job(sink.sink, req).result, GSHSCENE_ERR_REFUSED);
  GSHSCENE_Report_Summary sum = summary(report.report);
  ASSERT_EQ(sum.failure.chain_count, 2u);
  EXPECT_EQ(sum.failure.chain[0], 2u);
  EXPECT_EQ(sum.failure.chain[1], 1u);
  EXPECT_EQ(sum.units_processed, 4u);
  EXPECT_STREQ(sum.failure.reason, "strict: refused while drawing (the sink's resource limit, or a glyph)");
}

// The frame bytes are the scratch a render used, with a workspace or without; the sink's own failures say why.
TEST(DumpSink, FrameBytesAndTheTestSinksReasons) {
  Scene s;
  const GSHSCENE_List * list = answer_list(s);
  SinkRef sink(make_full(nullptr, nullptr));
  auto stream = make_stream();
  ReportRef report;
  GSHSCENE_Render_Request req = request_for(list, *stream, report.report);
  size_t need = 0;
  req.flags = GSHSCENE_RENDER_CALLER_MEMORY;
  ASSERT_EQ(gshscene_sink_workspace_bytes(sink.sink, &req, &need), GSHSCENE_OK);
  req.flags = 0;
  ASSERT_EQ(render_job(sink.sink, req).result, GSHSCENE_OK);
  EXPECT_EQ(summary(report.report).frame_bytes, need);
  stream->fail_at = 2;
  ASSERT_EQ(render_job(sink.sink, req).result, GSHSCENE_ERR_IO);
  EXPECT_STREQ(summary(report.report).failure.reason, "the stream refused a write");
  stream->fail_at = -1;
  GSHSCENE_Cancel cancel;
  gshscene_cancel_init(&cancel);
  CancelAt at{&cancel, 3};
  req.cancel = &cancel;
  req.progress = cancel_at;
  req.progress_ctx = &at;
  ASSERT_EQ(render_job(sink.sink, req).result, GSHSCENE_ERR_CANCELLED);
  EXPECT_STREQ(summary(report.report).failure.reason, "cancelled between units");
  // A failing write of the last line of a render that had already failed keeps the first failure.
  gshscene_cancel_init(&cancel);
  auto counting = make_stream();
  counting->fail_at = LONG_MAX;
  GSHSCENE_Render_Request rc = req;
  rc.target = &counting->target;
  ASSERT_EQ(render_job(sink.sink, rc).result, GSHSCENE_ERR_CANCELLED);
  gshscene_cancel_init(&cancel);
  auto last = make_stream();
  last->fail_at = counting->writes - 1;
  rc.target = &last->target;
  EXPECT_EQ(render_job(sink.sink, rc).result, GSHSCENE_ERR_CANCELLED);
  // The sink's own allocation failing while drawing (a report entry, when the planned ones filled the report's first
  // storage: 16 ties): its generic reason.
  GSHSCENE_Group depth{};
  depth.opacity = 1.0;
  depth.ordering = GSHSCENE_ORDER_DEPTH;
  GSHSCENE_Paint red = solid(1, 0, 0);
  GSHSCENE_List * tied = s.open();
  gshscene_list_group_push(tied, &depth, 0, 0.0);
  for (int i = 0; i < 17; i++) {
    gshscene_list_fill(tied, s.sq(0, 0, 1), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 1.0);
  }
  gshscene_list_group_pop(tied);
  gshscene_list_fill(tied, s.sq(0, 0, 9), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  gshscene_list_close(tied);
  list = tied;
  GSHSCENE_Dump_Sink_Config c = config_default();
  c.max_extent = 7.0;
  SinkRef limited(make_with(c, nullptr, nullptr));
  tracker::Tracker t;
  GSHSCENE_Allocator a = tracker::allocator_for(&t);
  bool seen = false;
  for (long fail = 0; fail < 40 && !seen; fail++) {
    ReportRef r(&a);
    GSHSCENE_Render_Request q = request_for(list, *stream, r.report);
    t.fail_from = t.calls + fail;
    GSHSCENE_Result got = render_job(limited.sink, q).result;
    t.fail_from = -1;
    if (got == GSHSCENE_ERR_OOM && std::string(summary(r.report).failure.reason) == "the test sink failed") {
      seen = true;
    }
  }
  EXPECT_TRUE(seen) << "no allocation failure reached a report entry added while drawing";
}

// Deferred, the output is the in-line output; a step goes through exactly step_units units of every running job.
TEST(DumpSink, ADeferredRenderStepsEveryJobAndEndsAsTheInlineOne) {
  Scene s;
  const GSHSCENE_List * list = answer_list(s);
  SinkRef inline_sink(make_full(nullptr, nullptr));
  auto reference = make_stream();
  ReportRef rr;
  Rendered ref = render_job(inline_sink.sink, request_for(list, *reference, rr.report));
  ASSERT_EQ(ref.result, GSHSCENE_OK);
  GSHSCENE_Sink * sink = make_deferred(nullptr, nullptr); // three units a step
  auto a = make_stream();
  auto b = make_stream();
  ReportRef ra;
  ReportRef rb;
  GSHSCENE_Render_Request qa = request_for(list, *a, ra.report);
  GSHSCENE_Render_Request qb = request_for(list, *b, rb.report);
  GSHSCENE_Job ja{};
  GSHSCENE_Job jb{};
  ASSERT_EQ(gshscene_sink_begin(sink, &qa, &ja), GSHSCENE_OK);
  ASSERT_EQ(gshscene_sink_begin(sink, &qb, &jb), GSHSCENE_OK);
  GSHSCENE_Job_Status st{};
  gshscene_job_poll(&ja, &st);
  EXPECT_EQ(st.units_processed, 0u);
  size_t running = 0;
  ASSERT_EQ(gshscene_dump_sink_step(sink, &running), GSHSCENE_OK);
  EXPECT_EQ(running, 2u);
  gshscene_job_poll(&ja, &st);
  EXPECT_EQ(st.units_processed, 3u);
  gshscene_job_poll(&jb, &st);
  EXPECT_EQ(st.units_processed, 3u);
  while (running) {
    gshscene_dump_sink_step(sink, &running);
  }
  EXPECT_EQ(a->bytes, reference->bytes);
  EXPECT_EQ(b->bytes, reference->bytes);
  uint64_t h = 0;
  ASSERT_EQ(gshscene_dump_sink_output_hash(&ja, &h), GSHSCENE_OK);
  EXPECT_EQ(h, ref.output);
  // The job reused for a shorter render starts from nothing.
  GSHSCENE_List * one = s.open();
  GSHSCENE_Paint red = solid(1, 0, 0);
  gshscene_list_fill(one, s.sq(0, 0, 1), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  gshscene_list_close(one);
  GSHSCENE_Render_Request qc = request_for(one, *a, ra.report);
  ASSERT_EQ(gshscene_sink_begin(sink, &qc, &ja), GSHSCENE_OK);
  gshscene_job_poll(&ja, &st);
  EXPECT_EQ(st.state, GSHSCENE_JOB_RUNNING);
  EXPECT_EQ(st.units_processed, 0u);
  EXPECT_EQ(st.units_done, 0u);
  EXPECT_EQ(st.units_total, 1u);
  EXPECT_EQ(st.work_max, 0u);
  EXPECT_EQ(gshscene_dump_sink_output_hash(&ja, &h), GSHSCENE_ERR_INVALID);
  while (running || st.state == GSHSCENE_JOB_RUNNING) {
    gshscene_dump_sink_step(sink, &running);
    gshscene_job_poll(&ja, &st);
  }
  size_t need = 0;
  qc.flags = GSHSCENE_RENDER_CALLER_MEMORY;
  ASSERT_EQ(gshscene_sink_workspace_bytes(sink, &qc, &need), GSHSCENE_OK);
  EXPECT_EQ(summary(ra.report).frame_bytes, need) << "the peak is this render's, not the last one's";
  EXPECT_EQ(summary(ra.report).work_max, 1u);
  // A step from another thread on an affine sink is refused.
  EXPECT_EQ(gshscene_sink_destroy(sink), GSHSCENE_OK);
  GSHSCENE_Sink * affine = make_affine(nullptr, nullptr);
  GSHSCENE_Result stepped = GSHSCENE_ERR_INTERNAL;
  std::thread other([&] { stepped = gshscene_dump_sink_step(affine, nullptr); });
  other.join();
  EXPECT_EQ(stepped, GSHSCENE_ERR_INVALID);
  EXPECT_EQ(gshscene_sink_destroy(affine), GSHSCENE_OK);
}

// Prepare holds a run's outlines too, by id; destroy gives everything back; making a test sink can fail cleanly.
TEST(DumpSink, PrepareHoldsOutlinesAndCreateCanFail) {
  Scene s;
  const GSHSCENE_Resource * a = s.sq(0, 0, 2);
  const GSHSCENE_Resource * b = s.sq(1, 1, 2);
  GSHSCENE_Glyph glyphs[3] = {{1, 0, 0, a}, {2, 5, 0, b}, {3, 9, 0, a}};
  GSHSCENE_Glyph_Run run{};
  run.source = GSHSCENE_GLYPHS_FROM_OUTLINES;
  run.glyph_count = 3;
  run.glyphs = glyphs;
  const GSHSCENE_Resource * text = nullptr;
  ASSERT_EQ(gshscene_store_intern_glyph_run(s.store, &run, &text), GSHSCENE_OK);
  s.held.push_back(text);
  std::vector<const GSHSCENE_Resource *> many;
  GSHSCENE_Paint red = solid(1, 0, 0);
  GSHSCENE_List * l = s.open();
  gshscene_list_fill(l, text, nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  for (int i = 0; i < 40; i++) {
    gshscene_list_fill(l, s.sq(i, 0, 1), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  }
  gshscene_list_close(l);
  size_t ca = gshscene_resource_refcount(a);
  size_t cb = gshscene_resource_refcount(b);
  tracker::Tracker t;
  GSHSCENE_Allocator alloc = tracker::allocator_for(&t);
  {
    SinkRef sink(make_full(&alloc, nullptr));
    auto stream = make_stream();
    ASSERT_EQ(gshscene_sink_prepare(sink.sink, l, &stream->target), GSHSCENE_OK);
    EXPECT_EQ(gshscene_resource_refcount(a), ca + 1);
    EXPECT_EQ(gshscene_resource_refcount(b), cb + 1);
    uint64_t bytes = 0;
    gshscene_sink_static_bytes(sink.sink, &bytes);
    uint64_t expect = gshscene_resource_bytes(text) + gshscene_resource_bytes(a) + gshscene_resource_bytes(b);
    for (int i = 0; i < 40; i++) {
      expect += gshscene_resource_bytes(s.held[s.held.size() - 40 + (size_t)i]);
    }
    EXPECT_EQ(bytes, expect) << "the outlines are squares the list also fills: held once";
  }
  EXPECT_EQ(gshscene_resource_refcount(a), ca);
  EXPECT_TRUE(t.live.empty());
  for (long fail = 0; fail < 64; fail++) {
    tracker::Tracker f;
    f.fail_from = fail;
    GSHSCENE_Allocator fa = tracker::allocator_for(&f);
    GSHSCENE_Sink * sink = nullptr;
    GSHSCENE_Result r = gshscene_dump_sink_create(&fa, nullptr, nullptr, &sink);
    if (r == GSHSCENE_OK) {
      EXPECT_EQ(gshscene_sink_destroy(sink), GSHSCENE_OK);
    } else {
      EXPECT_EQ(r, GSHSCENE_ERR_OOM) << fail;
    }
    EXPECT_TRUE(f.live.empty()) << fail;
  }
  GSHSCENE_Limits huge{};
  huge.max_jobs = SIZE_MAX;
  GSHSCENE_Sink * sink = nullptr;
  EXPECT_EQ(gshscene_dump_sink_create(nullptr, &huge, nullptr, &sink), GSHSCENE_ERR_OOM);
}

// Masks-images-patterns story I2 (S21): the records of an image fill.  The image is written once, then its paint once,
// each by id the first time a render meets it, and every fill names its paint with `img=`.
TEST(DumpSink, AnImageAndItsPaintAreRecordedOnceAndEveryFillNamesItsPaint) {
  Scene s;
  GIMG_Raster * raster = nullptr;
  ASSERT_EQ(gimg_raster_create(5, 4, &GIMG_PIXEL_RGBA8, GIMG_RASTER_OWNED, nullptr, 0, &raster), GIMG_OK);
  GSHSCENE_Image_Params params{};
  const GSHSCENE_Resource * image = nullptr;
  ASSERT_EQ(gshscene_store_intern_image(s.store, raster, &params, &image), GSHSCENE_OK);
  gimg_raster_destroy(raster);
  s.held.push_back(image);
  auto paint_resource = [&](uint32_t filter) {
    GSHSCENE_Image_Paint ip;
    gshscene_image_paint_init(&ip);
    ip.image = image;
    ip.magnify = ip.minify = filter;
    const GSHSCENE_Resource * r = nullptr;
    EXPECT_EQ(gshscene_store_intern_image_paint(s.store, &ip, &r), GSHSCENE_OK);
    s.held.push_back(r);
    return r;
  };
  const GSHSCENE_Resource * linear = paint_resource(GSHSCENE_IMAGE_FILTER_LINEAR);
  const GSHSCENE_Resource * nearest = paint_resource(GSHSCENE_IMAGE_FILTER_NEAREST);
  GSHSCENE_List * l = s.open();
  for (const GSHSCENE_Resource * paint : {linear, nearest, linear, linear}) {
    GSHSCENE_Paint p = solid(0, 0, 0, 1.0);
    p.kind = GSHSCENE_PAINT_IMAGE;
    p.resource = paint;
    ASSERT_EQ(gshscene_list_fill(l, s.sq(2, 2, 8), nullptr, GSHGEOM_FILL_NONZERO, &p, 0, 0.0), GSHSCENE_OK);
  }
  ASSERT_EQ(gshscene_list_close(l), GSHSCENE_OK);
  SinkRef sink(make_full(nullptr, nullptr));
  auto stream = make_stream(GSHSCENE_UNIT_MILLIMETER);
  ReportRef report;
  Rendered r = render_job(sink.sink, request_for(l, *stream, report.report));
  ASSERT_EQ(r.result, GSHSCENE_OK);
  std::vector<std::string> lines;
  for (size_t at = 0; at < stream->bytes.size();) {
    size_t end = stream->bytes.find('\n', at);
    lines.push_back(stream->bytes.substr(at, end - at));
    at = end + 1;
  }
  size_t images = 0, paints = 0, fills = 0;
  std::string image_id = std::to_string(dump_id(image));
  for (const std::string & line : lines) {
    if (line.rfind("M ", 0) == 0) {
      images++;
      EXPECT_EQ(line.rfind("M " + image_id + " ", 0), 0u);
      EXPECT_NE(line.find(" w=5 h=4 "), std::string::npos);
    } else if (line.rfind("J ", 0) == 0) {
      paints++;
      EXPECT_NE(line.find(" image=" + image_id + " "), std::string::npos);
      EXPECT_NE(line.find(" tint=-"), std::string::npos);
    } else if (line.find(" img=") != std::string::npos) {
      fills++;
    }
  }
  EXPECT_EQ(images, 1u) << "the image once, however many paints and fills name it";
  EXPECT_EQ(paints, 2u) << "each paint once";
  EXPECT_EQ(fills, 4u);
  EXPECT_NE(stream->bytes.find(" img=" + std::to_string(dump_id(linear)) + " "), std::string::npos);
  EXPECT_NE(stream->bytes.find(" img=" + std::to_string(dump_id(nearest)) + " "), std::string::npos);
}

// The writer-like sink has no reflection: a REFLECT image fill is refused there and nothing of the image is written; the
// toolpath-like sink has no image at all.
TEST(DumpSink, ARefusedImageFillWritesNoRecordOfItsImage) {
  for (int configuration = 0; configuration < 2; configuration++) {
    Scene s;
    GIMG_Raster * raster = nullptr;
    ASSERT_EQ(gimg_raster_create(3, 3, &GIMG_PIXEL_RGBA8, GIMG_RASTER_OWNED, nullptr, 0, &raster), GIMG_OK);
    GSHSCENE_Image_Params params{};
    const GSHSCENE_Resource * image = nullptr;
    ASSERT_EQ(gshscene_store_intern_image(s.store, raster, &params, &image), GSHSCENE_OK);
    gimg_raster_destroy(raster);
    s.held.push_back(image);
    GSHSCENE_Image_Paint ip;
    gshscene_image_paint_init(&ip);
    ip.image = image;
    ip.extend_x = GSHSCENE_IMAGE_EXTEND_REFLECT;
    const GSHSCENE_Resource * paint = nullptr;
    ASSERT_EQ(gshscene_store_intern_image_paint(s.store, &ip, &paint), GSHSCENE_OK);
    s.held.push_back(paint);
    GSHSCENE_Paint p = solid(0, 0, 0, 1.0);
    p.kind = GSHSCENE_PAINT_IMAGE;
    p.resource = paint;
    GSHSCENE_List * l = s.open();
    ASSERT_EQ(gshscene_list_fill(l, s.sq(2, 2, 8), nullptr, GSHGEOM_FILL_NONZERO, &p, 0, 0.0), GSHSCENE_OK);
    ASSERT_EQ(gshscene_list_close(l), GSHSCENE_OK);
    SinkRef sink(configuration ? make_toolpath_like(nullptr, nullptr) : make_writer_like(nullptr, nullptr));
    auto stream = make_stream(GSHSCENE_UNIT_MILLIMETER);
    ReportRef report;
    Rendered r = render_job(sink.sink, request_for(l, *stream, report.report));
    ASSERT_EQ(r.result, GSHSCENE_OK);
    EXPECT_NE(stream->bytes.find(" X class=1 reason=32"), std::string::npos) << configuration;
    EXPECT_EQ(stream->bytes.find("\nM "), std::string::npos) << "no image record for a refused fill";
    EXPECT_EQ(stream->bytes.find("\nJ "), std::string::npos);
    auto refused = sinkconf::entries(report.report);
    ASSERT_EQ(refused.size(), 1u);
    EXPECT_EQ(refused[0].reason, GSHSCENE_REASON_IMAGE);
    size_t reflect = 1u << GSHSCENE_IMAGE_EXTEND_REFLECT;
    size_t everything = reflect | (1u << GSHSCENE_IMAGE_EXTEND_PAD) |
        ((size_t)(GSHSCENE_IMAGE_FORMAT_UNORM8 | GSHSCENE_IMAGE_FORMAT_RGBA) << GSHSCENE_IMAGE_REQUIRED_FORMAT_SHIFT);
    EXPECT_EQ(refused[0].second, configuration ? everything : reflect) << "the writer lacks only reflection; the pen lacks all";
  }
}

// MK14: a sink that applies masks records each mask once per handle, with its picture's hash and never its items, and the
// group's record names it and its placement; one that applies none refuses the group.
TEST(DumpSink, AMaskIsRecordedOncePerHandleAndTheGroupNamesItAndItsPlacement) {
  Scene s;
  auto picture_with = [&](double at) {
    GSHSCENE_List * pl = s.open();
    GSHSCENE_Paint white = solid(1, 1, 1);
    EXPECT_EQ(gshscene_list_fill(pl, s.sq(at, at, 8), nullptr, GSHGEOM_FILL_NONZERO, &white, 0, 0.0), GSHSCENE_OK);
    EXPECT_EQ(gshscene_list_close(pl), GSHSCENE_OK);
    const GSHSCENE_Resource * pic = nullptr;
    EXPECT_EQ(gshscene_store_intern_picture(s.store, pl, &pic), GSHSCENE_OK);
    s.held.push_back(pic);
    return pic;
  };
  const GSHSCENE_Resource * pic_a = picture_with(1.0);
  const GSHSCENE_Resource * pic_b = picture_with(3.0);
  static const double table[3] = {0.0, 0.5, 1.0};
  GSHSCENE_Mask ma{};
  ma.picture = pic_a;
  ma.mode = GSHSCENE_MASK_ALPHA;
  GSHSCENE_Mask mb{};
  mb.picture = pic_b;
  mb.mode = GSHSCENE_MASK_ALPHA;
  mb.transfer.kind = GSHSCENE_TRANSFER_TABLE;
  mb.transfer.sample_count = 3;
  mb.transfer.samples = table;
  const GSHSCENE_Resource * a = nullptr;
  const GSHSCENE_Resource * b = nullptr;
  ASSERT_EQ(gshscene_store_intern_mask(s.store, &ma, &a), GSHSCENE_OK);
  s.held.push_back(a);
  ASSERT_EQ(gshscene_store_intern_mask(s.store, &mb, &b), GSHSCENE_OK);
  s.held.push_back(b);
  GSHSCENE_List * l = s.open();
  GSHGEOM_Map moved;
  ASSERT_EQ(gshgeom_map_translate(2, 5.0, 6.0, 0.0, &moved), GSHGEOM_OK);
  for (const GSHSCENE_Resource * mask : {a, b, a, a}) {
    GSHSCENE_Group g{};
    g.opacity = 1.0;
    g.soft_mask = mask;
    if (mask == b) {
      g.soft_mask_map = moved;
    }
    ASSERT_EQ(gshscene_list_group_push(l, &g, 0, 0.0), GSHSCENE_OK);
    ASSERT_EQ(gshscene_list_fill(l, s.sq(2, 2, 8), nullptr, GSHGEOM_FILL_NONZERO, nullptr, 0, 0.0), GSHSCENE_OK);
    ASSERT_EQ(gshscene_list_group_pop(l), GSHSCENE_OK);
  }
  ASSERT_EQ(gshscene_list_close(l), GSHSCENE_OK);
  struct Want {
    const char * name;
    size_t records, groups, soft_mask_refusals, feature_refusals;
  };
  // Raster-like: every feature, so both masks are recorded; writer-like: no transfer, so the table mask is refused and its
  // group's block skipped; toolpath-like: no mask at all.
  const Want wants[3] = {{"raster-like", 2, 4, 0, 0}, {"writer-like", 1, 3, 0, 1}, {"toolpath-like", 0, 0, 4, 0}};
  for (int configuration = 0; configuration < 3; configuration++) {
    SinkRef sink(configuration == 0 ? make_full(nullptr, nullptr)
                                    : configuration == 1 ? make_writer_like(nullptr, nullptr) : make_toolpath_like(nullptr, nullptr));
    auto stream = make_stream(GSHSCENE_UNIT_MILLIMETER);
    ReportRef report;
    Rendered r = render_job(sink.sink, request_for(l, *stream, report.report));
    ASSERT_EQ(r.result, GSHSCENE_OK) << wants[configuration].name;
    size_t records = 0, groups = 0, transfers = 0;
    std::string text = stream->bytes;
    for (size_t at = 0; at < text.size();) {
      size_t end = text.find('\n', at);
      std::string line = text.substr(at, end - at);
      at = end + 1;
      if (line.rfind("W ", 0) == 0) {
        records++;
      } else if (line.rfind("w kind=", 0) == 0) {
        transfers++;
      } else if (line.find(" G ") != std::string::npos && line.find(" mask=") != std::string::npos) {
        groups++;
        EXPECT_NE(line.find(" maskmap="), std::string::npos) << line;
      }
    }
    size_t soft = 0, features = 0;
    for (const auto & e : sinkconf::entries(report.report)) {
      if (e.reason == GSHSCENE_REASON_SOFT_MASK) {
        soft++;
      } else if (e.reason == GSHSCENE_REASON_MASK_FEATURE) {
        features++;
        EXPECT_EQ(e.second, (size_t)GSHSCENE_MASK_NATIVE_TRANSFER_TABLE);
        EXPECT_EQ(e.chain_count, 1u);
      }
    }
    const Want & w = wants[configuration];
    EXPECT_EQ(records, w.records) << w.name << ": one record per handle, however many groups name it";
    EXPECT_EQ(transfers, w.records) << w.name;
    EXPECT_EQ(groups, w.groups) << w.name;
    EXPECT_EQ(soft, w.soft_mask_refusals) << w.name;
    EXPECT_EQ(features, w.feature_refusals) << w.name;
    // The record names the picture by hash and holds none of its items.
    char want[64];
    std::snprintf(want, sizeof want, " picture=%016llx ", (unsigned long long)gshscene_resource_hash(pic_a));
    EXPECT_EQ(text.find(want) != std::string::npos, w.records > 0) << w.name;
  }
}

// S22: a sink that draws patterns records each pattern and each tile once per handle, however many fills name them, with the
// fill naming the pattern; one that does not refuses every such unit and writes neither record.
TEST(DumpSink, APatternAndItsTileAreRecordedOncePerHandleAndARefusedUnitWritesNeitherRecord) {
  Scene s;
  GSHSCENE_List * tl = s.open();
  GSHSCENE_Paint white = solid(1, 1, 1);
  ASSERT_EQ(gshscene_list_fill(tl, s.sq(0, 0, 4), nullptr, GSHGEOM_FILL_NONZERO, &white, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_close(tl), GSHSCENE_OK);
  const GSHSCENE_Resource * tile = nullptr;
  ASSERT_EQ(gshscene_store_intern_picture(s.store, tl, &tile), GSHSCENE_OK);
  s.held.push_back(tile);
  GSHSCENE_Pattern a;
  gshscene_pattern_init(&a);
  a.tile = tile;
  a.w = 4.0;
  a.h = 3.0;
  a.x_step = 5.0;
  a.y_step = 6.0;
  GSHSCENE_Pattern b = a;
  b.repeat_y = 0;
  b.has_tint = 1;
  b.tint = solid(0.25, 0.5, 0.75, 1.0);
  const GSHSCENE_Resource * pa = nullptr;
  const GSHSCENE_Resource * pb = nullptr;
  ASSERT_EQ(gshscene_store_intern_pattern(s.store, &a, &pa), GSHSCENE_OK);
  s.held.push_back(pa);
  ASSERT_EQ(gshscene_store_intern_pattern(s.store, &b, &pb), GSHSCENE_OK);
  s.held.push_back(pb);
  GSHSCENE_List * l = s.open();
  for (const GSHSCENE_Resource * pattern : {pa, pb, pa, pa, pb}) {
    GSHSCENE_Paint p = solid(0, 0, 0, 1.0);
    p.kind = GSHSCENE_PAINT_PATTERN;
    p.resource = pattern;
    ASSERT_EQ(gshscene_list_fill(l, s.sq(2, 2, 20), nullptr, GSHGEOM_FILL_NONZERO, &p, 0, 0.0), GSHSCENE_OK);
  }
  // A stroke painted with a pattern is keyed and recorded as a fill is.
  GSHSCENE_Stroke_Style stroke_style;
  gshscene_stroke_style_init(&stroke_style);
  const GSHSCENE_Resource * style = nullptr;
  ASSERT_EQ(gshscene_store_intern_stroke_style(s.store, &stroke_style, &style), GSHSCENE_OK);
  s.held.push_back(style);
  GSHSCENE_Pattern c = a;
  c.x = 0.5;
  const GSHSCENE_Resource * pc = nullptr;
  ASSERT_EQ(gshscene_store_intern_pattern(s.store, &c, &pc), GSHSCENE_OK);
  s.held.push_back(pc);
  {
    GSHSCENE_Paint p = solid(0, 0, 0, 1.0);
    p.kind = GSHSCENE_PAINT_PATTERN;
    p.resource = pc;
    ASSERT_EQ(gshscene_list_stroke(l, s.sq(2, 2, 20), style, nullptr, &p, 0, 0.0), GSHSCENE_OK);
  }
  ASSERT_EQ(gshscene_list_close(l), GSHSCENE_OK);
  for (int configuration = 0; configuration < 3; configuration++) {
    SinkRef sink(configuration == 0 ? make_full(nullptr, nullptr)
                                    : configuration == 1 ? make_writer_like(nullptr, nullptr) : make_toolpath_like(nullptr, nullptr));
    auto stream = make_stream(GSHSCENE_UNIT_MILLIMETER);
    ReportRef report;
    Rendered r = render_job(sink.sink, request_for(l, *stream, report.report));
    ASSERT_EQ(r.result, GSHSCENE_OK) << configuration;
    size_t tiles = 0, patterns = 0, fills = 0, refused = 0;
    std::string z_lines;
    std::string text = stream->bytes;
    for (size_t at = 0; at < text.size();) {
      size_t end = text.find('\n', at);
      std::string line = text.substr(at, end - at);
      at = end + 1;
      if (line.rfind("U ", 0) == 0) {
        // The tile's units are the planning pass's: no unit of the render has a chain that goes into one.
        EXPECT_EQ(line.substr(2, line.find(' ', 2) - 2).find('.'), std::string::npos) << line;
      }
      if (line.rfind("V ", 0) == 0) {
        tiles++;
        char want[96];
        std::snprintf(want, sizeof want, "V %llu %016llx items=1", (unsigned long long)dump_id(tile),
            (unsigned long long)gshscene_resource_hash(tile));
        EXPECT_EQ(line, want);
      } else if (line.rfind("Z ", 0) == 0) {
        patterns++;
        z_lines += line + "\n";
      } else if ((line.find(" F res=") != std::string::npos || line.find(" K res=") != std::string::npos) &&
                 line.find(" pat=") != std::string::npos) {
        fills++;
      } else if (line.find(" X class=1 reason=36") != std::string::npos) {
        refused++;
      }
    }
    if (configuration == 2) {
      EXPECT_EQ(tiles, 0u) << "a pen records no tile";
      EXPECT_EQ(patterns, 0u);
      EXPECT_EQ(fills, 0u);
      EXPECT_EQ(refused, 6u) << "every fill and stroke painted with a pattern is refused";
      auto entries = sinkconf::entries(report.report);
      ASSERT_EQ(entries.size(), 6u);
      for (const auto & e : entries) {
        EXPECT_EQ(e.reason, GSHSCENE_REASON_PATTERN);
      }
      continue;
    }
    EXPECT_EQ(tiles, 1u) << configuration << ": the tile once however many patterns name it";
    EXPECT_EQ(patterns, 3u) << configuration << ": each pattern once however many fills name it, and one only a stroke names";
    EXPECT_EQ(fills, 6u) << configuration;
    EXPECT_EQ(refused, 0u);
    char want_a[512], want_b[512];
    std::snprintf(want_a, sizeof want_a,
        "Z %llu %016llx tile=%llu cell=%016llx %016llx %016llx %016llx step=%016llx %016llx repeat=11 map=%016llx tint=-\n",
        (unsigned long long)dump_id(pa), (unsigned long long)gshscene_resource_hash(pa),
        (unsigned long long)dump_id(tile), 0ull, 0ull, (unsigned long long)gshgeom_f64_bits(4.0),
        (unsigned long long)gshgeom_f64_bits(3.0), (unsigned long long)gshgeom_f64_bits(5.0),
        (unsigned long long)gshgeom_f64_bits(6.0), (unsigned long long)gshgeom_map_hash(&a.map));
    std::snprintf(want_b, sizeof want_b,
        "Z %llu %016llx tile=%llu cell=%016llx %016llx %016llx %016llx step=%016llx %016llx repeat=10 map=%016llx tint=0 "
        "%016llx %016llx %016llx %016llx 0:0:0000000000000000 0\n",
        (unsigned long long)dump_id(pb), (unsigned long long)gshscene_resource_hash(pb),
        (unsigned long long)dump_id(tile), 0ull, 0ull, (unsigned long long)gshgeom_f64_bits(4.0),
        (unsigned long long)gshgeom_f64_bits(3.0), (unsigned long long)gshgeom_f64_bits(5.0),
        (unsigned long long)gshgeom_f64_bits(3.0) /* y does not repeat in b: its step is kept as the height (PT3) */,
        (unsigned long long)gshgeom_map_hash(&b.map),
        (unsigned long long)gshgeom_f64_bits(0.25), (unsigned long long)gshgeom_f64_bits(0.5),
        (unsigned long long)gshgeom_f64_bits(0.75), (unsigned long long)gshgeom_f64_bits(1.0));
    char want_c[512];
    std::snprintf(want_c, sizeof want_c,
        "Z %llu %016llx tile=%llu cell=%016llx %016llx %016llx %016llx step=%016llx %016llx repeat=11 map=%016llx tint=-\n",
        (unsigned long long)dump_id(pc), (unsigned long long)gshscene_resource_hash(pc),
        (unsigned long long)dump_id(tile), (unsigned long long)gshgeom_f64_bits(0.5), 0ull,
        (unsigned long long)gshgeom_f64_bits(4.0), (unsigned long long)gshgeom_f64_bits(3.0),
        (unsigned long long)gshgeom_f64_bits(5.0), (unsigned long long)gshgeom_f64_bits(6.0),
        (unsigned long long)gshgeom_map_hash(&c.map));
    EXPECT_EQ(z_lines, std::string(want_a) + want_b + want_c) << configuration << ": the records are the fields, in the order the file states";
    EXPECT_NE(text.find(" pat=" + std::to_string(dump_id(pa)) + " "), std::string::npos);
    EXPECT_NE(text.find(" pat=" + std::to_string(dump_id(pb)) + " "), std::string::npos);
  }
}

// R2: a pattern fill's record carries `copies=<n>`, the copies of the use counted over the closed rectangle of the fill's pixel
// box met with the clips in force and the extent, whatever the damage.  The expected counts are restated here by brute force over a
// window of indices on axis-aligned cells (a quarter turn keeps them axis-aligned), not by shape-geometry's enumeration.
namespace {

/** The cells [x + i xs, x + i xs + w] of one axis that meet the closed interval [lo, hi], by brute force over a window. */
size_t brute_axis(double x, double w, double step, double lo, double hi) {
  size_t n = 0;
  for (int i = -200; i <= 200; i++) {
    double a = x + i * step;
    if (a <= hi && a + w >= lo) {
      n++;
    }
  }
  return n;
}

/** The ` copies=` fields of the records of fills painted with a pattern, in order. */
std::vector<std::string> copies_fields(const std::string & text) {
  std::vector<std::string> out;
  for (size_t at = 0; at < text.size();) {
    size_t end = text.find('\n', at);
    std::string line = text.substr(at, end - at);
    at = end + 1;
    size_t p = line.find(" pat=");
    if (line.find(" F res=") != std::string::npos && p != std::string::npos) {
      size_t c = line.find(" copies=", p);
      size_t e = line.find(' ', c + 1);
      out.push_back(c == std::string::npos ? "" : line.substr(c + 8, e - c - 8));
    }
  }
  return out;
}

}  // namespace

TEST(DumpSink, APatternFillsCopiesAreCountedOverTheClosedBoxMetWithTheClipsAndTheExtentWhateverTheDamage) {
  Scene s;
  GSHSCENE_List * tl = s.open();
  GSHSCENE_Paint white = solid(1, 1, 1);
  ASSERT_EQ(gshscene_list_fill(tl, s.sq(0, 0, 1), nullptr, GSHGEOM_FILL_NONZERO, &white, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_close(tl), GSHSCENE_OK);
  const GSHSCENE_Resource * tile = nullptr;
  ASSERT_EQ(gshscene_store_intern_picture(s.store, tl, &tile), GSHSCENE_OK);
  s.held.push_back(tile);
  struct Config {
    double w, h, xs, ys;
    double m[4];
    uint32_t repeat_y;
  };
  const Config configs[] = {
      {4, 4, 4, 4, {1, 0, 0, 1}, 1},    // abutting
      {3, 3, 5, 5, {1, 0, 0, 1}, 1},    // gapped
      {3, 3, 2, 7, {0, -1, 1, 0}, 1},   // overlapping in x and gapped in y, a quarter turn: (x, y) to (-y, x)
  };
  auto pattern_of = [&](const Config & c) {
    GSHSCENE_Pattern p;
    gshscene_pattern_init(&p);
    p.tile = tile;
    p.w = c.w;
    p.h = c.h;
    p.x_step = c.xs;
    p.y_step = c.ys;
    p.repeat_y = c.repeat_y;
    const double zero[2] = {0.0, 0.0};
    EXPECT_EQ(gshgeom_map_from_matrix(2, c.m, zero, &p.map), GSHGEOM_OK);
    const GSHSCENE_Resource * r = nullptr;
    EXPECT_EQ(gshscene_store_intern_pattern(s.store, &p, &r), GSHSCENE_OK);
    s.held.push_back(r);
    return r;
  };
  auto paint_of = [](const GSHSCENE_Resource * r) {
    GSHSCENE_Paint p = solid(0, 0, 0, 1.0);
    p.kind = GSHSCENE_PAINT_PATTERN;
    p.resource = r;
    return p;
  };
  // The expected counts for a box [x0, x1] x [y0, y1], by brute force over the cells of each axis (the pattern origin is 0).
  auto expected = [](const Config & c, double x0, double y0, double x1, double y1) {
    if (c.m[1] == 0.0) {
      return brute_axis(0, c.w, c.xs, x0, x1) * brute_axis(0, c.h, c.ys, y0, y1);
    }
    // (x, y) to (-y, x): the device x is -y, the device y is x; the cells along y map to [-(j ys + h), -j ys]
    size_t nx = 0;
    for (int j = -200; j <= 200; j++) {
      nx += (-(j * c.ys) >= x0 && -(j * c.ys + c.h) <= x1) ? 1 : 0;
    }
    return nx * brute_axis(0, c.w, c.xs, y0, y1);
  };
  GSHSCENE_Paint pa = paint_of(pattern_of(configs[0]));
  GSHGEOM_Map twice;
  gshgeom_map_scale(2, 2.0, 2.0, 1.0, &twice);
  // The list, with the expected count (on a raster of extent [0, 64), and on a writer's target, which has none) of each fill.
  struct Want {
    std::string raster, stream;
  };
  std::vector<Want> want;
  GSHSCENE_List * l = s.open();
  auto fill = [&](const GSHSCENE_Resource * path, const GSHGEOM_Map * map, const GSHSCENE_Paint & p, std::string raster,
                  std::string stream = "") {
    ASSERT_EQ(gshscene_list_fill(l, path, map, GSHGEOM_FILL_NONZERO, &p, 0, 0.0), GSHSCENE_OK);
    want.push_back({raster, stream.empty() ? raster : stream});
  };
  auto n = [](size_t v) { return std::to_string(v); };
  for (const Config & c : configs) {
    GSHSCENE_Paint p = paint_of(pattern_of(c));
    fill(s.sq(0, 0, 20), nullptr, p, n(expected(c, 0, 0, 20, 20)));
  }
  EXPECT_EQ(want[0].raster, "49");  // closed: the cell [-4, 0] and the cell [20, 24] touch the box
  EXPECT_EQ(want[1].raster, "25");
  EXPECT_EQ(want[2].raster, "48");
  // Under a clip of 10; under two (the inner one wider); under one wider than the extent; the last two on a writer's target
  // are met with the clip alone.
  ASSERT_EQ(gshscene_list_clip_push(l, s.sq(0, 0, 10), nullptr, GSHGEOM_FILL_NONZERO, 0, 0.0), GSHSCENE_OK);
  fill(s.sq(0, 0, 20), nullptr, pa, n(expected(configs[0], 0, 0, 10, 10)));
  ASSERT_EQ(gshscene_list_clip_push(l, s.sq(0, 0, 30), nullptr, GSHGEOM_FILL_NONZERO, 0, 0.0), GSHSCENE_OK);
  fill(s.sq(0, 0, 20), nullptr, pa, n(expected(configs[0], 0, 0, 10, 10)));
  ASSERT_EQ(gshscene_list_clip_pop(l), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_clip_pop(l), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_clip_push(l, s.sq(-10, -10, 100), nullptr, GSHGEOM_FILL_NONZERO, 0, 0.0), GSHSCENE_OK);
  fill(s.sq(0, 0, 100), nullptr, pa, n(expected(configs[0], 0, 0, 64, 64)), n(expected(configs[0], 0, 0, 90, 90)));
  ASSERT_EQ(gshscene_list_clip_pop(l), GSHSCENE_OK);
  // In a group, whose layer takes none of the clips around it.
  GSHSCENE_Group group{};
  group.opacity = 1.0;
  ASSERT_EQ(gshscene_list_group_push(l, &group, 0, 0.0), GSHSCENE_OK);
  fill(s.sq(0, 0, 20), nullptr, pa, "49");
  ASSERT_EQ(gshscene_list_group_pop(l), GSHSCENE_OK);
  // Outside the extent (0 on a raster), and below zero.
  fill(s.sq(100, 100, 20), nullptr, pa, "0", n(expected(configs[0], 100, 100, 120, 120)));
  fill(s.sq(-30, -30, 20), nullptr, pa, "0", n(expected(configs[0], -30, -30, -10, -10)));
  // A box that is not square, off the origin (the rectangle's corners are not interchangeable), and under the item's map.
  fill(s.sq(5, 0, 20), nullptr, pa, n(expected(configs[0], 5, 0, 25, 20)));
  fill(s.sq(0, 0, 10), &twice, pa, n(brute_axis(0, 8, 8, 0, 20) * brute_axis(0, 8, 8, 0, 20)));  // the pattern is in the item's space: 8 px cells
  // More copies than the field counts to: 2^-10 cells under a box of 20 is 20480 squared.
  Config tiny = {1.0 / 1024, 1.0 / 1024, 1.0 / 1024, 1.0 / 1024, {1, 0, 0, 1}, 1};
  fill(s.sq(0, 0, 20), nullptr, paint_of(pattern_of(tiny)), ">4194304");
  ASSERT_EQ(gshscene_list_close(l), GSHSCENE_OK);
  EXPECT_EQ(want[3].raster, "16");
  EXPECT_EQ(want[4].raster, "16");
  EXPECT_EQ(want[5].raster, "324");
  EXPECT_EQ(want[5].stream, "576");
  EXPECT_EQ(want[7].stream, "49");
  EXPECT_EQ(want[8].stream, "36");
  EXPECT_EQ(want[9].raster, "42");
  for (int target = 0; target < 3; target++) {
    ReportRef report;
    std::vector<std::string> got;
    if (target == 0) {
      SinkRef sink(make_full(nullptr, nullptr));
      auto stream = make_stream(GSHSCENE_UNIT_MILLIMETER);
      ASSERT_EQ(render_job(sink.sink, request_for(l, *stream, report.report)).result, GSHSCENE_OK);
      got = copies_fields(stream->bytes);
    } else {
      GSHSCENE_Dump_Sink_Config cfg = config_default();
      Log log;
      cfg.log = &log.writer;
      SinkRef sink(make_with(cfg, nullptr, nullptr));
      auto raster = make_raster();
      const GSHSCENE_Rect damage{0, 0, 8, 8};
      if (target == 2) {
        raster->target.damage = &damage;  // the count is the whole render's
      }
      ASSERT_EQ(render_job(sink.sink, request_for(l, *raster, report.report)).result, GSHSCENE_OK);
      got = copies_fields(log.text);
    }
    std::vector<std::string> expect;
    for (const Want & w : want) {
      expect.push_back(target == 0 ? w.stream : w.raster);
    }
    EXPECT_EQ(got, expect) << "target " << target;
  }
  // The bound itself: exactly 2^22 copies are counted, one more is the limit (one row of 1 by 1 cells, a box 4194302 wide
  // holds that many plus the two that touch it).
  Config row = {1, 1000000, 1, 1, {1, 0, 0, 1}, 0};
  GSHSCENE_Paint pr = paint_of(pattern_of(row));
  for (int over = 0; over < 2; over++) {
    GSHSCENE_List * rl = s.open();
    ASSERT_EQ(gshscene_list_fill(rl, s.sq(0, 0, 4194302.0 + over), nullptr, GSHGEOM_FILL_NONZERO, &pr, 0, 0.0), GSHSCENE_OK);
    ASSERT_EQ(gshscene_list_close(rl), GSHSCENE_OK);
    SinkRef rsink(make_full(nullptr, nullptr));
    ReportRef rreport;
    auto rstream = make_stream(GSHSCENE_UNIT_MILLIMETER);
    ASSERT_EQ(render_job(rsink.sink, request_for(rl, *rstream, rreport.report)).result, GSHSCENE_OK);
    auto fields = copies_fields(rstream->bytes);
    ASSERT_EQ(fields.size(), 1u);
    EXPECT_EQ(fields[0], over ? ">4194304" : "4194304");
  }
  // A stroke's record has the field too, over its own box (the pen makes it wider than the fill's, so at least as many copies).
  GSHSCENE_Stroke_Style stroke_style;
  gshscene_stroke_style_init(&stroke_style);
  const GSHSCENE_Resource * style = nullptr;
  ASSERT_EQ(gshscene_store_intern_stroke_style(s.store, &stroke_style, &style), GSHSCENE_OK);
  s.held.push_back(style);
  GSHSCENE_List * sl = s.open();
  ASSERT_EQ(gshscene_list_stroke(sl, s.sq(0, 0, 20), style, nullptr, &pa, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_close(sl), GSHSCENE_OK);
  SinkRef ssink(make_full(nullptr, nullptr));
  ReportRef sreport;
  auto sstream = make_stream(GSHSCENE_UNIT_MILLIMETER);
  ASSERT_EQ(render_job(ssink.sink, request_for(sl, *sstream, sreport.report)).result, GSHSCENE_OK);
  size_t at = sstream->bytes.find(" K res=");
  ASSERT_NE(at, std::string::npos);
  size_t c = sstream->bytes.find(" copies=", at);
  size_t eol = sstream->bytes.find('\n', at);
  ASSERT_TRUE(c != std::string::npos && c < eol) << sstream->bytes;
  EXPECT_GE(std::stoull(sstream->bytes.substr(c + 8)), 49u);
}

// S22, PT10, PT13: the planning pass gives a unit in a tile the maps of its chain, the item's and the pattern's in that order: a
// stroke whose width needs a similarity is native when the two compose to one in the order of the chain, and refused (its style)
// when they are given the other way round.
TEST(DumpSink, ATilesStrokeSeesTheItemsMapAndThePatternsInTheOrderOfTheChain) {
  Scene s;
  GSHSCENE_Stroke_Style st;
  gshscene_stroke_style_init(&st);
  const GSHSCENE_Resource * style = nullptr;
  ASSERT_EQ(gshscene_store_intern_stroke_style(s.store, &st, &style), GSHSCENE_OK);
  s.held.push_back(style);
  GSHSCENE_List * tl = s.open();
  ASSERT_EQ(gshscene_list_stroke(tl, s.sq(0, 0, 4), style, nullptr, nullptr, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_close(tl), GSHSCENE_OK);
  const GSHSCENE_Resource * tile = nullptr;
  ASSERT_EQ(gshscene_store_intern_picture(s.store, tl, &tile), GSHSCENE_OK);
  s.held.push_back(tile);
  GSHGEOM_Map item_map, pattern_map;
  gshgeom_map_scale(2, 1.0, 2.0, 1.0, &item_map);
  const double rotated[4] = {0.0, -2.0, 1.0, 0.0};  // diag(2, 1) times a quarter turn
  const double zero[2] = {0.0, 0.0};
  ASSERT_EQ(gshgeom_map_from_matrix(2, rotated, zero, &pattern_map), GSHGEOM_OK);
  GSHSCENE_Dump_Sink_Config config;
  gshscene_dump_sink_config_default(&config);
  for (GSHSCENE_Sink_Caps * caps : {&config.raster_caps, &config.stream_caps}) {
    caps->flags &= ~GSHSCENE_CAP_STROKE_EXPAND;
    caps->stroke_native = GSHSCENE_STROKE_NATIVE_ALL & ~GSHSCENE_STROKE_NATIVE_WIDTH_LOCAL_ANISOTROPIC;
  }
  for (int swapped = 0; swapped < 2; swapped++) {
    GSHSCENE_Pattern p;
    gshscene_pattern_init(&p);
    p.tile = tile;
    p.w = p.h = p.x_step = p.y_step = 4.0;
    p.map = swapped ? item_map : pattern_map;
    const GSHSCENE_Resource * pattern = nullptr;
    ASSERT_EQ(gshscene_store_intern_pattern(s.store, &p, &pattern), GSHSCENE_OK);
    s.held.push_back(pattern);
    GSHSCENE_Paint paint = solid(0, 0, 0, 1.0);
    paint.kind = GSHSCENE_PAINT_PATTERN;
    paint.resource = pattern;
    GSHSCENE_List * l = s.open();
    const GSHGEOM_Map & mine = swapped ? pattern_map : item_map;
    ASSERT_EQ(gshscene_list_fill(l, s.sq(2, 2, 20), &mine, GSHGEOM_FILL_NONZERO, &paint, 0, 0.0), GSHSCENE_OK);
    ASSERT_EQ(gshscene_list_close(l), GSHSCENE_OK);
    SinkRef sink(make_with(config, nullptr, nullptr));
    auto stream = make_stream(GSHSCENE_UNIT_MILLIMETER);
    ReportRef report;
    Rendered r = render_job(sink.sink, request_for(l, *stream, report.report));
    ASSERT_EQ(r.result, GSHSCENE_OK);
    auto entries = sinkconf::entries(report.report);
    if (!swapped) {
      EXPECT_TRUE(entries.empty()) << "the item's map and then the pattern's compose to a similarity";
    } else {
      ASSERT_EQ(entries.size(), 2u) << "the other order does not: the stroke in the tile, then the pattern";
      EXPECT_EQ(entries[0].reason, GSHSCENE_REASON_PATTERN);
      EXPECT_EQ(entries[1].reason, GSHSCENE_REASON_STROKE_STYLE);
      EXPECT_EQ(entries[1].chain_count, 2u);
    }
  }
}

// MK14: a mask's record is its fields, line by line, as the format states them: restated here from the resource's content and
// compared with what the sink wrote, with zeros that print in full, and the group's line names the mask and the placement's hash.
TEST(DumpSink, AMaskRecordIsExactlyItsFieldsAndTheGroupLineNamesItsMaskAndPlacement) {
  Scene s;
  GSHSCENE_List * pl = s.open();
  GSHSCENE_Paint white = solid(1, 1, 1);
  EXPECT_EQ(gshscene_list_fill(pl, s.sq(1, 1, 8), nullptr, GSHGEOM_FILL_NONZERO, &white, 0, 0.0), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_close(pl), GSHSCENE_OK);
  const GSHSCENE_Resource * pic = nullptr;
  ASSERT_EQ(gshscene_store_intern_picture(s.store, pl, &pic), GSHSCENE_OK);
  s.held.push_back(pic);
  static const double leaf_samples[3] = {0.0, 0.25, 1.0};
  static const double table[2] = {0.0, 0.75};
  GSHSCENE_Transfer_Piece pieces[2];
  std::memset(pieces, 0, sizeof pieces);
  pieces[0].lo = 0.0;
  pieces[0].hi = 0.5;
  pieces[0].e0 = 0.0;  // zero prints as sixteen digits
  pieces[0].e1 = 0.0;
  pieces[0].leaf_kind = GSHSCENE_TRANSFER_EXPONENTIAL;
  pieces[0].c0 = 0.125;
  pieces[0].c1 = 0.875;
  pieces[0].n = 2.0;
  pieces[1].lo = 0.5;
  pieces[1].hi = 1.0;
  pieces[1].e0 = 0.25;
  pieces[1].e1 = 0.0;
  pieces[1].leaf_kind = GSHSCENE_TRANSFER_TABLE;
  pieces[1].sample_count = 3;
  pieces[1].samples = leaf_samples;
  GSHSCENE_Mask stitched{};
  stitched.picture = pic;
  stitched.mode = GSHSCENE_MASK_LUMINANCE;
  stitched.coefficients = GSHSCENE_MASK_COEFF_REC709;
  stitched.acts_on = GSHSCENE_MASK_ACTS_ON_SHAPE;
  auto named = [](GCOL_Primaries primaries, GCOL_Transfer transfer, double gamma) {
    GSHSCENE_Color_Space sp{};
    sp.primaries = primaries;
    sp.transfer = transfer;
    sp.gamma = gamma;
    return sp;
  };
  stitched.space = named(GCOL_PRIMARIES_SRGB, GCOL_TRANSFER_LINEAR, 0.0);
  stitched.render_space = named(GCOL_PRIMARIES_SRGB, GCOL_TRANSFER_SRGB, 0.0);
  stitched.backdrop[0] = 0.25;
  stitched.backdrop[1] = 0.5;
  stitched.backdrop[2] = 0.75;
  stitched.backdrop_space = named(GCOL_PRIMARIES_ADOBE_RGB, GCOL_TRANSFER_GAMMA, 2.2);
  stitched.transfer.kind = GSHSCENE_TRANSFER_STITCHING;
  stitched.transfer.piece_count = 2;
  stitched.transfer.pieces = pieces;
  GSHSCENE_Mask tabled{};
  tabled.picture = pic;
  tabled.mode = GSHSCENE_MASK_ALPHA;
  tabled.transfer.kind = GSHSCENE_TRANSFER_TABLE;
  tabled.transfer.sample_count = 2;
  tabled.transfer.samples = table;
  GSHSCENE_Mask powered{};
  powered.picture = pic;
  powered.mode = GSHSCENE_MASK_ALPHA;
  powered.transfer.kind = GSHSCENE_TRANSFER_EXPONENTIAL;
  powered.transfer.c0 = 0.125;
  powered.transfer.c1 = 0.875;
  powered.transfer.n = 2.0;
  const GSHSCENE_Resource * ms = nullptr;
  const GSHSCENE_Resource * mt = nullptr;
  const GSHSCENE_Resource * mp = nullptr;
  ASSERT_EQ(gshscene_store_intern_mask(s.store, &stitched, &ms), GSHSCENE_OK);
  s.held.push_back(ms);
  ASSERT_EQ(gshscene_store_intern_mask(s.store, &powered, &mp), GSHSCENE_OK);
  s.held.push_back(mp);
  ASSERT_EQ(gshscene_store_intern_mask(s.store, &tabled, &mt), GSHSCENE_OK);
  s.held.push_back(mt);
  GSHGEOM_Map moved;
  ASSERT_EQ(gshgeom_map_translate(2, 5.0, 6.0, 0.0, &moved), GSHGEOM_OK);
  GSHSCENE_List * l = s.open();
  GSHSCENE_List * unmasked = s.open();  // the same groups with no mask: only the records differ
  for (const GSHSCENE_Resource * mask : {ms, mt, mp}) {
    GSHSCENE_Group g{};
    g.opacity = 1.0;
    g.soft_mask = mask;
    g.soft_mask_map = moved;
    ASSERT_EQ(gshscene_list_group_push(l, &g, 0, 0.0), GSHSCENE_OK);
    ASSERT_EQ(gshscene_list_fill(l, s.sq(2, 2, 8), nullptr, GSHGEOM_FILL_NONZERO, nullptr, 0, 0.0), GSHSCENE_OK);
    ASSERT_EQ(gshscene_list_group_pop(l), GSHSCENE_OK);
    GSHSCENE_Group plain{};
    plain.opacity = 1.0;
    plain.isolation = GSHSCENE_ISOLATION_NON_ISOLATED;  // a group that is pushed without a mask
    ASSERT_EQ(gshscene_list_group_push(unmasked, &plain, 0, 0.0), GSHSCENE_OK);
    ASSERT_EQ(gshscene_list_fill(unmasked, s.sq(2, 2, 8), nullptr, GSHGEOM_FILL_NONZERO, nullptr, 0, 0.0), GSHSCENE_OK);
    ASSERT_EQ(gshscene_list_group_pop(unmasked), GSHSCENE_OK);
  }
  // An instance of the mask's picture, so that the two lists nest pictures alike and only the mask records differ.
  ASSERT_EQ(gshscene_list_instance(unmasked, pic, nullptr, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_close(l), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_close(unmasked), GSHSCENE_OK);
  SinkRef sink(make_full(nullptr, nullptr));
  auto stream = make_stream(GSHSCENE_UNIT_MILLIMETER);
  ReportRef report;
  ASSERT_EQ(render_job(sink.sink, request_for(l, *stream, report.report)).result, GSHSCENE_OK);
  auto x = [](double v) {
    uint64_t b;
    std::memcpy(&b, &v, sizeof b);
    char buf[24];
    std::snprintf(buf, sizeof buf, "%016llx", (unsigned long long)b);
    return std::string(buf);
  };
  auto h = [](uint64_t v) {
    char buf[24];
    std::snprintf(buf, sizeof buf, "%016llx", (unsigned long long)v);
    return std::string(buf);
  };
  auto space = [&](const GSHSCENE_Color_Space & sp) {
    return std::to_string((unsigned)sp.primaries) + ":" + std::to_string((unsigned)sp.transfer) + ":" + x(sp.gamma);
  };
  std::string want;
  want += "W " + std::to_string(dump_id(ms)) + " " + h(gshscene_resource_hash(ms)) + " picture=" +
          h(gshscene_resource_hash(pic)) + " mode=2 coeff=1 acts=1 rspace=" + space(stitched.render_space) + " lspace=" +
          space(stitched.space) + " backdrop=" + x(0.25) + " " + x(0.5) + " " + x(0.75) + " bspace=" + space(stitched.backdrop_space) + "\n";
  want += "w kind=3 c0=" + x(0) + " c1=" + x(0) + " n=" + x(0) + " samples=0 pieces=2\n";
  want += "p lo=" + x(0.0) + " hi=" + x(0.5) + " e0=" + x(0.0) + " e1=" + x(0.0) + " leaf=1 c0=" + x(0.125) + " c1=" + x(0.875) +
          " n=" + x(2.0) + " samples=0\n";
  want += "p lo=" + x(0.5) + " hi=" + x(1.0) + " e0=" + x(0.25) + " e1=" + x(0.0) + " leaf=2 c0=" + x(0) + " c1=" + x(0) + " n=" + x(0) +
          " samples=3\n";
  want += "s " + x(0.0) + "\ns " + x(0.25) + "\ns " + x(1.0) + "\n";
 std::string power_record = "W " + std::to_string(dump_id(mp)) + " " + h(gshscene_resource_hash(mp)) + " picture=" +
      h(gshscene_resource_hash(pic)) + " mode=1 coeff=0 acts=0 rspace=0:0:" + x(0) + " lspace=0:0:" + x(0) + " backdrop=" + x(0) + " " +
      x(0) + " " + x(0) + " bspace=0:0:" + x(0) + "\nw kind=1 c0=" + x(0.125) + " c1=" + x(0.875) + " n=" + x(2.0) + " samples=0 pieces=0\n";
  std::string table_record = "W " + std::to_string(dump_id(mt)) + " " + h(gshscene_resource_hash(mt)) + " picture=" +
      h(gshscene_resource_hash(pic)) + " mode=1 coeff=0 acts=0 rspace=0:0:" + x(0) + " lspace=0:0:" + x(0) + " backdrop=" + x(0) + " " +
      x(0) + " " + x(0) + " bspace=0:0:" + x(0) + "\nw kind=2 c0=" + x(0) + " c1=" + x(0) + " n=" + x(0) + " samples=2 pieces=0\ns " +
      x(0.0) + "\ns " + x(0.75) + "\n";
  EXPECT_NE(stream->bytes.find(want), std::string::npos) << "the stitched mask's record, line by line:\n" << want << "\nin\n" << stream->bytes;
  EXPECT_NE(stream->bytes.find(table_record), std::string::npos) << "the table mask's record:\n" << table_record << "\nin\n" << stream->bytes;
  EXPECT_NE(stream->bytes.find(power_record), std::string::npos) << "the exponential mask's record:\n" << power_record << "\nin\n" << stream->bytes;
  // The group's line: the mask's hash, then the placement's.
  EXPECT_NE(stream->bytes.find(" mask=" + h(gshscene_resource_hash(ms)) + " maskmap=" + h(gshgeom_map_hash(&moved)) + "\n"), std::string::npos)
      << stream->bytes;
  EXPECT_NE(stream->bytes.find(" mask=" + h(gshscene_resource_hash(mt)) + " maskmap=" + h(gshgeom_map_hash(&moved)) + "\n"), std::string::npos);
  // The ids the records are remembered by are in the sink's workspace: the need grows with the masks, over the same groups
  // without them (each is one more id to remember).
  GSHSCENE_Render_Request probe = request_for(l, *stream, report.report);
  size_t with_masks = 0, without_masks = 0;
  ASSERT_EQ(gshscene_sink_workspace_bytes(sink.sink, &probe, &with_masks), GSHSCENE_OK);
  GSHSCENE_Render_Request plain_request = request_for(unmasked, *stream, report.report);
  ASSERT_EQ(gshscene_sink_workspace_bytes(sink.sink, &plain_request, &without_masks), GSHSCENE_OK);
  EXPECT_GE(with_masks, without_masks + 3 * sizeof(uint64_t)) << "three masks are three ids to remember";
}


namespace {

/** The primitive and arc scene of PR10: tagged and untagged paths under maps that keep a circle, mirror it, stretch it and collapse it. */
const GSHSCENE_List * primitive_list(Scene & s) {
  auto hold = [&](const GSHSCENE_Resource * r) {
    EXPECT_NE(r, nullptr);
    s.held.push_back(r);
    return r;
  };
  auto tag = [&](const GSHSCENE_Primitive & p) {
    const GSHSCENE_Resource * r = nullptr;
    EXPECT_EQ(gshscene_store_intern_primitive(s.store, &p, &r), GSHSCENE_OK);
    return hold(r);
  };
  GSHSCENE_Primitive circle;
  std::memset(&circle, 0, sizeof circle);
  circle.kind = GSHSCENE_PRIMITIVE_ELLIPSE;
  circle.cx = 50;
  circle.cy = 30;
  circle.rx = 20;
  circle.ry = 20;
  GSHSCENE_Primitive ell = circle;
  ell.cx = 10;
  ell.cy = 20;
  ell.rx = 8;
  ell.ry = 4;
  ell.flip_x = 1;
  GSHSCENE_Primitive rr;
  std::memset(&rr, 0, sizeof rr);
  rr.kind = GSHSCENE_PRIMITIVE_ROUNDED_RECT;
  rr.w = 100;
  rr.h = 60;
  const GSHGEOM_Corner corners[4] = {{10, 12}, {6, 5}, {4, 4}, {8, 9}};
  for (int i = 0; i < 4; i++) {
    rr.r[i] = corners[i];
  }
  GSHSCENE_Primitive rc;
  std::memset(&rc, 0, sizeof rc);
  rc.kind = GSHSCENE_PRIMITIVE_RECT;
  rc.x = 1;
  rc.y = 2;
  rc.w = 3;
  rc.h = 4;
  rc.flip_y = 1;
  const GSHSCENE_Resource * circle_res = tag(circle);
  GSHGEOM_Path * plain = nullptr;
  EXPECT_EQ(gshgeom_path_create(nullptr, nullptr, 2, &plain), GSHGEOM_OK);
  EXPECT_EQ(gshgeom_path_add_ellipse(plain, 50, 30, 20, 20, 0, 0), GSHGEOM_OK);
  const GSHSCENE_Resource * untagged = nullptr;
  EXPECT_EQ(gshscene_store_intern_path(s.store, plain, &untagged), GSHSCENE_OK);
  hold(untagged);
  gshgeom_path_destroy(plain);
  GSHSCENE_Paint red = solid(1, 0, 0);
  GSHGEOM_Map rot, stretch, mirror, flat;
  EXPECT_EQ(gshgeom_map_rotate(GSHGEOM_ANGLE_DEGREES, 30.0, &rot), GSHGEOM_OK);
  EXPECT_EQ(gshgeom_map_scale(2, 2.0, 1.0, 1.0, &stretch), GSHGEOM_OK);
  EXPECT_EQ(gshgeom_map_scale(2, -1.0, 1.0, 1.0, &mirror), GSHGEOM_OK);
  EXPECT_EQ(gshgeom_map_scale(2, 0.0, 1.0, 1.0, &flat), GSHGEOM_OK);
  GSHSCENE_List * l = s.open();
  auto fill = [&](const GSHSCENE_Resource * r, const GSHGEOM_Map * m) {
    EXPECT_EQ(gshscene_list_fill(l, r, m, GSHGEOM_FILL_NONZERO, &red, 0, 0.0), GSHSCENE_OK);
  };
  fill(circle_res, nullptr);
  fill(circle_res, &rot);
  fill(circle_res, &stretch);
  fill(circle_res, &mirror);
  fill(circle_res, &flat);
  fill(untagged, nullptr);
  fill(tag(ell), nullptr);
  fill(tag(rr), nullptr);
  fill(tag(rc), nullptr);
  fill(s.sq(0, 0, 4), nullptr);
  GSHSCENE_Stroke_Style st;
  gshscene_stroke_style_init(&st);
  const GSHSCENE_Resource * style = nullptr;
  EXPECT_EQ(gshscene_store_intern_stroke_style(s.store, &st, &style), GSHSCENE_OK);
  hold(style);
  EXPECT_EQ(gshscene_list_stroke(l, circle_res, style, nullptr, &red, 0, 0.0), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_close(l), GSHSCENE_OK);
  return l;
}

std::string records_dump(const GSHSCENE_Dump_Sink_Config & config, Scene & s, const GSHSCENE_List * list) {
  SinkRef sink(make_with(config, nullptr, nullptr));
  auto stream = make_stream(GSHSCENE_UNIT_MILLIMETER);
  ReportRef report;
  Rendered r = render_job(sink.sink, request_for(list, *stream, report.report));
  EXPECT_EQ(r.result, GSHSCENE_OK);
  (void)s;
  return stream->bytes;
}

/** The lines of unit @p unit's block of a dump (without the unit's own record), in order. */
std::vector<std::string> block_of(const std::string & text, int unit) {
  std::vector<std::string> out;
  const std::string head = "U " + std::to_string(unit) + " ";
  size_t at = 0;
  bool inside = false;
  while (at < text.size()) {
    size_t end = text.find('\n', at);
    if (end == std::string::npos) {
      end = text.size();
    }
    const std::string line = text.substr(at, end - at);
    at = end + 1;
    if (line.compare(0, 2, "U ") == 0) {
      inside = line.compare(0, head.size(), head) == 0;
      continue;
    }
    if (line.compare(0, 2, "E ") == 0 || line.compare(0, 2, "Q ") == 0) {
      inside = false;
    }
    if (inside) {
      out.push_back(line);
    }
  }
  return out;
}

size_t lines_starting(const std::string & text, const char * prefix) {
  size_t n = 0;
  const std::string needle = std::string("\n") + prefix;
  for (size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + 1)) {
    n++;
  }
  return n;
}

double bits_to_double(const std::string & hex) {
  uint64_t v = std::stoull(hex, nullptr, 16);
  double d;
  std::memcpy(&d, &v, sizeof d);
  return d;
}

}  // namespace

TEST(DumpSink, ThePrimitiveRecordsAreTheWriterLikeConfigurationsAndNoOthers) {
  Scene s;
  const GSHSCENE_List * list = primitive_list(s);
  const std::string plain = records_dump(config_default(), s, list);
  const std::string writer = records_dump(config_writer_like(), s, list);
  const std::string pen = records_dump(config_toolpath_like(), s, list);
  EXPECT_EQ(lines_starting(plain, "T "), 0u) << "without the configuration's records the dump is what it was";
  EXPECT_EQ(lines_starting(plain, "a "), 0u);
  EXPECT_EQ(lines_starting(pen, "T "), 0u);
  EXPECT_EQ(lines_starting(writer, "a "), 0u);
  EXPECT_EQ(lines_starting(writer, "T "), 9u) << "a tagged path in six fills and the stroke; never the untagged ones";
  const std::string circle =
      "T prim=ellipse flip_x=0 flip_y=0 cx=4049000000000000 cy=403e000000000000 rx=4034000000000000 ry=4034000000000000";
  for (int u : {0, 1, 2, 3, 4, 10}) {
    EXPECT_EQ(block_of(writer, u), (std::vector<std::string>{circle})) << u;
  }
  EXPECT_EQ(block_of(writer, 5), (std::vector<std::string>{})) << "the same geometry untagged is a path: nothing is recorded";
  EXPECT_EQ(block_of(writer, 6), (std::vector<std::string>{"T prim=ellipse flip_x=1 flip_y=0 cx=4024000000000000 cy=4034000000000000 "
                                                           "rx=4020000000000000 ry=4010000000000000"}));
  EXPECT_EQ(block_of(writer, 7),
      (std::vector<std::string>{"T prim=rounded-rect flip_x=0 flip_y=0 x=0000000000000000 y=0000000000000000 w=4059000000000000 "
                                "h=404e000000000000 rtlx=4024000000000000 rtly=4028000000000000 rtrx=4018000000000000 "
                                "rtry=4014000000000000 rbrx=4010000000000000 rbry=4010000000000000 rblx=4020000000000000 "
                                "rbly=4022000000000000"}));
  EXPECT_EQ(block_of(writer, 8), (std::vector<std::string>{"T prim=rect flip_x=0 flip_y=1 x=3ff0000000000000 y=4000000000000000 "
                                                           "w=4008000000000000 h=4010000000000000"}));
  EXPECT_EQ(block_of(writer, 9), (std::vector<std::string>{}));
}

TEST(DumpSink, AUnionClipIsRecordedWithItsMembersAndRefusedByCapsAsCU13Orders) {
  Scene s;
  const GSHSCENE_Resource * a = s.sq(0, 0, 4);
  const GSHSCENE_Resource * b = s.sq(10, 0, 4);
  const GSHSCENE_Resource * near = s.sq(2, 2, 4);
  GSHSCENE_Clip_Member m[2];
  std::memset(m, 0, sizeof m);
  m[0].resource = a;
  m[1].resource = b;
  m[1].rule = GSHGEOM_FILL_EVEN_ODD;
  const GSHSCENE_Resource * apart = nullptr;
  ASSERT_EQ(gshscene_store_intern_clip_union(s.store, m, 2, &apart), GSHSCENE_OK);
  m[1].resource = near;
  const GSHSCENE_Resource * clash = nullptr;
  ASSERT_EQ(gshscene_store_intern_clip_union(s.store, m, 2, &clash), GSHSCENE_OK);
  auto list_of = [&](const GSHSCENE_Resource * u) {
    GSHSCENE_List * l = nullptr;
    EXPECT_EQ(gshscene_list_create(nullptr, nullptr, s.store, &l), GSHSCENE_OK);
    EXPECT_EQ(gshscene_list_clip_push(l, u, nullptr, GSHGEOM_FILL_NONZERO, 0, 0.0), GSHSCENE_OK);
    GSHSCENE_Paint p{};
    p.kind = GSHSCENE_PAINT_SOLID;
    p.rgba[0] = 1;
    p.rgba[3] = 1;
    EXPECT_EQ(gshscene_list_fill(l, a, nullptr, GSHGEOM_FILL_NONZERO, &p, 0, 0.0), GSHSCENE_OK);
    EXPECT_EQ(gshscene_list_clip_pop(l), GSHSCENE_OK);
    EXPECT_EQ(gshscene_list_close(l), GSHSCENE_OK);
    return l;
  };
  GSHSCENE_List * apart_list = list_of(apart);
  GSHSCENE_List * clash_list = list_of(clash);
  const std::string plain = records_dump(config_default(), s, apart_list);
  const std::string writer = records_dump(config_writer_like(), s, apart_list);
  EXPECT_EQ(lines_starting(plain, "m "), 0u) << "the records are the configuration's";
  EXPECT_EQ(lines_starting(writer, "m "), 2u);
  EXPECT_NE(writer.find(" C res=clip-union:"), std::string::npos);
  const auto block = block_of(writer, 0);
  ASSERT_GE(block.size(), 2u);
  GSHSCENE_Clip_Member first, second;
  ASSERT_EQ(gshscene_resource_clip_union_member(apart, 0, &first), GSHSCENE_OK);
  ASSERT_EQ(gshscene_resource_clip_union_member(apart, 1, &second), GSHSCENE_OK);
  char want[160];
  snprintf(want, sizeof want, "m 0 res=path:%016llx", (unsigned long long)gshscene_resource_hash(first.resource));
  EXPECT_EQ(block[0].substr(0, std::strlen(want)), want) << "canonical order";
  EXPECT_NE(block[1].find(second.rule == GSHGEOM_FILL_EVEN_ODD ? "rule=1" : "rule=0"), std::string::npos);
  // GENERAL cleared: the overlapping union is refused UNION_OVERLAP (S24) and the disjoint one is drawn; both cleared: CLIP_UNION.
  GSHSCENE_Dump_Sink_Config fast = config_writer_like();
  GSHSCENE_Dump_Sink_Config none = config_writer_like();
  for (GSHSCENE_Sink_Caps * c : {&fast.raster_caps, &fast.stream_caps}) {
    c->flags &= ~(GSHSCENE_CAP_CLIP_UNION_GENERAL | GSHSCENE_CAP_CLIP_UNION_INNER);
  }
  for (GSHSCENE_Sink_Caps * c : {&none.raster_caps, &none.stream_caps}) {
    c->flags &= ~(GSHSCENE_CAP_CLIP_UNION | GSHSCENE_CAP_CLIP_UNION_GENERAL | GSHSCENE_CAP_CLIP_UNION_INNER);
  }
  auto reason_of = [&](const GSHSCENE_Dump_Sink_Config & config, const GSHSCENE_List * l) {
    const std::string d = records_dump(config, s, l);
    return d.find(" X class=") != std::string::npos ? d.substr(d.find(" X class=")) : std::string();
  };
  char overlap[64], unionr[64];
  snprintf(overlap, sizeof overlap, " X class=%d reason=%d", (int)GSHSCENE_ENTRY_REFUSED, (int)GSHSCENE_REASON_UNION_OVERLAP);
  snprintf(unionr, sizeof unionr, " X class=%d reason=%d", (int)GSHSCENE_ENTRY_REFUSED, (int)GSHSCENE_REASON_CLIP_UNION);
  EXPECT_EQ(reason_of(fast, clash_list).substr(0, std::strlen(overlap)), overlap);
  EXPECT_EQ(reason_of(fast, apart_list), "") << "disjoint members are drawn by a sink without GENERAL";
  EXPECT_EQ(reason_of(none, apart_list).substr(0, std::strlen(unionr)), unionr);
  EXPECT_EQ(reason_of(config_toolpath_like(), apart_list).substr(0, std::strlen(unionr)), unionr) << "a pen cannot follow a clip region (CU24)";
  EXPECT_EQ(reason_of(config_default(), clash_list), "") << "the default test sink draws any union";
  gshscene_list_destroy(apart_list);
  gshscene_list_destroy(clash_list);
  // The interning handed out one reference to each union; the store is not destroyed with one outstanding.
  gshscene_resource_release(apart);
  gshscene_resource_release(clash);
}

TEST(DumpSink, TheArcRecordsAreTheToolpathLikeConfigurationAndNeverTheChord) {
  Scene s;
  const GSHSCENE_List * list = primitive_list(s);
  const std::string pen = records_dump(config_toolpath_like(), s, list);
  auto four = [](const char * tail) {
    std::vector<std::string> v;
    for (int i = 1; i <= 4; i++) {
      v.push_back("a " + std::to_string(i) + " " + tail);
    }
    return v;
  };
  const char * const same = "circular=1 centre=4049000000000000 403e000000000000 radius=4034000000000000 positive=1";
  EXPECT_EQ(block_of(pen, 0), four(same)) << "a circle is four arcs a pen can follow as G2";
  EXPECT_EQ(block_of(pen, 5), four(same)) << "an untagged circle's arcs are the same: the arcs need no tag";
  EXPECT_EQ(block_of(pen, 2), four("circular=0")) << "a stretch makes an ellipse";
  EXPECT_EQ(block_of(pen, 4), four("circular=0")) << "a map that collapses the plane has no circle";
  EXPECT_EQ(block_of(pen, 3), four("circular=1 centre=c049000000000000 403e000000000000 radius=4034000000000000 positive=0"))
      << "a mirror keeps the circle and turns it the other way (G3)";
  EXPECT_EQ(block_of(pen, 6), four("circular=0")) << "an elliptical arc is not a circle";
  EXPECT_EQ(block_of(pen, 7), (std::vector<std::string>{
      "a 2 circular=0", "a 4 circular=1 centre=4058000000000000 404c000000000000 radius=4010000000000000 positive=1",
      "a 6 circular=0", "a 8 circular=0"})) << "a rounded rect's corners: only the equal-radii one is a circle";
  EXPECT_EQ(block_of(pen, 8), (std::vector<std::string>{}));
  EXPECT_EQ(block_of(pen, 9), (std::vector<std::string>{}));
  /* a rotation by 30 degrees keeps it a circle; the centre is the rotated one, to rounding */
  const std::vector<std::string> turned = block_of(pen, 1);
  ASSERT_EQ(turned.size(), 4u);
  for (const std::string & line : turned) {
    ASSERT_NE(line.find("circular=1"), std::string::npos) << line;
    const size_t c = line.find("centre=");
    EXPECT_NEAR(bits_to_double(line.substr(c + 7, 16)), 50.0 * std::sqrt(3.0) / 2.0 - 15.0, 1e-12);
    EXPECT_NEAR(bits_to_double(line.substr(c + 24, 16)), 25.0 + 15.0 * std::sqrt(3.0), 1e-12);
    EXPECT_NE(line.find("radius=4034000000000000 positive=1"), std::string::npos) << line;
  }
  EXPECT_EQ(pen.find("circular=0 centre"), std::string::npos);
}


// S23, HX14: a hatch fill is recorded by handle, once, with its lines and the hash of its pieces at the canonical map, in every
// configuration that draws hatches; a sink without the flag refuses the unit and writes neither the record nor the fields; the
// hatch record states the resource, so reading it back gives an equal hatch (the lossless round trip a CAD writer needs).
namespace {

struct HatchWorld {
  Scene s;
  const GSHSCENE_Resource * style = nullptr;
  const GSHSCENE_Resource * hatch_a = nullptr;
  const GSHSCENE_Resource * hatch_b = nullptr;
  std::vector<double> dashes{3.0, -1.0, 0.0, -1.0};
  GSHSCENE_Hatch_Family fam[2];
  GSHSCENE_Hatch spec_a, spec_b;
  const GSHSCENE_List * list = nullptr;
  HatchWorld() {
    GSHSCENE_Stroke_Style st;
    gshscene_stroke_style_init(&st);
    st.width = 0.25;
    st.cap = GSHSCENE_STROKE_CAP_ROUND;
    EXPECT_EQ(gshscene_store_intern_stroke_style(s.store, &st, &style), GSHSCENE_OK);
    s.held.push_back(style);
    fam[0] = {45.0, 0.5, 0.25, 0.0, 1.5, 0, nullptr};
    fam[1] = {0.0, 0.0, 0.0, 0.5, 2.0, dashes.size(), dashes.data()};
    gshscene_hatch_init(&spec_a);
    spec_a.style = style;
    spec_a.family_count = 1;
    spec_a.families = fam;
    spec_b = spec_a;
    spec_b.family_count = 2;
    spec_b.nesting = GSHSCENE_HATCH_NESTING_OUTER;
    spec_b.ink = solid(0.25, 0.5, 0.75, 1.0);
    spec_b.map = hatch_translate(0.125, 0.0);
    EXPECT_EQ(gshscene_store_intern_hatch(s.store, &spec_a, &hatch_a), GSHSCENE_OK);
    s.held.push_back(hatch_a);
    EXPECT_EQ(gshscene_store_intern_hatch(s.store, &spec_b, &hatch_b), GSHSCENE_OK);
    s.held.push_back(hatch_b);
    GSHSCENE_List * l = s.open();
    for (const GSHSCENE_Resource * h : {hatch_a, hatch_b, hatch_a}) {
      GSHSCENE_Paint p = solid(0, 0, 0, 0.5);
      p.kind = GSHSCENE_PAINT_HATCH;
      p.resource = h;
      EXPECT_EQ(gshscene_list_fill(l, s.sq(2, 2, 20), nullptr, GSHGEOM_FILL_NONZERO, &p, 0, 0.0), GSHSCENE_OK);
    }
    EXPECT_EQ(gshscene_list_close(l), GSHSCENE_OK);
    list = l;
  }
};

std::vector<std::string> lines_of(const std::string & text) {
  std::vector<std::string> out;
  for (size_t at = 0; at < text.size();) {
    size_t end = text.find('\n', at);
    out.push_back(text.substr(at, end - at));
    at = end + 1;
  }
  return out;
}

}  // namespace

TEST(DumpSink, AHatchFillCarriesItsLinesAndPiecesAndTheHatchIsRecordedOncePerHandleInEveryConfiguration) {
  HatchWorld w;
  for (int configuration = 0; configuration < 3; configuration++) {
    SinkRef sink(configuration == 0 ? make_full(nullptr, nullptr)
                                    : configuration == 1 ? make_writer_like(nullptr, nullptr) : make_toolpath_like(nullptr, nullptr));
    auto stream = make_stream(GSHSCENE_UNIT_MILLIMETER);
    ReportRef report;
    Rendered r = render_job(sink.sink, request_for(w.list, *stream, report.report));
    ASSERT_EQ(r.result, GSHSCENE_OK) << configuration;
    size_t records = 0, fills = 0;
    std::vector<std::string> fields;
    for (const std::string & line : lines_of(stream->bytes)) {
      if (line.rfind("H ", 0) == 0) {
        records++;
      }
      size_t at = line.find(" hatch=");
      if (line.find(" F res=") != std::string::npos && at != std::string::npos) {
        fills++;
        fields.push_back(line.substr(at, line.find(" box=", at) - at));
      }
    }
    // A pen follows the centerline and cannot draw the dot of the second hatch's dashes (a degenerate shape under a round cap, HX14): it
    // refuses that hatch's fill, `STROKE_STYLE`, and writes no record for it.
    const bool pen = configuration == 2;
    EXPECT_EQ(records, pen ? 1u : 2u) << "one record per handle, however many fills name it, and none for a refused hatch";
    ASSERT_EQ(fills, pen ? 2u : 3u);
    // the lines and the pieces are shape-geometry's at the canonical map: the same text for the same hatch, and for the same hatch twice
    EXPECT_EQ(fields[0], fields[pen ? 1 : 2]);
    if (!pen) {
      EXPECT_NE(fields[0], fields[1]);
    }
    EXPECT_NE(fields[0].find(" lines="), std::string::npos);
    EXPECT_NE(fields[0].find(" pieces="), std::string::npos);
    EXPECT_EQ(fields[0].find("pieces=-"), std::string::npos) << "the first draws something";
  }
}

TEST(DumpSink, ThePiecesFieldIsTheGeometrysHashAtTheCanonicalMapAndAWholePixelShiftDoesNotMoveIt) {
  HatchWorld w;
  auto text_of = [&](double dx, double dy) {
    GSHSCENE_List * l = w.s.open();
    GSHSCENE_Paint p = solid(0, 0, 0, 1.0);
    p.kind = GSHSCENE_PAINT_HATCH;
    p.resource = w.hatch_b;
    GSHGEOM_Map m = hatch_translate(dx, dy);
    EXPECT_EQ(gshscene_list_fill(l, w.s.sq(2, 2, 20), &m, GSHGEOM_FILL_NONZERO, &p, 0, 0.0), GSHSCENE_OK);
    EXPECT_EQ(gshscene_list_close(l), GSHSCENE_OK);
    SinkRef sink(make_full(nullptr, nullptr));
    auto stream = make_stream(GSHSCENE_UNIT_PIXEL);
    ReportRef report;
    Rendered r = render_job(sink.sink, request_for(l, *stream, report.report));
    EXPECT_EQ(r.result, GSHSCENE_OK);
    for (const std::string & line : lines_of(stream->bytes)) {
      size_t at = line.find(" hatch=");
      if (at != std::string::npos) {
        return line.substr(at + 1, line.find(" box=", at) - at - 1);
      }
    }
    return std::string();
  };
  const std::string base = text_of(0.25, 0.5);
  EXPECT_FALSE(base.empty());
  EXPECT_NE(base.find("hatch="), std::string::npos);
  auto pieces = [](const std::string & t) { return t.substr(t.find("pieces=")); };
  auto lines = [](const std::string & t) { return t.substr(t.find("lines="), t.find(" pieces=") - t.find("lines=")); };
  EXPECT_EQ(pieces(text_of(7.25, -3.5)), pieces(base)) << "a whole-pixel translation is the same expansion";
  EXPECT_EQ(lines(text_of(7.25, -3.5)), lines(base));
  EXPECT_NE(pieces(text_of(0.7, 0.5)), pieces(base)) << "another fraction is another expansion";
}

TEST(DumpSink, ASinkWithoutTheHatchFlagRefusesTheUnitAndWritesNeitherRecordNorFields) {
  HatchWorld w;
  GSHSCENE_Dump_Sink_Config c = config_default();
  c.raster_caps.flags &= ~GSHSCENE_CAP_HATCH;
  c.stream_caps.flags &= ~GSHSCENE_CAP_HATCH;
  SinkRef sink(make_with(c, nullptr, nullptr));
  auto stream = make_stream(GSHSCENE_UNIT_MILLIMETER);
  ReportRef report;
  Rendered r = render_job(sink.sink, request_for(w.list, *stream, report.report));
  ASSERT_EQ(r.result, GSHSCENE_OK);
  EXPECT_EQ(stream->bytes.find("\nH "), std::string::npos);
  EXPECT_EQ(stream->bytes.find(" hatch="), std::string::npos);
  size_t refused = 0;
  for (const auto & e : entries(report.report)) {
    refused += e.entry_class == GSHSCENE_ENTRY_REFUSED && e.reason == GSHSCENE_REASON_HATCH;
  }
  EXPECT_EQ(refused, 3u);
  auto strict = make_stream(GSHSCENE_UNIT_MILLIMETER);
  ReportRef sr;
  GSHSCENE_Render_Request req = request_for(w.list, *strict, sr.report);
  req.flags = GSHSCENE_RENDER_STRICT;
  EXPECT_EQ(render_job(sink.sink, req).result, GSHSCENE_ERR_REFUSED);
}

TEST(DumpSink, TheHatchRecordStatesTheResourceSoReadingItBackGivesAnEqualHatch) {
  HatchWorld w;
  SinkRef sink(make_writer_like(nullptr, nullptr));
  auto stream = make_stream(GSHSCENE_UNIT_MILLIMETER);
  ReportRef report;
  ASSERT_EQ(render_job(sink.sink, request_for(w.list, *stream, report.report)).result, GSHSCENE_OK);
  // parse the records of hatch_b back into a hatch: its style by the Q record, its families by the h and d lines
  const std::vector<std::string> lines = lines_of(stream->bytes);
  char want[64];
  std::snprintf(want, sizeof want, "H %llu ", (unsigned long long)dump_id(w.hatch_b));
  size_t at = 0;
  for (; at < lines.size() && lines[at].rfind(want, 0) != 0; at++) {
  }
  ASSERT_LT(at, lines.size());
  unsigned unit = 0, nesting = 0, ink_kind = 0, entry = 0;
  unsigned long long id = 0, hash = 0, style_id = 0, map_hash = 0, rgba[4] = {0}, gamma = 0, families = 0;
  unsigned primaries = 0, transfer = 0;
  ASSERT_EQ(std::sscanf(lines[at].c_str(),
                "H %llu %llx unit=%u nesting=%u style=%llu map=%llx ink=%u %llx %llx %llx %llx %u:%u:%llx %u families=%llu", &id, &hash,
                &unit, &nesting, &style_id, &map_hash, &ink_kind, &rgba[0], &rgba[1], &rgba[2], &rgba[3], &primaries, &transfer, &gamma,
                &entry, &families),
      16);
  EXPECT_EQ(hash, gshscene_resource_hash(w.hatch_b));
  EXPECT_EQ(style_id, dump_id(w.style));
  ASSERT_EQ(families, 2u);
  std::vector<GSHSCENE_Hatch_Family> back(2);
  std::vector<std::vector<double>> back_dashes(2);
  size_t cursor = at + 1;
  auto d = [](unsigned long long bits) {
    double v;
    std::memcpy(&v, &bits, sizeof v);
    return v;
  };
  for (size_t k = 0; k < 2; k++) {
    ASSERT_LT(cursor, lines.size());
    unsigned long long f[5] = {0}, nd = 0;
    ASSERT_EQ(std::sscanf(lines[cursor].c_str(), "h %llx %llx %llx %llx %llx dashes=%llu", &f[0], &f[1], &f[2], &f[3], &f[4], &nd), 6)
        << lines[cursor];
    cursor++;
    for (unsigned long long q = 0; q < nd; q++, cursor++) {
      unsigned long long bits = 0;
      ASSERT_EQ(std::sscanf(lines[cursor].c_str(), "d %llx", &bits), 1) << lines[cursor];
      back_dashes[k].push_back(d(bits));
    }
    back[k] = {d(f[0]), d(f[1]), d(f[2]), d(f[3]), d(f[4]), back_dashes[k].size(), back_dashes[k].empty() ? nullptr : back_dashes[k].data()};
  }
  GSHSCENE_Hatch again;
  gshscene_hatch_init(&again);
  again.angle_unit = unit;
  again.nesting = nesting;
  again.style = w.style;
  again.family_count = 2;
  again.families = back.data();
  again.map = hatch_translate(0.125, 0.0);  // the record names the map by its hash; the caller holds the map (the item's own, in a real reader)
  EXPECT_EQ(gshgeom_map_hash(&again.map), map_hash);
  again.ink = solid(d(rgba[0]), d(rgba[1]), d(rgba[2]), d(rgba[3]));
  again.ink.kind = (GSHSCENE_Paint_Kind)ink_kind;
  std::memset(&again.ink.space, 0, sizeof again.ink.space);
  again.ink.entry = entry;
  const GSHSCENE_Resource * equal = nullptr;
  ASSERT_EQ(gshscene_store_intern_hatch(w.s.store, &again, &equal), GSHSCENE_OK);
  w.s.held.push_back(equal);
  EXPECT_EQ(equal, w.hatch_b) << "equal content is the same handle";
}


// --- the fields of a hatch fill follow every part of the hatch, and its box is a stroke's (the ht-/hx- plants) --------------------------------------

namespace {

struct HatchFill {
  std::string fields;      // " hatch=<id> lines=<n> pieces=<hash|->" without the id
  uint64_t lines = 0;
  std::string pieces;
  double box[4] = {0, 0, 0, 0};
  bool found = false;
};

/** Renders a fill of @p region painted with @p hatch (under @p map, @p rule) to a stream of @p unit and reads its hatch fields back. */
HatchFill render_hatch(Scene & s, const GSHSCENE_Resource * region, const GSHSCENE_Resource * hatch, GSHGEOM_Fill_Rule rule, uint32_t unit,
    const GSHGEOM_Map * map = nullptr) {
  GSHSCENE_List * l = s.open();
  GSHSCENE_Paint p = solid(0, 0, 0, 1.0);
  p.kind = GSHSCENE_PAINT_HATCH;
  p.resource = hatch;
  EXPECT_EQ(gshscene_list_fill(l, region, map, rule, &p, 0, 0.0), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_close(l), GSHSCENE_OK);
  SinkRef sink(make_full(nullptr, nullptr));
  auto stream = make_stream(unit);
  ReportRef report;
  Rendered r = render_job(sink.sink, request_for(l, *stream, report.report));
  EXPECT_EQ(r.result, GSHSCENE_OK);
  HatchFill out;
  for (const std::string & line : lines_of(stream->bytes)) {
    size_t at = line.find(" hatch=");
    if (line.find(" F res=") == std::string::npos || at == std::string::npos) {
      continue;
    }
    out.found = true;
    size_t lp = line.find(" lines=", at);
    size_t pp = line.find(" pieces=", at);
    size_t bp = line.find(" box=", at);
    out.lines = std::strtoull(line.c_str() + lp + 7, nullptr, 10);
    out.pieces = line.substr(pp + 8, bp - pp - 8);
    std::string rest = line.substr(bp + 5);
    for (int i = 0; i < 4; i++) {
      size_t sp = rest.find(' ');
      out.box[i] = bits_to_double(rest.substr(0, sp));
      rest = sp == std::string::npos ? std::string() : rest.substr(sp + 1);
    }
    out.fields = line.substr(at + 1, bp - at - 1);
    out.fields = out.fields.substr(out.fields.find(" lines="));
  }
  EXPECT_TRUE(out.found);
  return out;
}

const GSHSCENE_Resource * pen(Scene & s, double width, uint32_t space = GSHSCENE_STROKE_WIDTH_LOCAL, uint32_t cap = GSHSCENE_STROKE_CAP_BUTT) {
  GSHSCENE_Stroke_Style st;
  gshscene_stroke_style_init(&st);
  st.width = width;
  st.width_space = space;
  st.cap = cap;
  const GSHSCENE_Resource * r = nullptr;
  EXPECT_EQ(gshscene_store_intern_stroke_style(s.store, &st, &r), GSHSCENE_OK);
  s.held.push_back(r);
  return r;
}

const GSHSCENE_Resource * hatch_of(Scene & s, const GSHSCENE_Resource * style, std::vector<GSHSCENE_Hatch_Family> fams, uint32_t nesting = 0,
    const GSHGEOM_Map * map = nullptr) {
  static std::deque<std::vector<GSHSCENE_Hatch_Family>> keep;
  keep.push_back(std::move(fams));
  GSHSCENE_Hatch h;
  gshscene_hatch_init(&h);
  h.style = style;
  h.family_count = keep.back().size();
  h.families = keep.back().data();
  h.nesting = nesting;
  if (map) {
    h.map = *map;
  }
  const GSHSCENE_Resource * r = nullptr;
  EXPECT_EQ(gshscene_store_intern_hatch(s.store, &h, &r), GSHSCENE_OK);
  s.held.push_back(r);
  return r;
}

/** A path of two nested squares of one direction: a nonzero fill covers both, an even-odd one leaves the inner a hole. */
const GSHSCENE_Resource * nested(Scene & s) {
  GSHGEOM_Path * p = nullptr;
  EXPECT_EQ(gshgeom_path_create(nullptr, nullptr, 2, &p), GSHGEOM_OK);
  EXPECT_EQ(gshgeom_path_add_rect(p, 2, 2, 20, 20, 0, 0), GSHGEOM_OK);
  EXPECT_EQ(gshgeom_path_add_rect(p, 7, 7, 10, 10, 0, 0), GSHGEOM_OK);
  const GSHSCENE_Resource * r = nullptr;
  EXPECT_EQ(gshscene_store_intern_path(s.store, p, &r), GSHSCENE_OK);
  gshgeom_path_destroy(p);
  s.held.push_back(r);
  return r;
}

GSHSCENE_Hatch_Family fam(double angle, double ox, double oy, double dx, double dy, const std::vector<double> * dashes = nullptr) {
  static std::deque<std::vector<double>> keep;
  GSHSCENE_Hatch_Family f{angle, ox, oy, dx, dy, 0, nullptr};
  if (dashes) {
    keep.push_back(*dashes);
    f.dash_count = keep.back().size();
    f.dashes = keep.back().data();
  }
  return f;
}

}  // namespace

TEST(DumpSink, EveryPartOfAHatchMovesTheHashOfItsPiecesAndItsLineCountIsTheGeometrys) {
  Scene s;
  const GSHSCENE_Resource * butt = pen(s, 0.25);
  const GSHSCENE_Resource * region = s.sq(2, 2, 20);
  // horizontal lines every 2 over [2, 22]: y = 2, 4, ..., 22
  HatchFill plain = render_hatch(s, region, hatch_of(s, butt, {fam(0, 0, 0, 0, 2.0)}), GSHGEOM_FILL_NONZERO, GSHSCENE_UNIT_PIXEL);
  EXPECT_EQ(plain.lines, 11u);
  EXPECT_NE(plain.pieces, "-");
  const std::vector<double> d = {3.0, -2.0};
  HatchFill base = render_hatch(s, region, hatch_of(s, butt, {fam(45, 0.5, 0.25, 0.3, 1.7, &d)}), GSHGEOM_FILL_NONZERO, GSHSCENE_UNIT_PIXEL);
  EXPECT_GT(base.lines, 0u);
  EXPECT_NE(base.pieces, "-");
  struct Variant {
    const char * what;
    std::vector<GSHSCENE_Hatch_Family> fams;
  };
  const Variant variants[] = {
      {"origin x", {fam(45, 1.5, 0.25, 0.3, 1.7, &d)}},
      {"along", {fam(45, 0.5, 0.25, 0.9, 1.7, &d)}},
      {"angle", {fam(40, 0.5, 0.25, 0.3, 1.7, &d)}},
      {"across", {fam(45, 0.5, 0.25, 0.3, 1.9, &d)}},
  };
  for (const Variant & v : variants) {
    HatchFill got = render_hatch(s, region, hatch_of(s, butt, v.fams), GSHGEOM_FILL_NONZERO, GSHSCENE_UNIT_PIXEL);
    EXPECT_NE(got.pieces, base.pieces) << v.what;
  }
  // the dashes (with the same total, another split)
  const std::vector<double> d2 = {2.0, -3.0};
  EXPECT_NE(render_hatch(s, region, hatch_of(s, butt, {fam(45, 0.5, 0.25, 0.3, 1.7, &d2)}), GSHGEOM_FILL_NONZERO, GSHSCENE_UNIT_PIXEL).pieces, base.pieces);
  // the hatch map: the whole pattern moves, and the nesting and the fill rule change what is covered
  GSHGEOM_Map sc;
  ASSERT_EQ(gshgeom_map_scale(2, 1.5, 1.5, 1.0, &sc), GSHGEOM_OK);
  EXPECT_NE(render_hatch(s, region, hatch_of(s, butt, {fam(45, 0.5, 0.25, 0.3, 1.7, &d)}, 0, &sc), GSHGEOM_FILL_NONZERO, GSHSCENE_UNIT_PIXEL).pieces,
            base.pieces);
  const GSHSCENE_Resource * two = nested(s);
  const GSHSCENE_Resource * h = hatch_of(s, butt, {fam(0, 0, 0, 0, 1.0)});
  HatchFill nz = render_hatch(s, two, h, GSHGEOM_FILL_NONZERO, GSHSCENE_UNIT_PIXEL);
  HatchFill eo = render_hatch(s, two, h, GSHGEOM_FILL_EVEN_ODD, GSHSCENE_UNIT_PIXEL);
  EXPECT_NE(nz.pieces, eo.pieces) << "the fill rule reaches the pieces";
  HatchFill outer = render_hatch(s, two, hatch_of(s, butt, {fam(0, 0, 0, 0, 1.0)}, GSHSCENE_HATCH_NESTING_OUTER), GSHGEOM_FILL_NONZERO, GSHSCENE_UNIT_PIXEL);
  EXPECT_NE(outer.pieces, nz.pieces) << "the nesting reaches the pieces";
  // a unit of millimeters makes the pixel another size, so the lines of the use differ
  HatchFill mm = render_hatch(s, region, hatch_of(s, butt, {fam(45, 0.5, 0.25, 0.3, 1.7, &d)}), GSHGEOM_FILL_NONZERO, GSHSCENE_UNIT_MILLIMETER);
  EXPECT_FALSE(mm.pieces.empty());
  // lines that meet the region and leave no piece (the only dash is far from it) are counted and carry no hash
  const std::vector<double> far = {1.0, -1000.0};
  HatchFill none = render_hatch(s, region, hatch_of(s, butt, {fam(0, 100, 0, 0, 2.0, &far)}), GSHGEOM_FILL_NONZERO, GSHSCENE_UNIT_PIXEL);
  EXPECT_GT(none.lines, 0u);
  EXPECT_EQ(none.pieces, "-");
}

TEST(DumpSink, TheBoxOfAHatchFillIsTheRegionsOutsetByThePenInTheTargetsUnit) {
  Scene s;
  const GSHSCENE_Resource * region = s.sq(10, 10, 10);
  for (uint32_t unit : {(uint32_t)GSHSCENE_UNIT_PIXEL, (uint32_t)GSHSCENE_UNIT_MILLIMETER}) {
    for (uint32_t space : {(uint32_t)GSHSCENE_STROKE_WIDTH_LOCAL, (uint32_t)GSHSCENE_STROKE_WIDTH_DEVICE}) {
      const GSHSCENE_Resource * wide = pen(s, 4.0, space, GSHSCENE_STROKE_CAP_SQUARE);
      HatchFill got = render_hatch(s, region, hatch_of(s, wide, {fam(0, 0, 0, 0, 3.0)}), GSHGEOM_FILL_NONZERO, unit);
      GSHGEOM_Bounds in{}, want{};
      in.min.x = 10;
      in.min.y = 10;
      in.max.x = 20;
      in.max.y = 20;
      GSHGEOM_Map id;
      gshgeom_map_identity(2, &id);
      ASSERT_EQ(gshscene_hatch_bounds(wide, &in, &id, unit, &want), GSHSCENE_OK);
      EXPECT_EQ(got.box[0], want.min.x) << unit << " " << space;
      EXPECT_EQ(got.box[1], want.min.y);
      EXPECT_EQ(got.box[2], want.max.x);
      EXPECT_EQ(got.box[3], want.max.y);
      EXPECT_LT(got.box[0], 10.0) << "past the region";
      EXPECT_GT(got.box[2], 20.0);
    }
  }
}


namespace {

/** The pieces' hash and the lines of the use as shape-geometry makes them from the same data at the canonical map of the target's unit. */
void expected_pieces(const GSHSCENE_Hatch & h, const GSHGEOM_Path * path, GSHGEOM_Fill_Rule rule, uint32_t unit, const GSHGEOM_Map & item_map,
    uint64_t * lines, std::string * pieces) {
  GSHGEOM_Hatch geom;
  std::memset(&geom, 0, sizeof geom);
  geom.angle_unit = h.angle_unit;
  geom.nesting = h.nesting;
  geom.map = h.map;
  std::vector<GSHGEOM_Hatch_Family> fams;
  for (size_t i = 0; i < h.family_count; i++) {
    const GSHSCENE_Hatch_Family & f = h.families[i];
    fams.push_back({f.angle, f.origin_x, f.origin_y, f.offset_along, f.offset_across, f.dash_count, f.dashes});
  }
  geom.family_count = fams.size();
  geom.families = fams.data();
  GSHGEOM_Map scale, pixels, canon;
  const double size = unit == GSHSCENE_UNIT_MILLIMETER ? 25.4 / 96.0 : 1.0;
  ASSERT_EQ(gshgeom_map_scale(2, 1.0 / size, 1.0 / size, 1.0, &scale), GSHGEOM_OK);
  ASSERT_EQ(gshgeom_map_compose(&scale, &item_map, &pixels), GSHGEOM_OK);
  int64_t sx, sy;
  ASSERT_EQ(gshgeom_stroke_canonical_map(&pixels, &canon, &sx, &sy), GSHGEOM_OK);
  GSHGEOM_Hatch_Pieces * p = nullptr;
  ASSERT_EQ(gshgeom_hatch_pieces(path, rule, &geom, &canon, 0, nullptr, nullptr, &p), GSHGEOM_OK);
  *lines = gshgeom_hatch_pieces_lines(p);
  char buf[32];
  std::snprintf(buf, sizeof buf, "%016llx", (unsigned long long)gshgeom_hatch_pieces_hash(p));
  *pieces = gshgeom_hatch_pieces_count(p) ? buf : "-";
  gshgeom_hatch_pieces_destroy(p);
}

}  // namespace

TEST(DumpSink, ThePiecesFieldIsWhatShapeGeometryMakesOfTheSameDataInEveryUnitUnderEveryRuleAndNesting) {
  Scene s;
  const GSHSCENE_Resource * butt = pen(s, 0.25);
  GSHGEOM_Path * region_path = nullptr;
  ASSERT_EQ(gshgeom_path_create(nullptr, nullptr, 2, &region_path), GSHGEOM_OK);
  ASSERT_EQ(gshgeom_path_add_rect(region_path, 2, 2, 20, 20, 0, 0), GSHGEOM_OK);
  ASSERT_EQ(gshgeom_path_add_rect(region_path, 7, 7, 10, 10, 0, 0), GSHGEOM_OK);
  const GSHSCENE_Resource * region = nullptr;
  ASSERT_EQ(gshscene_store_intern_path(s.store, region_path, &region), GSHSCENE_OK);
  s.held.push_back(region);
  const std::vector<double> d = {3.0, -2.0, 0.0, -1.0};
  GSHGEOM_Map sc;
  ASSERT_EQ(gshgeom_map_scale(2, 1.5, 0.75, 1.0, &sc), GSHGEOM_OK);
  GSHGEOM_Map item_map;
  ASSERT_EQ(gshgeom_map_translate(2, 0.3125, -0.6, 0.0, &item_map), GSHGEOM_OK);
  struct Case {
    std::vector<GSHSCENE_Hatch_Family> fams;
    uint32_t nesting;
    const GSHGEOM_Map * hmap;
    GSHGEOM_Fill_Rule rule;
    uint32_t unit;
  };
  const Case cases[] = {
      {{fam(45, 0.5, 0.25, 0.3, 1.7, &d)}, 0, nullptr, GSHGEOM_FILL_NONZERO, GSHSCENE_UNIT_PIXEL},
      {{fam(45, 0.5, 0.25, 0.3, 1.7, &d)}, 0, nullptr, GSHGEOM_FILL_NONZERO, GSHSCENE_UNIT_MILLIMETER},
      {{fam(30, 1.25, 0.75, 0.9, 1.3, &d), fam(120, 0.0, 0.5, 0.0, 2.1)}, 0, &sc, GSHGEOM_FILL_EVEN_ODD, GSHSCENE_UNIT_PIXEL},
      {{fam(30, 1.25, 0.75, 0.9, 1.3, &d)}, GSHSCENE_HATCH_NESTING_OUTER, nullptr, GSHGEOM_FILL_NONZERO, GSHSCENE_UNIT_MILLIMETER},
      {{fam(10, 3.5, 0.0, 0.4, 1.1, &d)}, GSHSCENE_HATCH_NESTING_IGNORE, &sc, GSHGEOM_FILL_EVEN_ODD, GSHSCENE_UNIT_MILLIMETER},
  };
  for (const Case & c : cases) {
    const GSHSCENE_Resource * hatch = hatch_of(s, butt, c.fams, c.nesting, c.hmap);
    HatchFill got = render_hatch(s, region, hatch, c.rule, c.unit, &item_map);
    GSHSCENE_Hatch h;
    ASSERT_EQ(gshscene_resource_hatch(hatch, &h), GSHSCENE_OK);
    uint64_t lines = 0;
    std::string pieces;
    expected_pieces(h, region_path, c.rule, c.unit, item_map, &lines, &pieces);
    EXPECT_EQ(got.lines, lines);
    EXPECT_EQ(got.pieces, pieces);
    EXPECT_GT(got.lines, 0u);
  }
  gshgeom_path_destroy(region_path);
}

TEST(DumpSink, EveryFailingAllocationOfARenderIsTheSinksLimitAndLeavesNothingBehind) {
  // CAP-15: the scratch of a stroke's outline, of a glyph's notes and of a hatch's pieces is taken from the allocator the sink was
  // created with, a render at a time.  Each allocation of a render is made to fail in turn, over the lists of strokes, glyph runs, a glyph
  // run that is stroked (its centerline is made of the glyphs' outlines), hatches and the primitives, under the configurations that
  // record, that write and that follow a pen; a failure is the sink's own resource limit (never a crash, never a half-written block that
  // is kept), and nothing it took is kept.
  Scene s;
  HatchWorld hw;
  const GSHSCENE_List * base[] = {stroke_list(s), glyph_list(s), primitive_list(s), answer_list(s)};
  // A stroked run of outlines.
  const GSHSCENE_Resource * sq_a = s.sq(0, 0, 2);
  const GSHSCENE_Resource * sq_b = s.sq(3, 0, 2);
  GSHSCENE_Glyph outlines[3] = {{1, 0, 0, sq_a}, {2, 5, 0, sq_b}, {3, 9, 0, sq_a}};
  GSHSCENE_Glyph_Run run{};
  run.source = GSHSCENE_GLYPHS_FROM_OUTLINES;
  run.glyph_count = 3;
  run.glyphs = outlines;
  const GSHSCENE_Resource * text = nullptr;
  ASSERT_EQ(gshscene_store_intern_glyph_run(s.store, &run, &text), GSHSCENE_OK);
  s.held.push_back(text);
  GSHSCENE_Stroke_Style pen;
  gshscene_stroke_style_init(&pen);
  pen.width = 0.5;
  pen.cap = GSHSCENE_STROKE_CAP_ROUND;
  pen.join = GSHSCENE_STROKE_JOIN_ROUND;
  const GSHSCENE_Resource * pen_style = nullptr;
  ASSERT_EQ(gshscene_store_intern_stroke_style(s.store, &pen, &pen_style), GSHSCENE_OK);
  s.held.push_back(pen_style);
  GSHSCENE_Paint ink = solid(0.2, 0.3, 0.9);
  GSHSCENE_List * stroked = s.open();
  ASSERT_EQ(gshscene_list_stroke(stroked, text, pen_style, nullptr, &ink, 0, 0.0), GSHSCENE_OK);
  gshscene_list_close(stroked);
  // A hatch over the run (its region is the run's glyphs' contours, made in the centerline scratch), and a hatch over a path whose map
  // cannot be inverted for a device pixel.
  GSHSCENE_Hatch_Family fam{45.0, 0.0, 0.0, 0.0, 1.0, 0, nullptr};
  GSHSCENE_Hatch spec;
  gshscene_hatch_init(&spec);
  spec.style = pen_style;
  spec.family_count = 1;
  spec.families = &fam;
  const GSHSCENE_Resource * hatch = nullptr;
  ASSERT_EQ(gshscene_store_intern_hatch(s.store, &spec, &hatch), GSHSCENE_OK);
  s.held.push_back(hatch);
  GSHSCENE_Paint hp = solid(0, 0, 0, 0.5);
  hp.kind = GSHSCENE_PAINT_HATCH;
  hp.resource = hatch;
  GSHSCENE_List * hatched = s.open();
  ASSERT_EQ(gshscene_list_fill(hatched, text, nullptr, GSHGEOM_FILL_NONZERO, &hp, 0, 0.0), GSHSCENE_OK);
  gshscene_list_close(hatched);
  const GSHSCENE_List * lists[] = {base[0], base[1], base[2], base[3], hw.list, stroked, hatched};
  struct Config {
    const char * name;
    GSHSCENE_Dump_Sink_Config config;
  };
  const Config configs[] = {{"default", config_default()}, {"writer", config_writer_like()}, {"pen", config_toolpath_like()}};
  int which = 0;
  for (const GSHSCENE_List * list : lists) {
    for (const Config & c : configs) {
      tracker::Tracker t;
      GSHSCENE_Allocator alloc = tracker::allocator_for(&t);
      {
        SinkRef sink(make_with(c.config, &alloc, nullptr));
        bool done = false;
        for (long k = 0; k < 800 && !done; k++) {
          auto stream = make_stream(GSHSCENE_UNIT_MILLIMETER);
          ReportRef report;
          const size_t before = t.live.size();
          t.fail_from = t.calls + k;
          t.persistent = false;
          t.failed = false;
          Rendered r = render_job(sink.sink, request_for(list, *stream, report.report));
          t.fail_from = -1;
          if (!t.failed) {
            EXPECT_TRUE(r.result == GSHSCENE_OK) << "list " << which << " " << c.name << " k=" << k;
            done = true;
          } else {
            EXPECT_TRUE(r.result == GSHSCENE_OK || r.result == GSHSCENE_ERR_LIMIT || r.result == GSHSCENE_ERR_OOM)
                << "list " << which << " " << c.name << " k=" << k << " result " << (int)r.result;
          }
          EXPECT_EQ(t.live.size(), before) << "list " << which << " " << c.name << " k=" << k << ": a render kept memory";
        }
        EXPECT_TRUE(done) << "list " << which << " " << c.name;
      }
      EXPECT_TRUE(t.live.empty()) << "list " << which << " " << c.name << ": " << t.live.size() << " blocks leaked";
    }
    which++;
  }
}

TEST(DumpSink, AStrokeOrAHatchOfARunOrAPathThatTheMapOrThePointCapCannotHoldIsTheSinksLimitNeverAnInternalError) {
  // The scratch of a stroke's outline, of a glyph run's notes and of a hatch's pieces is carved from the one block the render takes, so its
  // exhaustion is not an allocation failing but the cap of points (`max_stroke_points`) or a placement the canonical map cannot take; both
  // are the sink's resource limit (ST1, HX14), at every size, and the render after one is whole.
  Scene s;
  const GSHSCENE_Resource * sq_a = s.sq(0, 0, 2);
  const GSHSCENE_Resource * sq_b = s.sq(3, 0, 2);
  GSHSCENE_Glyph outlines[3] = {{1, 0, 0, sq_a}, {2, 5, 0, sq_b}, {3, 9, 0, sq_a}};
  GSHSCENE_Glyph_Run run{};
  run.source = GSHSCENE_GLYPHS_FROM_OUTLINES;
  run.glyph_count = 3;
  run.glyphs = outlines;
  const GSHSCENE_Resource * text = nullptr;
  ASSERT_EQ(gshscene_store_intern_glyph_run(s.store, &run, &text), GSHSCENE_OK);
  s.held.push_back(text);
  const GSHSCENE_Resource * path = s.sq(1, 1, 6);
  GSHSCENE_Stroke_Style pen;
  gshscene_stroke_style_init(&pen);
  pen.width = 0.5;
  const GSHSCENE_Resource * pen_style = nullptr;
  ASSERT_EQ(gshscene_store_intern_stroke_style(s.store, &pen, &pen_style), GSHSCENE_OK);
  s.held.push_back(pen_style);
  GSHSCENE_Hatch_Family fam{45.0, 0.0, 0.0, 0.0, 1.0, 0, nullptr};
  GSHSCENE_Hatch spec;
  gshscene_hatch_init(&spec);
  spec.style = pen_style;
  spec.family_count = 1;
  spec.families = &fam;
  const GSHSCENE_Resource * hatch = nullptr;
  ASSERT_EQ(gshscene_store_intern_hatch(s.store, &spec, &hatch), GSHSCENE_OK);
  s.held.push_back(hatch);
  GSHSCENE_Paint hp = solid(0, 0, 0, 0.5);
  hp.kind = GSHSCENE_PAINT_HATCH;
  hp.resource = hatch;
  GSHSCENE_Paint ink = solid(0.2, 0.3, 0.9);
  GSHGEOM_Map maps[9];
  // a placement the constructor refuses is replaced by the identity: only maps that were made are placed
  auto made = [&](int i, GSHGEOM_Result r) {
    if (r != GSHGEOM_OK) {
      gshgeom_map_identity(2, &maps[i]);
    }
  };
  made(0, gshgeom_map_scale(2, 1.0, 1.0, 1.0, &maps[0]));
  made(1, gshgeom_map_scale(2, 0.0, 1.0, 1.0, &maps[1]));
  made(2, gshgeom_map_scale(2, 1e300, 1e300, 1.0, &maps[2]));
  made(3, gshgeom_map_scale(2, 1e-300, 1e-300, 1.0, &maps[3]));
  made(4, gshgeom_map_scale(2, 1e150, 1e-150, 1.0, &maps[4]));
  // a translation past the range the canonical map can split, and factors whose product with the unit's scale overflows
  made(5, gshgeom_map_translate(2, 1e300, 0.0, 0.0, &maps[5]));
  made(6, gshgeom_map_translate(2, 0.0, -1e300, 0.0, &maps[6]));
  made(7, gshgeom_map_scale(2, 1.7e308, 1.7e308, 1.0, &maps[7]));
  made(8, gshgeom_map_translate(2, 9.3e18, 9.3e18, 0.0, &maps[8]));
  const size_t caps[] = {0, 1, 2, 3, 4, 8, 16, 64, 1024};
  // Runs of many glyphs: the notes of a run (a note a glyph) and its centerline are taken from a scratch of one mebibyte, so a run past
  // it is the sink's resource limit at each of the three places that take from it; the counts bracket every one.
  std::vector<const GSHSCENE_Resource *> bigs;
  for (size_t n : {size_t(300), size_t(3000), size_t(12000), size_t(30000), size_t(60000), size_t(200000)}) {
    std::vector<GSHSCENE_Glyph> many(n);
    for (size_t i = 0; i < n; i++) {
      many[i] = {1, double(i % 100) * 3.0, double(i / 100) * 3.0, (i & 1) ? sq_a : sq_b};
    }
    GSHSCENE_Glyph_Run big{};
    big.source = GSHSCENE_GLYPHS_FROM_OUTLINES;
    big.glyph_count = n;
    big.glyphs = many.data();
    const GSHSCENE_Resource * r = nullptr;
    if (gshscene_store_intern_glyph_run(s.store, &big, &r) == GSHSCENE_OK) {
      s.held.push_back(r);
      bigs.push_back(r);
    }
  }
  std::vector<const GSHSCENE_Resource *> subjects{text, path};
  subjects.insert(subjects.end(), bigs.begin(), bigs.end());
  std::set<int> verdicts;
  for (int what = 0; what < 4; what++) {
    for (const GSHSCENE_Resource * subject : subjects) {
      for (const GSHGEOM_Map & map : maps) {
        GSHSCENE_List * l = s.open();
        GSHSCENE_Result made = what < 2 ? gshscene_list_stroke(l, subject, pen_style, &map, &ink, 0, 0.0)
                                        : gshscene_list_fill(l, subject, &map, GSHGEOM_FILL_NONZERO, &hp, 0, 0.0);
        if (made != GSHSCENE_OK) {
          continue;
        }
        gshscene_list_close(l);
        for (size_t cap : caps) {
          GSHSCENE_Dump_Sink_Config c = (cap & 1) ? config_toolpath_like() : config_default();
          c.max_stroke_points = cap;
          tracker::Tracker t;
          GSHSCENE_Allocator alloc = tracker::allocator_for(&t);
          {
            SinkRef sink(make_with(c, &alloc, nullptr));
            auto stream = make_stream(GSHSCENE_UNIT_MILLIMETER);
            ReportRef report;
            Rendered r = render_job(sink.sink, request_for(l, *stream, report.report));
            EXPECT_TRUE(r.result == GSHSCENE_OK || r.result == GSHSCENE_ERR_LIMIT)
                << "what " << what << " cap " << cap << " result " << (int)r.result;
            if (stream->bytes.find(" reason=" + std::to_string((int)GSHSCENE_REASON_RESOURCE_LIMIT)) != std::string::npos) {
              verdicts.insert(what * 16 + (int)GSHSCENE_ERR_LIMIT);
            }
          }
          EXPECT_TRUE(t.live.empty());
        }
      }
    }
  }
  for (int what = 0; what < 4; what++) {
    EXPECT_TRUE(verdicts.count(what * 16 + (int)GSHSCENE_ERR_LIMIT)) << "what " << what << " never reached the limit";
  }
}

#ifndef _WIN32
// The system's mutex initialisation, made to fail on demand: the executable's definition is the one the library's call resolves to, and every
// other call is passed on to the system's.
static std::atomic<int> g_mutex_init_failures{0};

extern "C" int pthread_mutex_init(pthread_mutex_t * mutex, const pthread_mutexattr_t * attr) {
  using Real = int (*)(pthread_mutex_t *, const pthread_mutexattr_t *);
  static Real real = reinterpret_cast<Real>(dlsym(RTLD_NEXT, "pthread_mutex_init"));
  int armed = g_mutex_init_failures.load();
  while (armed > 0 && !g_mutex_init_failures.compare_exchange_weak(armed, armed - 1)) {
  }
  if (armed > 0) {
    return ENOMEM;
  }
  return real(mutex, attr);
}
#endif

TEST(DumpSink, ASinkWhoseMutexCannotBeMadeIsRefusedAsOutOfMemoryAndLeavesNothingBehind) {
#ifdef _WIN32
  GTEST_SKIP() << "a Windows SRWLOCK has no initialisation that can fail";
#else
  tracker::Tracker t;
  GSHSCENE_Allocator alloc = tracker::allocator_for(&t);
  GSHSCENE_Dump_Sink_Config c = config_default();
  GSHSCENE_Sink * sink = nullptr;
  g_mutex_init_failures = 1;
  GSHSCENE_Result r = gshscene_dump_sink_create(&alloc, nullptr, &c, &sink);
  g_mutex_init_failures = 0;
  EXPECT_EQ(r, GSHSCENE_ERR_OOM);
  EXPECT_EQ(sink, nullptr);
  EXPECT_TRUE(t.live.empty()) << t.live.size() << " blocks kept by a refused create";
  // and the next create, once the system can make a mutex, is whole
  r = gshscene_dump_sink_create(&alloc, nullptr, &c, &sink);
  EXPECT_EQ(r, GSHSCENE_OK);
  gshscene_sink_destroy(sink);
  EXPECT_TRUE(t.live.empty());
#endif
}

TEST(DumpSink, TheWalkOfAListIsAlwaysMadeInTheBytesTheSinkCarvesForItSoItsInternalErrorIsUnreachable) {
  // The dump sink carves gshscene_expansion_bytes(list) for the walk and starts it there; that start fails for a list that is not closed, for no
  // memory, or for fewer bytes, and the contract layer refuses an open list before the sink sees it, while the carve is never smaller than the
  // bytes and never null.  So the INTERNAL a failed start would return is no API input's.
  Scene s;
  const GSHSCENE_List * lists[] = {stroke_list(s), glyph_list(s), primitive_list(s), answer_list(s)};
  for (const GSHSCENE_List * list : lists) {
    std::vector<unsigned char> exact(gshscene_expansion_bytes(list) + sizeof(void *));
    GSHSCENE_Expansion walk;
    EXPECT_EQ(gshscene_expansion_init(&walk, list, exact.data(), gshscene_expansion_bytes(list)), GSHSCENE_OK);
    EXPECT_EQ(gshscene_expansion_init(&walk, list, exact.data(), gshscene_expansion_bytes(list) - 1), GSHSCENE_ERR_INVALID);
  }
  GSHSCENE_List * open = s.open();
  GSHSCENE_Paint red = solid(1, 0, 0);
  ASSERT_EQ(gshscene_list_fill(open, s.sq(0, 0, 4), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0), GSHSCENE_OK);
  SinkRef sink(make_full(nullptr, nullptr));
  auto stream = make_stream(GSHSCENE_UNIT_MILLIMETER);
  ReportRef report;
  GSHSCENE_Render_Request req = request_for(open, *stream, report.report);
  GSHSCENE_Job job{};
  EXPECT_EQ(gshscene_sink_begin(sink.sink, &req, &job), GSHSCENE_ERR_INVALID);
}

TEST(DumpSink, TheHashOfAReportInItsDumpIsAlwaysSixteenDigits) {
  // %016 in the report line: a hash below 2^60 has leading zeros, which are digits of the line (the vectors, and the diff of two dumps, are
  // text). Reports of one to 120 placeholders are dumped: some hashes have a leading zero, and every hash is sixteen digits.
  Scene s;
  int leading_zero = 0;
  for (int n = 1; n <= 120; n++) {
    GSHSCENE_List * l = s.open();
    for (int i = 0; i < n; i++) {
      EXPECT_EQ(gshscene_list_placeholder(l, GSHSCENE_PLACEHOLDER_SOURCE_COLR, GSHSCENE_PLACEHOLDER_COLR_NO_RECORD, 0, nullptr, nullptr,
                    (int32_t)(i % 5), 0.0),
          GSHSCENE_OK);
    }
    EXPECT_EQ(gshscene_list_close(l), GSHSCENE_OK);
    SinkRef sink(make_full(nullptr, nullptr));
    auto stream = make_stream(GSHSCENE_UNIT_MILLIMETER);
    ReportRef report;
    ASSERT_EQ(render_job(sink.sink, request_for(l, *stream, report.report)).result, GSHSCENE_OK);
    std::string text = report_dump(report.report);
    size_t at = text.find("hash=");
    ASSERT_NE(at, std::string::npos);
    size_t end = text.find('\n', at);
    EXPECT_EQ(end - (at + 5), 16u) << text;
    leading_zero += text[at + 5] == '0';
  }
  EXPECT_GT(leading_zero, 0) << "the test sees a hash with a leading zero";
}

TEST(DumpSink, AHatchFillOfAGlyphRunCarriesTheLinesAndPiecesOfTheRunsContoursAsOneRegion) {
  // HX14: the region of a hatch over a run is the path of all its glyphs' contours (the run is one region); the record has its lines and the
  // hash of its pieces like a path's. Three squares side by side, hatched at 45 degrees a unit apart: lines, and pieces that are not "-".
  Scene s;
  const GSHSCENE_Resource * sq_a = s.sq(0, 0, 4);
  GSHSCENE_Glyph g[3] = {{1, 0, 0, sq_a}, {2, 6, 0, sq_a}, {3, 12, 0, sq_a}};
  GSHSCENE_Glyph_Run run{};
  run.source = GSHSCENE_GLYPHS_FROM_OUTLINES;
  run.glyph_count = 3;
  run.glyphs = g;
  const GSHSCENE_Resource * text = nullptr;
  ASSERT_EQ(gshscene_store_intern_glyph_run(s.store, &run, &text), GSHSCENE_OK);
  s.held.push_back(text);
  GSHSCENE_Stroke_Style pen;
  gshscene_stroke_style_init(&pen);
  pen.width = 0.25;
  const GSHSCENE_Resource * pen_style = nullptr;
  ASSERT_EQ(gshscene_store_intern_stroke_style(s.store, &pen, &pen_style), GSHSCENE_OK);
  s.held.push_back(pen_style);
  GSHSCENE_Hatch_Family fam{45.0, 0.0, 0.0, 0.0, 1.0, 0, nullptr};
  GSHSCENE_Hatch spec;
  gshscene_hatch_init(&spec);
  spec.style = pen_style;
  spec.family_count = 1;
  spec.families = &fam;
  const GSHSCENE_Resource * hatch = nullptr;
  ASSERT_EQ(gshscene_store_intern_hatch(s.store, &spec, &hatch), GSHSCENE_OK);
  s.held.push_back(hatch);
  GSHSCENE_Paint hp = solid(0, 0, 0, 0.5);
  hp.kind = GSHSCENE_PAINT_HATCH;
  hp.resource = hatch;
  GSHSCENE_List * l = s.open();
  ASSERT_EQ(gshscene_list_fill(l, text, nullptr, GSHGEOM_FILL_NONZERO, &hp, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_close(l), GSHSCENE_OK);
  SinkRef sink(make_full(nullptr, nullptr));
  auto stream = make_stream(GSHSCENE_UNIT_MILLIMETER);
  ReportRef report;
  ASSERT_EQ(render_job(sink.sink, request_for(l, *stream, report.report)).result, GSHSCENE_OK);
  size_t fills = 0;
  for (const std::string & line : lines_of(stream->bytes)) {
    size_t at = line.find(" hatch=");
    if (line.find(" F res=") != std::string::npos && at != std::string::npos) {
      fills++;
      const std::string field = line.substr(at, line.find(" box=", at) - at);
      EXPECT_NE(field.find(" lines="), std::string::npos) << line;
      EXPECT_EQ(field.find(" lines=0"), std::string::npos) << "the hatch lines cross the squares: " << field;
      EXPECT_NE(field.find(" pieces="), std::string::npos) << line;
      EXPECT_EQ(field.find("pieces=-"), std::string::npos) << "the run's region is hatched: " << field;
    }
  }
  EXPECT_EQ(fills, 1u) << stream->bytes;
}

TEST(DumpSink, ANullListHoldsNothingAndAPaintWhoseResourceIsOfAnotherKindIsRefused) {
  // The witnesses of two arguments (tools/argued-plants.json): the dump sink's walk of a list's pictures may be handed no list because a
  // list that is none has no item (the kind test before it only saves the call), and a gradient test on an item need only read the
  // resource's kind where the paint says gradient because the list refuses a paint whose resource is of another kind.
  EXPECT_EQ(gshscene_list_count(nullptr), 0u);
  Scene s;
  const GSHSCENE_Resource * path = s.sq(0, 0, 4);
  GSHSCENE_List * l = s.open();
  for (GSHSCENE_Paint_Kind k : {GSHSCENE_PAINT_GRADIENT, GSHSCENE_PAINT_IMAGE, GSHSCENE_PAINT_PATTERN, GSHSCENE_PAINT_HATCH}) {
    GSHSCENE_Paint p = solid(0, 0, 0, 1.0);
    p.kind = k;
    p.resource = path;
    EXPECT_NE(gshscene_list_fill(l, path, nullptr, GSHGEOM_FILL_NONZERO, &p, 0, 0.0), GSHSCENE_OK) << (int)k;
  }
  EXPECT_EQ(gshscene_list_count(l), 0u) << "none of them was recorded";
}

// --- a glyph run from a font as a member of a clip union and as an inner clip (clip_union.h, CU24; report.h, `member`) ---------------

namespace {

/** A union of the given members and a list that clips a fill by it; the union is held by @p s. */
struct FontUnion {
  const GSHSCENE_Resource * u = nullptr;
  const GSHSCENE_List * list = nullptr;
};

GSHSCENE_Clip_Member part(const GSHSCENE_Resource * r, const GSHSCENE_Clip_Inner * inner = nullptr, size_t inner_count = 0) {
  GSHSCENE_Clip_Member m{};
  m.resource = r;
  m.rule = GSHGEOM_FILL_NONZERO;
  m.inner = inner;
  m.inner_count = inner_count;
  return m;
}

GSHSCENE_Clip_Inner inner_part(const GSHSCENE_Resource * r) {
  GSHSCENE_Clip_Inner in{};
  in.resource = r;
  in.rule = GSHGEOM_FILL_NONZERO;
  return in;
}

FontUnion make_font_union(Scene & s, std::vector<GSHSCENE_Clip_Member> members) {
  FontUnion f;
  EXPECT_EQ(gshscene_store_intern_clip_union(s.store, members.data(), members.size(), &f.u), GSHSCENE_OK);
  s.held.push_back(f.u);
  GSHSCENE_Paint red = solid(1, 0, 0);
  GSHSCENE_List * l = s.open();
  gshscene_list_clip_push(l, f.u, nullptr, GSHGEOM_FILL_NONZERO, 0, 0.0);
  gshscene_list_fill(l, s.sq(0, 0, 60), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  gshscene_list_clip_pop(l);
  EXPECT_EQ(gshscene_list_close(l), GSHSCENE_OK);
  f.list = l;
  return f;
}

/** The canonical index of the member of @p u whose own resource is @p r. */
size_t member_index(const GSHSCENE_Resource * u, const GSHSCENE_Resource * r) {
  for (size_t i = 0; i < gshscene_resource_clip_union_count(u); i++) {
    GSHSCENE_Clip_Member m{};
    gshscene_resource_clip_union_member(u, i, &m);
    if (m.resource == r) {
      return i;
    }
  }
  ADD_FAILURE() << "no such member";
  return 0;
}

/** The hash of a report of a render that succeeded, restated from the spelling in report.h: the class byte's bit 7 and a trailing `u64` mark an entry's member. */
uint64_t restated_report_hash(const GSHSCENE_Report * report) {
  const GSHSCENE_Report_Summary sum = summary(report);
  GSHGEOM_Hash h;
  gshgeom_hash_init(&h);
  gshgeom_hash_u32(&h, 1);
  gshgeom_hash_u32(&h, 0x54525052u);
  gshgeom_hash_u32(&h, (uint32_t)sum.result);
  gshgeom_hash_u64(&h, sum.units_total);
  gshgeom_hash_u64(&h, sum.units_processed);
  gshgeom_hash_u64(&h, sum.units_done);
  gshgeom_hash_u64(&h, sum.counted);
  gshgeom_hash_u8(&h, (uint8_t)(sum.overflowed != 0));
  for (int c = GSHSCENE_ENTRY_REFUSED; c < GSHSCENE_ENTRY_CLASS_COUNT; c++) {
    gshgeom_hash_u64(&h, sum.by_class[c]);
  }
  gshgeom_hash_u64(&h, sum.static_bytes);
  gshgeom_hash_u64(&h, sum.work_max);
  gshgeom_hash_u32(&h, (uint32_t)sum.failure.result);
  gshgeom_hash_u64(&h, sum.failure.chain_count);
  const auto e = entries(report);
  gshgeom_hash_u64(&h, e.size());
  for (const auto & x : e) {
    gshgeom_hash_u8(&h, (uint8_t)(x.entry_class | (x.member ? 0x80u : 0u)));
    gshgeom_hash_u32(&h, (uint32_t)x.reason);
    gshgeom_hash_u64(&h, x.chain_count);
    for (size_t k = 0; k < x.chain_count; k++) {
      gshgeom_hash_u64(&h, x.chain[k]);
    }
    gshgeom_hash_u64(&h, x.second);
    gshgeom_hash_f64(&h, x.depth);
    if (x.member) {
      gshgeom_hash_u64(&h, x.member);
    }
  }
  return gshgeom_hash_value(&h);
}

}  // namespace

TEST(DumpSink, AFontRunIsAUnionMemberAndAnUnavailableGlyphNamesItsPart) {
  Scene s;
  const GSHSCENE_Resource * face = s.face();
  const GSHSCENE_Resource * text = s.glyphs(face, {1, 9, 2}, 6.0, GSHSCENE_HINT_NONE); // glyph 9 is unavailable: index 1 of the run
  FontUnion f = make_font_union(s, {part(text), part(s.sq(30, 30, 10))});
  SinkRef sink(make_full(nullptr, nullptr));
  auto stream = make_stream();
  ReportRef report;
  ASSERT_EQ(render_job(sink.sink, request_for(f.list, *stream, report.report)).result, GSHSCENE_OK);
  auto e = entries(report.report);
  const size_t i = member_index(f.u, text);
  ASSERT_EQ(e.size(), 1u);
  EXPECT_EQ(e[0].entry_class, GSHSCENE_ENTRY_REFUSED);
  EXPECT_EQ(e[0].reason, GSHSCENE_REASON_GLYPH_UNAVAILABLE);
  ASSERT_EQ(e[0].chain_count, 1u);
  EXPECT_EQ(e[0].chain[0], 0u);
  EXPECT_EQ(e[0].second, 1u) << "the glyph's index in the run";
  EXPECT_EQ(e[0].member, GSHSCENE_REPORT_MEMBER(i));
  EXPECT_NE(e[0].member, 0u);
  // the glyph records of the part are in the dump, whatever records the configuration asks for
  EXPECT_NE(stream->bytes.find("Y 0 "), std::string::npos) << stream->bytes;
  EXPECT_NE(stream->bytes.find("Y 1 x reason="), std::string::npos) << stream->bytes;
}

TEST(DumpSink, AFontRunAsAnInnerClipNamesItsInnerIndex) {
  Scene s;
  const GSHSCENE_Resource * face = s.face();
  const GSHSCENE_Resource * text = s.glyphs(face, {1, 9}, 6.0, GSHSCENE_HINT_NONE);
  const GSHSCENE_Resource * base = s.sq(0, 0, 50);
  GSHSCENE_Clip_Inner inner[1] = {inner_part(text)};
  FontUnion f = make_font_union(s, {part(base, inner, 1), part(s.sq(30, 30, 10))});
  SinkRef sink(make_full(nullptr, nullptr));
  auto stream = make_stream();
  ReportRef report;
  ASSERT_EQ(render_job(sink.sink, request_for(f.list, *stream, report.report)).result, GSHSCENE_OK);
  auto e = entries(report.report);
  const size_t i = member_index(f.u, base);
  ASSERT_EQ(e.size(), 1u);
  EXPECT_EQ(e[0].reason, GSHSCENE_REASON_GLYPH_UNAVAILABLE);
  EXPECT_EQ(e[0].second, 1u);
  EXPECT_EQ(e[0].member, GSHSCENE_REPORT_INNER(i, 0));
  EXPECT_EQ(e[0].member & 0xffffu, 1u);
  EXPECT_EQ(e[0].member >> 16, i + 1);
}

TEST(DumpSink, ASinkWithoutGlyphsFromAFontRefusesAUnionWithAFontPartNamingIt) {
  Scene s;
  const GSHSCENE_Resource * text = s.glyphs(s.face(), {1, 2}, 6.0, GSHSCENE_HINT_NONE);
  FontUnion f = make_font_union(s, {part(s.sq(30, 30, 10)), part(text)});
  SinkRef sink(make_narrow(nullptr, nullptr));
  auto stream = make_stream();
  ReportRef report;
  ASSERT_EQ(render_job(sink.sink, request_for(f.list, *stream, report.report)).result, GSHSCENE_OK);
  auto e = entries(report.report);
  ASSERT_EQ(e.size(), 1u);
  EXPECT_EQ(e[0].entry_class, GSHSCENE_ENTRY_REFUSED);
  EXPECT_EQ(e[0].reason, GSHSCENE_REASON_GLYPH_SOURCE);
  EXPECT_EQ(e[0].second, 0u);
  EXPECT_EQ(e[0].member, GSHSCENE_REPORT_MEMBER(member_index(f.u, text)));
}

TEST(DumpSink, AFontPartWhoseFaceIsUnboundRefusesTheUnionNamingItAndSkipsItsBlock) {
  Scene s;
  const GSHSCENE_Resource * text = s.glyphs(s.face(1, 0), {1}, 6.0, GSHSCENE_HINT_NONE);
  FontUnion f = make_font_union(s, {part(text), part(s.sq(30, 30, 10))});
  SinkRef sink(make_full(nullptr, nullptr));
  auto stream = make_stream();
  ReportRef report;
  ASSERT_EQ(render_job(sink.sink, request_for(f.list, *stream, report.report)).result, GSHSCENE_OK);
  auto e = entries(report.report);
  ASSERT_EQ(e.size(), 1u);
  EXPECT_EQ(e[0].entry_class, GSHSCENE_ENTRY_REFUSED);
  EXPECT_EQ(e[0].reason, GSHSCENE_REASON_FACE_UNBOUND);
  EXPECT_EQ(e[0].member, GSHSCENE_REPORT_MEMBER(member_index(f.u, text)));
  EXPECT_EQ(summary(report.report).by_class[GSHSCENE_ENTRY_REFUSED], 1u);
  EXPECT_EQ(stream->bytes.find("F res=path:"), std::string::npos) << "the fill inside the refused block is not drawn";
}

TEST(DumpSink, AStrictRenderStopsAtAFontPartsRefusedGlyph) {
  Scene s;
  s.provider.flags = GSHSCENE_FACE_HINTING;
  // glyph 5: its program fails, and under FONT_STRICT that refuses the glyph
  const GSHSCENE_Resource * text = s.glyphs(s.face(), {1, 5}, 6.0, GSHSCENE_HINT_FONT_STRICT);
  FontUnion f = make_font_union(s, {part(text), part(s.sq(30, 30, 10))});
  SinkRef sink(make_full(nullptr, nullptr));
  auto raster = make_raster(); // the fast tier, whose hinting is the provider's, is the raster's
  ReportRef report;
  GSHSCENE_Render_Request req = request_for(f.list, *raster, report.report);
  req.flags |= GSHSCENE_RENDER_STRICT;
  EXPECT_EQ(render_job(sink.sink, req).result, GSHSCENE_ERR_REFUSED);
  bool found = false;
  for (const auto & x : entries(report.report)) {
    if (x.member != 0 && x.entry_class == GSHSCENE_ENTRY_REFUSED && x.second == 1u) {
      found = true;
      EXPECT_EQ(x.member, GSHSCENE_REPORT_MEMBER(member_index(f.u, text)));
    }
  }
  EXPECT_TRUE(found);
}

TEST(DumpSink, TheMemberOfAnEntryIsInTheHashTheDumpAndTheOrder) {
  Scene s;
  const GSHSCENE_Resource * text = s.glyphs(s.face(), {1, 9}, 6.0, GSHSCENE_HINT_NONE);
  FontUnion f = make_font_union(s, {part(text), part(s.sq(30, 30, 10))});
  SinkRef sink(make_full(nullptr, nullptr));
  auto stream = make_stream();
  ReportRef report;
  ASSERT_EQ(render_job(sink.sink, request_for(f.list, *stream, report.report)).result, GSHSCENE_OK);
  capture::Stream captured;
  ASSERT_EQ(gshscene_report_dump(report.report, captured.get()), GSHSCENE_OK);
  std::string dump = captured.finish();
  const std::string want = " member=" + std::to_string(GSHSCENE_REPORT_MEMBER(member_index(f.u, text)));
  EXPECT_NE(dump.find(want), std::string::npos) << dump;
  EXPECT_EQ(gshscene_report_hash(report.report), restated_report_hash(report.report)) << "the spelling of report.h";
  // an entry without a part has no member in its line, and a different member is a different hash
  ReportRef plain;
  Scene s2;
  GSHSCENE_Paint red = solid(1, 0, 0);
  GSHSCENE_List * l = s2.open();
  gshscene_list_fill(l, s2.glyphs(s2.face(), {1, 9}, 6.0, GSHSCENE_HINT_NONE), nullptr, GSHGEOM_FILL_NONZERO, &red, 0, 0.0);
  gshscene_list_close(l);
  auto stream2 = make_stream();
  ASSERT_EQ(render_job(sink.sink, request_for(l, *stream2, plain.report)).result, GSHSCENE_OK);
  auto pe = entries(plain.report);
  ASSERT_EQ(pe.size(), 1u);
  EXPECT_EQ(pe[0].member, 0u);
  EXPECT_NE(gshscene_report_hash(plain.report), gshscene_report_hash(report.report));
  EXPECT_EQ(gshscene_report_hash(plain.report), restated_report_hash(plain.report)) << "an entry without a part is spelled as before";
}

TEST(DumpSink, AFailingAllocationInAFontUnionRenderLeavesTheSinkUsable) {
  Scene s;
  const GSHSCENE_Resource * text = s.glyphs(s.face(), {1, 9, 2}, 6.0, GSHSCENE_HINT_NONE);
  FontUnion f = make_font_union(s, {part(text), part(s.sq(30, 30, 10))});
  bool finished = false;
  long ooms = 0;
  for (long k = 0; k < 4000 && !finished; k++) {
    tracker::Tracker t;
    GSHSCENE_Allocator alloc = tracker::allocator_for(&t);
    {
      SinkRef sink(make_full(&alloc, nullptr));
      ASSERT_NE(sink.sink, nullptr);
      auto stream = make_stream();
      ReportRef report(&alloc);
      t.fail_from = t.calls + k;
      const GSHSCENE_Result r = render_job(sink.sink, request_for(f.list, *stream, report.report)).result;
      t.fail_from = -1;
      if (r == GSHSCENE_ERR_OOM) {
        ooms++;
      } else {
        ASSERT_EQ(r, GSHSCENE_OK) << "call " << k;
        finished = true;
      }
    }
    EXPECT_TRUE(t.live.empty()) << "call " << k << " leaked";
  }
  EXPECT_TRUE(finished);
  EXPECT_GT(ooms, 0);
}

// FL1, D-FL11: a sink that applies filters records a filtered group with its filter's hash; one without the flag refuses the group,
// `FILTER`; one with the flag and not every primitive refuses it naming the missing bits, `FILTER_PRIMITIVE`; one without canonical space
// refuses a group under a rotated map, `FILTER_MAP`, and a refused group's block is skipped.
TEST(DumpSink, AFilteredGroupIsRecordedOrRefusedByWhatTheSinkApplies) {
  Scene s;
  GSHSCENE_Filter_Input prev = {GSHSCENE_FILTER_INPUT_PREVIOUS, 0};
  GSHSCENE_Filter_Primitive blur{};
  blur.kind = GSHSCENE_FILTER_GAUSSIAN_BLUR;
  blur.input_count = 1;
  blur.inputs = &prev;
  blur.sx = 2;
  blur.sy = 2;
  GSHSCENE_Filter_Primitive shift{};
  shift.kind = GSHSCENE_FILTER_OFFSET;
  shift.input_count = 1;
  shift.inputs = &prev;
  shift.dx = 1;
  GSHSCENE_Filter_Primitive prims[2] = {blur, shift};
  GSHSCENE_Filter f{};
  f.region_mode = GSHSCENE_FILTER_REGION_AUTO;
  f.color_space = GSHSCENE_FILTER_SPACE_LINEAR_RGB;
  f.primitive_count = 2;
  f.primitives = prims;
  const GSHSCENE_Resource * filter = nullptr;
  ASSERT_EQ(gshscene_store_intern_filter(s.store, &f, &filter), GSHSCENE_OK);
  s.held.push_back(filter);
  GSHSCENE_List * l = s.open();
  GSHSCENE_Group g{};
  g.opacity = 1.0;
  g.filter = filter;
  ASSERT_EQ(gshscene_list_group_push(l, &g, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_fill(l, s.sq(2, 2, 8), nullptr, GSHGEOM_FILL_NONZERO, nullptr, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_group_pop(l), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_close(l), GSHSCENE_OK);
  const uint32_t both = (1u << GSHSCENE_FILTER_GAUSSIAN_BLUR) | (1u << GSHSCENE_FILTER_OFFSET) | GSHSCENE_FILTER_NATIVE_REGION_AUTO;
  struct Want {
    const char * name;
    bool rotated;
    GSHSCENE_Reason reason;  // 0: drawn
    size_t second;
  };
  const Want wants[] = {
      {"every primitive and feature", true, (GSHSCENE_Reason)0, 0},
      {"no flag", false, GSHSCENE_REASON_FILTER, 0},
      {"no primitive", false, GSHSCENE_REASON_FILTER_PRIMITIVE, both},
      {"no offset and no auto region", false, GSHSCENE_REASON_FILTER_PRIMITIVE,
          (size_t)((1u << GSHSCENE_FILTER_OFFSET) | GSHSCENE_FILTER_NATIVE_REGION_AUTO)},
      {"no canonical space, axis aligned", false, (GSHSCENE_Reason)0, 0},
      {"no canonical space, rotated", true, GSHSCENE_REASON_FILTER_MAP, 0},
  };
  for (size_t k = 0; k < sizeof wants / sizeof wants[0]; k++) {
    const Want & w = wants[k];
    GSHSCENE_Dump_Sink_Config c = config_default();
    for (GSHSCENE_Sink_Caps * caps : {&c.raster_caps, &c.stream_caps}) {
      switch (k) {
        case 1:
          caps->flags &= ~GSHSCENE_CAP_GROUP_FILTER;
          break;
        case 2:
          caps->filter_native = 0;
          break;
        case 3:
          caps->filter_native = (1u << GSHSCENE_FILTER_GAUSSIAN_BLUR);
          break;
        case 4:
        case 5:
          caps->filter_native &= ~GSHSCENE_FILTER_NATIVE_CANONICAL_SPACE;
          break;
        default:
          break;
      }
    }
    SinkRef sink(make_with(c, nullptr, nullptr));
    auto stream = make_stream(GSHSCENE_UNIT_MILLIMETER);
    if (k >= 4) {
      GSHGEOM_Map turn;
      ASSERT_EQ(gshgeom_map_rotate(GSHGEOM_ANGLE_DEGREES, 30.0, &turn), GSHGEOM_OK);
      if (w.rotated) {
        stream->target.map = turn;
      }
    }
    ReportRef report;
    Rendered r = render_job(sink.sink, request_for(l, *stream, report.report));
    ASSERT_EQ(r.result, GSHSCENE_OK) << w.name;
    auto got = sinkconf::entries(report.report);
    char want_hash[40];
    std::snprintf(want_hash, sizeof want_hash, " filter=%016llx", (unsigned long long)gshscene_resource_hash(filter));
    const bool recorded = stream->bytes.find(want_hash) != std::string::npos;
    if (w.reason == 0) {
      EXPECT_TRUE(got.empty()) << w.name;
      EXPECT_TRUE(recorded) << w.name << ": the group's record names the filter\n" << stream->bytes;
    } else {
      ASSERT_EQ(got.size(), 1u) << w.name;
      EXPECT_EQ(got[0].reason, w.reason) << w.name;
      EXPECT_EQ(got[0].second, w.second) << w.name;
      EXPECT_EQ(got[0].chain_count, 1u) << w.name;
      EXPECT_FALSE(recorded) << w.name << ": a refused group's block is skipped";
    }
  }
  EXPECT_STREQ(gshscene_reason_string(GSHSCENE_REASON_FILTER), "filter");
  EXPECT_STREQ(gshscene_reason_string(GSHSCENE_REASON_FILTER_PRIMITIVE), "filter-primitive");
  EXPECT_STREQ(gshscene_reason_string(GSHSCENE_REASON_FILTER_MAP), "filter-map");
}

// D-FL13: a backdrop group is refused by name by a sink that lacks `BACKDROP` (a filter sink without it still draws the own-content
// group, and a sink without the flag refuses with `FILTER` as before), and the record of the group that is drawn says `fmode=1`.
TEST(DumpSink, ABackdropFilterIsRecordedOrRefusedByTheBackdropBit) {
  Scene s;
  GSHSCENE_Filter_Input prev = {GSHSCENE_FILTER_INPUT_PREVIOUS, 0};
  GSHSCENE_Filter_Primitive blur{};
  blur.kind = GSHSCENE_FILTER_GAUSSIAN_BLUR;
  blur.input_count = 1;
  blur.inputs = &prev;
  blur.sx = 2;
  blur.sy = 2;
  GSHSCENE_Filter f{};
  f.region_mode = GSHSCENE_FILTER_REGION_AUTO;
  f.color_space = GSHSCENE_FILTER_SPACE_LINEAR_RGB;
  f.primitive_count = 1;
  f.primitives = &blur;
  const GSHSCENE_Resource * filter = nullptr;
  ASSERT_EQ(gshscene_store_intern_filter(s.store, &f, &filter), GSHSCENE_OK);
  s.held.push_back(filter);
  struct Want {
    const char * name;
    uint32_t mode;
    int variant;  // 0 every bit, 1 no BACKDROP bit, 2 no flag
    GSHSCENE_Reason reason;  // 0: drawn
    size_t second;
  };
  const Want wants[] = {
      {"backdrop, every bit", GSHSCENE_FILTER_MODE_BACKDROP, 0, (GSHSCENE_Reason)0, 0},
      {"backdrop, no backdrop bit", GSHSCENE_FILTER_MODE_BACKDROP, 1, GSHSCENE_REASON_FILTER_PRIMITIVE,
          (size_t)GSHSCENE_FILTER_NATIVE_BACKDROP},
      {"backdrop, no flag", GSHSCENE_FILTER_MODE_BACKDROP, 2, GSHSCENE_REASON_FILTER, 0},
      {"own content, no backdrop bit", GSHSCENE_FILTER_MODE_OWN, 1, (GSHSCENE_Reason)0, 0},
  };
  for (const Want & w : wants) {
    GSHSCENE_List * l = s.open();
    GSHSCENE_Group g{};
    g.opacity = 1.0;
    g.filter = filter;
    g.filter_mode = w.mode;
    ASSERT_EQ(gshscene_list_group_push(l, &g, 0, 0.0), GSHSCENE_OK) << w.name;
    ASSERT_EQ(gshscene_list_fill(l, s.sq(2, 2, 8), nullptr, GSHGEOM_FILL_NONZERO, nullptr, 0, 0.0), GSHSCENE_OK) << w.name;
    ASSERT_EQ(gshscene_list_group_pop(l), GSHSCENE_OK) << w.name;
    ASSERT_EQ(gshscene_list_close(l), GSHSCENE_OK) << w.name;
    GSHSCENE_Dump_Sink_Config c = config_default();
    for (GSHSCENE_Sink_Caps * caps : {&c.raster_caps, &c.stream_caps}) {
      if (w.variant == 1) {
        caps->filter_native &= ~GSHSCENE_FILTER_NATIVE_BACKDROP;
      } else if (w.variant == 2) {
        caps->flags &= ~GSHSCENE_CAP_GROUP_FILTER;
      }
    }
    SinkRef sink(make_with(c, nullptr, nullptr));
    auto stream = make_stream(GSHSCENE_UNIT_MILLIMETER);
    ReportRef report;
    Rendered r = render_job(sink.sink, request_for(l, *stream, report.report));
    ASSERT_EQ(r.result, GSHSCENE_OK) << w.name;
    auto got = sinkconf::entries(report.report);
    const bool recorded = stream->bytes.find(" fmode=1") != std::string::npos;
    if (w.reason == 0) {
      EXPECT_TRUE(got.empty()) << w.name;
      EXPECT_EQ(recorded, w.mode == GSHSCENE_FILTER_MODE_BACKDROP) << w.name << "\n" << stream->bytes;
    } else {
      ASSERT_EQ(got.size(), 1u) << w.name;
      EXPECT_EQ(got[0].reason, w.reason) << w.name;
      EXPECT_EQ(got[0].second, w.second) << w.name;
      EXPECT_FALSE(recorded) << w.name << ": a refused group's block is skipped";
    }
  }
  EXPECT_STREQ(gshscene_reason_string(GSHSCENE_REASON_FILTER_BACKDROP), "filter-backdrop");
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
