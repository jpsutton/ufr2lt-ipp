/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Page byte-code generator, written from spec/11-page-data-bytecode.md.
 */
#include "bytecode.h"
#include "slim.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Growable buffer                                                     */
/* ------------------------------------------------------------------ */

void
cbuf_init(cbuf_t *b)
{
  memset(b, 0, sizeof(*b));
}

void
cbuf_free(cbuf_t *b)
{
  free(b->data);
  memset(b, 0, sizeof(*b));
}

void
cbuf_put(cbuf_t *b, const void *p, size_t n)
{
  if (b->oom)
    return;
  if (b->len + n > b->cap)
  {
    size_t ncap = b->cap ? b->cap : 4096;
    uint8_t *nd;

    while (ncap < b->len + n)
      ncap *= 2;
    nd = realloc(b->data, ncap);
    if (!nd)
    {
      b->oom = 1;
      return;
    }
    b->data = nd;
    b->cap = ncap;
  }
  if (n)
    memcpy(b->data + b->len, p, n);
  b->len += n;
}

void
cbuf_flush(cbuf_t *b)
{
  if (!b->flush_cb || b->oom)
    return;
  if (b->len && b->flush_cb(b->flush_ctx, b->data, b->len) != 0)
    b->oom = 1;
  b->len = 0;
}

void
cbuf_u8(cbuf_t *b, unsigned v)
{
  uint8_t c = (uint8_t)v;
  cbuf_put(b, &c, 1);
}

void
cbuf_u16(cbuf_t *b, unsigned v)
{
  uint8_t c[2] = { (uint8_t)(v >> 8), (uint8_t)v };
  cbuf_put(b, c, 2);
}

void
cbuf_u32(cbuf_t *b, uint32_t v)
{
  uint8_t c[4] = { (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8),
                   (uint8_t)v };
  cbuf_put(b, c, 4);
}

/* ------------------------------------------------------------------ */
/* Paper table                                                         */
/* ------------------------------------------------------------------ */

#define M 118
#define ME 236

const ufr_paper_t ufr_papers[] =
{
  /* pwg                       ppd          pp  ss    pt_w   pt_h    W     H   S    L   margin */
  { "na_letter_8.5x11in",      "Letter",    100, 0x0d, 612.0, 792.0, 5100, 6600, 80, 1552, M },
  { "na_legal_8.5x14in",       "Legal",     102, 0x0c, 612.0, 1008.0, 5100, 8400, 80, 1552, M },
  { "na_statement_5.5x8.5in",  "Statement", 107, 0x3c, 396.0, 612.0, 3300, 5100, 52, 1104, M },
  { "na_executive_7.25x10.5in","Executive", 101, 0x0a, 522.0, 756.0, 4350, 6300, 68, 1364, M },
  { "iso_a4_210x297mm",        "A4",          0, 0x02, 595.3, 841.9, 4961, 7016, 78, 1520, M },
  { "iso_a5_148x210mm",        "A5",          2, 0x03, 419.5, 595.3, 3496, 4961, 55, 1152, M },
  { "jis_b5_182x257mm",        "B5",         11, 0x07, 515.9, 728.5, 4299, 6071, 68, 1352, M },
  { "na_monarch_3.875x7.5in",  "EnvMonarch", 36, 0x17, 279.0, 540.0, 2325, 4500, 37, 860, ME },
  { "na_number-10_4.125x9.5in","Env10",      35, 0x16, 297.0, 684.0, 2475, 5700, 39, 896, ME },
  { "iso_dl_110x220mm",        "EnvDL",      39, 0x18, 311.8, 623.6, 2598, 5197, 41, 928, ME },
  { "iso_c5_162x229mm",        "EnvC5",      37, 0x15, 459.2, 649.1, 3827, 5409, 60, 1236, ME },
  { "na_index-3x5_3x5in",      "Index3x5",  115, 0x40, 216.0, 360.0, 1800, 3000, 29, 728, M },
  { "na_foolscap_8.5x13in",    "Foolscap",  112, 0x3d, 612.0, 936.0, 5100, 7800, 80, 1552, M },
  { "om_16k_195x270mm",        "16K",       120, 0xd4, 552.7, 765.4, 4606, 6378, 72, 1428, M },
};

