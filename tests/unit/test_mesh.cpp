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
 * Meshes (mesh.h, ME1 to ME7): the resource and its limits, the mesh paint in a list, the planning pass and the test
 * sink, and the tessellation: the Coons inner points, the order of a folded patch, and no point left between two
 * elements that share an edge.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include "test_helpers.h"

#include "../alloc_tracker.h"
#include "../scene_fixtures.h"
#include "../scene_helpers.h"

#include <ghoti.io/shape-geometry/orient.h>

#include <cmath>
#include <cstring>
#include <set>
#include <string>
#include <vector>

using namespace scene;

namespace {

GSHGEOM_Map identity() {
  GSHGEOM_Map m;
  gshgeom_map_identity(2, &m);
  return m;
}

/** A mesh's arrays and its description. */
struct Desc {
  GSHSCENE_Mesh m{};
  std::vector<double> points;
  std::vector<GSHSCENE_Paint> colors;
  std::vector<double> params;
  std::vector<GSHSCENE_Gradient_Stop> stops;
  explicit Desc(uint32_t kind) {
    m.kind = kind;
    m.map = identity();
  }
  Desc & add(const std::vector<double> & xy) {
    points.insert(points.end(), xy.begin(), xy.end());
    m.element_count++;
    for (size_t c = 0; c < gshscene_mesh_corners(m.kind); c++) {
      colors.push_back(solid(c == 0, c == 1, c == 2, 1));
    }
    return *this;
  }
  GSHSCENE_Mesh * get() {
    m.points = points.empty() ? nullptr : points.data();
    m.stop_count = stops.size();
    m.stops = stops.empty() ? nullptr : stops.data();
    m.colors = stops.empty() && !colors.empty() ? colors.data() : nullptr;
    m.params = params.empty() ? nullptr : params.data();
    return &m;
  }
};

Desc triangle() {
  Desc d(GSHSCENE_MESH_TRIANGLES);
  d.add({0, 0, 8, 0, 0, 8});
  return d;
}

/** A Coons patch from its four corners, in the order of points 1, 4, 7, 10, with straight sides. */
std::vector<double> straight(double x1, double y1, double x4, double y4, double x7, double y7, double x10, double y10) {
  const double c[4][2] = {{x1, y1}, {x4, y4}, {x7, y7}, {x10, y10}};
  std::vector<double> out;
  for (int side = 0; side < 4; side++) {
    for (int i = 0; i < 3; i++) {
      for (int k = 0; k < 2; k++) {
        out.push_back(c[side][k] + (c[(side + 1) % 4][k] - c[side][k]) * i / 3.0);
      }
    }
  }
  return out;
}

const GSHSCENE_Resource * intern_m(GSHSCENE_Store * store, Desc d) {
  const GSHSCENE_Resource * r = nullptr;
  EXPECT_EQ(gshscene_store_intern_mesh(store, d.get(), &r), GSHSCENE_OK);
  return r;
}

GSHSCENE_Result try_intern(GSHSCENE_Store * store, Desc d) {
  const GSHSCENE_Resource * r = nullptr;
  GSHSCENE_Result result = gshscene_store_intern_mesh(store, d.get(), &r);
  gshscene_resource_release(r);
  return result;
}

struct Tri {
  GSHSCENE_Mesh_Vertex v[3];
};

std::vector<Tri> tessellate(const GSHSCENE_Resource * mesh, double tolerance = 0.25, GSHGEOM_Map map = identity()) {
  std::vector<Tri> out;
  GSHSCENE_Mesh m;
  EXPECT_EQ(gshscene_resource_mesh(mesh, &m), GSHSCENE_OK);
  for (size_t e = 0; e < m.element_count; e++) {
    EXPECT_EQ(gshscene_mesh_tessellate(
                  mesh, e, &map, tolerance,
                  [](void * ctx, const GSHSCENE_Mesh_Vertex v[3]) {
                    ((std::vector<Tri> *)ctx)->push_back(Tri{{v[0], v[1], v[2]}});
                    return 0;
                  },
                  &out),
        GSHSCENE_OK);
  }
  return out;
}

/** The last triangle that holds the point, boundary included (exact), or -1. */
long holds(const std::vector<Tri> & tris, double x, double y) {
  for (size_t i = tris.size(); i-- > 0;) {
    int sign[3] = {0, 0, 0};
    for (int k = 0; k < 3; k++) {
      const GSHSCENE_Mesh_Vertex & a = tris[i].v[k];
      const GSHSCENE_Mesh_Vertex & b = tris[i].v[(k + 1) % 3];
      gshgeom_orient2d(P(a.x, a.y), P(b.x, b.y), P(x, y), &sign[k]);
    }
    const bool all_zero_sign = !sign[0] && !sign[1] && !sign[2];
    if (!all_zero_sign && ((sign[0] >= 0 && sign[1] >= 0 && sign[2] >= 0) || (sign[0] <= 0 && sign[1] <= 0 && sign[2] <= 0))) {
      return (long)i;
    }
  }
  return -1;
}

/* Two patches that share a curved side, the second running it the other way, with an edge level above its neighbors'. */
const double SHARED[8] = {32.1, 0.3, 52.7, 20.9, 12.2, 44.6, 32.4, 64.7};

std::vector<double> left_patch() {
  std::vector<double> p = straight(0, 0, 0, 64, 32, 64, 32, 0);
  /* points 7 to 10: from (32, 64) down the shared curve to (32, 0) */
  for (int i = 0; i < 4; i++) {
    p[2 * (6 + i)] = SHARED[2 * (3 - i)];
    p[2 * (6 + i) + 1] = SHARED[2 * (3 - i) + 1];
  }
  return p;
}

std::vector<double> right_patch() {
  std::vector<double> p = straight(32, 64, 32, 0, 640, 0, 640, 64);
  /* points 1 to 4: from (32, 64) down the shared curve to (32, 0), the other way from the left patch's own order of it */
  for (int i = 0; i < 4; i++) {
    p[2 * i] = SHARED[2 * (3 - i)];
    p[2 * i + 1] = SHARED[2 * (3 - i) + 1];
  }
  return p;
}

GSHSCENE_Paint mesh_paint(const GSHSCENE_Resource * m, double alpha = 1.0) {
  GSHSCENE_Paint p{};
  p.kind = GSHSCENE_PAINT_MESH;
  p.resource = m;
  p.rgba[3] = alpha;
  return p;
}

}  // namespace

TEST(Mesh, ThePinnedValuesArePinned) {
  EXPECT_EQ((int)GSHSCENE_PAINT_MESH, 7);
  EXPECT_EQ((int)GSHSCENE_RESOURCE_MESH, 19);
  EXPECT_EQ((int)GSHSCENE_REASON_MESH, 53);
  EXPECT_EQ((int)GSHSCENE_MESH_TRIANGLES, 1);
  EXPECT_EQ((int)GSHSCENE_MESH_COONS, 2);
  EXPECT_EQ((int)GSHSCENE_MESH_TENSOR, 3);
  EXPECT_EQ(gshscene_mesh_points(GSHSCENE_MESH_COONS), 12u);
  EXPECT_EQ(gshscene_mesh_points(GSHSCENE_MESH_TENSOR), 16u);
  EXPECT_EQ(gshscene_mesh_points(0), 0u);
  EXPECT_EQ(gshscene_mesh_corners(GSHSCENE_MESH_TRIANGLES), 3u);
  EXPECT_EQ(gshscene_mesh_corners(9), 0u);
  EXPECT_STREQ(gshscene_resource_kind_string(GSHSCENE_RESOURCE_MESH), "mesh");
  EXPECT_STREQ(gshscene_reason_string(GSHSCENE_REASON_MESH), "mesh");
}

