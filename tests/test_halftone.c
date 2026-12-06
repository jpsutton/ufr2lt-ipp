/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Colour separation, curves, screens and halftone behaviour (spec 05). */
#include "../src/colour.h"
#include "../src/halftone.h"
#include "../src/screen.h"
#include "sepvectors.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(c, ...) do { if (!(c)) { failures++; printf("FAIL: "); \
  printf(__VA_ARGS__); printf("\n"); } } while (0)

static int
px(const ufr_page_t *pg, int plane, int x, int y)
{
  uint8_t b = pg->img[plane][(size_t)y * pg->ib + x / 4];

  return (b >> (6 - 2 * (x & 3))) & 3;
}

/* mean nominal coverage (n1 + 2 n2 + 3 n3) / (3 N) of a region */
static double
mean_nominal(const ufr_page_t *pg, int plane, int x0, int y0, int w, int h, double *frac12)
{
  long sum = 0, n12 = 0;
  int x, y;

  for (y = y0; y < y0 + h; y++)
    for (x = x0; x < x0 + w; x++)
    {
      int v = px(pg, plane, x, y);

      sum += v;
      if (v == 1 || v == 2)
        n12++;
    }
  if (frac12)
    *frac12 = (double)n12 / ((double)w * h);
  return sum / (3.0 * w * h);
}

/* fill the whole sheet with one colour through the pipeline */
static ufr_page_t *
flat_page(const char *size, int mono, const ufr_ht_params_t *params, int r, int g, int b)
{
  const ufr_paper_t *paper = ufr_paper_by_ppd(size);
  ufr_page_t *pg = malloc(sizeof(*pg));
  ufr_ht_t *ht;
  uint8_t *line = malloc((size_t)paper->w * 3);
  int y, x;

  ufr_page_init(pg, paper, mono);
  ht = ufr_ht_new(pg, params);
  for (x = 0; x < paper->w; x++)
  {
    line[3 * x] = (uint8_t)r;
    line[3 * x + 1] = (uint8_t)g;
    line[3 * x + 2] = (uint8_t)b;
  }
  for (y = 0; y < paper->h; y++)
    ufr_ht_row(ht, y, line, paper->w, UFR_FMT_RGB8);
  ufr_ht_free(ht);
  free(line);
  return pg;
}

static void
separation_vectors(void)
{
  ufr_curves_t cv;
  int i, n = (int)(sizeof(SEPVEC) / sizeof(SEPVEC[0])), bad = 0;
  double worst_curve = 0;

  ufr_curves_builtin(&cv);
  for (i = 0; i < n; i++)
  {
    float o[4];
    uint16_t t[4];
    int k;

    ufr_separate((uint8_t)SEPVEC[i][0], (uint8_t)SEPVEC[i][1], (uint8_t)SEPVEC[i][2], o);
    ufr_separate_1023(&cv, (uint8_t)SEPVEC[i][0], (uint8_t)SEPVEC[i][1], (uint8_t)SEPVEC[i][2], t);
    for (k = 0; k < 4; k++)
    {
      if (fabs(o[k] - SEPVEC[i][3 + k]) > 0.002)
        bad++;
      if (fabs(t[k] / 1023.0 - SEPVEC[i][7 + k]) > worst_curve)
        worst_curve = fabs(t[k] / 1023.0 - SEPVEC[i][7 + k]);
    }
  }
  CHECK(bad == 0, "separation: %d values off by more than 0.002", bad);
  /* the fallback curves are 17 points of this unit's curves: close, not identical */
  CHECK(worst_curve < 0.03, "after-curve values differ by %.3f", worst_curve);
  printf("ok   separation matches the %d spec vectors (+-0.002); fallback curves within %.3f\n", n, worst_curve);
}

