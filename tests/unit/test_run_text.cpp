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
 * The text of a run (resource.h, RT1 to RT6): the resource and what it refuses, the annotation of a list item and of a
 * scene node, that it is no part of any hash, equality, dump or rendering, that pictures keep it apart, and that every
 * failing allocation is reported.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include "test_helpers.h"

#include "../alloc_tracker.h"
#include "../glyph_test_provider.h"
#include "../scene_fixtures.h"
#include "../scene_helpers.h"
#include "../test_capture.h"

#include <ghoti.io/shape-scene/dump_sink.h>

#include <cstring>
#include <string>
#include <vector>

using namespace scene;

namespace {

/** A held reference. */
struct Held {
  const GSHSCENE_Resource * r = nullptr;
  Held() = default;
  Held(const GSHSCENE_Resource * resource) : r(resource) {}
  ~Held() { gshscene_resource_release(r); }
  Held(const Held &) = delete;
  Held & operator=(const Held &) = delete;
};

GSHSCENE_Result intern_text(GSHSCENE_Store * store, const std::string & utf8, const std::vector<uint32_t> & clusters,
    const GSHSCENE_Resource ** out) {
  GSHSCENE_Run_Text t = {utf8.data(), utf8.size(), clusters.data(), clusters.size()};
  return gshscene_store_intern_run_text(store, &t, out);
}

const GSHSCENE_Resource * text_of(GSHSCENE_Store * store, const std::string & utf8, const std::vector<uint32_t> & clusters) {
  const GSHSCENE_Resource * r = nullptr;
  EXPECT_EQ(intern_text(store, utf8, clusters, &r), GSHSCENE_OK) << utf8;
  return r;
}

std::string read_text(const GSHSCENE_Resource * r, std::vector<uint32_t> * clusters = nullptr) {
  GSHSCENE_Run_Text t;
  if (gshscene_resource_run_text(r, &t) != GSHSCENE_OK) {
    ADD_FAILURE() << "not a run text";
    return "";
  }
  if (clusters) {
    clusters->assign(t.clusters, t.clusters + t.cluster_count);
  }
  EXPECT_EQ(t.text[t.length], '\0');
  return std::string(t.text, t.length);
}

/** A store, a face and a run of @p n glyphs of the test provider. */
struct Fixture {
  GSHSCENE_Test_Provider tp{};
  StoreHolder s;
  Held face, run;
  explicit Fixture(size_t n = 3, const GSHSCENE_Allocator * alloc = nullptr) : s(nullptr, alloc) {
    tp.upem = 2048;
    face.r = gshscene_tp_face(s.store, &tp, 1, 0x51u, 0);
    std::vector<GSHSCENE_Glyph> glyphs;
    for (size_t i = 0; i < n; i++) {
      GSHSCENE_Glyph g = {1 + (uint32_t)(i % 3), 20.0 * (double)i, 30.0, nullptr};
      glyphs.push_back(g);
    }
    run.r = intern_font_run(s.store, face.r, 24.0, glyphs);
  }
};

std::string list_dump(const GSHSCENE_List * list) {
  capture::Stream out;
  EXPECT_EQ(gshscene_list_dump(list, out.get()), GSHSCENE_OK);
  return out.finish();
}

GSHSCENE_Result write_file(void * ctx, const void * data, size_t size) {
  return std::fwrite(data, 1, size, (FILE *)ctx) == size ? GSHSCENE_OK : GSHSCENE_ERR_IO;
}

/** What the test sink records of a render of @p list to a stream: everything it draws. */
std::string drawn(const GSHSCENE_List * list) {
  GSHSCENE_Dump_Sink_Config config;
  gshscene_dump_sink_config_default(&config);
  GSHSCENE_Sink * sink = nullptr;
  EXPECT_EQ(gshscene_dump_sink_create(nullptr, nullptr, &config, &sink), GSHSCENE_OK);
  capture::Stream out;
  GSHSCENE_Writer writer = {write_file, out.get()};
  GSHSCENE_Target target;
  std::memset(&target, 0, sizeof target);
  target.kind = GSHSCENE_TARGET_STREAM;
  target.unit = GSHSCENE_UNIT_MILLIMETER;
  target.surface = &writer;
  GSHSCENE_Report * report = nullptr;
  EXPECT_EQ(gshscene_report_create(nullptr, nullptr, &report), GSHSCENE_OK);
  GSHSCENE_Render_Request request;
  std::memset(&request, 0, sizeof request);
  request.list = list;
  request.target = &target;
  request.report = report;
  EXPECT_EQ(gshscene_sink_render(sink, &request), GSHSCENE_OK);
  EXPECT_EQ(gshscene_sink_destroy(sink), GSHSCENE_OK);
  gshscene_report_destroy(report);
  return out.finish();
}

TEST(RunText, IsInternedByItsTextAndClusters) {
  StoreHolder s;
  Held a(text_of(s.store, "ffi", {0})), same(text_of(s.store, "ffi", {0})), other(text_of(s.store, "ffj", {0}));
  Held split(text_of(s.store, "ffi", {0, 1, 2}));
  EXPECT_EQ(a.r, same.r);
  EXPECT_NE(a.r, other.r);
  EXPECT_NE(a.r, split.r);
  EXPECT_NE(gshscene_resource_hash(a.r), gshscene_resource_hash(split.r));
  EXPECT_EQ(gshscene_resource_kind(a.r), GSHSCENE_RESOURCE_RUN_TEXT);
  EXPECT_STREQ(gshscene_resource_kind_string(GSHSCENE_RESOURCE_RUN_TEXT), "run-text");
  EXPECT_EQ(gshscene_resource_bytes(a.r), GSHSCENE_BYTES_BASE + 3 + sizeof(uint32_t));
  capture::Stream stream;
  ASSERT_EQ(gshscene_resource_dump(split.r, stream.get()), GSHSCENE_OK);
  std::string dump = stream.finish();
  EXPECT_NE(dump.find("text bytes=3 clusters=3 utf8=666669\nc 0\nc 1\nc 2\n"), std::string::npos) << dump;
}

/* A ligature is one glyph with several characters; a base and its marks several glyphs with one offset; right to left
 * is falling offsets.  Each reads back as it was given. */
TEST(RunText, HoldsLigaturesMarksAndRightToLeftClusters) {
  StoreHolder s;
  std::vector<uint32_t> back;
  Held ligature(text_of(s.store, "office", {0, 1, 4, 5}));
  EXPECT_EQ(read_text(ligature.r, &back), "office");
  EXPECT_EQ(back, (std::vector<uint32_t>{0, 1, 4, 5}));
  Held marks(text_of(s.store, "e\xCC\x81x", {0, 0, 3}));
  EXPECT_EQ(read_text(marks.r, &back), "e\xCC\x81x");
  EXPECT_EQ(back, (std::vector<uint32_t>{0, 0, 3}));
  Held rtl(text_of(s.store, "\xD7\x90\xD7\x91\xD7\x92", {4, 2, 0}));
  EXPECT_EQ(read_text(rtl.r, &back), "\xD7\x90\xD7\x91\xD7\x92");
  EXPECT_EQ(back, (std::vector<uint32_t>{4, 2, 0}));
  Held nul(text_of(s.store, std::string("a\0b", 3), {0, 1, 2}));
  EXPECT_EQ(read_text(nul.r), std::string("a\0b", 3));
  Held empty(text_of(s.store, "", {0, 0}));
  EXPECT_EQ(read_text(empty.r), "");
  Held nothing(text_of(s.store, "", {}));
  EXPECT_EQ(read_text(nothing.r), "");
}

TEST(RunText, RefusesWhatIsNotTextAndClustersOfIt) {
  StoreHolder s;
  const GSHSCENE_Resource * out = (const GSHSCENE_Resource *)&s;
  const GSHSCENE_Resource * untouched = out;
  EXPECT_EQ(intern_text(s.store, "\xC3", {0}, &out), GSHSCENE_ERR_INVALID) << "a truncated character";
  EXPECT_EQ(intern_text(s.store, "\xED\xA0\x80", {0}, &out), GSHSCENE_ERR_INVALID) << "a surrogate";
  EXPECT_EQ(intern_text(s.store, "\xC0\xAF", {0}, &out), GSHSCENE_ERR_INVALID) << "an overlong form";
  EXPECT_EQ(intern_text(s.store, "\xC3\xA9", {0, 1}, &out), GSHSCENE_ERR_INVALID) << "inside a character";
  EXPECT_EQ(intern_text(s.store, "ab", {0, 2}, &out), GSHSCENE_ERR_INVALID) << "past the text";
  EXPECT_EQ(intern_text(s.store, "ab", {0, UINT32_MAX}, &out), GSHSCENE_ERR_INVALID);
  EXPECT_EQ(intern_text(s.store, "ab", {1}, &out), GSHSCENE_ERR_INVALID) << "a character no glyph has";
  EXPECT_EQ(intern_text(s.store, "ab", {}, &out), GSHSCENE_ERR_INVALID) << "text and no glyph";
  EXPECT_EQ(intern_text(s.store, "", {1}, &out), GSHSCENE_ERR_INVALID);
  GSHSCENE_Run_Text no_text = {nullptr, 2, nullptr, 0};
  EXPECT_EQ(gshscene_store_intern_run_text(s.store, &no_text, &out), GSHSCENE_ERR_INVALID);
  GSHSCENE_Run_Text no_clusters = {"", 0, nullptr, 2};
  EXPECT_EQ(gshscene_store_intern_run_text(s.store, &no_clusters, &out), GSHSCENE_ERR_INVALID);
  EXPECT_EQ(gshscene_store_intern_run_text(s.store, nullptr, &out), GSHSCENE_ERR_INVALID);
  EXPECT_EQ(gshscene_store_intern_run_text(nullptr, &no_text, &out), GSHSCENE_ERR_INVALID);
  EXPECT_EQ(out, untouched);
  GSHSCENE_Run_Text read;
  EXPECT_EQ(gshscene_resource_run_text(nullptr, &read), GSHSCENE_ERR_INVALID);
}

TEST(RunText, IsBoundedByTheStoresLimits) {
  GSHSCENE_Limits limits;
  gshscene_limits_default(&limits);
  limits.max_resource_elements = 4;
  StoreHolder s(&limits);
  const GSHSCENE_Resource * out = nullptr;
  EXPECT_EQ(intern_text(s.store, "abcde", {0}, &out), GSHSCENE_ERR_LIMIT);
  EXPECT_EQ(intern_text(s.store, "a", {0, 0, 0, 0, 0}, &out), GSHSCENE_ERR_LIMIT);
  Held fits(text_of(s.store, "abcd", {0, 1, 2, 3}));
  EXPECT_NE(fits.r, nullptr);
  limits.max_resource_elements = 0;
  limits.max_bytes = GSHSCENE_BYTES_BASE + 4;
  StoreHolder small(&limits);
  EXPECT_EQ(intern_text(small.store, "a", {0}, &out), GSHSCENE_ERR_LIMIT);
}

TEST(RunText, ASubsetKeepsTheCharactersOfTheGlyphsKept) {
  StoreHolder s;
  /* "ab" + e with an acute (two glyphs, one cluster) + "cd" as one ligature, right to left: glyphs in visual order. */
  Held whole(text_of(s.store, "abe\xCC\x81" "cd", {5, 2, 2, 1, 0}));
  auto subset = [&](const std::vector<size_t> & keep, std::vector<uint32_t> * clusters) {
    const GSHSCENE_Resource * r = nullptr;
    EXPECT_EQ(gshscene_store_intern_run_text_subset(s.store, whole.r, keep.data(), keep.size(), &r), GSHSCENE_OK);
    Held held(r);
    return read_text(r, clusters);
  };
  std::vector<uint32_t> c;
  EXPECT_EQ(subset({0, 2, 4}, &c), "ae\xCC\x81" "cd") << "one glyph of a cluster keeps all its characters";
  EXPECT_EQ(c, (std::vector<uint32_t>{4, 1, 0}));
  EXPECT_EQ(subset({1, 2}, &c), "e\xCC\x81");
  EXPECT_EQ(c, (std::vector<uint32_t>{0, 0}));
  EXPECT_EQ(subset({3}, &c), "b");
  EXPECT_EQ(subset({}, &c), "");
  Held none(text_of(s.store, "", {0, 0}));
  const GSHSCENE_Resource * r = nullptr;
  const size_t second = 1, past = 2;
  ASSERT_EQ(gshscene_store_intern_run_text_subset(s.store, none.r, &second, 1, &r), GSHSCENE_OK);
  Held one(r);
  EXPECT_EQ(read_text(r, &c), "");
  EXPECT_EQ(c, (std::vector<uint32_t>{0}));
  EXPECT_EQ(gshscene_store_intern_run_text_subset(s.store, none.r, &past, 1, &r), GSHSCENE_ERR_INVALID);
  EXPECT_EQ(gshscene_store_intern_run_text_subset(s.store, none.r, nullptr, 1, &r), GSHSCENE_ERR_INVALID);
  StoreHolder other;
  EXPECT_EQ(gshscene_store_intern_run_text_subset(other.store, whole.r, &second, 1, &r), GSHSCENE_ERR_INVALID);
}

/* The exit of the story: nothing a list says of itself, and nothing a sink draws, depends on the text. */
TEST(RunText, ChangesNoHashEqualityDumpOrRendering) {
  Fixture f;
  GSHSCENE_Stroke_Style style;
  gshscene_stroke_style_init(&style);
  const GSHSCENE_Resource * line = nullptr;
  ASSERT_EQ(gshscene_store_intern_stroke_style(f.s.store, &style, &line), GSHSCENE_OK);
  Held held_line(line);
  Held text(text_of(f.s.store, "abc", {0, 1, 2}));
  ListHolder plain(f.s.store), annotated(f.s.store);
  for (ListHolder * l : {&plain, &annotated}) {
    ASSERT_EQ(gshscene_list_clip_push(l->list, f.run.r, nullptr, GSHGEOM_FILL_NONZERO, 0, 0.0), GSHSCENE_OK);
    ASSERT_EQ(gshscene_list_fill(l->list, f.run.r, nullptr, GSHGEOM_FILL_NONZERO, nullptr, 0, 0.0), GSHSCENE_OK);
    ASSERT_EQ(gshscene_list_stroke(l->list, f.run.r, line, nullptr, nullptr, 0, 0.0), GSHSCENE_OK);
    ASSERT_EQ(gshscene_list_clip_pop(l->list), GSHSCENE_OK);
  }
  for (size_t i = 0; i < 3; i++) {
    ASSERT_EQ(gshscene_list_set_text(annotated.list, i, text.r), GSHSCENE_OK);
  }
  EXPECT_EQ(gshscene_resource_refcount(text.r), 4u);
  ASSERT_EQ(gshscene_list_close(plain.list), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_close(annotated.list), GSHSCENE_OK);
  const GSHSCENE_Item * item = nullptr;
  ASSERT_EQ(gshscene_list_item(annotated.list, 1, &item), GSHSCENE_OK);
  EXPECT_EQ(item->text, text.r);
  ASSERT_EQ(gshscene_list_item(plain.list, 1, &item), GSHSCENE_OK);
  EXPECT_EQ(item->text, nullptr);
  EXPECT_EQ(gshscene_list_hash(plain.list), gshscene_list_hash(annotated.list));
  EXPECT_TRUE(gshscene_list_equal(plain.list, annotated.list));
  EXPECT_EQ(list_dump(plain.list), list_dump(annotated.list));
  std::string a = drawn(plain.list), b = drawn(annotated.list);
  EXPECT_FALSE(a.empty());
  EXPECT_EQ(a, b);
}

TEST(RunText, AnItemTakesOnlyTheTextOfItsOwnRun) {
  Fixture f;
  StoreHolder other;
  Held text(text_of(f.s.store, "abc", {0, 1, 2})), shorter(text_of(f.s.store, "ab", {0, 1}));
  Held foreign(text_of(other.store, "abc", {0, 1, 2}));
  PathHolder outline(square_path());
  Ref square(intern(f.s.store, outline.path));
  ListHolder l(f.s.store);
  ASSERT_EQ(gshscene_list_fill(l.list, f.run.r, nullptr, GSHGEOM_FILL_NONZERO, nullptr, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_fill(l.list, square.get(), nullptr, GSHGEOM_FILL_NONZERO, nullptr, 0, 0.0), GSHSCENE_OK);
  GSHSCENE_Group group{};
  group.opacity = 0.5;
  ASSERT_EQ(gshscene_list_group_push(l.list, &group, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_group_pop(l.list), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_set_text(l.list, 0, shorter.r), GSHSCENE_ERR_INVALID);
  EXPECT_EQ(gshscene_list_set_text(l.list, 0, foreign.r), GSHSCENE_ERR_INVALID);
  EXPECT_EQ(gshscene_list_set_text(l.list, 0, f.run.r), GSHSCENE_ERR_INVALID);
  EXPECT_EQ(gshscene_list_set_text(l.list, 1, text.r), GSHSCENE_ERR_INVALID) << "a path";
  EXPECT_EQ(gshscene_list_set_text(l.list, 2, text.r), GSHSCENE_ERR_INVALID) << "a group";
  EXPECT_EQ(gshscene_list_set_text(l.list, 4, text.r), GSHSCENE_ERR_INVALID);
  EXPECT_EQ(gshscene_list_set_text(nullptr, 0, text.r), GSHSCENE_ERR_INVALID);
  EXPECT_EQ(gshscene_resource_refcount(text.r), 1u);
  ASSERT_EQ(gshscene_list_set_text(l.list, 0, text.r), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_set_text(l.list, 0, text.r), GSHSCENE_OK) << "the same again";
  EXPECT_EQ(gshscene_resource_refcount(text.r), 2u);
  ASSERT_EQ(gshscene_list_set_text(l.list, 0, nullptr), GSHSCENE_OK);
  EXPECT_EQ(gshscene_resource_refcount(text.r), 1u);
  ASSERT_EQ(gshscene_list_set_text(l.list, 0, text.r), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_truncate(l.list, 0), GSHSCENE_OK);
  EXPECT_EQ(gshscene_resource_refcount(text.r), 1u);
  ASSERT_EQ(gshscene_list_close(l.list), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_set_text(l.list, 0, text.r), GSHSCENE_ERR_INVALID) << "a closed list";
}

/* A close into depth order moves the items; each keeps its own text. */
TEST(RunText, MovesWithItsItemWhenTheListIsOrdered) {
  Fixture f;
  Held near(text_of(f.s.store, "abc", {0, 1, 2})), far(text_of(f.s.store, "xyz", {0, 1, 2}));
  ListHolder l(f.s.store);
  GSHSCENE_Group group{};
  group.opacity = 1.0;
  group.ordering = GSHSCENE_ORDER_DEPTH;
  ASSERT_EQ(gshscene_list_group_push(l.list, &group, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_fill(l.list, f.run.r, nullptr, GSHGEOM_FILL_NONZERO, nullptr, 0, 1.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_set_text(l.list, 1, near.r), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_fill(l.list, f.run.r, nullptr, GSHGEOM_FILL_NONZERO, nullptr, 0, 2.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_set_text(l.list, 2, far.r), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_group_pop(l.list), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_close(l.list), GSHSCENE_OK);
  const GSHSCENE_Item * item = nullptr;
  ASSERT_EQ(gshscene_list_item(l.list, 1, &item), GSHSCENE_OK);
  EXPECT_EQ(item->depth, 2.0);
  EXPECT_EQ(item->text, far.r);
  ASSERT_EQ(gshscene_list_item(l.list, 2, &item), GSHSCENE_OK);
  EXPECT_EQ(item->text, near.r);
}

const GSHSCENE_Resource * picture_of(GSHSCENE_Store * store, const GSHSCENE_Resource * run, const GSHSCENE_Resource * text) {
  ListHolder l(store);
  EXPECT_EQ(gshscene_list_fill(l.list, run, nullptr, GSHGEOM_FILL_NONZERO, nullptr, 0, 0.0), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_set_text(l.list, 0, text), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_close(l.list), GSHSCENE_OK);
  const GSHSCENE_Resource * out = nullptr;
  EXPECT_EQ(gshscene_store_intern_picture(store, l.list, &out), GSHSCENE_OK);
  return out;
}

/* Equal glyphs may stand for different characters: a picture must not take another's. */
TEST(RunText, KeepsPicturesApartThatDifferInItAlone) {
  Fixture f;
  Held a(text_of(f.s.store, "a b", {0, 1, 2})), b(text_of(f.s.store, "a\xC2\xA0" "b", {0, 1, 3}));
  Held plain(picture_of(f.s.store, f.run.r, nullptr)), first(picture_of(f.s.store, f.run.r, a.r));
  Held second(picture_of(f.s.store, f.run.r, b.r)), again(picture_of(f.s.store, f.run.r, a.r));
  EXPECT_NE(plain.r, first.r);
  EXPECT_NE(first.r, second.r);
  EXPECT_EQ(first.r, again.r);
  EXPECT_EQ(gshscene_resource_hash(plain.r), gshscene_resource_hash(first.r));
  EXPECT_EQ(gshscene_resource_hash(first.r), gshscene_resource_hash(second.r));
  const GSHSCENE_Item * item = nullptr;
  ASSERT_EQ(gshscene_list_item(gshscene_resource_picture(second.r), 0, &item), GSHSCENE_OK);
  EXPECT_EQ(item->text, b.r);

  StoreHolder other;
  const GSHSCENE_Resource * copy = nullptr;
  ASSERT_EQ(gshscene_store_copy_resource(other.store, second.r, &copy), GSHSCENE_OK);
  Held held_copy(copy);
  ASSERT_EQ(gshscene_list_item(gshscene_resource_picture(copy), 0, &item), GSHSCENE_OK);
  ASSERT_NE(item->text, nullptr);
  EXPECT_NE(item->text, b.r);
  EXPECT_EQ(read_text(item->text), "a\xC2\xA0" "b");
}

TEST(RunText, ASceneNodeCarriesItToTheItemItEmits) {
  SceneHolder s;
  GSHSCENE_Test_Provider tp{};
  tp.upem = 2048;
  Held face(gshscene_tp_face(s.store(), &tp, 1, 0x51u, 0));
  Held run(intern_font_run(s.store(), face.r, 24.0, {{1, 0.0, 0.0, nullptr}, {2, 20.0, 0.0, nullptr}}));
  Held text(text_of(s.store(), "ab", {0, 1})), other(text_of(s.store(), "cd", {0, 1})), wrong(text_of(s.store(), "a", {0}));
  PathHolder outline(square_path());
  Ref square(intern(s.store(), outline.path));
  EditHolder e(s);
  GSHSCENE_Node bad = shape_node(run.r);
  bad.text = wrong.r;
  uint64_t id = 0;
  EXPECT_EQ(gshscene_edit_add(e.edit, GSHSCENE_ROOT_ID, GSHSCENE_APPEND, &bad, nullptr, &id), GSHSCENE_ERR_INVALID);
  bad = shape_node(square.get());
  bad.text = text.r;
  EXPECT_EQ(gshscene_edit_add(e.edit, GSHSCENE_ROOT_ID, GSHSCENE_APPEND, &bad, nullptr, &id), GSHSCENE_ERR_INVALID);
  bad = group_node();
  bad.clip = square.get();
  bad.text = text.r;
  EXPECT_EQ(gshscene_edit_add(e.edit, GSHSCENE_ROOT_ID, GSHSCENE_APPEND, &bad, nullptr, &id), GSHSCENE_ERR_INVALID);

  GSHSCENE_Node clipped = group_node();
  clipped.clip = run.r;
  clipped.text = text.r;
  uint64_t group = add(e.edit, GSHSCENE_ROOT_ID, clipped);
  GSHSCENE_Node shape = shape_node(run.r);
  shape.text = other.r;
  uint64_t leaf = add(e.edit, group, shape);
  VersionRef first;
  publish(s, e, &first);
  EXPECT_EQ(info_of(first.get(), leaf).node.text, other.r);

  const GSHSCENE_List * list = nullptr;
  ASSERT_EQ(gshscene_version_list(first.get(), &list), GSHSCENE_OK);
  const GSHSCENE_Item * item = nullptr;
  ASSERT_EQ(gshscene_list_item(list, 0, &item), GSHSCENE_OK);
  EXPECT_EQ(item->text, text.r);
  ASSERT_EQ(gshscene_list_item(list, 1, &item), GSHSCENE_OK);
  EXPECT_EQ(item->text, other.r);

  /* A change of the text alone is a change of the node, and of no hash. */
  EditHolder again(s);
  shape.text = text.r;
  ASSERT_EQ(gshscene_edit_set(again.edit, leaf, &shape), GSHSCENE_OK);
  VersionRef second;
  publish(s, again, &second);
  EXPECT_EQ(info_of(second.get(), leaf).node.text, text.r);
  EXPECT_EQ(gshscene_version_hash(first.get()), gshscene_version_hash(second.get()));
  const GSHSCENE_List * changed = nullptr;
  ASSERT_EQ(gshscene_version_list(second.get(), &changed), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_item(changed, 1, &item), GSHSCENE_OK);
  EXPECT_EQ(item->text, text.r);

  SceneHolder into;
  EditHolder import(into);
  uint64_t imported = 0;
  ASSERT_EQ(gshscene_edit_import(import.edit, GSHSCENE_ROOT_ID, GSHSCENE_APPEND, second.get(), group, &imported), GSHSCENE_OK);
  GSHSCENE_Node_Info info;
  ASSERT_EQ(gshscene_edit_node(import.edit, imported, &info), GSHSCENE_OK);
  ASSERT_NE(info.node.text, nullptr);
  EXPECT_EQ(read_text(info.node.text), "ab");
}

/* Every allocation behind the text fails once, and the failure is an ERR_OOM that leaves nothing behind. */
TEST(RunText, ReportsEveryFailedAllocation) {
  for (long k = 0;; k++) {
    tracker::Tracker t;
    GSHSCENE_Allocator alloc = tracker::allocator_for(&t);
    bool done = false;
    {
      Fixture f(3, &alloc);
      ASSERT_NE(f.run.r, nullptr);
      t.fail_from = t.calls + k;
      const GSHSCENE_Resource * text = nullptr, * less = nullptr, * picture = nullptr;
      GSHSCENE_List * list = nullptr;
      const size_t keep[2] = {0, 2};
      GSHSCENE_Result r = intern_text(f.s.store, "abc", {0, 1, 2}, &text);
      if (r == GSHSCENE_OK) {
        r = gshscene_store_intern_run_text_subset(f.s.store, text, keep, 2, &less);
      }
      if (r == GSHSCENE_OK) {
        r = gshscene_list_create(&alloc, nullptr, f.s.store, &list);
      }
      if (r == GSHSCENE_OK) {
        r = gshscene_list_fill(list, f.run.r, nullptr, GSHGEOM_FILL_NONZERO, nullptr, 0, 0.0);
      }
      if (r == GSHSCENE_OK) {
        r = gshscene_list_set_text(list, 0, text);
      }
      if (r == GSHSCENE_OK) {
        r = gshscene_list_close(list);
      }
      if (r == GSHSCENE_OK) {
        r = gshscene_store_intern_picture(f.s.store, list, &picture);
      }
      if (t.failed) {
        EXPECT_EQ(r, GSHSCENE_ERR_OOM) << "allocation " << k;
      } else {
        EXPECT_EQ(r, GSHSCENE_OK);
        done = true;
      }
      t.fail_from = -1;
      gshscene_resource_release(picture);
      gshscene_list_destroy(list);
      gshscene_resource_release(less);
      gshscene_resource_release(text);
    }
    EXPECT_TRUE(t.live.empty()) << "allocation " << k;
    if (done) {
      break;
    }
  }
}

}  // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