const int ufr_npapers = (int)(sizeof(ufr_papers) / sizeof(ufr_papers[0]));

const ufr_paper_t *
ufr_paper_by_ppd(const char *name)
{
  int i;

  for (i = 0; name && i < ufr_npapers; i++)
    if (!strcmp(ufr_papers[i].ppd, name))
      return &ufr_papers[i];
  return NULL;
}

const ufr_paper_t *
ufr_paper_by_pwg(const char *name)
{
  int i;

  for (i = 0; name && i < ufr_npapers; i++)
    if (!strcmp(ufr_papers[i].pwg, name))
      return &ufr_papers[i];
  return NULL;
}

const ufr_paper_t *
ufr_paper_by_points(double w, double h, double tol)
{
  const ufr_paper_t *best = NULL;
  double bestd = 1e9;
  int i;

  for (i = 0; i < ufr_npapers; i++)
  {
    double dw = fabs(ufr_papers[i].pt_w - w), dh = fabs(ufr_papers[i].pt_h - h);
    double d = dw > dh ? dw : dh;

    if (d <= tol && d < bestd)
    {
      best = &ufr_papers[i];
      bestd = d;
    }
  }
  return best;
}

/* ------------------------------------------------------------------ */
/* Registration (spec 11 section 8.1)                                  */
/* ------------------------------------------------------------------ */

static double
um_to_dots(double g)
{
  return 600.0 * g / 25.4 / 1000.0;
}

static int
round_away(double v)
{
  return v >= 0 ? (int)(v + 0.5) : (int)(v - 0.5);
}

int
ufr_reg_plane(const ufr_paper_t *paper, const int gap[3], int8_t *seg_off,
                ufr_reglist_t *list)
{
  int Wp = paper->w, S = paper->segs;
  double X = 600.0 * 105 / 25.4;
  double yL = um_to_dots(gap[0]), yC = um_to_dots(gap[1]), yR = um_to_dots(gap[2]);
  double a = ((yR + yL) / 2 - yC) / (X * X);
  double b = (yR - yL) / (X + X);
  double c = yC;
  int x0 = -Wp / 2;
  double val[128];
  int off[128], code[128];
  int i;

  for (i = 0; i < S; i++)
  {
    double x = (double)(x0 + 64 * i);
    int o;

    val[i] = a * x * x + b * x + c;
    o = round_away(val[i]);
    if (o < -128) o = -128;
    if (o > 127) o = 127;
    off[i] = o;
  }

  if (a == 0)
  {
    int cd = (b == 0) ? 1 : (b < 0 ? 4 : 2);

    for (i = 0; i < S; i++)
      code[i] = cd;
  }
  else
  {
    double xv = b / (-2 * a);

    if (xv < x0 || xv > x0 + Wp)
    {
      int cd = b < 0 ? 4 : 2;

      for (i = 0; i < S; i++)
        code[i] = cd;
    }
    else
    {
      int t = 0, v;

      for (i = 1; i < S; i++)
        if (a > 0 ? val[i] < val[t] : val[i] > val[t])
          t = i;
      for (i = 0; i < S; i++)
      {
        if (a > 0)
          code[i] = i < t ? 4 : 2;
        else
          code[i] = i < t ? 2 : 4;
      }
      v = off[t];
      for (i = 0; i < S; i++)
        if (off[i] == v)
          off[i] += a > 0 ? 1 : -1;
    }
  }

  for (i = 0; i < S; i++)
  {
    int o = -off[i];

    if (o + 24 < 0)
      o = -24;
    if (o + 24 > 47)
      o = 23;
    seg_off[i] = (int8_t)o;
    off[i] = o;
  }

  list->n = 0;
  for (i = 0; i < S;)
  {
    int j = i;

    while (j < S && off[j] == off[i] && code[j] == code[i])
      j++;
    if (list->n >= UFR_MAX_REG_ENTRIES)
      return -1;
    list->count[list->n] = (uint16_t)(j - i);
    list->off[list->n] = (int8_t)off[i];
    list->code[list->n] = (uint8_t)code[i];
    list->n++;
    i = j;
  }
  return S;
}

