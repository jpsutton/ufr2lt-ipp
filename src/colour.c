/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Stock colour separation (fitted formulas) and tone curves, from spec 05.
 */
#include "colour.h"
#include "colour_fallback.h"
#include "colour_tables.h"

#include <math.h>
#include <pthread.h>
#include <string.h>

/* piecewise-linear lookup tables over t = i/255 */
static float LP[4][3][256], LS[4][3][256], LN[4][256];
static pthread_once_t once = PTHREAD_ONCE_INIT;

static double
pl(const double knots[8], double t)
{
  /* points (0,0), (k/8, knots[k-1]) */
  double pos = t * 8.0;
  int k = (int)pos;
  double f = pos - k, a, b;

  if (k >= 8)
    return knots[7];
  a = k == 0 ? 0.0 : knots[k - 1];
  b = knots[k];
  return a + (b - a) * f;
}

static void
init_tables(void)
{
  int o, p, i;

  for (o = 0; o < 4; o++)
    for (i = 0; i < 256; i++)
    {
      double t = i / 255.0;

      for (p = 0; p < 3; p++)
      {
        LP[o][p][i] = (float)pl(FP[o][p], t);
        LS[o][p][i] = (float)pl(FS[o][p], t);
      }
      LN[o][i] = (float)pl(FN[o], t);
    }
}

void
ufr_colour_init(void)
{
  pthread_once(&once, init_tables);
}

void
ufr_curves_builtin(ufr_curves_t *c)
{
  int k, i, seg;

  for (k = 0; k < 4; k++)
  {
    seg = 0;
    for (i = 0; i < 1024; i++)
    {
      double f;

      while (seg < 15 && i > FB_X[seg + 1])
        seg++;
      f = (double)(i - FB_X[seg]) / (FB_X[seg + 1] - FB_X[seg]);
      c->v[k][i] = (uint16_t)(FB_Y[k][seg] + (FB_Y[k][seg + 1] - FB_Y[k][seg]) * f + 0.5);
    }
  }
}

void
ufr_curves_identity(ufr_curves_t *c)
{
  int k, i;

  for (k = 0; k < 4; k++)
    for (i = 0; i < 1024; i++)
      c->v[k][i] = (uint16_t)i;
}

int
ufr_curves_valid(const ufr_curves_t *c)
{
  int k, i;

  for (k = 0; k < 4; k++)
  {
    if (c->v[k][1023] < 900 || c->v[k][0] > 20)
      return 0;
    for (i = 0; i < 1024; i++)
    {
      if (c->v[k][i] > 1023)
        return 0;
      if (i && c->v[k][i] + 8 < c->v[k][i - 1])   /* monotonic, small noise tolerated */
        return 0;
    }
  }
  return 1;
}

void
ufr_separate(uint8_t r, uint8_t g, uint8_t b, float out[4])
{
  int v[3] = { 255 - r, 255 - g, 255 - b };      /* c, m, y as 0..255 */
  int idx[3] = { 0, 1, 2 }, t, o;
  int P, mn, S, sector, v1, v2, v3;
  float p, s, n;

  ufr_colour_init();

  /* stable sort, descending: equal values keep the order C, M, Y */
  if (v[idx[1]] > v[idx[0]]) { t = idx[0]; idx[0] = idx[1]; idx[1] = t; }
  if (v[idx[2]] > v[idx[1]]) { t = idx[1]; idx[1] = idx[2]; idx[2] = t; }
  if (v[idx[1]] > v[idx[0]]) { t = idx[0]; idx[0] = idx[1]; idx[1] = t; }
  P = idx[0];
  mn = idx[2];
  S = mn;                                        /* secondary named by the min channel */
  v1 = v[idx[0]];
  v2 = v[idx[1]];
  v3 = v[idx[2]];
  p = (v1 - v2) / 255.0f;
  s = (v2 - v3) / 255.0f;
  n = v3 / 255.0f;

  /* sectors: (C,minM) (C,minY) (M,minC) (M,minY) (Y,minC) (Y,minM) */
  if (P == 0)
    sector = mn == 1 ? 0 : 1;
  else if (P == 1)
    sector = mn == 0 ? 2 : 3;
  else
    sector = mn == 0 ? 4 : 5;

  for (o = 0; o < 4; o++)
  {
    const double *a = SEC[o][sector];
    float val = LP[o][P][v1] - LP[o][P][v2] + LS[o][S][v2] - LS[o][S][v3] + LN[o][v3] +
                (float)(a[0] * p * n + a[1] * s * n + a[2] * p * n * n + a[3] * s * n * n +
                        a[4] * p * s);

    if (val > 1.0f)
      val = 1.0f;
    if (val < 0.01f)
      val = 0.0f;
    out[o] = val;
  }
}

void
ufr_separate_1023(const ufr_curves_t *curves, uint8_t r, uint8_t g, uint8_t b,
                    uint16_t out[4])
{
  static const int curve_of[4] = { UFR_CURVE_K, UFR_CURVE_C, UFR_CURVE_M, UFR_CURVE_Y };
  float v[4];
  int o;

  ufr_separate(r, g, b, v);
  for (o = 0; o < 4; o++)
    out[o] = curves->v[curve_of[o]][(int)(v[o] * 1023.0f + 0.5f)];
}