TEST(Mesh, InternsOnceAndReadsBack) {
  StoreHolder s;
  Ref a(intern_m(s.store, triangle()));
  Ref b(intern_m(s.store, triangle()));
  EXPECT_EQ(a.get(), b.get());
  Desc other = triangle();
  other.colors[2].rgba[3] = 0.5;
  Ref c(intern_m(s.store, other));
  EXPECT_NE(a.get(), c.get());
  GSHSCENE_Mesh back;
  ASSERT_EQ(gshscene_resource_mesh(a.get(), &back), GSHSCENE_OK);
  EXPECT_EQ(back.element_count, 1u);
  EXPECT_EQ(back.points[2], 8.0);
  EXPECT_EQ(back.params, nullptr);
  EXPECT_EQ(back.colors[1].rgba[1], 1.0);

  /* a copy into another store has the hash of the original */
  StoreHolder t;
  const GSHSCENE_Resource * copy = nullptr;
  ASSERT_EQ(gshscene_store_copy_resource(t.store, a.get(), &copy), GSHSCENE_OK);
  Ref held(copy);
  EXPECT_EQ(gshscene_resource_hash(copy), gshscene_resource_hash(a.get()));

  FILE * f = tmpfile();
  ASSERT_EQ(gshscene_resource_dump(a.get(), f), GSHSCENE_OK);
  rewind(f);
  char text[2048] = {0};
  ASSERT_GT(fread(text, 1, sizeof text - 1, f), 0u);
  fclose(f);
  EXPECT_NE(std::string(text).find("mesh kind=1"), std::string::npos) << text;
  EXPECT_NE(std::string(text).find("elements=1 stops=0"), std::string::npos) << text;
}

TEST(Mesh, HostileContentIsRefused) {
  StoreHolder s;
  Desc nan = triangle();
  nan.points[3] = std::nan("");
  EXPECT_EQ(try_intern(s.store, nan), GSHSCENE_ERR_INVALID);
  Desc huge = triangle();
  huge.points[3] = 0x1p65;
  EXPECT_EQ(try_intern(s.store, huge), GSHSCENE_ERR_LIMIT);
  huge.points[0] = std::nan(""); /* validity first */
  EXPECT_EQ(try_intern(s.store, huge), GSHSCENE_ERR_INVALID);
  Desc kind = triangle();
  kind.m.kind = 4;
  EXPECT_EQ(try_intern(s.store, kind), GSHSCENE_ERR_INVALID);
  Desc nested = triangle();
  nested.colors[0].kind = GSHSCENE_PAINT_GRADIENT;
  EXPECT_EQ(try_intern(s.store, nested), GSHSCENE_ERR_INVALID);
  Desc many = triangle();
  many.m.element_count = SIZE_MAX / 2;
  EXPECT_EQ(try_intern(s.store, many), GSHSCENE_ERR_LIMIT);
  Desc both = triangle();
  both.params = {0, 1, 2};
  EXPECT_EQ(try_intern(s.store, both), GSHSCENE_ERR_INVALID);
  GSHSCENE_Limits limits{};
  limits.max_resource_elements = 5;
  StoreHolder small(&limits);
  Desc two = triangle();
  two.add({0, 0, 1, 0, 0, 1});
  EXPECT_EQ(try_intern(small.store, two), GSHSCENE_ERR_LIMIT);
  EXPECT_EQ(try_intern(small.store, triangle()), GSHSCENE_OK);
}

TEST(Mesh, EveryAllocationFailureIsReportedAndLeaksNothing) {
  Desc d(GSHSCENE_MESH_TENSOR);
  std::vector<double> sixteen = straight(0, 0, 0, 8, 8, 8, 8, 0);
  sixteen.insert(sixteen.end(), {3, 3, 3, 5, 5, 5, 5, 3});
  d.add(sixteen);
  d.params = {0, 1, 2, 3};
  d.colors.clear();
  d.stops = {{0.0, solid(0, 0, 0, 1)}, {1.0, solid(1, 1, 1, 1)}};
  bool done = false;
  for (long n = 0; !done; n++) {
    tracker::Tracker t;
    GSHSCENE_Allocator alloc = tracker::allocator_for(&t);
    GSHSCENE_Store * store = nullptr;
    ASSERT_EQ(gshscene_store_create_with_index_hash(&alloc, nullptr, nullptr, nullptr, &store), GSHSCENE_OK);
    t.fail_from = t.calls + n;
    const GSHSCENE_Resource * r = nullptr;
    const GSHSCENE_Result result = gshscene_store_intern_mesh(store, d.get(), &r);
    done = !t.failed;
    EXPECT_EQ(result, done ? GSHSCENE_OK : GSHSCENE_ERR_OOM) << n;
    gshscene_resource_release(r);
    gshscene_store_destroy(store);
    EXPECT_TRUE(t.live.empty()) << n;
    ASSERT_LT(n, 100);
  }
}

TEST(Mesh, TheColorsAreResolvedAndAPaletteEntryMayBeMissing) {
  StoreHolder s;
  Desc d = triangle();
  GSHSCENE_Paint fg{};
  fg.kind = GSHSCENE_PAINT_FOREGROUND;
  fg.rgba[3] = 0.5;
  d.colors[0] = fg;
  Ref mesh(intern_m(s.store, d));
  GSHSCENE_Color foreground{{0.25, 0.5, 0.75, 1.0}, {}};
  const GSHSCENE_Color_Space target = space_of(GCOL_PRIMARIES_SRGB, GCOL_TRANSFER_SRGB);
  double rgba[4][4];
  ASSERT_EQ(gshscene_mesh_corner_colors(mesh.get(), 0, &foreground, nullptr, &target, nullptr, rgba), GSHSCENE_OK);
  EXPECT_EQ(rgba[0][2], 0.75);
  EXPECT_EQ(rgba[0][3], 0.5);
  EXPECT_EQ(rgba[2][2], 1.0);
  EXPECT_EQ(gshscene_mesh_corner_colors(mesh.get(), 1, &foreground, nullptr, &target, nullptr, rgba), GSHSCENE_ERR_INVALID);

  double w[4];
  gshscene_mesh_weights(GSHSCENE_MESH_TRIANGLES, 0.25, 0.5, w);
  EXPECT_EQ(w[0], 0.25);
  EXPECT_EQ(w[2], 0.5);
  EXPECT_EQ(w[3], 0.0);
  gshscene_mesh_weights(GSHSCENE_MESH_COONS, 0.25, 0.5, w); /* c1 (0,0), c2 (0,1), c3 (1,1), c4 (1,0) */
  EXPECT_EQ(w[0], 0.375);
  EXPECT_EQ(w[1], 0.375);
  EXPECT_EQ(w[2], 0.125);
  EXPECT_EQ(w[3], 0.125);
}

