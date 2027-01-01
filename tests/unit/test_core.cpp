/**
 * @file
 *
 * The version: the placeholder test the scaffold ships with.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include "test_helpers.h"

#include "../../src/rounding.h"

#include <cstdint>
#include <vector>

#include <ghoti.io/shape-scene/libver.h>

#include <cstring>

TEST(Version, StringMatchesTheGeneratedHeader) {
  EXPECT_STREQ(gshscene_version_string(), GSHSCENE_VERSION_STRING);
  EXPECT_EQ(gshscene_version_number(), GSHSCENE_VERSION_NUMBER);
  EXPECT_EQ(GSHSCENE_VERSION_NUMBER,
      GSHSCENE_MAKE_VERSION(GSHSCENE_VERSION_MAJOR, GSHSCENE_VERSION_MINOR,
          GSHSCENE_VERSION_PATCH));
}

TEST(Version, StringIsNeverNullOrEmpty) {
  ASSERT_NE(gshscene_version_string(), nullptr);
  EXPECT_GT(std::strlen(gshscene_version_string()), 0u);
}

#include <set>
#include <string>

TEST(Result, EveryCodeHasItsOwnNonEmptyString) {
  std::set<std::string> seen;
  for (int r = 0; r < (int)GSHSCENE_RESULT_COUNT; r++) {
    const char * text = gshscene_result_string((GSHSCENE_Result)r);
    ASSERT_NE(text, nullptr) << r;
    EXPECT_GT(std::strlen(text), 0u) << r;
    EXPECT_TRUE(seen.insert(text).second) << "duplicate string for " << r << ": " << text;
  }
  EXPECT_STREQ(gshscene_result_string(GSHSCENE_OK), "ok");
}

TEST(Result, EveryCodeNamesItselfInWords) {
  EXPECT_STREQ(gshscene_result_string(GSHSCENE_OK), "ok");
  EXPECT_STREQ(gshscene_result_string(GSHSCENE_ERR_IO), "I/O error");
  EXPECT_STREQ(gshscene_result_string(GSHSCENE_ERR_FORMAT), "format error");
  EXPECT_STREQ(gshscene_result_string(GSHSCENE_ERR_UNSUPPORTED), "unsupported");
  EXPECT_STREQ(gshscene_result_string(GSHSCENE_ERR_LIMIT), "limit exceeded");
  EXPECT_STREQ(gshscene_result_string(GSHSCENE_ERR_CORRUPT), "corrupt");
  EXPECT_STREQ(gshscene_result_string(GSHSCENE_ERR_OOM), "out of memory");
  EXPECT_STREQ(gshscene_result_string(GSHSCENE_ERR_INVALID), "invalid argument");
  EXPECT_STREQ(gshscene_result_string(GSHSCENE_ERR_INTERNAL), "internal error");
  EXPECT_STREQ(gshscene_result_string(GSHSCENE_ERR_REFUSED), "refused");
  EXPECT_STREQ(gshscene_result_string(GSHSCENE_ERR_CANCELLED), "cancelled");
}

TEST(Result, ACodeOutsideTheEnumHasAStringAndNoneOfTheRealOnes) {
  const char * unknown = gshscene_result_string(GSHSCENE_RESULT_COUNT);
  ASSERT_NE(unknown, nullptr);
  EXPECT_STREQ(unknown, "unknown result");
  EXPECT_STREQ(gshscene_result_string((GSHSCENE_Result)-1), "unknown result");
  EXPECT_STREQ(gshscene_result_string((GSHSCENE_Result)99), "unknown result");
}

TEST(Result, TheVocabularyIsTheSuitesFixedOneInItsOrder) {
  // CONVENTIONS section 5: the values are the order of the table.
  EXPECT_EQ((int)GSHSCENE_OK, 0);
  EXPECT_EQ((int)GSHSCENE_ERR_IO, 1);
  EXPECT_EQ((int)GSHSCENE_ERR_FORMAT, 2);
  EXPECT_EQ((int)GSHSCENE_ERR_UNSUPPORTED, 3);
  EXPECT_EQ((int)GSHSCENE_ERR_LIMIT, 4);
  EXPECT_EQ((int)GSHSCENE_ERR_CORRUPT, 5);
  EXPECT_EQ((int)GSHSCENE_ERR_OOM, 6);
  EXPECT_EQ((int)GSHSCENE_ERR_INVALID, 7);
  EXPECT_EQ((int)GSHSCENE_ERR_INTERNAL, 8);
  EXPECT_EQ((int)GSHSCENE_ERR_REFUSED, 9);    // AD-9, AD-11
  EXPECT_EQ((int)GSHSCENE_ERR_CANCELLED, 10); // AD-11, AD-26: the sink contract (story 13a)
  EXPECT_EQ((int)GSHSCENE_RESULT_COUNT, 11);
}

TEST(Limits, DefaultsAreTheDocumentedOnes) {
  GSHSCENE_Limits limits;
  std::memset(&limits, 0xAB, sizeof limits);
  gshscene_limits_default(&limits);
  EXPECT_EQ(limits.max_resources, (size_t)1 << 24);
  EXPECT_EQ(limits.max_resource_elements, (size_t)1 << 22);
  EXPECT_EQ(limits.max_list_items, (size_t)1 << 20);
  EXPECT_EQ(limits.max_list_bytes, (size_t)256 * 1024 * 1024);
  EXPECT_EQ(limits.max_depth, (size_t)256);
  EXPECT_EQ(limits.max_picture_depth, (size_t)32);
  EXPECT_EQ(limits.max_expansion, (size_t)1 << 24);
  EXPECT_EQ(limits.max_bytes, (size_t)1 << 30);
  EXPECT_EQ(limits.max_nodes, (size_t)1 << 22);
  EXPECT_EQ(limits.max_node_depth, (size_t)256);
  EXPECT_EQ(limits.max_report_entries, (size_t)1 << 16);
  EXPECT_EQ(limits.max_jobs, (size_t)64);
  for (unsigned char byte : limits._reserved) {
    EXPECT_EQ(byte, 0);
  }
  EXPECT_EQ(GSHSCENE_LIST_ITEMS_CEILING, (size_t)1 << 30);
  EXPECT_EQ(GSHSCENE_NODE_DEPTH_CEILING, (size_t)1024);
}

TEST(Limits, DefaultIgnoresNull) {
  gshscene_limits_default(nullptr);
  SUCCEED();
}

TEST(Allocator, DefaultIsNeverNullAndAllocates) {
  const GSHSCENE_Allocator * a = gshscene_allocator_default();
  ASSERT_NE(a, nullptr);
  void * p = a->malloc_fn(a->ctx, 16);
  ASSERT_NE(p, nullptr);
  a->free_fn(a->ctx, p);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

/* Every int64 where the conversion could round another way than the cast: both sides of each width, and the halfway cases
 * at and above 2^53; then a walk over every magnitude. */
