/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Clustered-dot screen tables, written from spec 05 (lattices, growth rule).
 */
#include "screen.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct { int key; double d2; double ang; } cls_t;

static int
cmp_cls(const void *a, const void *b)
{
  const cls_t *x = a, *y = b;

  if (x->d2 < y->d2 - 1e-9)
    return -1;
  if (x->d2 > y->d2 + 1e-9)
    return 1;
  if (x->ang < y->ang)
    return -1;
  return x->ang > y->ang;
}

static void
build(ufr_screen_t *s, int b1x, int b1y, int b2x, int b2y, double ystretch)
{
  int N = abs(b1x * b2y - b1y * b2x), x, y, ncls = 0;
  int det = b1x * b2y - b1y * b2x;
  cls_t cls[400];
  uint8_t seen[400];

  memset(s, 0, sizeof(*s));
  memset(seen, 0, sizeof(seen));
  s->n = N;
  s->det = det;
  s->b1x = b1x;
  s->b1y = b1y;
  s->b2x = b2x;
  s->b2y = b2y;

  for (y = 0; y < N; y++)
    for (x = 0; x < N; x++)
    {
      int nu = (b2y * x - b2x * y) % N, nv = (-b1y * x + b1x * y) % N, key;
      double px = x + 0.5, py = y + 0.5;
      double u = (b2y * px - b2x * py) / det, v = (-b1y * px + b1x * py) / det;
      double du = (u - floor(u)) - 0.5, dv = (v - floor(v)) - 0.5;
      double vx = du * b1x + dv * b2x, vy = du * b1y + dv * b2y;

      if (nu < 0) nu += N;
      if (nv < 0) nv += N;
      key = nu * N + nv;
      if (seen[key])
        continue;
      seen[key] = 1;
      cls[ncls].key = key;
      cls[ncls].d2 = vx * vx + (vy * ystretch) * (vy * ystretch);
      cls[ncls].ang = atan2(vy, vx);
      ncls++;
    }
  qsort(cls, (size_t)ncls, sizeof(cls[0]), cmp_cls);
  for (x = 0; x < ncls; x++)
    s->rank[cls[x].key] = (uint8_t)x;
}

void
ufr_screens_init(ufr_screen_t s[4])
{
  build(&s[UFR_SCREEN_K], 2, 3, -3, 2, 1.0);     /* 166 lpi, 56.3 degrees */
  build(&s[UFR_SCREEN_C], 2, 4, -4, 2, 1.0);     /* 134 lpi, 63.4 degrees */
  build(&s[UFR_SCREEN_M], 4, 2, 2, -4, 1.0);     /* 134 lpi, 26.6 degrees */
  build(&s[UFR_SCREEN_Y], 3, 0, 0, 3, 1.6);      /* 200 lpi, 0 degrees; dots grow in horizontal pairs */
}
