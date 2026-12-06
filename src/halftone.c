/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Halftoning.
 */
#include "halftone.h"
#include "screen.h"

#include <stdlib.h>
#include <string.h>

struct ufr_ht
{
  ufr_page_t *pg;
  ufr_ht_params_t p;
  int W, H, IB, margin, mono, nplanes;
  int lv[4];
  ufr_screen_t screen[4];      /* K, C, M, Y */
  int16_t *err[4][3];            /* diffusion error rows per plane */
  uint16_t *cov[4];              /* 10-bit coverage rows per plane (page order K, Y, M, C) */
};

static const int plane_to_sep[4] = { 0, 3, 2, 1 };   /* page plane -> K, C, M, Y index */

void
ufr_ht_params_defaults(ufr_ht_params_t *p)
{
  memset(p, 0, sizeof(*p));
  p->quality = UFR_Q_NORMAL;
  p->mode = UFR_HT_SCREEN;
  p->levels[0] = 0;
  p->levels[1] = 85;
  p->levels[2] = 170;
  p->levels[3] = 255;
  ufr_curves_builtin(&p->curves);
}

int
ufr_levels_valid(const uint8_t lv[4])
{
  return lv[0] == 0 && lv[1] > lv[0] && lv[2] > lv[1] && lv[3] > lv[2];
}

ufr_ht_t *
ufr_ht_new(ufr_page_t *pg, const ufr_ht_params_t *params)
{
  ufr_ht_t *ht = calloc(1, sizeof(*ht));
  int p, r, k;

  if (!ht)
    return NULL;
  ht->pg = pg;
  if (params)
    ht->p = *params;
  else
    ufr_ht_params_defaults(&ht->p);
  if (!ufr_levels_valid(ht->p.levels))
  {
    ht->p.levels[0] = 0;
    ht->p.levels[1] = 85;
    ht->p.levels[2] = 170;
    ht->p.levels[3] = 255;
  }
  for (k = 0; k < 4; k++)
    ht->lv[k] = ht->p.levels[k];
  ht->W = pg->paper->w;
  ht->H = pg->paper->h;
  ht->IB = pg->ib;
  ht->margin = pg->paper->margin;
  ht->mono = pg->mono;
  ht->nplanes = pg->mono ? 1 : 4;
  ufr_colour_init();
  ufr_screens_init(ht->screen);

  for (p = 0; p < ht->nplanes; p++)
  {
    ht->cov[p] = calloc((size_t)ht->W + 4, sizeof(uint16_t));
    if (!ht->cov[p])
      goto fail;
    for (r = 0; r < 3; r++)
    {
      ht->err[p][r] = calloc((size_t)ht->W + 8, sizeof(int16_t));
      if (!ht->err[p][r])
        goto fail;
    }
  }
  return ht;

fail:
  ufr_ht_free(ht);
  return NULL;
}

void
ufr_ht_free(ufr_ht_t *ht)
{
  int p, r;

  if (!ht)
    return;
  for (p = 0; p < 4; p++)
  {
    free(ht->cov[p]);
    for (r = 0; r < 3; r++)
      free(ht->err[p][r]);
  }
  free(ht);
}

static inline int
clamp_level(int v)
{
  return v < 0 ? 0 : (v > 3 ? 3 : v);
}

/* Diffusion kernels */
typedef struct
{
  int den;
  int n;
  struct { int dx, dy, w; } tap[12];
} kernel_t;

static const kernel_t fs_kernel =
  { 16, 4, { { 1, 0, 7 }, { -1, 1, 3 }, { 0, 1, 5 }, { 1, 1, 1 } } };

static const kernel_t stucki_kernel =
  { 42, 12, { { 1, 0, 8 }, { 2, 0, 4 },
              { -2, 1, 2 }, { -1, 1, 4 }, { 0, 1, 8 }, { 1, 1, 4 }, { 2, 1, 2 },
              { -2, 2, 1 }, { -1, 2, 2 }, { 0, 2, 4 }, { 1, 2, 2 }, { 2, 2, 1 } } };