static void
screens(void)
{
  ufr_screen_t s[4];
  static const char *name[4] = { "K", "C", "M", "Y" };
  static const int cov[] = { 60, 150, 300, 512, 700, 900, 1023 };
  const int mid[4] = { 0, 85, 170, 255 };
  int k, c, x, y;

  ufr_screens_init(s);
  for (k = 0; k < 4; k++)
  {
    int bad_period = 0;

    for (c = 0; c < (int)(sizeof(cov) / sizeof(cov[0])); c++)
    {
      long sum = 0, n12 = 0;
      int w = 600, h = 600;

      for (y = 0; y < h; y++)
        for (x = 0; x < w; x++)
        {
          int v = ufr_screen_level(&s[k], x, y, cov[c], mid);

          sum += v;
          if (v == 1 || v == 2)
            n12++;
        }
      {
        double mean = sum / (3.0 * w * h), want = cov[c] / 1023.0, f12 = (double)n12 / (w * h);

        CHECK(fabs(mean - want) < 0.012, "screen %s cov %d: mean nominal %.3f want %.3f", name[k],
              cov[c], mean, want);
        CHECK(f12 < 0.12, "screen %s cov %d: %.1f %% of pixels at level 1 or 2", name[k], cov[c], f12 * 100);
      }
    }
    /* the pattern repeats over 4 dots in each lattice direction (the rounding of the growing
     * pixel is dithered over a 4x4 dot pattern) */
    for (y = 20; y < 60; y++)
      for (x = 20; x < 60; x++)
        if (ufr_screen_level(&s[k], x, y, 400, mid) !=
              ufr_screen_level(&s[k], x + 4 * s[k].b1x, y + 4 * s[k].b1y, 400, mid) ||
            ufr_screen_level(&s[k], x, y, 400, mid) !=
              ufr_screen_level(&s[k], x + 4 * s[k].b2x, y + 4 * s[k].b2y, 400, mid))
          bad_period++;
    CHECK(bad_period == 0, "screen %s is not periodic over 4 lattice vectors (%d)", name[k], bad_period);
    /* cell sizes of the spec lattices */
    CHECK(s[k].n == (k == 0 ? 13 : (k == 3 ? 9 : 20)), "screen %s cell %d", name[k], s[k].n);
  }
  printf("ok   screens: linear in nominal coverage, periodic, levels 1/2 only on growing pixels\n");
}

