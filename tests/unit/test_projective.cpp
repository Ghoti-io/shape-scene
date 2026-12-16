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
 * The projective item (projective.h, PJ1 to PJ11): the record call and every argument it refuses, the hash and dump the
 * independent generator states, equality, the counts, the composition of the homography with the affine maps, the copy of a
 * picture that holds one, and the planning pass's decision (PJ9).  What a sink does with one is the conformance suite's.
 */

#include "test_helpers.h"

#include "../known_answers.h"
#include "../scene_fixtures.h"

#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

using namespace scene;

namespace {

const double kNaN = std::numeric_limits<double>::quiet_NaN();
const double kInf = std::numeric_limits<double>::infinity();

/** The picture fixture of tools/gen-scene-vectors.py (known::kPictureHash). */
const GSHSCENE_Resource * fixture_picture(GSHSCENE_Store * store, const GSHSCENE_Resource * sq, const GSHSCENE_Resource * p2) {
  GSHGEOM_Map tr = translate(1.5, -2.25);
  GSHSCENE_List * inner = nullptr;
  gshscene_list_create(nullptr, nullptr, store, &inner);
  gshscene_list_fill(inner, sq, nullptr, GSHGEOM_FILL_NONZERO, nullptr, 0, 0);
  GSHSCENE_Group half = make_group(0.5);
  gshscene_list_group_push(inner, &half, 0, 0);
  GSHSCENE_Paint orange = solid(1.0, 0.5, 0.25, 0.75);
  gshscene_list_fill(inner, p2, &tr, GSHGEOM_FILL_EVEN_ODD, &orange, 2, 0);
  gshscene_list_group_pop(inner);
  gshscene_list_close(inner);
  const GSHSCENE_Resource * picture = nullptr;
  gshscene_store_intern_picture(store, inner, &picture);
  gshscene_list_destroy(inner);
  return picture;
}

struct World {
  StoreHolder s;
  Ref sq{intern_square(s.store)};
  Ref p2{intern_fixture(s.store)};
  Ref pic{fixture_picture(s.store, sq.get(), p2.get())};
};

const int32_t kWindow[4] = {0, 0, 16, 8};
const double kIdentity[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
const double kTriangle[6] = {0, 0, 16, 0, 8, 8};
const double kRect[8] = {0, 0, 16, 0, 16, 8, 0, 8};

GSHSCENE_Result record(GSHSCENE_List * l, const GSHSCENE_Resource * pic, const int32_t * window, const double * h,
    const double * poly, size_t n, GSHSCENE_Image_Filter mag = GSHSCENE_IMAGE_FILTER_LINEAR,
    GSHSCENE_Image_Filter min = GSHSCENE_IMAGE_FILTER_AREA, int32_t layer = 0, double depth = 0.0) {
  return gshscene_list_projective(l, pic, window, h, poly, n, mag, min, layer, depth);
}

}  // namespace

TEST(Projective, ThePinnedValuesArePinned) {
  EXPECT_EQ((int)GSHSCENE_ITEM_PROJECTIVE, 9);
  EXPECT_EQ((int)GSHSCENE_REASON_PROJECTIVE, 51);
  EXPECT_EQ(GSHSCENE_CAP_PROJECTIVE, UINT32_C(1) << 24);
  EXPECT_EQ(GSHSCENE_CAP_FLAGS_ALL, (UINT32_C(1) << 25) - 1);
  EXPECT_STREQ(gshscene_reason_string(GSHSCENE_REASON_PROJECTIVE), "projective");
  EXPECT_EQ(GSHSCENE_PROJECTIVE_MAX_VERTICES, 64u);
}

TEST(Projective, RecordsTheGeneratorsListAndItsHashAndDump) {
  World w;
  ListHolder l(w.s.store);
  GSHSCENE_Paint fill_paint = solid(0.25, 0.5, 0.75, 1.0);
  ASSERT_EQ(gshscene_list_fill(l.list, w.sq.get(), nullptr, GSHGEOM_FILL_NONZERO, &fill_paint, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_resource_hash(w.pic.get()), known::kPictureHash);
  const int32_t w1[4] = {0, 0, 16, 8};
  const double h1[9] = {1.0, 0.0, 2.0, 0.0, 1.0, 3.0, 0.0, 0.0, 1.0};
  const double p1[6] = {-0.0, 0.0, 16.0, 0.0, 8.0, 8.0}; /* a negative zero vertex: stored as +0 */
  ASSERT_EQ(record(l.list, w.pic.get(), w1, h1, p1, 3, GSHSCENE_IMAGE_FILTER_LINEAR, GSHSCENE_IMAGE_FILTER_AREA), GSHSCENE_OK);
  const int32_t w2[4] = {-4, -2, 12, 6};
  const double h2[9] = {0.5, -0.0, 0.25, 0.0, 0.5, -0.0, 0.0, 0.015625, 1.0}; /* negative zeros: stored as +0 */
  const double p2[8] = {-4.0, -2.0, 12.0, -2.0, 12.0, 6.0, -4.0, 6.0};
  ASSERT_EQ(record(l.list, w.pic.get(), w2, h2, p2, 4, GSHSCENE_IMAGE_FILTER_CUBIC, GSHSCENE_IMAGE_FILTER_NEAREST, 2, 1.5), GSHSCENE_OK);
  const int32_t w3[4] = {3, 5, 11, 9};
  const double h3[9] = {1.25, 0.5, 0.0, 0.125, 0.75, 4.0, 0.001953125, 0.0, 1.0};
  const double p3[8] = {3.0, 5.0, 3.0, 9.0, 11.0, 9.0, 10.0, 6.0}; /* the other winding */
  ASSERT_EQ(record(l.list, w.pic.get(), w3, h3, p3, 4, GSHSCENE_IMAGE_FILTER_NEAREST, GSHSCENE_IMAGE_FILTER_LINEAR, -1, -2.5), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_hash(l.list), known::kProjectiveListHash);
  EXPECT_EQ(dump_list(l.list), std::string(known::kProjectiveListDump));
  ASSERT_EQ(gshscene_list_close(l.list), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_hash(l.list), known::kProjectiveListHash) << "flat: closing reorders nothing";
  const GSHSCENE_Item * item = nullptr;
  ASSERT_EQ(gshscene_list_item(l.list, 2, &item), GSHSCENE_OK);
  EXPECT_EQ(item->kind, GSHSCENE_ITEM_PROJECTIVE);
  EXPECT_EQ(item->resource, w.pic.get());
  EXPECT_EQ(item->style, nullptr);
  EXPECT_EQ(item->layer, 2);
  EXPECT_EQ(item->depth, 1.5);
  EXPECT_EQ(item->projective.window[0], -4);
  EXPECT_EQ(item->projective.vertex_count, 4u);
  EXPECT_EQ(item->projective.magnify, (uint32_t)GSHSCENE_IMAGE_FILTER_CUBIC);
  EXPECT_EQ(item->projective.minify, (uint32_t)GSHSCENE_IMAGE_FILTER_NEAREST);
  EXPECT_FALSE(std::signbit(item->projective.h[1])) << "-0 is stored as +0";
  const GSHSCENE_Item * first = nullptr;
  ASSERT_EQ(gshscene_list_item(l.list, 1, &first), GSHSCENE_OK);
  EXPECT_FALSE(std::signbit(first->projective.polygon[0])) << "a vertex's -0 is stored as +0";
  EXPECT_FALSE(std::signbit(item->projective.h[5]));
  EXPECT_EQ(item->projective.h[7], 0.015625);
  EXPECT_EQ(item->projective.polygon[2], 12.0);
  EXPECT_NE(item->projective.polygon, p2) << "the polygon is the list's own copy";
  GSHGEOM_Map identity;
  gshgeom_map_identity(2, &identity);
  EXPECT_EQ(std::memcmp(&item->map, &identity, sizeof identity), 0) << "a projective item has no map: H is its placement";
  ASSERT_EQ(gshscene_list_item(l.list, 0, &item), GSHSCENE_OK);
  GSHSCENE_Projective none;
  std::memset(&none, 0, sizeof none);
  EXPECT_EQ(std::memcmp(&item->projective, &none, sizeof none), 0) << "a fill's projective fields are zero";
}

TEST(Projective, AcceptsEveryShapeOfConvexPolygonAndRefusesTheRest) {
  World w;
  const int32_t win[4] = {0, 0, 16, 8};
  ListHolder l(w.s.store);
  auto count_hash = [&]() { return std::make_pair(gshscene_list_count(l.list), gshscene_list_hash(l.list)); };
  auto expect_refused = [&](const char * what, const double * poly, size_t n, const double * h = kIdentity,
                            const int32_t * window = kWindow, GSHSCENE_Result want = GSHSCENE_ERR_INVALID) {
    auto before = count_hash();
    EXPECT_EQ(record(l.list, w.pic.get(), window, h, poly, n), want) << what;
    EXPECT_EQ(count_hash(), before) << what << ": a failing call leaves the list as it was";
  };
  /* accepted: both windings, a collinear vertex, a repeated vertex, a vertex on the window's edge */
  const double cw[8] = {0, 0, 0, 8, 16, 8, 16, 0};
  const double collinear[10] = {0, 0, 8, 0, 16, 0, 16, 8, 0, 8};
  const double repeated[8] = {0, 0, 16, 0, 16, 0, 8, 8};
  EXPECT_EQ(record(l.list, w.pic.get(), win, kIdentity, kRect, 4), GSHSCENE_OK);
  EXPECT_EQ(record(l.list, w.pic.get(), win, kIdentity, cw, 4), GSHSCENE_OK);
  EXPECT_EQ(record(l.list, w.pic.get(), win, kIdentity, collinear, 5), GSHSCENE_OK);
  EXPECT_EQ(record(l.list, w.pic.get(), win, kIdentity, repeated, 4), GSHSCENE_OK);
  /* refused polygons */
  const double concave[10] = {0, 0, 16, 0, 16, 8, 8, 2, 0, 8};
  const double pentagram[10] = {8, 0, 13, 8, 0, 3, 16, 3, 3, 8}; /* every turn the same way, and it winds twice */
  const double bowtie[8] = {0, 0, 16, 8, 16, 0, 0, 8};
  const double line[6] = {0, 0, 8, 4, 16, 8};
  const double same[6] = {4, 4, 4, 4, 4, 4};
  const double outside_x[6] = {0, 0, 17, 0, 8, 8};
  const double outside_y[6] = {0, -1, 16, 0, 8, 8};
  const double with_nan[6] = {0, 0, kNaN, 0, 8, 8};
  const double with_inf[6] = {0, 0, kInf, 0, 8, 8};
  expect_refused("concave", concave, 5);
  expect_refused("a pentagram", pentagram, 5);
  expect_refused("a bow tie", bowtie, 4);
  expect_refused("collinear: no area", line, 3);
  expect_refused("one point", same, 3);
  expect_refused("past the window in x", outside_x, 3);
  expect_refused("past the window in y", outside_y, 3);
  const double outside_xl[6] = {-0.5, 0, 16, 0, 8, 8};
  const double outside_yh[6] = {0, 0, 16, 0, 8, 8.5};
  const double l_shape[12] = {0, 0, 16, 0, 16, 4, 8, 4, 8, 8, 0, 8}; /* monotone in x and in y, and concave: only the turns say so */
  expect_refused("just left of the window", outside_xl, 3);
  expect_refused("just below the window", outside_yh, 3);
  expect_refused("an L: concave, monotone", l_shape, 6);
  expect_refused("NaN", with_nan, 3);
  expect_refused("infinity", with_inf, 3);
  expect_refused("two vertices", kTriangle, 2);
  expect_refused("no vertices", kTriangle, 0);
  std::vector<double> many;
  for (size_t i = 0; i <= GSHSCENE_PROJECTIVE_MAX_VERTICES; i++) {
    const double a = 6.283185307179586 * (double)i / (double)(GSHSCENE_PROJECTIVE_MAX_VERTICES + 1);
    many.push_back(8.0 + 7.0 * std::cos(a));
    many.push_back(4.0 + 3.0 * std::sin(a));
  }
  expect_refused("more than the most", many.data(), GSHSCENE_PROJECTIVE_MAX_VERTICES + 1);
  EXPECT_EQ(record(l.list, w.pic.get(), win, kIdentity, many.data(), GSHSCENE_PROJECTIVE_MAX_VERTICES), GSHSCENE_OK) << "the most";
  EXPECT_EQ(record(l.list, w.pic.get(), win, kIdentity, kTriangle, 3, (GSHSCENE_Image_Filter)(GSHSCENE_IMAGE_FILTER_COUNT - 1),
                (GSHSCENE_Image_Filter)(GSHSCENE_IMAGE_FILTER_COUNT - 1)), GSHSCENE_OK) << "the last filter";
  auto last = count_hash();
  EXPECT_EQ(record(l.list, w.pic.get(), win, kIdentity, kTriangle, 3, GSHSCENE_IMAGE_FILTER_LINEAR, (GSHSCENE_Image_Filter)GSHSCENE_IMAGE_FILTER_COUNT),
      GSHSCENE_ERR_INVALID);
  EXPECT_EQ(count_hash(), last);
  /* the window */
  const int32_t empty_x[4] = {4, 0, 4, 8}, inverted[4] = {16, 0, 0, 8}, huge[4] = {0, 0, 16777217, 8}, far[4] = {-16777217, 0, 0, 8};
  const int32_t wide[4] = {-16777216, 0, 16777216, 8};
  expect_refused("an empty window", kTriangle, 3, kIdentity, empty_x);
  expect_refused("an inverted window", kTriangle, 3, kIdentity, inverted);
  expect_refused("a window past 2^24", kTriangle, 3, kIdentity, huge);
  expect_refused("a window corner past 2^24", kTriangle, 3, kIdentity, far);
  expect_refused("a window wider than 2^24", kTriangle, 3, kIdentity, wide);
  const int32_t low_only[4] = {-16777217, 0, -16777210, 8}, high_only[4] = {16777210, 0, 16777217, 8};
  const int32_t tall[4] = {0, -16777216, 8, 16777216}, low_y[4] = {0, -16777217, 8, -16777210}, high_y[4] = {0, 16777210, 8, 16777217};
  /* the polygons lie inside their windows, so that only the window's own bounds can refuse */
  const double in_low[6] = {-16777216.5, 1, -16777212, 1, -16777214, 6}, in_high[6] = {16777211, 1, 16777216, 1, 16777213, 6};
  const double in_tall[6] = {0, -16777216, 8, -16777216, 4, 16777216}, in_low_y[6] = {1, -16777216.5, 6, -16777216.5, 3, -16777212},
               in_high_y[6] = {1, 16777211, 6, 16777211, 3, 16777216};
  expect_refused("a small window past -2^24", in_low, 3, kIdentity, low_only);
  expect_refused("a small window past 2^24", in_high, 3, kIdentity, high_only);
  expect_refused("a window taller than 2^24", in_tall, 3, kIdentity, tall);
  expect_refused("a small window below -2^24 in y", in_low_y, 3, kIdentity, low_y);
  expect_refused("a small window past 2^24 in y", in_high_y, 3, kIdentity, high_y);
  /* the homography */
  const double h_nan[9] = {1, 0, 0, 0, 1, 0, 0, kNaN, 1};
  const double h_singular[9] = {1, 2, 0, 2, 4, 0, 0, 0, 1};
  const double h_flip[9] = {-1, 0, 0, 0, -1, 0, 0, 0, -1}; /* the same map as the identity, but W < 0 */
  const double h_horizon[9] = {1, 0, 0, 0, 1, 0, -0.0625, 0, 1}; /* W = 1 - x / 16 is 0 at the vertex (16, 0) */
  const double h_behind[9] = {1, 0, 0, 0, 1, 0, -0.125, 0, 1};
  expect_refused("NaN in H", kTriangle, 3, h_nan);
  expect_refused("a singular H", kTriangle, 3, h_singular);
  expect_refused("W < 0", kTriangle, 3, h_flip);
  expect_refused("W = 0 at a vertex", kTriangle, 3, h_horizon);
  expect_refused("W < 0 at a vertex", kTriangle, 3, h_behind);
  const double h_horizon_y[9] = {1, 0, 0, 0, 1, 0, 0, -0.125, 1}; /* W = 1 - y / 8 is 0 at the vertex (8, 8) */
  expect_refused("W = 0 through y", kTriangle, 3, h_horizon_y);
  const double h_near[9] = {1, 0, 0, 0, 1, 0, -0.0625, 0, 1.0001};
  EXPECT_EQ(record(l.list, w.pic.get(), win, h_near, kTriangle, 3), GSHSCENE_OK) << "W > 0 at every vertex";
  /* the arguments */
  EXPECT_EQ(record(l.list, nullptr, win, kIdentity, kTriangle, 3), GSHSCENE_ERR_INVALID);
  EXPECT_EQ(record(l.list, w.sq.get(), win, kIdentity, kTriangle, 3), GSHSCENE_ERR_INVALID) << "a path is no picture";
  EXPECT_EQ(record(l.list, w.pic.get(), nullptr, kIdentity, kTriangle, 3), GSHSCENE_ERR_INVALID);
  EXPECT_EQ(record(l.list, w.pic.get(), win, nullptr, kTriangle, 3), GSHSCENE_ERR_INVALID);
  EXPECT_EQ(record(l.list, w.pic.get(), win, kIdentity, nullptr, 3), GSHSCENE_ERR_INVALID);
  EXPECT_EQ(record(l.list, w.pic.get(), win, kIdentity, kTriangle, 3, (GSHSCENE_Image_Filter)GSHSCENE_IMAGE_FILTER_COUNT), GSHSCENE_ERR_INVALID);
  EXPECT_EQ(record(l.list, w.pic.get(), win, kIdentity, kTriangle, 3, GSHSCENE_IMAGE_FILTER_LINEAR, (GSHSCENE_Image_Filter)99), GSHSCENE_ERR_INVALID);
  EXPECT_EQ(record(l.list, w.pic.get(), win, kIdentity, kTriangle, 3, GSHSCENE_IMAGE_FILTER_LINEAR, GSHSCENE_IMAGE_FILTER_AREA, 0, kNaN),
      GSHSCENE_ERR_INVALID);
  EXPECT_EQ(record(nullptr, w.pic.get(), win, kIdentity, kTriangle, 3), GSHSCENE_ERR_INVALID);
  World other;
  EXPECT_EQ(record(l.list, other.pic.get(), win, kIdentity, kTriangle, 3), GSHSCENE_ERR_INVALID) << "a picture of another store";
  GSHSCENE_List * closed = nullptr;
  ASSERT_EQ(gshscene_list_create(nullptr, nullptr, w.s.store, &closed), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_close(closed), GSHSCENE_OK);
  EXPECT_EQ(record(closed, w.pic.get(), win, kIdentity, kTriangle, 3), GSHSCENE_ERR_INVALID) << "a closed list";
  gshscene_list_destroy(closed);
}

TEST(Projective, EqualityHashAndDumpSeeEveryValue) {
  World w;
  const double h[9] = {1, 0, 2, 0, 1, 3, 0, 0, 1};
  auto make = [&](ListHolder & l, const int32_t * win, const double * hh, const double * poly, GSHSCENE_Image_Filter mag,
                  GSHSCENE_Image_Filter mino, int32_t layer, double depth) {
    ASSERT_EQ(record(l.list, w.pic.get(), win, hh, poly, 3, mag, mino, layer, depth), GSHSCENE_OK);
  };
  ListHolder base(w.s.store);
  make(base, kWindow, h, kTriangle, GSHSCENE_IMAGE_FILTER_LINEAR, GSHSCENE_IMAGE_FILTER_AREA, 0, 0.0);
  ListHolder same(w.s.store);
  make(same, kWindow, h, kTriangle, GSHSCENE_IMAGE_FILTER_LINEAR, GSHSCENE_IMAGE_FILTER_AREA, 0, 0.0);
  EXPECT_EQ(gshscene_list_equal(base.list, same.list), 1);
  EXPECT_EQ(gshscene_list_hash(base.list), gshscene_list_hash(same.list));
  EXPECT_EQ(dump_list(base.list), dump_list(same.list));
  std::vector<std::string> variants;
  auto vary = [&](const char * what, const int32_t * win, const double * hh, const double * poly, GSHSCENE_Image_Filter mag,
                  GSHSCENE_Image_Filter mino, int32_t layer, double depth) {
    ListHolder v(w.s.store);
    make(v, win, hh, poly, mag, mino, layer, depth);
    EXPECT_EQ(gshscene_list_equal(base.list, v.list), 0) << what;
    EXPECT_NE(gshscene_list_hash(base.list), gshscene_list_hash(v.list)) << what;
    EXPECT_NE(dump_list(base.list), dump_list(v.list)) << what;
  };
  const int32_t win2[4] = {0, 0, 16, 9};
  const double h2[9] = {1, 0, 2, 0, 1, 3, 0, 0, 1.0000000000000002};
  const double h3[9] = {1, 0, 2, 0, 1, 3, 0, 1e-300, 1};
  const double tri2[6] = {0, 0, 16, 0, 8, 7.999999999999999};
  vary("the window", win2, h, kTriangle, GSHSCENE_IMAGE_FILTER_LINEAR, GSHSCENE_IMAGE_FILTER_AREA, 0, 0.0);
  vary("one bit of H", kWindow, h2, kTriangle, GSHSCENE_IMAGE_FILTER_LINEAR, GSHSCENE_IMAGE_FILTER_AREA, 0, 0.0);
  vary("a tiny perspective term", kWindow, h3, kTriangle, GSHSCENE_IMAGE_FILTER_LINEAR, GSHSCENE_IMAGE_FILTER_AREA, 0, 0.0);
  vary("one bit of a vertex", kWindow, h, tri2, GSHSCENE_IMAGE_FILTER_LINEAR, GSHSCENE_IMAGE_FILTER_AREA, 0, 0.0);
  vary("magnify", kWindow, h, kTriangle, GSHSCENE_IMAGE_FILTER_CUBIC, GSHSCENE_IMAGE_FILTER_AREA, 0, 0.0);
  vary("minify", kWindow, h, kTriangle, GSHSCENE_IMAGE_FILTER_LINEAR, GSHSCENE_IMAGE_FILTER_NEAREST, 0, 0.0);
  vary("the layer", kWindow, h, kTriangle, GSHSCENE_IMAGE_FILTER_LINEAR, GSHSCENE_IMAGE_FILTER_AREA, 1, 0.0);
  vary("the depth", kWindow, h, kTriangle, GSHSCENE_IMAGE_FILTER_LINEAR, GSHSCENE_IMAGE_FILTER_AREA, 0, 0.5);
  /* the same triangle starting at another vertex is another item: the order is part of the value */
  const double rotated[6] = {16, 0, 8, 8, 0, 0};
  vary("the vertex order", kWindow, h, rotated, GSHSCENE_IMAGE_FILTER_LINEAR, GSHSCENE_IMAGE_FILTER_AREA, 0, 0.0);
  /* a polygon with a repeated last vertex begins as the triangle does, and is another item */
  const double repeated[8] = {0, 0, 16, 0, 8, 8, 8, 8};
  {
    ListHolder v(w.s.store);
    ASSERT_EQ(record(v.list, w.pic.get(), kWindow, h, repeated, 4), GSHSCENE_OK);
    EXPECT_EQ(gshscene_list_equal(base.list, v.list), 0);
    EXPECT_EQ(gshscene_list_equal(v.list, base.list), 0);
  }
  /* a projective item is not an instance of the same picture */
  ListHolder inst(w.s.store);
  ASSERT_EQ(gshscene_list_instance(inst.list, w.pic.get(), nullptr, 0, 0.0), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_equal(base.list, inst.list), 0);
  EXPECT_NE(gshscene_list_hash(base.list), gshscene_list_hash(inst.list));
}

TEST(Projective, CountsOneForTheExpansionAndTheNestingOfAnInstance) {
  World w;
  ListHolder l(w.s.store);
  ASSERT_EQ(record(l.list, w.pic.get(), kWindow, kIdentity, kTriangle, 3), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_close(l.list), GSHSCENE_OK);
  ListHolder inst(w.s.store);
  ASSERT_EQ(gshscene_list_instance(inst.list, w.pic.get(), nullptr, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_close(inst.list), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_expansion(l.list), 1u) << "the picture is the sink's to draw, as a mask's is: no unit of the walk";
  EXPECT_GT(gshscene_list_expansion(inst.list), 1u);
  /* a truncate counts the list again, and the count is the same */
  ListHolder cut(w.s.store);
  ASSERT_EQ(record(cut.list, w.pic.get(), kWindow, kIdentity, kTriangle, 3), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_truncate(cut.list, 1), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_close(cut.list), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_expansion(cut.list), 1u);
  /* the picture a list holding one freezes into is as deep as one holding an instance */
  const GSHSCENE_Resource * a = nullptr;
  const GSHSCENE_Resource * b = nullptr;
  ASSERT_EQ(gshscene_store_intern_picture(w.s.store, l.list, &a), GSHSCENE_OK);
  ASSERT_EQ(gshscene_store_intern_picture(w.s.store, inst.list, &b), GSHSCENE_OK);
  EXPECT_EQ(gshscene_resource_picture_depth(a), gshscene_resource_picture_depth(b));
  gshscene_resource_release(a);
  gshscene_resource_release(b);
  /* the limits a record meets: the item count, then the expansion */
  GSHSCENE_Limits limits;
  std::memset(&limits, 0, sizeof limits);
  limits.max_list_items = 2;
  GSHSCENE_List * small = nullptr;
  ASSERT_EQ(gshscene_list_create(nullptr, &limits, w.s.store, &small), GSHSCENE_OK);
  EXPECT_EQ(record(small, w.pic.get(), kWindow, kIdentity, kTriangle, 3), GSHSCENE_OK);
  EXPECT_EQ(record(small, w.pic.get(), kWindow, kIdentity, kTriangle, 3), GSHSCENE_OK);
  const size_t bytes = gshscene_list_bytes(small);
  EXPECT_EQ(record(small, w.pic.get(), kWindow, kIdentity, kTriangle, 3), GSHSCENE_ERR_LIMIT);
  EXPECT_EQ(gshscene_list_count(small), 2u);
  EXPECT_EQ(gshscene_list_bytes(small), bytes) << "a refused record takes no arena";
  gshscene_list_destroy(small);
  std::memset(&limits, 0, sizeof limits);
  limits.max_expansion = 1;
  ASSERT_EQ(gshscene_list_create(nullptr, &limits, w.s.store, &small), GSHSCENE_OK);
  EXPECT_EQ(record(small, w.pic.get(), kWindow, kIdentity, kTriangle, 3), GSHSCENE_OK);
  EXPECT_EQ(record(small, w.pic.get(), kWindow, kIdentity, kTriangle, 3), GSHSCENE_ERR_LIMIT) << "1 + 1 passes 1";
  gshscene_list_destroy(small);
}

TEST(Projective, ComposesItsHomographyWithTheAffineMapsAfterIt) {
  World w;
  ListHolder l(w.s.store);
  const double h[9] = {2, 0, 1, 0, 3, 5, 0.01, 0.02, 1};
  ASSERT_EQ(record(l.list, w.pic.get(), kWindow, h, kTriangle, 3), GSHSCENE_OK);
  const GSHSCENE_Item * item = nullptr;
  ASSERT_EQ(gshscene_list_item(l.list, 0, &item), GSHSCENE_OK);
  GSHGEOM_Map target = translate(10.0, 20.0);
  GSHGEOM_Map inst[2] = {translate(1.0, 0.0), translate(0.0, 2.0)};
  double p[9];
  ASSERT_EQ(gshscene_projective_compose(item, inst, 2, &target, p), GSHSCENE_OK);
  /* T I1 I2 H: the three translations are (11, 22), so row 0 gains 11 times the third row, and row 1 22 times it */
  const double want[9] = {2 + 0.11, 0 + 0.22, 1 + 11, 0 + 0.22, 3 + 0.44, 5 + 22, 0.01, 0.02, 1};
  for (int i = 0; i < 9; i++) {
    EXPECT_NEAR(p[i], want[i], 1e-12) << i;
  }
  ASSERT_EQ(gshscene_projective_compose(item, nullptr, 0, &target, p), GSHSCENE_OK);
  EXPECT_NEAR(p[2], 1 + 10, 1e-12);
  /* the argument rules */
  GSHSCENE_Item fill_item = *item;
  fill_item.kind = GSHSCENE_ITEM_FILL;
  EXPECT_EQ(gshscene_projective_compose(&fill_item, nullptr, 0, &target, p), GSHSCENE_ERR_INVALID);
  EXPECT_EQ(gshscene_projective_compose(nullptr, nullptr, 0, &target, p), GSHSCENE_ERR_INVALID);
  EXPECT_EQ(gshscene_projective_compose(item, nullptr, 1, &target, p), GSHSCENE_ERR_INVALID);
  EXPECT_EQ(gshscene_projective_compose(item, nullptr, 0, nullptr, p), GSHSCENE_ERR_INVALID);
  GSHSCENE_Item big = *item;
  big.projective.h[0] = 1e308;
  GSHGEOM_Map ten;
  gshgeom_map_scale(2, 10.0, 10.0, 1.0, &ten);
  EXPECT_EQ(gshscene_projective_compose(&big, nullptr, 0, &ten, p), GSHSCENE_ERR_LIMIT) << "a product past the finite range";
}

TEST(Projective, ACopyOfAPictureHoldingOneIsEqualAndIndependent) {
  World w;
  ListHolder l(w.s.store);
  ASSERT_EQ(record(l.list, w.pic.get(), kWindow, kIdentity, kTriangle, 3, GSHSCENE_IMAGE_FILTER_CUBIC, GSHSCENE_IMAGE_FILTER_NEAREST, 3, 2.0),
      GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_close(l.list), GSHSCENE_OK);
  const GSHSCENE_Resource * picture = nullptr;
  ASSERT_EQ(gshscene_store_intern_picture(w.s.store, l.list, &picture), GSHSCENE_OK);
  Ref held(picture);
  StoreHolder dst;
  const GSHSCENE_Resource * copy = nullptr;
  ASSERT_EQ(gshscene_store_copy_resource(dst.store, picture, &copy), GSHSCENE_OK);
  Ref copied(copy);
  EXPECT_EQ(gshscene_resource_hash(copy), gshscene_resource_hash(picture)) << "the copy is the same content";
  const GSHSCENE_List * a = gshscene_resource_picture(picture);
  const GSHSCENE_List * b = gshscene_resource_picture(copy);
  EXPECT_EQ(gshscene_list_hash(a), gshscene_list_hash(b));
  EXPECT_EQ(dump_list(a), dump_list(b));
  const GSHSCENE_Item * ia = nullptr;
  const GSHSCENE_Item * ib = nullptr;
  ASSERT_EQ(gshscene_list_item(a, 0, &ia), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_item(b, 0, &ib), GSHSCENE_OK);
  EXPECT_NE(ia->projective.polygon, ib->projective.polygon) << "each list holds its own polygon";
  EXPECT_EQ(ib->projective.magnify, (uint32_t)GSHSCENE_IMAGE_FILTER_CUBIC);
}

namespace {

GSHSCENE_Sink_Caps all_caps() {
  GSHSCENE_Sink_Caps caps;
  std::memset(&caps, 0, sizeof caps);
  for (uint32_t k = GSHSCENE_ITEM_FILL; k < GSHSCENE_ITEM_KIND_COUNT; k++) {
    caps.item_kinds |= UINT32_C(1) << k;
  }
  caps.flags = GSHSCENE_CAP_PROJECTIVE;
  caps.image_filters = (UINT32_C(1) << GSHSCENE_IMAGE_FILTER_COUNT) - 1u;
  return caps;
}

GSHSCENE_Disposition decide(const GSHSCENE_Sink_Caps & caps, const GSHSCENE_Item * item) {
  GSHGEOM_Map target;
  gshgeom_map_identity(2, &target);
  GSHSCENE_Color_Space space;
  std::memset(&space, 0, sizeof space);
  return gshscene_caps_disposition(&caps, item, nullptr, 0, &target, &space, nullptr);
}

}  // namespace

TEST(Projective, ThePlanningPassRefusesWithoutTheFlagAndApproximatesAFilterTheSinkLacks) {
  World w;
  ListHolder l(w.s.store);
  ASSERT_EQ(record(l.list, w.pic.get(), kWindow, kIdentity, kTriangle, 3, GSHSCENE_IMAGE_FILTER_CUBIC, GSHSCENE_IMAGE_FILTER_AREA), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_close(l.list), GSHSCENE_OK);
  const GSHSCENE_Item * item = nullptr;
  ASSERT_EQ(gshscene_list_item(l.list, 0, &item), GSHSCENE_OK);
  GSHSCENE_Sink_Caps caps = all_caps();
  GSHSCENE_Disposition d = decide(caps, item);
  EXPECT_EQ(d.entry_class, 0) << "drawn as it says";
  /* PJ9: without the flag, whatever the kinds say, `PROJECTIVE` */
  caps.flags = 0;
  d = decide(caps, item);
  EXPECT_EQ(d.entry_class, GSHSCENE_ENTRY_REFUSED);
  EXPECT_EQ(d.reason, GSHSCENE_REASON_PROJECTIVE);
  /* with the flag and not the kind, the generic reason */
  caps = all_caps();
  caps.item_kinds &= ~(UINT32_C(1) << GSHSCENE_ITEM_PROJECTIVE);
  d = decide(caps, item);
  EXPECT_EQ(d.entry_class, GSHSCENE_ENTRY_REFUSED);
  EXPECT_EQ(d.reason, GSHSCENE_REASON_ITEM_KIND);
  /* the flag and no kinds at all: the flag's reason comes first only when the flag is missing */
  caps = all_caps();
  caps.item_kinds = 0;
  EXPECT_EQ(decide(caps, item).reason, GSHSCENE_REASON_ITEM_KIND);
  caps.flags = 0;
  EXPECT_EQ(decide(caps, item).reason, GSHSCENE_REASON_PROJECTIVE);
  /* the filters: either one missing is an approximation, both present is none */
  for (uint32_t missing : {GSHSCENE_IMAGE_FILTER_CUBIC, GSHSCENE_IMAGE_FILTER_AREA}) {
    caps = all_caps();
    caps.image_filters &= ~(UINT32_C(1) << missing);
    d = decide(caps, item);
    EXPECT_EQ(d.entry_class, GSHSCENE_ENTRY_APPROXIMATED) << missing;
    EXPECT_EQ(d.reason, GSHSCENE_REASON_IMAGE_FILTER) << missing;
  }
  caps = all_caps();
  caps.image_filters &= ~(UINT32_C(1) << GSHSCENE_IMAGE_FILTER_NEAREST);
  EXPECT_EQ(decide(caps, item).entry_class, 0) << "a filter the item does not use is no matter";
  /* a fill is not touched by the flag */
  caps = all_caps();
  caps.flags = 0;
  ListHolder f(w.s.store);
  ASSERT_EQ(gshscene_list_fill(f.list, w.sq.get(), nullptr, GSHGEOM_FILL_NONZERO, nullptr, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_item(f.list, 0, &item), GSHSCENE_OK);
  EXPECT_EQ(decide(caps, item).entry_class, 0);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