TEST(Mesh, ACoonsPatchIsTheCoonsSurface) {
  /* A patch with curved sides: the tessellation's inner vertices are SC + SD - SB (8.7.4.5.7). */
  std::vector<double> p = straight(0, 0, 0, 90, 90, 90, 90, 0);
  p[2] = -30;  /* point 2, on the side u = 0 */
  p[9] = 130;  /* point 5's y, on the side v = 1 */
  p[20] = 50;  /* point 11's x, on the side v = 0 */
  p[21] = 25;
  Desc d(GSHSCENE_MESH_COONS);
  d.add(p);
  StoreHolder s;
  Ref mesh(intern_m(s.store, d));
  auto bezier = [&](int a, int b, int c, int e, double t, int k) {
    const double u = 1 - t;
    return u * u * u * p[2 * a + k] + 3 * u * u * t * p[2 * b + k] + 3 * u * t * t * p[2 * c + k] + t * t * t * p[2 * e + k];
  };
  const std::vector<Tri> tris = tessellate(mesh.get());
  size_t inner = 0;
  for (const Tri & t : tris) {
    for (const GSHSCENE_Mesh_Vertex & q : t.v) {
      if (q.u == 0 || q.u == 1 || q.v == 0 || q.v == 1) {
        continue;
      }
      inner++;
      for (int k = 0; k < 2; k++) {
        const double c1 = bezier(0, 11, 10, 9, q.u, k), c2 = bezier(3, 4, 5, 6, q.u, k);
        const double d1 = bezier(0, 1, 2, 3, q.v, k), d2 = bezier(9, 8, 7, 6, q.v, k);
        const double sc = (1 - q.v) * c1 + q.v * c2, sd = (1 - q.u) * d1 + q.u * d2;
        const double sb = (1 - q.v) * ((1 - q.u) * p[k] + q.u * p[18 + k]) + q.v * ((1 - q.u) * p[6 + k] + q.u * p[12 + k]);
        ASSERT_NEAR(k ? q.y : q.x, sc + sd - sb, 1e-9) << q.u << " " << q.v;
      }
    }
  }
  EXPECT_GT(inner, 100u);
}

TEST(Mesh, ATensorPatchReadsItsPointsInTheOrderOfTheStream) {
  /* Points 13 to 16 are p11 p12 p22 p21: moving p12 alone moves the surface near (u, v) = (1/3, 2/3). */
  std::vector<double> p = straight(0, 0, 0, 90, 90, 90, 90, 0);
  p.insert(p.end(), {30, 30, 30, 60, 60, 60, 60, 30});
  p[2 * 13] = 30 - 27; /* point 14 */
  Desc d(GSHSCENE_MESH_TENSOR);
  d.add(p);
  StoreHolder s;
  Ref mesh(intern_m(s.store, d));
  bool seen = false;
  for (const Tri & t : tessellate(mesh.get(), 0.05)) {
    for (const GSHSCENE_Mesh_Vertex & q : t.v) {
      if (q.u > 0 && q.u < 1 && q.v > 0 && q.v < 1) {
        const double b1u = 3 * q.u * (1 - q.u) * (1 - q.u), b2v = 3 * q.v * q.v * (1 - q.v);
        ASSERT_NEAR(q.x, 90 * q.u - 27 * b1u * b2v, 1e-9);
        ASSERT_NEAR(q.y, 90 * q.v, 1e-9);
        seen = true;
      }
    }
  }
  EXPECT_TRUE(seen);
}

TEST(Mesh, NothingIsLeftBetweenTwoPatchesThatShareASide) {
  Desc d(GSHSCENE_MESH_COONS);
  d.add(left_patch()).add(right_patch());
  StoreHolder s;
  Ref mesh(intern_m(s.store, d));
  /* The flattening of the shared side is the same from both, so the far patch's size does not change it. */
  GSHGEOM_Map turned;
  gshgeom_map_identity(2, &turned);
  turned.m[0][0] = 3.0;
  turned.m[0][1] = 1.25;
  turned.m[1][0] = -0.5;
  turned.m[1][1] = 2.75;
  turned.t[0] = 0.1;
  for (const GSHGEOM_Map & map : {identity(), turned}) {
    const std::vector<Tri> tris = tessellate(mesh.get(), 0.25, map);
    /* Points along the shared curve, on it and a hair to each side, and across the whole. */
    size_t tested = 0;
    for (int i = 1; i < 4000; i++) {
      const double t = i / 4000.0, u = 1 - t;
      for (double off : {-0.05, -1e-9, 0.0, 1e-9, 0.05}) {
        const double x = u * u * u * SHARED[0] + 3 * u * u * t * SHARED[2] + 3 * u * t * t * SHARED[4] + t * t * t * SHARED[6] + off;
        const double y = u * u * u * SHARED[1] + 3 * u * u * t * SHARED[3] + 3 * u * t * t * SHARED[5] + t * t * t * SHARED[7];
        ASSERT_GE(holds(tris, map.m[0][0] * x + map.m[0][1] * y + map.t[0], map.m[1][0] * x + map.m[1][1] * y + map.t[1]), 0)
            << t << " " << off;
        tested++;
      }
    }
    EXPECT_EQ(tested, 3999u * 5);
  }
}

TEST(Mesh, ASharedSideHasTheSameVerticesWhateverTheGridsInside) {
  /* The same two sides as tensor patches; the second's inner points bend it far from its corners, so its grid is finer. */
  std::vector<double> a = left_patch();
  std::vector<double> b = right_patch();
  a.insert(a.end(), {10, 20, 10, 40, 16, 40, 16, 20});
  b.insert(b.end(), {300, 700, 300, -600, 450, 700, 450, -600});
  Desc d(GSHSCENE_MESH_TENSOR);
  d.add(a).add(b);
  StoreHolder s;
  Ref mesh(intern_m(s.store, d));
  uint32_t ku[2], kv[2];
  GSHGEOM_Map map = identity();
  for (size_t e = 0; e < 2; e++) {
    ASSERT_EQ(gshscene_mesh_element_levels(mesh.get(), e, &map, 0.25, &ku[e], &kv[e]), GSHSCENE_OK);
  }
  EXPECT_GT(kv[1], kv[0] + 1) << "the test needs grids that differ along the shared side";
  /* also with the side across the origin, where the two ends of a midpoint differ most in magnitude */
  for (const double shift : {0.0, -32.3, -21.7}) {
  map.t[0] = shift;
  map.t[1] = shift;
  std::set<std::pair<uint64_t, uint64_t>> side[2];
  for (size_t e = 0; e < 2; e++) {
    std::vector<Tri> tris;
    ASSERT_EQ(gshscene_mesh_tessellate(
                  mesh.get(), e, &map, 0.25,
                  [](void * ctx, const GSHSCENE_Mesh_Vertex v[3]) {
                    ((std::vector<Tri> *)ctx)->push_back(Tri{{v[0], v[1], v[2]}});
                    return 0;
                  },
                  &tris),
        GSHSCENE_OK);
    for (const Tri & t : tris) {
      for (const GSHSCENE_Mesh_Vertex & q : t.v) {
        if (q.u == (e ? 0.0 : 1.0)) {
          side[e].insert({gshgeom_f64_bits(q.x), gshgeom_f64_bits(q.y)});
        }
      }
    }
  }
  EXPECT_GT(side[0].size(), 4u);
  EXPECT_EQ(side[0], side[1]) << shift;
  }
}