static std::vector<int64_t> conversion_values() {
  std::vector<int64_t> values = {0, INT64_MAX, INT64_MIN, INT64_MIN + 1};
  for (int bit = 0; bit < 63; bit++) {
    const int64_t power = (int64_t)(UINT64_C(1) << bit);
    const int64_t half = bit >= 53 ? (int64_t)(UINT64_C(1) << (bit - 53)) : 0;
    for (int64_t step : {INT64_C(0), INT64_C(1), INT64_C(2), INT64_C(3), half, half + 1, 3 * half, 3 * half + 1}) {
      for (int64_t v : {power - step, power + (step < power ? step : 0)}) {
        values.push_back(v);
        values.push_back(-v);
      }
    }
  }
  for (int64_t step : {INT64_C(511), INT64_C(512), INT64_C(513), INT64_C(1535), INT64_C(1536)}) {
    values.push_back(INT64_MAX - step);
    values.push_back(INT64_MIN + step);
  }
  uint64_t state = UINT64_C(0x9e3779b97f4a7c15);
  for (int i = 0; i < 20000; i++) {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    values.push_back((int64_t)state >> (i % 64));
  }
  return values;
}

TEST(Rounding, Int64ToDoubleHasTheBitsOfTheCast) {
  for (int64_t v : conversion_values()) {
    volatile int64_t in = v;
    const double cast = (double)in;
    ASSERT_EQ(gshgeom_f64_bits(i64_to_double(v)), gshgeom_f64_bits(cast)) << v;
  }
}