void
ufr_ht_row(ufr_ht_t *ht, int y, const uint8_t *line, int src_w, ufr_pixfmt_t fmt)
{
  int W = ht->W, x, p;

  if (y < 0 || y >= ht->H)
    return;
  if (src_w > W)
    src_w = W;

  /* ---- colour conversion to 10-bit coverage per plane ---- */
  for (p = 0; p < ht->nplanes; p++)
    memset(ht->cov[p], 0, (size_t)W * sizeof(uint16_t));

  if (y >= ht->margin && y < ht->H - ht->margin)
  {
    int x0 = ht->margin, x1 = W - ht->margin;

    if (x1 > src_w)
      x1 = src_w;
    for (x = x0; x < x1; x++)
    {
      if (ht->mono)
      {
        int l;

        if (fmt == UFR_FMT_GRAY8)
          l = line[x];
        else
        {
          const uint8_t *px = line + 3 * x;

          l = (2126 * px[0] + 7152 * px[1] + 722 * px[2] + 5000) / 10000;   /* Rec.709 luma */
        }
        ht->cov[0][x] = ht->p.curves.v[UFR_CURVE_K][(255 - l) * 1023 / 255];
      }
      else
      {
        uint16_t c4[4];
        uint8_t r, g, b;

        if (fmt == UFR_FMT_GRAY8)
          r = g = b = line[x];
        else
        {
          r = line[3 * x];
          g = line[3 * x + 1];
          b = line[3 * x + 2];
        }
        ufr_separate_1023(&ht->p.curves, r, g, b, c4);   /* K, C, M, Y */
        for (p = 0; p < 4; p++)
          ht->cov[p][x] = c4[plane_to_sep[p]];
      }
    }
  }

  if (ht->p.toner_save)
    for (p = 0; p < ht->nplanes; p++)
      for (x = 0; x < W; x++)
        ht->cov[p][x] = (uint16_t)(ht->cov[p][x] * 7 / 10);

  /* ---- halftone to 2 bits per pixel ---- */
  for (p = 0; p < ht->nplanes; p++)
  {
    uint8_t *dst = ht->pg->img[p] + (size_t)y * ht->IB;
    const uint16_t *cov = ht->cov[p];

    if (ht->p.mode == UFR_HT_SCREEN)
    {
      const ufr_screen_t *sc = &ht->screen[plane_to_sep[p]];

      for (x = 0; x < W; x++)
        if (cov[x])
          dst[x >> 2] |= (uint8_t)(ufr_screen_level(sc, x, y, cov[x], ht->lv) << (6 - 2 * (x & 3)));
    }
    else
    {
      const kernel_t *k = ht->p.quality == UFR_Q_HIGH ? &stucki_kernel : &fs_kernel;
      int16_t *rows[3] = { ht->err[p][0] + 4, ht->err[p][1] + 4, ht->err[p][2] + 4 };
      int serp = y & 1, i;

      for (i = 0; i < W; i++)
      {
        int xx = serp ? W - 1 - i : i;
        int dir = serp ? -1 : 1;
        int want = cov[xx] * 255 / 1023 * 16 + rows[0][xx];
        int lvl = 0, err, t, best = 1 << 30, q;

        for (q = 0; q < 4; q++)
        {
          int d = want - ht->lv[q] * 16;

          if (d < 0)
            d = -d;
          if (d < best)
          {
            best = d;
            lvl = q;
          }
        }
        lvl = clamp_level(lvl);
        err = want - ht->lv[lvl] * 16;
        dst[xx >> 2] |= (uint8_t)(lvl << (6 - 2 * (xx & 3)));
        for (t = 0; t < k->n; t++)
        {
          int tx = xx + k->tap[t].dx * dir, ty = k->tap[t].dy;
          int add = err * k->tap[t].w / k->den, v;

          if (tx < -2 || tx >= W + 2)
            continue;
          v = rows[ty][tx] + add;
          if (v > 32767) v = 32767;
          if (v < -32768) v = -32768;
          rows[ty][tx] = (int16_t)v;
        }
      }
      {
        int16_t *tmp = ht->err[p][0];

        ht->err[p][0] = ht->err[p][1];
        ht->err[p][1] = ht->err[p][2];
        ht->err[p][2] = tmp;
        memset(tmp, 0, ((size_t)W + 8) * sizeof(int16_t));
      }
    }
  }
}