TEST(Mesh, ALaterElementCoversAnEarlierOneAndAFoldTakesTheLargerV) {
  StoreHolder s;
  Desc two = triangle();
  two.add({0, 0, 8, 0, 0, 8});
  Ref both(intern_m(s.store, two));
  EXPECT_EQ(holds(tessellate(both.get()), 2, 2), 1);
  /* A patch folded along v: the side v = 1 is brought back to the middle, so y rises to 2/3 of the height and returns. */
  std::vector<double> p = straight(0, 0, 0, 90, 90, 90, 90, 0);
  p.insert(p.end(), {30, 90, 30, 90, 60, 90, 60, 90});
  for (int i : {3, 4, 5, 6}) {
    p[2 * i + 1] = 30;
  }
  for (int i : {2, 7}) {
    p[2 * i + 1] = 90;
  }
  for (int i : {1, 8}) {
    p[2 * i + 1] = 90;
  }
  Desc d(GSHSCENE_MESH_TENSOR);
  d.add(p);
  Ref mesh(intern_m(s.store, d));
  const std::vector<Tri> tris = tessellate(mesh.get(), 0.05);
  const long at = holds(tris, 45, 45);
  ASSERT_GE(at, 0);
  /* y (v) = 90 (3 v (1-v)) + 30 v^3 reaches 45 twice; the larger v wins (about 0.858, not 0.183) */
  EXPECT_GT(tris[(size_t)at].v[0].v, 0.7);
}

TEST(Mesh, ATessellationPastItsLevelIsRefused) {
  std::vector<double> p = straight(0, 0, 0, 64, 64, 64, 64, 0);
  p[2] = -1e7;
  Desc d(GSHSCENE_MESH_COONS);
  d.add(p);
  StoreHolder s;
  Ref mesh(intern_m(s.store, d));
  GSHGEOM_Map map = identity();
  uint32_t ku = 77, kv = 77;
  EXPECT_EQ(gshscene_mesh_element_levels(mesh.get(), 0, &map, 0.25, &ku, &kv), GSHSCENE_ERR_LIMIT);
  int calls = 0;
  EXPECT_EQ(gshscene_mesh_tessellate(
                mesh.get(), 0, &map, 0.25, [](void * ctx, const GSHSCENE_Mesh_Vertex *) { return ++*(int *)ctx, 0; }, &calls),
      GSHSCENE_ERR_LIMIT);
  EXPECT_EQ(calls, 0);
  double box[4];
  ASSERT_EQ(gshscene_mesh_element_bounds(mesh.get(), 0, &map, box), GSHSCENE_OK);
  EXPECT_EQ(box[0], -1e7);
  EXPECT_EQ(box[2], 64);
  /* a straight patch needs no cells; a map that overflows is a limit */
  Desc flat(GSHSCENE_MESH_COONS);
  flat.add(straight(0, 0, 0, 64, 64, 64, 64, 0));
  Ref f(intern_m(s.store, flat));
  ASSERT_EQ(gshscene_mesh_element_levels(f.get(), 0, &map, 0.25, &ku, &kv), GSHSCENE_OK);
  EXPECT_EQ(ku + kv, 0u);
  map.m[0][0] = 1e308;
  EXPECT_EQ(gshscene_mesh_element_levels(f.get(), 0, &map, 0.25, &ku, &kv), GSHSCENE_ERR_LIMIT);
  EXPECT_EQ(gshscene_mesh_element_levels(f.get(), 0, &map, 0.0, &ku, &kv), GSHSCENE_ERR_INVALID);
  EXPECT_EQ(gshscene_mesh_element_levels(f.get(), 1, &map, 0.25, &ku, &kv), GSHSCENE_ERR_INVALID);
}

TEST(Mesh, ASinkThatDoesNotDrawTheKindRefusesItByNameAndTheTestSinkRecordsIt) {
  StoreHolder s;
  Ref sq(intern_square(s.store));
  Ref mesh(intern_m(s.store, triangle()));
  ListHolder l(s.store);
  GSHSCENE_Paint p = mesh_paint(mesh.get());
  ASSERT_EQ(gshscene_list_fill(l.list, sq.get(), nullptr, GSHGEOM_FILL_NONZERO, &p, 0, 0.0), GSHSCENE_OK);
  GSHSCENE_Paint bad = mesh_paint(sq.get());
  EXPECT_EQ(gshscene_list_fill(l.list, sq.get(), nullptr, GSHGEOM_FILL_NONZERO, &bad, 0, 0.0), GSHSCENE_ERR_INVALID);
  ASSERT_EQ(gshscene_list_close(l.list), GSHSCENE_OK);
  const GSHSCENE_Item * item = nullptr;
  ASSERT_EQ(gshscene_list_item(l.list, 0, &item), GSHSCENE_OK);
  GSHSCENE_Sink_Caps caps;
  std::memset(&caps, 0, sizeof caps);
  caps.item_kinds = ~0u;
  caps.gradient_kinds = ~0u;
  const GSHSCENE_Color_Space target = space_of(GCOL_PRIMARIES_SRGB, GCOL_TRANSFER_SRGB);
  GSHSCENE_Disposition d = gshscene_caps_disposition(&caps, item, nullptr, 0, nullptr, &target, nullptr);
  EXPECT_EQ(d.entry_class, GSHSCENE_ENTRY_REFUSED);
  EXPECT_EQ(d.reason, GSHSCENE_REASON_MESH);
  caps.mesh_kinds = 1u << GSHSCENE_MESH_TRIANGLES;
  d = gshscene_caps_disposition(&caps, item, nullptr, 0, nullptr, &target, nullptr);
  EXPECT_EQ((int)d.entry_class, 0);
  EXPECT_EQ((int)gshscene_paint_notice(item, nullptr, 0, nullptr), 0);
  GSHGEOM_Map flat = identity();
  flat.m[1][1] = 0.0;
  EXPECT_EQ(gshscene_paint_notice(item, nullptr, 0, &flat), GSHSCENE_REASON_MAP_NOT_INVERTIBLE);

  GSHSCENE_Dump_Sink_Config config;
  gshscene_dump_sink_config_default(&config);
  EXPECT_EQ(config.raster_caps.mesh_kinds, 0xEu);
  std::string dump;
  GSHSCENE_Writer log{};
  log.write = [](void * ctx, const void * bytes, size_t count) {
    ((std::string *)ctx)->append((const char *)bytes, count);
    return GSHSCENE_OK;
  };
  log.ctx = &dump;
  config.log = &log;
  GSHSCENE_Sink * sink = nullptr;
  ASSERT_EQ(gshscene_dump_sink_create(nullptr, nullptr, &config, &sink), GSHSCENE_OK);
  GSHSCENE_Report * report = nullptr;
  gshscene_report_create(nullptr, nullptr, &report);
  GIMG_Raster * raster = nullptr;
  GIMG_Pixel_Format format = GIMG_PIXEL_RGBA8;
  ASSERT_EQ(gimg_raster_create(16, 16, &format, GIMG_RASTER_OWNED, nullptr, 0, &raster), GIMG_OK);
  GSHSCENE_Target tg{};
  tg.kind = GSHSCENE_TARGET_RASTER;
  tg.surface = raster;
  tg.map = identity();
  GSHSCENE_Render_Request rq{};
  rq.list = l.list;
  rq.target = &tg;
  rq.report = report;
  EXPECT_EQ(gshscene_sink_render(sink, &rq), GSHSCENE_OK);
  EXPECT_NE(dump.find(" mesh="), std::string::npos) << dump;
  EXPECT_NE(dump.find(" kind=1 space="), std::string::npos) << dump;
  EXPECT_NE(dump.find("\nn 3ff0000000000000 0000000000000000 0000000000000000 3ff0000000000000\n"), std::string::npos) << dump;
  gshscene_sink_destroy(sink);
  gshscene_report_destroy(report);
  gimg_raster_destroy(raster);
}


