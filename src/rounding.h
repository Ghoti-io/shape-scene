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
 * Doubles to 64-bit integers, rounding outward, without libm and without a double-to-int64 conversion; and 64-bit integers
 * to doubles without an int64-to-double conversion.
 */
#ifndef GHOTI_IO_GSHSCENE_ROUNDING_H
#define GHOTI_IO_GSHSCENE_ROUNDING_H

#include <ghoti.io/shape-geometry/hash.h>
#include <ghoti.io/shape-scene/macros.h>

#include <stdint.h>

/* --- rounding outward, without libm -------------------------------------------------------------------- */

/* Beyond this magnitude a double is not converted: the damage is unbounded. */
#define RANGE_LIMIT 4.0e18

/* The magnitude of |x| below 2^62 truncated toward zero, whether a fraction was dropped, and the sign, by integer
 * arithmetic on the bits: a 32-bit x86 target converts a double and an int64 through the x87 stack (and its control word),
 * which the determinism gate refuses, and the result here is the same on every target. */
static inline void split_i64(double x, uint64_t * magnitude, int * fraction, int * negative) {
  uint64_t bits = gshgeom_f64_bits(x);
  *negative = (int)(bits >> 63);
  int exponent = (int)((bits >> 52) & 0x7ff);
  uint64_t mantissa = bits & ((UINT64_C(1) << 52) - 1);
  *magnitude = 0;
  *fraction = 0;
  if (exponent == 0) { /* zero, or a subnormal below one */
    *fraction = mantissa != 0;
    return;
  }
  mantissa |= UINT64_C(1) << 52;
  int shift = exponent - 1075;
  if (shift >= 0) { /* |x| < 2^62 makes this at most 9 */
    *magnitude = mantissa << shift;
  } else if (shift <= -64) {
    *fraction = 1;
  } else {
    *magnitude = mantissa >> -shift;
    *fraction = (mantissa & ((UINT64_C(1) << -shift) - 1)) != 0;
  }
}

static inline int floor_i64(double x, int64_t * out) {
  if (!(x > -RANGE_LIMIT && x < RANGE_LIMIT)) {
    return 0;
  }
  uint64_t magnitude;
  int fraction, negative;
  split_i64(x, &magnitude, &fraction, &negative);
  int64_t t = (int64_t)magnitude;
  *out = negative ? -t - (fraction ? 1 : 0) : t;
  return 1;
}

static inline int ceil_i64(double x, int64_t * out) {
  if (!(x > -RANGE_LIMIT && x < RANGE_LIMIT)) {
    return 0;
  }
  uint64_t magnitude;
  int fraction, negative;
  split_i64(x, &magnitude, &fraction, &negative);
  int64_t t = (int64_t)magnitude;
  *out = negative ? -t : t + (fraction ? 1 : 0);
  return 1;
}

/* (double)v for every int64, made of its 32-bit halves, for the same reason as above.  The high half times 2^32 and the
 * low half are both exact, so their sum is rounded once, in the current rounding mode: the bits of the plain conversion. */
static inline double i64_to_double(int64_t v) {
  const int32_t hi = (int32_t)(v >> 32);
  const uint32_t lo = (uint32_t)v;
  return (double)hi * 4294967296.0 + ((double)(int32_t)(lo ^ UINT32_C(0x80000000)) + 2147483648.0);
}

#endif /* GHOTI_IO_GSHSCENE_ROUNDING_H */
