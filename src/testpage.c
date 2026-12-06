/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Built-in test page renderer.
 */
#include "testpage.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

/* 5x7 glyphs, one byte per row (bit 4 = leftmost). */
static const struct { char ch; uint8_t rows[7]; } font[] =
{
  { 'A', { 0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 } },
  { 'B', { 0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E } },
  { 'C', { 0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E } },
  { 'D', { 0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E } },
  { 'E', { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F } },
  { 'F', { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10 } },
  { 'G', { 0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F } },
  { 'H', { 0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 } },
  { 'I', { 0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E } },
  { 'J', { 0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C } },
  { 'K', { 0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11 } },
  { 'L', { 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F } },
  { 'M', { 0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11 } },
  { 'N', { 0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11 } },
  { 'O', { 0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E } },
  { 'P', { 0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10 } },
  { 'Q', { 0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D } },
  { 'R', { 0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11 } },
  { 'S', { 0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E } },
  { 'T', { 0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04 } },
  { 'U', { 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E } },
  { 'V', { 0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04 } },
  { 'W', { 0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A } },
  { 'X', { 0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11 } },
  { 'Y', { 0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04 } },
  { 'Z', { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F } },
  { '0', { 0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E } },
  { '1', { 0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E } },
  { '2', { 0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F } },
  { '3', { 0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E } },
  { '4', { 0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02 } },
  { '5', { 0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E } },
  { '6', { 0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E } },
  { '7', { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08 } },
  { '8', { 0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E } },
  { '9', { 0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C } },
  { '-', { 0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00 } },
  { '.', { 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C } },
  { ':', { 0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00 } },
  { '/', { 0x01, 0x01, 0x02, 0x04, 0x08, 0x10, 0x10 } },
};

static const uint8_t *
glyph(char ch)
{
  size_t i;

  ch = (char)toupper((unsigned char)ch);
  for (i = 0; i < sizeof(font) / sizeof(font[0]); i++)
    if (font[i].ch == ch)
      return font[i].rows;
  return NULL;
}

typedef struct
{
  int W, H;
  double s;
  uint8_t *rgb;
} ctx_t;

static int
sc(const ctx_t *c, int v)
{
  return (int)(v * c->s + 0.5);
}

static void
hspan(ctx_t *c, int x0, int x1, uint8_t r, uint8_t g, uint8_t b)
{
  int x;

  if (x0 < 0)
    x0 = 0;
  if (x1 > c->W)
    x1 = c->W;
  for (x = x0; x < x1; x++)
  {
    c->rgb[3 * x] = r;
    c->rgb[3 * x + 1] = g;
    c->rgb[3 * x + 2] = b;
  }
}

static void
text(ctx_t *c, int y, int x0, int top, int scale, const char *s)
{
  int row, col, i;

  if (y < top || y >= top + 7 * scale)
    return;
  row = (y - top) / scale;
  for (i = 0; s[i]; i++)
  {
    const uint8_t *g = glyph(s[i]);
    int gx = x0 + i * 6 * scale;

    if (!g)
      continue;
    for (col = 0; col < 5; col++)
      if (g[row] & (0x10 >> col))
        hspan(c, gx + col * scale, gx + (col + 1) * scale, 0, 0, 0);
  }
}

static void
cross(ctx_t *c, int y, int cx, int cy)
{
  int arm = sc(c, 120), th = sc(c, 3) > 1 ? sc(c, 3) : 2;

  if (y >= cy - th / 2 && y < cy - th / 2 + th)
    hspan(c, cx - arm, cx + arm, 0, 0, 0);
  if (y >= cy - arm && y < cy + arm)
    hspan(c, cx - th / 2, cx - th / 2 + th, 0, 0, 0);
}

