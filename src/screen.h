/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Clustered-dot ordered screens (spec 05 "Halftone screens"): one dot lattice per colorant,
 * dots grow from fixed centres; levels 1 and 2 only for the single growing pixel of a dot.
 */
#ifndef UFR_SCREEN_H
#define UFR_SCREEN_H

#include <stdint.h>

typedef struct
{
  int n;                       /* pixels per dot cell (|det|) */
  int det;                     /* signed determinant of the basis */
  int b1x, b1y, b2x, b2y;      /* lattice basis, pixels (x right, y down) */
  uint8_t rank[400];           /* growth rank (0 = first pixel to fill) per class nu*n+nv */
} ufr_screen_t;

enum { UFR_SCREEN_K = 0, UFR_SCREEN_C, UFR_SCREEN_M, UFR_SCREEN_Y };

/* The four stock screens for K, C, M, Y. */
void ufr_screens_init(ufr_screen_t s[4]);

/* floor(a / b) for b != 0 */
static inline int
ufr_floordiv(int a, int b)
{
  int q = a / b;

  return (a % b != 0 && ((a < 0) != (b < 0))) ? q - 1 : q;
}

/*
 * Pixel value 0..3 at (x, y) for a 10-bit coverage.  Dots fill pixel by pixel; the one growing
 * pixel of a dot takes a value between its neighbours' densities `lv[0..3]` (0..255).  The
 * rounding of that pixel is dithered across neighbouring dots (4x4 pattern on the dot lattice),
 * so the mean density of a flat area is exact, not quantised to the step of one pixel level.
 */
static inline int
ufr_screen_level(const ufr_screen_t *s, int x, int y, int cov1023, const int lv[4])
{
  int N = s->n;
  int nu = (s->b2y * x - s->b2x * y) % N, nv = (-s->b1y * x + s->b1x * y) % N;
  long a256 = ((long)cov1023 * N * 256) / 1023;       /* dot area in 1/256 pixel */
  long r256 = (long)s->rank[(nu < 0 ? nu + N : nu) * N + (nv < 0 ? nv + N : nv)] * 256;

  if (a256 >= r256 + 256)
    return 3;
  if (a256 <= r256)
    return 0;
  {
    static const uint8_t bayer[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };
    int d = (int)(a256 - r256) * 255 / 256;           /* wanted density of this pixel, 1..254 */
    int k = d >= lv[3] ? 2 : (d >= lv[2] ? 2 : (d >= lv[1] ? 1 : 0));
    int iu = ufr_floordiv(s->b2y * x - s->b2x * y, s->det), iv = ufr_floordiv(-s->b1y * x + s->b1x * y, s->det);
    int t = (bayer[(iu & 3) * 4 + (iv & 3)] * 2 + 1);       /* 1..31 of 32 */

    if (d >= lv[3])
      return 3;
    /* between lv[k] and lv[k+1]: take the upper level with probability p */
    return k + ((d - lv[k]) * 32 > t * (lv[k + 1] - lv[k]) ? 1 : 0);
  }
}

#endif