/* ------------------------------------------------------------------ */
/* Page                                                                */
/* ------------------------------------------------------------------ */

int
ufr_page_init(ufr_page_t *pg, const ufr_paper_t *paper, int mono)
{
  int p, nplanes = mono ? 1 : 4;

  memset(pg, 0, sizeof(*pg));
  pg->paper = paper;
  pg->mono = mono;
  pg->ib = (paper->w + 3) / 4;
  for (p = 0; p < nplanes; p++)
  {
    pg->img[p] = calloc((size_t)paper->h, (size_t)pg->ib);
    if (!pg->img[p])
    {
      ufr_page_free(pg);
      return -1;
    }
  }
  return 0;
}

void
ufr_page_free(ufr_page_t *pg)
{
  int p;

  for (p = 0; p < 4; p++)
  {
    free(pg->img[p]);
    pg->img[p] = NULL;
  }
}

void
ufr_flag_map(int ib, uint8_t flag[256])
{
  static const uint8_t order[8] = { 0x40, 0x80, 0x10, 0x20, 0x04, 0x08, 0x01, 0x02 };
  int k;

  memset(flag, 0, 256);
  for (k = 0; k < ib && k / 8 < 256; k++)
    flag[k / 8] |= order[k % 8];
}

uint8_t
ufr_flag_parity(const uint8_t *flag)
{
  int a = 0, b = 0, i;
  uint8_t p = 0;

  for (i = 0; i < 256; i++)
  {
    a += __builtin_popcount(flag[i] & 0xAA);
    b += __builtin_popcount(flag[i] & 0x55);
  }
  if ((a & 1) == 0)
    p |= 0x80;
  if ((b & 1) == 0)
    p |= 0x40;
  return p;
}

typedef struct
{
  const ufr_page_t *pg;
  int W, H, L, S, IB;
  uint8_t flag[256];
  uint8_t parity;
  int8_t off[4][128];
  ufr_reglist_t list[4];
} gen_t;

/* Build n plane rows starting at plane row `pos` into buf (n * L bytes). */
static void
build_rows(const gen_t *g, int plane, int pos, int n, uint8_t *buf)
{
  int r, j, i;
  size_t L = (size_t)g->L;

  memset(buf, 0, (size_t)n * L);
  if (g->pg->mono && plane > 0)
    return;

  for (r = 0; r < n; r++)
  {
    int row = pos + r;
    uint8_t *out = buf + (size_t)r * L;
    const int8_t *off = g->off[plane];
    int q;

    /* flag map, columns 8..263 */
    for (j = 0; j < 256; j++)
    {
      int seg = j / 2;

      if (seg > g->S - 1)
        seg = g->S - 1;
      q = row - off[seg];
      if (q >= 23 && q <= 24 + g->H)
        out[8 + j] = g->flag[j];
    }

    /* parity, column 264 */
    q = row - off[g->S - 1];
    out[264] = (q >= 24 && q < 24 + g->H) ? g->parity : 0xC0;

    /* image bytes, columns 276.. */
    for (i = 0; i < g->S; i++)
    {
      int cnt = g->IB - 16 * i;

      if (cnt <= 0)
        break;
      if (cnt > 16)
        cnt = 16;
      q = row - off[i];
      if (q >= 24 && q < 24 + g->H)
        memcpy(out + 276 + 16 * i,
               g->pg->img[plane] + (size_t)(q - 24) * g->IB + 16 * i, (size_t)cnt);
    }
  }
}

static const uint8_t comp_param[4][8] =
{
  { 0x0d, 0x04, 0x02, 0x01, 0xfc, 0x00, 0x50, 0x00 },
  { 0x03, 0x0c, 0x03, 0x03, 0x00, 0xfd, 0x50, 0x00 },
  { 0x0a, 0x05, 0x02, 0x02, 0x01, 0xfc, 0x50, 0x00 },
  { 0x05, 0x0a, 0x02, 0x02, 0xff, 0xfa, 0x50, 0x00 }
};