namespace {

GSHSCENE_Paint palette_paint(uint32_t entry) {
  GSHSCENE_Paint p{};
  p.kind = GSHSCENE_PAINT_PALETTE;
  p.entry = entry;
  p.rgba[3] = 1.0;
  return p;
}

GSHSCENE_Paint foreground_paint() {
  GSHSCENE_Paint p{};
  p.kind = GSHSCENE_PAINT_FOREGROUND;
  p.rgba[3] = 1.0;
  return p;
}

/** A Coons patch and a lined triangle with every field stated. */
Desc stated_patch() {
  Desc d(GSHSCENE_MESH_COONS);
  d.add(straight(0, 0, 0, 64, 64, 64, 64, 0));
  d.colors[0] = palette_paint(1);
  d.colors[3] = foreground_paint();
  d.m.space = space_of(GCOL_PRIMARIES_SRGB, GCOL_TRANSFER_LINEAR);
  d.colors[1].space = d.colors[2].space = space_of(GCOL_PRIMARIES_SRGB, GCOL_TRANSFER_SRGB);
  d.m.premultiplied = 1;
  d.m.map.t[0] = 3;
  return d;
}

Desc lined() {
  Desc d = triangle();
  d.colors.clear();
  d.params = {0.25, 1, 2};
  d.stops = {{0.0, solid(0, 0, 0, 1)}, {1.0, solid(1, 1, 1, 1)}};
  return d;
}

}  // namespace

TEST(Mesh, ContentThatDiffersInOneThingIsAnotherMeshEvenWhenTheIndexCollides) {
  std::vector<Desc> all;
  all.push_back(stated_patch());
  auto from = [&](Desc (*base)(), auto && change) {
    Desc d = base();
    change(d);
    all.push_back(d);
  };
  from(stated_patch, [](Desc & d) { d.m.premultiplied = 0; });
  from(stated_patch, [](Desc & d) { d.m.space = space_of(GCOL_PRIMARIES_DISPLAY_P3, GCOL_TRANSFER_LINEAR); });
  from(stated_patch, [](Desc & d) { d.m.map.t[1] = 1; });
  from(stated_patch, [](Desc & d) { d.points[5] += 1; });
  from(stated_patch, [](Desc & d) { d.colors[0].entry = 2; });
  from(stated_patch, [](Desc & d) { d.colors[1].rgba[2] = 0.5; });
  from(stated_patch, [](Desc & d) {
    d.add(straight(0, 0, 0, 1, 1, 1, 1, 0));
    for (size_t i = 4; i < 8; i++) {
      d.colors[i].space = space_of(GCOL_PRIMARIES_SRGB, GCOL_TRANSFER_SRGB);
    }
  });
  /* the same boundary and colors as a tensor patch */
  from(stated_patch, [](Desc & d) {
    d.m.kind = GSHSCENE_MESH_TENSOR;
    d.points.insert(d.points.end(), {20, 20, 20, 40, 40, 40, 40, 20});
  });
  all.push_back(lined());
  from(lined, [](Desc & d) { d.params[1] = 0.5; });
  from(lined, [](Desc & d) { d.stops[1].offset = 2.0; });
  from(lined, [](Desc & d) { d.stops[1].color.rgba[0] = 0.5; });
  from(lined, [](Desc & d) { d.stops.push_back({1.0, solid(1, 0, 0, 1)}); });

  StoreHolder s(nullptr, nullptr, all_zero);
  std::vector<Ref> held;
  std::set<const GSHSCENE_Resource *> handles;
  std::set<uint64_t> hashes;
  for (size_t i = 0; i < all.size(); i++) {
    SCOPED_TRACE(i);
    held.emplace_back(intern_m(s.store, all[i]));
    EXPECT_TRUE(handles.insert(held.back().get()).second) << i;
    EXPECT_TRUE(hashes.insert(gshscene_resource_hash(held.back().get())).second) << i;
    Ref again(intern_m(s.store, all[i]));
    EXPECT_EQ(again.get(), held.back().get()) << i;
  }
}

/* Every field that is hashed, in its place: a change to the spelling changes these. */
TEST(Mesh, TheHashIsPinned) {
  StoreHolder s;
  Ref patch(intern_m(s.store, stated_patch()));
  Ref line(intern_m(s.store, lined()));
  EXPECT_EQ(gshscene_resource_hash(patch.get()), UINT64_C(5304980435362726309));
  EXPECT_EQ(gshscene_resource_hash(line.get()), UINT64_C(4202267305304011979));
}

TEST(Mesh, MinusZeroIsZero) {
  StoreHolder s;
  Desc plain = lined();
  plain.params = {0, 1, 2};
  Desc minus = plain;
  minus.points[0] = -0.0;
  minus.params[0] = -0.0;
  minus.stops[0].offset = -0.0;
  Ref a(intern_m(s.store, plain));
  Ref b(intern_m(s.store, minus));
  EXPECT_EQ(a.get(), b.get());
}