void
ufr_testpage_row(const ufr_paper_t *paper, const char *label, int y, uint8_t *rgb)
{
  ctx_t c;
  int m, x0, x1, w, i, k;
  static const uint8_t bars[8][3] =
  {
    { 0, 0, 0 }, { 0, 255, 255 }, { 255, 0, 255 }, { 255, 255, 0 },
    { 255, 0, 0 }, { 0, 255, 0 }, { 0, 0, 255 }, { 128, 128, 128 }
  };
  static const uint8_t ramp_end[4][3] =
    { { 0, 0, 0 }, { 0, 255, 255 }, { 255, 0, 255 }, { 255, 255, 0 } };
  char line[96];
  int tsc;

  c.W = paper->w;
  c.H = paper->h;
  c.s = paper->w / 5100.0;
  c.rgb = rgb;
  memset(rgb, 255, (size_t)paper->w * 3);

  m = paper->margin + sc(&c, 150);
  x0 = m;
  x1 = c.W - m;
  w = x1 - x0;

  /* registration marks */
  {
    int inset = paper->margin + sc(&c, 200);

    cross(&c, y, inset, inset);
    cross(&c, y, c.W - inset, inset);
    cross(&c, y, inset, c.H - inset);
    cross(&c, y, c.W - inset, c.H - inset);
    cross(&c, y, c.W / 2, c.H / 2);
  }

  /* title and info */
  tsc = sc(&c, 10) < 2 ? 2 : sc(&c, 10);
  text(&c, y, x0 + sc(&c, 150), sc(&c, 500), tsc, "CANON LBP7110CW TEST PAGE");
  snprintf(line, sizeof(line), "%s  %dX%d PX  600 DPI", label ? label : paper->ppd,
           paper->w, paper->h);
  tsc = sc(&c, 6) < 2 ? 2 : sc(&c, 6);
  text(&c, y, x0 + sc(&c, 150), sc(&c, 650), tsc, line);

  /* text samples at several sizes */
  {
    static const int sizes[5] = { 2, 3, 4, 6, 8 };
    int top = sc(&c, 800);

    for (i = 0; i < 5; i++)
    {
      int s = sizes[i] * (c.W >= 3000 ? 1 : 1);

      text(&c, y, x0 + sc(&c, 150), top, s, "THE QUICK BROWN FOX 0123456789");
      top += 7 * s + sc(&c, 40);
    }
  }

  /* colour bars */
  {
    int top = sc(&c, 1500), h = sc(&c, 350);

    if (y >= top && y < top + h)
      for (i = 0; i < 8; i++)
        hspan(&c, x0 + w * i / 8, x0 + w * (i + 1) / 8, bars[i][0], bars[i][1], bars[i][2]);
  }

  /* tone ramps: K, C, M, Y from white to full */
  {
    int top = sc(&c, 1950), h = sc(&c, 180);

    for (k = 0; k < 4; k++)
    {
      int t = top + k * (h + sc(&c, 30));

      if (y >= t && y < t + h)
      {
        int x;

        for (x = x0; x < x1; x++)
        {
          int f = (x - x0) * 255 / (w > 1 ? w - 1 : 1);   /* 0..255 coverage */
          uint8_t r = (uint8_t)(255 - f * (255 - ramp_end[k][0]) / 255),
                  g = (uint8_t)(255 - f * (255 - ramp_end[k][1]) / 255),
                  b = (uint8_t)(255 - f * (255 - ramp_end[k][2]) / 255);

          hspan(&c, x, x + 1, r, g, b);
        }
      }
    }
  }

  /* 2-bit level patches: 0, 1/3, 2/3, 3/3 coverage for K, C, M, Y */
  {
    int top = sc(&c, 2900), h = sc(&c, 200);

    for (k = 0; k < 4; k++)
    {
      int t = top + k * (h + sc(&c, 30));

      if (y >= t && y < t + h)
        for (i = 0; i < 4; i++)
        {
          int f = i * 255 / 3;
          uint8_t r = (uint8_t)(255 - f * (255 - ramp_end[k][0]) / 255),
                  g = (uint8_t)(255 - f * (255 - ramp_end[k][1]) / 255),
                  b = (uint8_t)(255 - f * (255 - ramp_end[k][2]) / 255);
          int px0 = x0 + w * i / 4 + sc(&c, 20), px1 = x0 + w * (i + 1) / 4 - sc(&c, 20);

          hspan(&c, px0, px1, r, g, b);
        }
    }
  }
}