void
ufr_emit_job_start(cbuf_t *out, const ufr_paper_t *paper)
{
  static const uint8_t bj[] =
    { 0x01, 0xc1, 0x85, 0x10, 0x00, 0x10, 0x04, 0xc2, 0x00, 0xd8, 0x84, 0x02,
      0x58, 0xdd, 0x80, 0xc8, 0xf0, 0x84, 0x08, 0x00 };

  cbuf_put(out, bj, sizeof(bj));
  /* BeginMedia */
  cbuf_u8(out, 0x02);
  cbuf_u8(out, 0xc3);
  cbuf_u8(out, (unsigned)paper->pp);
  cbuf_u8(out, 0xc5);
  cbuf_u8(out, 0x00);
  cbuf_u8(out, 0xc6);
  cbuf_u8(out, 0x00);
  /* SetPaperSource */
  cbuf_u8(out, 0x51);
  cbuf_u8(out, 0xf2);
  cbuf_u8(out, 0x00);
}

void
ufr_emit_job_end(cbuf_t *out)
{
  cbuf_u8(out, 0x12);   /* EndMedia */
  cbuf_u8(out, 0x11);   /* EndJob */
}

static void
emit_transfer(cbuf_t *out, const gen_t *g, int plane, int y, int nrows,
              const uint8_t *data, size_t dlen, int last)
{
  cbuf_t blk;
  size_t S;

  cbuf_init(&blk);
  cbuf_put(&blk, comp_param[plane], 8);
  cbuf_u8(&blk, last ? 0x00 : 0x01);
  /* little-endian length: compressed length + 4 */
  {
    uint32_t v = (uint32_t)(dlen + 4);
    uint8_t le[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16),
                      (uint8_t)(v >> 24) };
    cbuf_put(&blk, le, 4);
  }
  cbuf_put(&blk, data, dlen);
  if (last)
  {
    static const uint8_t tail[4] = { 0xBD, 0x3C, 0xBC, 0xBC };
    cbuf_put(&blk, tail, 4);
  }
  cbuf_u8(&blk, 0x80);
  S = blk.len;

  cbuf_u8(out, 0x62);
  cbuf_u8(out, 0xe3);
  cbuf_u8(out, 0x85);
  cbuf_u16(out, (unsigned)g->W);
  cbuf_u16(out, (unsigned)nrows);
  cbuf_u8(out, 0xe8);
  cbuf_u8(out, 0xa5);
  cbuf_u16(out, 0);
  cbuf_u16(out, (unsigned)y);
  cbuf_u8(out, 0xe1);
  cbuf_u8(out, 0x03);
  cbuf_u8(out, 0xd7);
  if (S > 65535)
  {
    cbuf_u8(out, 0x88);
    cbuf_u32(out, (uint32_t)S);
  }
  else
  {
    cbuf_u8(out, 0x84);
    cbuf_u16(out, (unsigned)S);
  }
  cbuf_u8(out, 0xe5);
  cbuf_u8(out, (unsigned)plane);
  cbuf_u8(out, 0xe4);
  cbuf_u8(out, last ? 1 : 0);
  if (S > 65535)
  {
    cbuf_u8(out, 0x9e);
    cbuf_u32(out, (uint32_t)S);
  }
  else
  {
    cbuf_u8(out, 0x9d);
    cbuf_u16(out, (unsigned)S);
  }
  cbuf_put(out, blk.data, blk.len);
  cbuf_free(&blk);
}

/* Encode one strip (plane rows [start, end)). */
static int
emit_strip(cbuf_t *out, const gen_t *g, int plane, int start, int end,
           size_t capacity, uint8_t *rows, uint8_t *enc, int is_last_strip)
{
  int pos = start;

  while (pos < end)
  {
    int n = end - pos > 64 ? 64 : end - pos, k = 0;
    size_t dlen;

    build_rows(g, plane, pos, n, rows);
    dlen = slim_encode(rows, g->L, n, comp_param[plane], capacity, enc, &k);
    if (k < 1)
      return -1;
    emit_transfer(out, g, plane, pos, k, enc, dlen,
                  is_last_strip && pos + k == end);
    pos += k;
  }
  return 0;
}