static void
pipeline(void)
{
  ufr_ht_params_t pr;
  ufr_page_t *pg;
  double f12, m;
  const ufr_paper_t *paper = ufr_paper_by_ppd("Letter");
  int i;
  /* a few of the spec's test colours: expected nominal coverage after the curves (K, C, M, Y) */
  static const int idx[] = { 2, 3, 4, 11, 15, 16, 17 };

  ufr_ht_params_defaults(&pr);

  /* white prints nothing */
  pg = flat_page("Letter", 0, &pr, 255, 255, 255);
  for (i = 0; i < 4; i++)
    CHECK(mean_nominal(pg, i, 500, 500, 800, 800, NULL) == 0.0, "white: plane %d not empty", i);
  ufr_page_free(pg);
  free(pg);

  /* stock "rich black": K 1.0, C/M/Y about 0.32-0.34 */
  pg = flat_page("Letter", 0, &pr, 0, 0, 0);
  CHECK(mean_nominal(pg, 0, 500, 500, 800, 800, &f12) > 0.985, "black K not solid");
  m = mean_nominal(pg, 1, 500, 500, 800, 800, NULL);
  CHECK(fabs(m - 0.323) < 0.02, "black: Y plane %.3f (want ~0.323)", m);
  m = mean_nominal(pg, 2, 500, 500, 800, 800, NULL);
  CHECK(fabs(m - 0.336) < 0.02, "black: M plane %.3f (want ~0.336)", m);
  m = mean_nominal(pg, 3, 500, 500, 800, 800, NULL);
  CHECK(fabs(m - 0.324) < 0.02, "black: C plane %.3f (want ~0.324)", m);
  /* margins cleared */
  CHECK(px(pg, 0, 10, paper->h / 2) == 0 && px(pg, 0, paper->w - 1, paper->h / 2) == 0 &&
        px(pg, 0, paper->w / 2, 10) == 0 && px(pg, 0, paper->w / 2, paper->h - 5) == 0, "margins not cleared");
  ufr_page_free(pg);
  free(pg);

  /* end to end: mean coverage of flat patches against the spec's after-curve columns */
  for (i = 0; i < (int)(sizeof(idx) / sizeof(idx[0])); i++)
  {
    const double *v = SEPVEC[idx[i]];
    int p;

    pg = flat_page("Letter", 0, &pr, (int)v[0], (int)v[1], (int)v[2]);
    for (p = 0; p < 4; p++)
    {
      /* page planes K, Y, M, C; spec columns K C M Y */
      static const int col[4] = { 7, 10, 9, 8 };
      double got = mean_nominal(pg, p, 500, 500, 1000, 1000, NULL), want = v[col[p]];

      CHECK(fabs(got - want) < 0.04, "colour (%d,%d,%d) plane %d: coverage %.3f want %.3f",
            (int)v[0], (int)v[1], (int)v[2], p, got, want);
    }
    ufr_page_free(pg);
    free(pg);
  }

  /* monochrome: only plane 0, the K curve applies (grey 128 -> K nominal ~ curve(0.502)) */
  pg = flat_page("Letter", 1, &pr, 128, 128, 128);
  m = mean_nominal(pg, 0, 500, 500, 1000, 1000, NULL);
  CHECK(fabs(m - pr.curves.v[UFR_CURVE_K][(255 - 128) * 1023 / 255] / 1023.0) < 0.02, "mono grey: %.3f", m);
  CHECK(pg->img[1] == NULL && pg->img[2] == NULL && pg->img[3] == NULL, "mono page has colour planes");
  ufr_page_free(pg);
  free(pg);

  /* toner save is lighter */
  {
    ufr_ht_params_t ps = pr;

    ps.toner_save = 1;
    pg = flat_page("Letter", 1, &ps, 0, 0, 0);
    m = mean_nominal(pg, 0, 500, 500, 800, 800, NULL);
    CHECK(m > 0.65 && m < 0.75, "toner save black K %.3f", m);
    ufr_page_free(pg);
    free(pg);
  }

  /* error diffusion stays available: custom levels keep the mean density */
  {
    static const uint8_t lv[4] = { 0, 60, 140, 230 };
    ufr_ht_params_t pd = pr;
    double sum = 0;
    int n = 0, x, y, q;
    static const char *qn[] = { "draft", "normal", "high" };

    pd.mode = UFR_HT_DIFFUSION;
    memcpy(pd.levels, lv, 4);
    ufr_curves_identity(&pd.curves);
    for (q = UFR_Q_DRAFT; q <= UFR_Q_HIGH; q++)
    {
      pd.quality = (ufr_quality_t)q;
      pg = flat_page("Letter", 1, &pd, 155, 155, 155);       /* coverage 100 of 255 */
      sum = 0;
      n = 0;
      for (y = 800; y < 1300; y++)
        for (x = 800; x < 1800; x++)
        {
          sum += lv[px(pg, 0, x, y)];
          n++;
        }
      CHECK(sum / n > 92 && sum / n < 108, "diffusion %s: mean density %.1f (want ~100)", qn[q - UFR_Q_DRAFT], sum / n);
      ufr_page_free(pg);
      free(pg);
    }
  }
  printf("ok   pipeline: white, rich black, margins, spec colours end to end, mono, toner save, diffusion option\n");
}

int
main(void)
{
  separation_vectors();
  screens();
  pipeline();
  if (failures)
  {
    printf("%d failure(s)\n", failures);
    return 1;
  }
  printf("halftone: all OK\n");
  return 0;
}