TEST(Mesh, EveryInvalidOrOversizedFieldIsRefused) {
  StoreHolder s;
  Ref sq(intern_square(s.store));
  auto with = [&](Desc (*base)(), auto && change) {
    Desc d = base();
    change(d);
    return try_intern(s.store, d);
  };
  const double nan = std::nan("");
  EXPECT_EQ(with(lined, [](Desc &) {}), GSHSCENE_OK);
  EXPECT_EQ(with(lined, [&](Desc & d) { d.params[2] = nan; }), GSHSCENE_ERR_INVALID);
  EXPECT_EQ(with(lined, [](Desc & d) { d.params[2] = 0x1p65; }), GSHSCENE_ERR_LIMIT);
  EXPECT_EQ(with(lined, [&](Desc & d) { d.stops[1].offset = nan; }), GSHSCENE_ERR_INVALID);
  EXPECT_EQ(with(lined, [](Desc & d) { d.stops[1].offset = 1e300; }), GSHSCENE_ERR_LIMIT);
  EXPECT_EQ(with(lined, [](Desc & d) { d.stops[1].color.rgba[0] = 1e300; }), GSHSCENE_ERR_LIMIT);
  EXPECT_EQ(with(triangle, [](Desc & d) { d.colors[1].rgba[0] = 1e300; }), GSHSCENE_ERR_LIMIT);
  EXPECT_EQ(with(triangle, [](Desc & d) { d.m.map.t[0] = 0x1p70; }), GSHSCENE_ERR_LIMIT);
  EXPECT_EQ(with(triangle, [](Desc & d) { d.m.premultiplied = 2; }), GSHSCENE_ERR_INVALID);
  EXPECT_NE(with(triangle, [](Desc & d) {
    d.m.space = space_of((GCOL_Primaries)99, GCOL_TRANSFER_SRGB);
    d.colors[0] = d.colors[1] = d.colors[2] = foreground_paint(); /* no color of its own to be refused for */
  }), GSHSCENE_OK);
  /* in a stated space a solid color states its own */
  EXPECT_EQ(with(triangle, [](Desc & d) { d.m.space = space_of(GCOL_PRIMARIES_SRGB, GCOL_TRANSFER_LINEAR); }),
      GSHSCENE_ERR_INVALID);
  /* a projective map is not drawn, and that is said before any size */
  auto projective = [](Desc & d) {
    d.m.map.dim = 3;
    d.m.map.m[2][2] = 1.0;
    d.points[2] = 0x1p65;
  };
  EXPECT_EQ(with(triangle, projective), GSHSCENE_ERR_UNSUPPORTED);
  /* a paint that is not one of the three, though it would pass in a list */
  GSHSCENE_Gradient g;
  std::memset(&g, 0, sizeof g);
  g.kind = GSHSCENE_GRADIENT_LINEAR;
  g.extend_start = g.extend_end = GSHSCENE_EXTEND_PAD;
  g.p1[0] = 1;
  g.map = identity();
  const GSHSCENE_Gradient_Stop stop = {0.0, solid(0, 0, 0, 1)};
  g.stops = &stop;
  g.stop_count = 1;
  const GSHSCENE_Resource * gradient = nullptr;
  ASSERT_EQ(gshscene_store_intern_gradient(s.store, &g, &gradient), GSHSCENE_OK);
  Ref held(gradient);
  EXPECT_EQ(with(triangle, [&](Desc & d) {
    d.colors[0] = GSHSCENE_Paint{};
    d.colors[0].kind = GSHSCENE_PAINT_GRADIENT;
    d.colors[0].resource = gradient;
    d.colors[0].rgba[3] = 1.0;
  }), GSHSCENE_ERR_INVALID);
  Desc stopless = lined();
  GSHSCENE_Mesh * m = stopless.get();
  m->stops = nullptr;
  const GSHSCENE_Resource * r = nullptr;
  EXPECT_EQ(gshscene_store_intern_mesh(s.store, m, &r), GSHSCENE_ERR_INVALID);
  EXPECT_EQ(with(lined, [](Desc & d) { d.stops.assign(GSHSCENE_GRADIENT_STOPS_MAX + 1, {0.0, solid(0, 0, 0, 1)}); }),
      GSHSCENE_ERR_LIMIT);
}

TEST(Mesh, ColorsAndStopsAreReadFromTheirPlacesInOrder) {
  StoreHolder s;
  Desc two = triangle();
  two.add({0, 0, 1, 0, 0, 1});
  two.colors[3] = solid(0.5, 0, 0, 1);
  Ref mesh(intern_m(s.store, two));
  const GSHSCENE_Color foreground{{0, 0, 0, 1}, {}};
  const GSHSCENE_Color_Space target = space_of(GCOL_PRIMARIES_SRGB, GCOL_TRANSFER_SRGB);
  double rgba[4][4];
  ASSERT_EQ(gshscene_mesh_corner_colors(mesh.get(), 1, &foreground, nullptr, &target, nullptr, rgba), GSHSCENE_OK);
  EXPECT_EQ(rgba[0][0], 0.5);
  EXPECT_EQ(rgba[1][1], 1.0);

  Desc d = lined();
  d.stops = {{1.0, solid(0, 0, 0, 1)}, {0.5, solid(1, 0, 0, 1)}, {0.5, solid(0, 1, 0, 1)}, {0.0, solid(0, 0, 1, 1)}};
  d.stops[0].color.space = space_of(GCOL_PRIMARIES_SRGB, GCOL_TRANSFER_LINEAR);
  d.stops[0].color.rgba[0] = 0.5;
  Ref line(intern_m(s.store, d));
  GSHSCENE_Resolved_Stop out[4];
  GSHSCENE_Color_Space into;
  ASSERT_EQ(gshscene_mesh_resolve_stops(line.get(), &foreground, nullptr, &target, &into, out, 4), GSHSCENE_OK);
  EXPECT_EQ(out[0].offset, 0.0);
  EXPECT_EQ(out[1].offset, 0.5);
  EXPECT_EQ(out[1].rgba[0], 1.0) << "equal offsets keep their order";
  EXPECT_EQ(out[2].rgba[1], 1.0);
  EXPECT_EQ(out[3].offset, 1.0);
  EXPECT_NEAR(out[3].rgba[0], 0.7354, 1e-3) << "a stated linear stop in an sRGB target";
  EXPECT_EQ(gshscene_mesh_resolve_stops(line.get(), &foreground, nullptr, &target, &into, out, 3), GSHSCENE_ERR_INVALID);

  d.stops[0].color = palette_paint(0); /* the last once sorted: the others are converted before it is met */
  Ref named(intern_m(s.store, d));
  out[0].offset = 77;
  EXPECT_EQ(gshscene_mesh_resolve_stops(named.get(), &foreground, nullptr, &target, &into, out, 4), GSHSCENE_ERR_REFUSED);
  EXPECT_EQ(out[0].offset, 77) << "nothing is written for a palette that lacks an entry";
}

TEST(Mesh, HowFinelyAPatchIsCutFollowsItsBend) {
  StoreHolder s;
  const GSHGEOM_Map map = identity();
  auto levels = [&](Desc d, uint32_t * ku, uint32_t * kv) {
    Ref mesh(intern_m(s.store, d));
    return gshscene_mesh_element_levels(mesh.get(), 0, &map, 0.25, ku, kv);
  };
  uint32_t ku = 0, kv = 0;
  /* straight sides, but a twist: only the mixed difference asks for cells */
  Desc twisted(GSHSCENE_MESH_COONS);
  twisted.add(straight(0, 0, 0, 64, 160, 160, 64, 0));
  ASSERT_EQ(levels(twisted, &ku, &kv), GSHSCENE_OK);
  EXPECT_EQ(ku, 4u);
  EXPECT_EQ(kv, 4u);
  /* straight sides and inner points moved along u only, then along v only */
  for (int axis = 0; axis < 2; axis++) {
    std::vector<double> p = straight(0, 0, 0, 90, 90, 90, 90, 0);
    p.insert(p.end(), {30, 30, 30, 60, 60, 60, 60, 30});
    for (int i : {12, 13, 14, 15}) {
      p[2 * i + (axis ? 1 : 0)] += 40;
    }
    Desc d(GSHSCENE_MESH_TENSOR);
    d.add(p);
    ASSERT_EQ(levels(d, &ku, &kv), GSHSCENE_OK);
    EXPECT_GT(ku + kv, 4u) << axis;
  }
  /* inner points so far off that no level holds the surface, though every side is straight */
  std::vector<double> p = straight(0, 0, 0, 90, 90, 90, 90, 0);
  p.insert(p.end(), {-1e7, -1e7, 30, 60, 1e7, 1e7, 60, 30});
  Desc wild(GSHSCENE_MESH_TENSOR);
  wild.add(p);
  EXPECT_EQ(levels(wild, &ku, &kv), GSHSCENE_ERR_LIMIT);
}