int
ufr_emit_page(cbuf_t *out, const ufr_page_t *pg, const ufr_reg_t *reg,
                size_t capacity)
{
  const ufr_paper_t *paper = pg->paper;
  gen_t *g = calloc(1, sizeof(*g));
  uint8_t *rows = NULL, *enc = NULL;
  int p, i, gr, rc = -1;
  int use_reg = reg && reg->valid;
  int R;

  if (!g)
    return -1;
  g->pg = pg;
  g->W = paper->w;
  g->H = paper->h;
  g->L = paper->l;
  g->S = paper->segs;
  g->IB = pg->ib;
  R = g->H + 48;
  if (!capacity)
    capacity = (size_t)g->L * 96;

  ufr_flag_map(g->IB, g->flag);
  g->parity = ufr_flag_parity(g->flag);

  if (use_reg)
  {
    for (p = 0; p < 4; p++)
      if (ufr_reg_plane(paper, reg->gap[p], g->off[p], &g->list[p]) < 0)
      {
        use_reg = 0;
        break;
      }
  }
  if (!use_reg)
  {
    for (p = 0; p < 4; p++)
    {
      memset(g->off[p], 0, sizeof(g->off[p]));
      g->list[p].n = 1;
      g->list[p].count[0] = (uint16_t)g->S;
      g->list[p].off[0] = 0;
      g->list[p].code[0] = 1;
    }
  }

  rows = malloc((size_t)64 * g->L);
  enc = malloc(capacity + SLIM_OUT_SLACK);
  if (!rows || !enc)
    goto done;

  /* BeginPage */
  cbuf_u8(out, 0x03);
  cbuf_u8(out, 0xe7);
  cbuf_u8(out, 0x85);
  cbuf_u16(out, (unsigned)g->W);
  cbuf_u16(out, (unsigned)g->H);
  cbuf_u8(out, 0xde);
  cbuf_u8(out, 0x80);
  cbuf_u8(out, 0x00);
  cbuf_u8(out, 0xc8);
  cbuf_u8(out, 0x00);
  cbuf_u8(out, 0xca);
  cbuf_u8(out, 0xa5);
  cbuf_u16(out, 0);
  cbuf_u16(out, 0);
  cbuf_u8(out, 0xcb);
  cbuf_u8(out, pg->mono ? 0 : 1);

  /* PrepareHalftone */
  cbuf_u8(out, 0x61);
  cbuf_u8(out, 0xe6);
  cbuf_u8(out, 0x80);
  cbuf_u8(out, 0x02);
  cbuf_u8(out, 0xe5);
  cbuf_u8(out, 0x0f);
  cbuf_u8(out, 0x88);
  cbuf_u8(out, 0x07);
  cbuf_u32(out, 0x30);
  cbuf_u32(out, 0x18);
  cbuf_u32(out, 0x00);
  cbuf_u32(out, 0x40);
  cbuf_u32(out, 0x114);
  cbuf_u32(out, 0x400);
  cbuf_u32(out, 0x20);
  for (p = 0; p < 4; p++)
  {
    const ufr_reglist_t *l = &g->list[p];

    cbuf_u8(out, 0x88);
    cbuf_u8(out, 0x01);
    cbuf_u32(out, (uint32_t)l->n);
    cbuf_u8(out, 0x9c);
    cbuf_u8(out, (unsigned)(l->n * 4));
    for (i = 0; i < l->n; i++)
    {
      cbuf_u8(out, l->count[i]);
      cbuf_u8(out, (uint8_t)l->off[i]);
      cbuf_u8(out, 0x00);
      cbuf_u8(out, l->code[i]);
    }
  }

  /* Main area, groups of 256 rows */
  for (gr = 0; gr < g->H; gr += 256)
  {
    int end = gr + 256 < g->H ? gr + 256 : g->H;

    for (p = 0; p < 4; p++)
      if (emit_strip(out, g, p, gr, end, capacity, rows, enc, 0) < 0)
        goto done;
  }
  /* Tail */
  for (p = 0; p < 4; p++)
    if (emit_strip(out, g, p, g->H, R, capacity, rows, enc, p == 3) < 0)
      goto done;

  cbuf_u8(out, 0x13);   /* EndPage */
  rc = out->oom ? -1 : 0;

done:
  free(rows);
  free(enc);
  free(g);
  return rc;
}
