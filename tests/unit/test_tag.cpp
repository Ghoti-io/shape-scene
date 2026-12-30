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
 * The tag of an item (list.h, TG1 to TG4): that each kind of item takes one and a sink's walk reads it, that it is no
 * part of any hash, equality or dump, and that every path that moves or rebuilds items keeps it.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include "test_helpers.h"

#include "../scene_fixtures.h"
#include "../scene_helpers.h"
#include "../test_capture.h"

#include <ghoti.io/shape-scene/clip_union.h>
#include <ghoti.io/shape-scene/sink.h>

#include <string>
#include <vector>

using namespace scene;

namespace {

/** A held reference. */
struct Held {
  const GSHSCENE_Resource * r = nullptr;
  ~Held() { gshscene_resource_release(r); }
};

/** The tags a sink's walk of @p list reads, unit by unit, the pops' among them. */
std::vector<uint32_t> walked(const GSHSCENE_List * list) {
  std::vector<uint32_t> tags;
  std::vector<void *> memory(gshscene_expansion_bytes(list) / sizeof(void *) + 1);
  GSHSCENE_Expansion walk;
  EXPECT_EQ(gshscene_expansion_init(&walk, list, memory.data(), memory.size() * sizeof(void *)), GSHSCENE_OK);
  const GSHSCENE_Item * item = nullptr;
  const size_t * chain = nullptr;
  size_t count = 0;
  while (gshscene_expansion_next(&walk, &item, &chain, &count)) {
    tags.push_back(item->tag);
  }
  return tags;
}

/** A picture of one path filled, its item tagged @p tag. */
const GSHSCENE_Resource * picture_tagged(GSHSCENE_Store * store, const GSHSCENE_Resource * path, uint32_t tag) {
  ListHolder l(store);
  EXPECT_EQ(gshscene_list_fill(l.list, path, nullptr, GSHGEOM_FILL_NONZERO, nullptr, 0, 0.0), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_set_tag(l.list, 0, tag), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_close(l.list), GSHSCENE_OK);
  const GSHSCENE_Resource * out = nullptr;
  EXPECT_EQ(gshscene_store_intern_picture(store, l.list, &out), GSHSCENE_OK);
  return out;
}

/* One item of each kind that takes a tag, in the list that `walked` reads as `kinds`: a clip push, a group push, a fill, a
 * stroke, a placeholder, two pops and an instance with its picture's fill. */
void every_kind(GSHSCENE_List * list, const GSHSCENE_Resource * path, const GSHSCENE_Resource * style,
    const GSHSCENE_Resource * picture, bool tagged) {
  GSHSCENE_Group group{};
  group.opacity = 0.5;
  ASSERT_EQ(gshscene_list_clip_push(list, path, nullptr, GSHGEOM_FILL_NONZERO, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_group_push(list, &group, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_fill(list, path, nullptr, GSHGEOM_FILL_NONZERO, nullptr, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_stroke(list, path, style, nullptr, nullptr, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_placeholder(list, 1, 1, 0, nullptr, nullptr, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_group_pop(list), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_clip_pop(list), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_instance(list, picture, nullptr, 0, 0.0), GSHSCENE_OK);
  if (tagged) {
    const size_t at[6] = {0, 1, 2, 3, 4, 7};
    for (size_t i = 0; i < 6; i++) {
      ASSERT_EQ(gshscene_list_set_tag(list, at[i], 11 + (uint32_t)i), GSHSCENE_OK) << at[i];
    }
  }
  ASSERT_EQ(gshscene_list_close(list), GSHSCENE_OK);
}

const std::vector<uint32_t> kEveryKind = {11, 12, 13, 14, 15, 0, 0, 16, 7};

struct Parts {
  StoreHolder s;
  Held style, picture;
  PathHolder outline{square_path()};
  Ref square;
  Parts() : square(intern(s.store, outline.path)) {
    GSHSCENE_Stroke_Style st;
    gshscene_stroke_style_init(&st);
    EXPECT_EQ(gshscene_store_intern_stroke_style(s.store, &st, &style.r), GSHSCENE_OK);
    picture.r = picture_tagged(s.store, square.get(), 7);
  }
};

TEST(Tag, ReachesASinkOnEveryKindAndChangesNoHashEqualityOrDump) {
  Parts p;
  ListHolder plain(p.s.store), tagged(p.s.store);
  every_kind(plain.list, p.square.get(), p.style.r, p.picture.r, false);
  every_kind(tagged.list, p.square.get(), p.style.r, p.picture.r, true);
  EXPECT_EQ(walked(tagged.list), kEveryKind);
  EXPECT_EQ(walked(plain.list), (std::vector<uint32_t>{0, 0, 0, 0, 0, 0, 0, 0, 7}));
  EXPECT_EQ(gshscene_list_hash(plain.list), gshscene_list_hash(tagged.list));
  EXPECT_TRUE(gshscene_list_equal(plain.list, tagged.list));
  capture::Stream a, b;
  ASSERT_EQ(gshscene_list_dump(plain.list, a.get()), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_dump(tagged.list, b.get()), GSHSCENE_OK);
  EXPECT_EQ(a.finish(), b.finish());
}

TEST(Tag, IsGivenToAnyItemOfAnOpenListButAPop) {
  Parts p;
  ListHolder l(p.s.store);
  ASSERT_EQ(gshscene_list_clip_push(l.list, p.square.get(), nullptr, GSHGEOM_FILL_NONZERO, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_clip_pop(l.list), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_set_tag(l.list, 1, 5), GSHSCENE_ERR_INVALID);
  EXPECT_EQ(gshscene_list_set_tag(l.list, 2, 5), GSHSCENE_ERR_INVALID);
  EXPECT_EQ(gshscene_list_set_tag(nullptr, 0, 5), GSHSCENE_ERR_INVALID);
  ASSERT_EQ(gshscene_list_set_tag(l.list, 0, UINT32_MAX), GSHSCENE_OK);
  const GSHSCENE_Item * item = nullptr;
  ASSERT_EQ(gshscene_list_item(l.list, 0, &item), GSHSCENE_OK);
  EXPECT_EQ(item->tag, UINT32_MAX);
  ASSERT_EQ(gshscene_list_set_tag(l.list, 0, 0), GSHSCENE_OK);
  EXPECT_EQ(item->tag, 0u);
  ASSERT_EQ(gshscene_list_close(l.list), GSHSCENE_OK);
  EXPECT_EQ(gshscene_list_set_tag(l.list, 0, 5), GSHSCENE_ERR_INVALID) << "a closed list";
}

TEST(Tag, MovesWithItsItemWhenTheListIsOrdered) {
  Parts p;
  ListHolder l(p.s.store);
  GSHSCENE_Group group{};
  group.opacity = 1.0;
  group.ordering = GSHSCENE_ORDER_DEPTH;
  ASSERT_EQ(gshscene_list_group_push(l.list, &group, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_fill(l.list, p.square.get(), nullptr, GSHGEOM_FILL_NONZERO, nullptr, 0, 1.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_set_tag(l.list, 1, 1), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_fill(l.list, p.square.get(), nullptr, GSHGEOM_FILL_NONZERO, nullptr, 0, 2.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_set_tag(l.list, 2, 2), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_group_pop(l.list), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_close(l.list), GSHSCENE_OK);
  EXPECT_EQ(walked(l.list), (std::vector<uint32_t>{0, 2, 1, 0}));
}

TEST(Tag, KeepsPicturesApartAndSurvivesACopyToAnotherStore) {
  Parts p;
  Held one, two, none, again;
  one.r = picture_tagged(p.s.store, p.square.get(), 1);
  two.r = picture_tagged(p.s.store, p.square.get(), 2);
  none.r = picture_tagged(p.s.store, p.square.get(), 0);
  again.r = picture_tagged(p.s.store, p.square.get(), 1);
  EXPECT_NE(one.r, two.r);
  EXPECT_NE(one.r, none.r);
  EXPECT_EQ(one.r, again.r);
  EXPECT_EQ(gshscene_resource_hash(one.r), gshscene_resource_hash(two.r));
  EXPECT_EQ(walked(gshscene_resource_picture(two.r)), (std::vector<uint32_t>{2}));

  ListHolder l(p.s.store);
  every_kind(l.list, p.square.get(), p.style.r, p.picture.r, true);
  Held whole, copy;
  ASSERT_EQ(gshscene_store_intern_picture(p.s.store, l.list, &whole.r), GSHSCENE_OK);
  StoreHolder other;
  ASSERT_EQ(gshscene_store_copy_resource(other.store, whole.r, &copy.r), GSHSCENE_OK);
  EXPECT_EQ(walked(gshscene_resource_picture(copy.r)), kEveryKind);
}

TEST(Tag, IsTheClipItemsOnEveryMemberOfAUnion) {
  Parts p;
  PathHolder other(square_path(3.0));
  Ref second(intern(p.s.store, other.path));
  GSHSCENE_Clip_Inner inner{};
  inner.resource = second.get();
  GSHSCENE_Clip_Member members[2] = {};
  members[0].resource = p.square.get();
  members[0].inner = &inner;
  members[0].inner_count = 1;
  members[1].resource = second.get();
  Held both;
  ASSERT_EQ(gshscene_store_intern_clip_union(p.s.store, members, 2, &both.r), GSHSCENE_OK);
  ListHolder l(p.s.store);
  ASSERT_EQ(gshscene_list_clip_push(l.list, both.r, nullptr, GSHGEOM_FILL_NONZERO, 0, 0.0), GSHSCENE_OK);
  ASSERT_EQ(gshscene_list_set_tag(l.list, 0, 9), GSHSCENE_OK);
  const GSHSCENE_Item * item = nullptr;
  ASSERT_EQ(gshscene_list_item(l.list, 0, &item), GSHSCENE_OK);
  for (size_t m = 0; m < 2; m++) {
    GSHSCENE_Item part;
    ASSERT_EQ(gshscene_clip_union_member_item(item, m, &part), GSHSCENE_OK);
    EXPECT_EQ(part.tag, 9u);
    GSHSCENE_Clip_Member info;
    ASSERT_EQ(gshscene_resource_clip_union_member(item->resource, m, &info), GSHSCENE_OK);
    for (size_t k = 0; k < info.inner_count; k++) {
      ASSERT_EQ(gshscene_clip_union_inner_item(item, m, k, &part), GSHSCENE_OK);
      EXPECT_EQ(part.tag, 9u);
    }
  }
  ASSERT_EQ(gshscene_list_clip_pop(l.list), GSHSCENE_OK);
}

/* A node's tag is on every item it emits, a picture's too; a change of it alone is a change of the node. */
TEST(Tag, OfASceneNodeIsOnTheItemsItEmits) {
  SceneHolder s;
  PathHolder outline(square_path());
  Ref square(intern(s.store(), outline.path));
  Held style;
  GSHSCENE_Stroke_Style st;
  gshscene_stroke_style_init(&st);
  ASSERT_EQ(gshscene_store_intern_stroke_style(s.store(), &st, &style.r), GSHSCENE_OK);
  EditHolder e(s);
  GSHSCENE_Node holder = group_node();
  holder.flags = GSHSCENE_NODE_HIDDEN;
  uint64_t hidden = add(e.edit, GSHSCENE_ROOT_ID, holder);
  GSHSCENE_Node inner = shape_node(square.get());
  inner.tag = 21;
  add(e.edit, hidden, inner);
  GSHSCENE_Node group = group_node(0.5);
  group.clip = square.get();
  group.tag = 22;
  uint64_t outer = add(e.edit, GSHSCENE_ROOT_ID, group);
  GSHSCENE_Node shape = shape_node(square.get());
  shape.tag = 23;
  uint64_t leaf = add(e.edit, outer, shape);
  GSHSCENE_Node stroke = stroke_node(square.get(), style.r);
  stroke.tag = 24;
  add(e.edit, outer, stroke);
  GSHSCENE_Node placeholder;
  gshscene_node_init(GSHSCENE_NODE_PLACEHOLDER, &placeholder);
  placeholder.placeholder.source = 1;
  placeholder.placeholder.code = 1;
  placeholder.tag = 25;
  add(e.edit, outer, placeholder);
  GSHSCENE_Node instance = instance_node(hidden);
  instance.tag = 26;
  add(e.edit, GSHSCENE_ROOT_ID, instance);
  VersionRef first;
  publish(s, e, &first);
  const GSHSCENE_List * list = nullptr;
  ASSERT_EQ(gshscene_version_list(first.get(), &list), GSHSCENE_OK);
  EXPECT_EQ(walked(list), (std::vector<uint32_t>{22, 22, 23, 24, 25, 0, 0, 26, 21}));

  EditHolder again(s);
  shape.tag = 33;
  ASSERT_EQ(gshscene_edit_set(again.edit, leaf, &shape), GSHSCENE_OK);
  VersionRef second;
  publish(s, again, &second);
  ASSERT_EQ(gshscene_version_list(second.get(), &list), GSHSCENE_OK);
  EXPECT_EQ(walked(list), (std::vector<uint32_t>{22, 22, 33, 24, 25, 0, 0, 26, 21}));
  EXPECT_EQ(gshscene_version_hash(first.get()), gshscene_version_hash(second.get()));
  GSHSCENE_Diff * diff = nullptr;
  ASSERT_EQ(gshscene_diff(first.get(), second.get(), nullptr, nullptr, &diff), GSHSCENE_OK);
  EXPECT_EQ(gshscene_diff_count(diff), 1u);
  gshscene_diff_destroy(diff);

  SceneHolder into;
  EditHolder import(into);
  uint64_t imported = 0;
  ASSERT_EQ(gshscene_edit_import(import.edit, GSHSCENE_ROOT_ID, GSHSCENE_APPEND, second.get(), outer, &imported), GSHSCENE_OK);
  GSHSCENE_Node_Info info;
  ASSERT_EQ(gshscene_edit_node(import.edit, imported, &info), GSHSCENE_OK);
  EXPECT_EQ(info.node.tag, 22u);
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