TEST(Mesh, ATessellationCoversItsPatchStopsWhenAskedAndRefusesWhatItCannot) {
  StoreHolder s;
  std::vector<double> p = straight(0, 0, 0, 90, 160, 160, 90, 0);
  Desc d(GSHSCENE_MESH_COONS);
  d.add(p);
  Ref mesh(intern_m(s.store, d));
  double area = 0.0, top = 0.0;
  for (const Tri & t : tessellate(mesh.get())) {
    area += std::fabs((t.v[1].x - t.v[0].x) * (t.v[2].y - t.v[0].y) - (t.v[2].x - t.v[0].x) * (t.v[1].y - t.v[0].y)) / 2;
    for (const GSHSCENE_Mesh_Vertex & q : t.v) {
      top = q.v > top ? q.v : top;
    }
  }
  EXPECT_EQ(top, 1.0);
  EXPECT_NEAR(area, 14400.0, 1e-6); /* the quadrilateral (0,0) (0,90) (160,160) (90,0) */

  GSHGEOM_Map map = identity();
  int calls = 0;
  auto stop = [](void * ctx, const GSHSCENE_Mesh_Vertex *) { return ++*(int *)ctx, 1; };
  ASSERT_EQ(gshscene_mesh_tessellate(mesh.get(), 0, &map, 0.25, stop, &calls), GSHSCENE_OK);
  EXPECT_EQ(calls, 1);

  Ref flat(intern_m(s.store, triangle()));
  const std::vector<Tri> one = tessellate(flat.get());
  ASSERT_EQ(one.size(), 1u);
  EXPECT_EQ(one[0].v[1].u, 1.0);
  EXPECT_EQ(one[0].v[1].v, 0.0);
  EXPECT_EQ(one[0].v[2].u, 0.0);
  EXPECT_EQ(one[0].v[2].v, 1.0);

  double box[4];
  calls = 0;
  EXPECT_EQ(gshscene_mesh_tessellate(mesh.get(), 0, &map, 0.0, stop, &calls), GSHSCENE_ERR_INVALID);
  EXPECT_EQ(gshscene_mesh_tessellate(mesh.get(), 0, &map, -1.0, stop, &calls), GSHSCENE_ERR_INVALID);
  GSHGEOM_Map three = identity();
  three.dim = 3;
  EXPECT_EQ(gshscene_mesh_element_bounds(mesh.get(), 0, &three, box), GSHSCENE_ERR_INVALID);
  GSHGEOM_Map huge = identity();
  huge.m[0][0] = 1e308;
  EXPECT_EQ(gshscene_mesh_element_bounds(mesh.get(), 0, &huge, box), GSHSCENE_ERR_LIMIT);
  EXPECT_EQ(gshscene_mesh_element_bounds(flat.get(), 0, &huge, box), GSHSCENE_ERR_LIMIT);
  EXPECT_EQ(gshscene_mesh_tessellate(flat.get(), 0, &huge, 0.25, stop, &calls), GSHSCENE_ERR_LIMIT);
  EXPECT_EQ(calls, 0);
}

TEST(Mesh, ThePlanSaysWhatASinkLacksForTheMeshAndForATileThatHoldsOne) {
  StoreHolder s;
  Ref sq(intern_square(s.store));
  Desc d = triangle();
  d.colors[0] = palette_paint(1);
  d.m.space = space_of(GCOL_PRIMARIES_SRGB, GCOL_TRANSFER_LINEAR);
  d.colors[1].space = d.colors[2].space = space_of(GCOL_PRIMARIES_SRGB, GCOL_TRANSFER_SRGB);
  Ref mesh(intern_m(s.store, d));
  Desc e = lined();
  e.stops[1].color = palette_paint(4);
  Ref stopped(intern_m(s.store, e));
  StoreHolder other;
  Ref foreign(intern_m(other.store, triangle()));

  GSHSCENE_Sink_Caps caps;
  std::memset(&caps, 0, sizeof caps);
  caps.item_kinds = ~0u;
  caps.gradient_kinds = ~0u;
  caps.mesh_kinds = 1u << GSHSCENE_MESH_TENSOR;
  const GSHSCENE_Color_Space target = space_of(GCOL_PRIMARIES_SRGB, GCOL_TRANSFER_SRGB);
  auto plan = [&](const GSHSCENE_Paint & paint) {
    ListHolder l(s.store);
    EXPECT_EQ(gshscene_list_fill(l.list, sq.get(), nullptr, GSHGEOM_FILL_NONZERO, &paint, 0, 0.0), GSHSCENE_OK);
    EXPECT_EQ(gshscene_list_close(l.list), GSHSCENE_OK);
    const GSHSCENE_Item * item = nullptr;
    EXPECT_EQ(gshscene_list_item(l.list, 0, &item), GSHSCENE_OK);
    return gshscene_caps_disposition(&caps, item, nullptr, 0, nullptr, &target, nullptr);
  };
  auto tiled = [&](const GSHSCENE_Resource * m) {
    ListHolder l(s.store);
    const GSHSCENE_Paint paint = mesh_paint(m);
    EXPECT_EQ(gshscene_list_fill(l.list, sq.get(), nullptr, GSHGEOM_FILL_NONZERO, &paint, 0, 0.0), GSHSCENE_OK);
    EXPECT_EQ(gshscene_list_close(l.list), GSHSCENE_OK);
    const GSHSCENE_Resource * picture = nullptr;
    EXPECT_EQ(gshscene_store_intern_picture(s.store, l.list, &picture), GSHSCENE_OK);
    Ref held(picture);
    GSHSCENE_Pattern pt;
    gshscene_pattern_init(&pt);
    pt.tile = picture;
    pt.w = pt.h = pt.x_step = pt.y_step = 8;
    const GSHSCENE_Resource * pattern = nullptr;
    EXPECT_EQ(gshscene_store_intern_pattern(s.store, &pt, &pattern), GSHSCENE_OK);
    return Ref(pattern);
  };

  EXPECT_EQ(plan(mesh_paint(mesh.get())).reason, GSHSCENE_REASON_MESH) << "another kind than the one drawn";
  caps.mesh_kinds = 1u << GSHSCENE_MESH_TRIANGLES;
  EXPECT_EQ(plan(mesh_paint(mesh.get())).reason, GSHSCENE_REASON_PALETTE_ENTRY);
  EXPECT_EQ(plan(mesh_paint(stopped.get())).reason, GSHSCENE_REASON_PALETTE_ENTRY);
  caps.flags |= GSHSCENE_CAP_PATTERN;
  caps.flags = ~0u;
  Ref pattern = tiled(mesh.get());
  GSHSCENE_Paint pp{};
  pp.kind = GSHSCENE_PAINT_PATTERN;
  pp.resource = pattern.get();
  pp.rgba[3] = 1.0;
  EXPECT_EQ(plan(pp).reason, GSHSCENE_REASON_PATTERN) << "the tile's mesh lacks its entry";

  caps.flags = 0;
  /* without the palette need: the space is approximated by a sink that interpolates in the target's only */
  Desc f = d;
  f.colors[0] = f.colors[1];
  Ref spaced(intern_m(s.store, f));
  const GSHSCENE_Disposition said = plan(mesh_paint(spaced.get()));
  EXPECT_EQ(said.entry_class, GSHSCENE_ENTRY_APPROXIMATED);
  EXPECT_EQ(said.reason, GSHSCENE_REASON_INTERPOLATION_SPACE);

  ListHolder l(s.store);
  const GSHSCENE_Paint paint = mesh_paint(foreign.get());
  EXPECT_EQ(gshscene_list_fill(l.list, sq.get(), nullptr, GSHGEOM_FILL_NONZERO, &paint, 0, 0.0), GSHSCENE_ERR_INVALID);
}

TEST(Mesh, ANewForegroundOrPaletteDamagesAShapeWhoseMeshReadsIt) {
  for (int of_palette = 0; of_palette < 2; of_palette++) {
    for (int reads = 0; reads < 2; reads++) {
      SceneHolder s;
      Ref sq(intern_square(s.store()));
      Desc use = triangle();
      if (reads) {
        use.colors[0] = of_palette ? palette_paint(0) : foreground_paint();
      }
      Ref mesh(intern_m(s.store(), use));
      VersionRef v1, v2;
      {
        EditHolder e(s);
        GSHSCENE_Node n = shape_node(sq.get());
        n.paint = mesh_paint(mesh.get());
        ASSERT_NE(add(e.edit, GSHSCENE_ROOT_ID, n), 0u);
        publish(s, e, &v1);
      }
      const GSHSCENE_Color red{{1, 0, 0, 1}, {}};
      const GSHSCENE_Resource * palette = nullptr;
      ASSERT_EQ(gshscene_store_intern_palette(s.store(), 1, &red, &palette), GSHSCENE_OK);
      Ref held(palette);
      {
        EditHolder e(s);
        ASSERT_EQ(of_palette ? gshscene_edit_set_palette(e.edit, palette) : gshscene_edit_set_foreground(e.edit, &red),
            GSHSCENE_OK);
        publish(s, e, &v2);
      }
      GSHSCENE_Diff * diff = nullptr;
      ASSERT_EQ(gshscene_diff(v1.version, v2.version, nullptr, nullptr, &diff), GSHSCENE_OK);
      GSHSCENE_Damage damage;
      ASSERT_EQ(gshscene_diff_damage(diff, &damage), GSHSCENE_OK);
      EXPECT_EQ(damage.empty, reads ? 0 : 1) << of_palette << " " << reads;
      gshscene_diff_destroy(diff);
    }
  }
}

TEST(Mesh, TheTestSinkRecordsEachMeshOnceForFillsAndStrokes) {
  StoreHolder s;
  Ref sq(intern_square(s.store));
  Ref corners(intern_m(s.store, triangle()));
  Desc e = lined();
  for (int i = 0; i < 300; i++) {
    e.stops.push_back({1.0, solid(1, 0, 0, 1)});
  }
  Ref line(intern_m(s.store, e));
  GSHSCENE_Stroke_Style st;
  gshscene_stroke_style_init(&st);
  const GSHSCENE_Resource * style_r = nullptr;
  ASSERT_EQ(gshscene_store_intern_stroke_style(s.store, &st, &style_r), GSHSCENE_OK);
  Ref style(style_r);
  auto dump_of = [&](auto && record) {
    ListHolder l(s.store);
    record(l.list);
    EXPECT_EQ(gshscene_list_close(l.list), GSHSCENE_OK);
    std::string dump;
    GSHSCENE_Writer log{};
    log.write = [](void * ctx, const void * bytes, size_t count) {
      ((std::string *)ctx)->append((const char *)bytes, count);
      return GSHSCENE_OK;
    };
    log.ctx = &dump;
    GSHSCENE_Dump_Sink_Config config;
    gshscene_dump_sink_config_default(&config);
    config.log = &log;
    GSHSCENE_Sink * sink = nullptr;
    EXPECT_EQ(gshscene_dump_sink_create(nullptr, nullptr, &config, &sink), GSHSCENE_OK);
    GSHSCENE_Report * report = nullptr;
    gshscene_report_create(nullptr, nullptr, &report);
    GIMG_Raster * raster = nullptr;
    GIMG_Pixel_Format format = GIMG_PIXEL_RGBA8;
    EXPECT_EQ(gimg_raster_create(16, 16, &format, GIMG_RASTER_OWNED, nullptr, 0, &raster), GIMG_OK);
    GSHSCENE_Target tg{};
    tg.kind = GSHSCENE_TARGET_RASTER;
    tg.surface = raster;
    tg.map = identity();
    GSHSCENE_Render_Request rq{};
    rq.list = l.list;
    rq.target = &tg;
    rq.report = report;
    EXPECT_EQ(gshscene_sink_render(sink, &rq), GSHSCENE_OK);
    gshscene_sink_destroy(sink);
    gshscene_report_destroy(report);
    gimg_raster_destroy(raster);
    return dump;
  };
  auto count = [](const std::string & text, const std::string & what) {
    size_t n = 0;
    for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + what.size())) {
      n++;
    }
    return n;
  };
  const GSHSCENE_Paint a = mesh_paint(corners.get()), b = mesh_paint(line.get());
  const std::string both = dump_of([&](GSHSCENE_List * l) {
    ASSERT_EQ(gshscene_list_fill(l, sq.get(), nullptr, GSHGEOM_FILL_NONZERO, &a, 0, 0.0), GSHSCENE_OK);
    ASSERT_EQ(gshscene_list_fill(l, sq.get(), nullptr, GSHGEOM_FILL_NONZERO, &a, 0, 0.0), GSHSCENE_OK);
    ASSERT_EQ(gshscene_list_stroke(l, sq.get(), style.get(), nullptr, &b, 0, 0.0), GSHSCENE_OK);
  });
  EXPECT_EQ(count(both, "\nN "), 2u) << both.substr(0, 2000);
  EXPECT_EQ(count(both, " mesh="), 3u);
  EXPECT_EQ(count(both, "\nn "), 3u + 302u);

  /* the resource's own dump */
  FILE * f = tmpfile();
  ASSERT_EQ(gshscene_resource_dump(line.get(), f), GSHSCENE_OK);
  rewind(f);
  std::string text(1 << 16, '\0');
  text.resize(fread(&text[0], 1, text.size(), f));
  fclose(f);
  EXPECT_EQ(count(text, "\ne "), 1u);
  EXPECT_NE(text.find("\nt 3fd0000000000000\nt 3ff0000000000000\nt 4000000000000000\n"), std::string::npos) << text.substr(0, 600);
  EXPECT_EQ(count(text, "\ns "), 302u);

  GSHSCENE_Dump_Sink_Config config;
  gshscene_dump_sink_config_default(&config);
  config.raster_caps.mesh_kinds = 1u;
  GSHSCENE_Sink * sink = nullptr;
  EXPECT_EQ(gshscene_dump_sink_create(nullptr, nullptr, &config, &sink), GSHSCENE_ERR_INVALID);
  gshscene_sink_destroy(sink);

  GSHGEOM_Map flat = identity();
  Desc squashed = triangle();
  squashed.m.map.m[1][1] = 0.0;
  Ref singular(intern_m(s.store, squashed));
  ListHolder l(s.store);
  const GSHSCENE_Paint paint = mesh_paint(singular.get());
  ASSERT_EQ(gshscene_list_stroke(l.list, sq.get(), style.get(), nullptr, &paint, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_close(l.list), GSHSCENE_OK);
  const GSHSCENE_Item * item = nullptr;
  ASSERT_EQ(gshscene_list_item(l.list, 0, &item), GSHSCENE_OK);
  EXPECT_EQ(gshscene_stroke_notice(item, nullptr, 0, &flat), GSHSCENE_REASON_MAP_NOT_INVERTIBLE);
}
int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
