/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Page byte-code generator (spec/11-page-data-bytecode.md).
 * Clean-room implementation written from the spec text only.
 */
#ifndef UFR_BYTECODE_H
#define UFR_BYTECODE_H

#include <stddef.h>
#include <stdint.h>

/* ---- growable byte buffer ---------------------------------------- */

typedef struct cbuf_s
{
  uint8_t *data;
  size_t len, cap;
  int oom;                /* set on allocation or flush failure */
  /* optional sink: cbuf_flush() hands the buffered bytes to it and resets */
  int (*flush_cb)(void *ctx, const void *p, size_t n);
  void *flush_ctx;
} cbuf_t;

void cbuf_init(cbuf_t *b);
void cbuf_free(cbuf_t *b);
void cbuf_put(cbuf_t *b, const void *p, size_t n);
void cbuf_flush(cbuf_t *b);
void cbuf_u8(cbuf_t *b, unsigned v);
void cbuf_u16(cbuf_t *b, unsigned v);
void cbuf_u32(cbuf_t *b, uint32_t v);

/* ---- paper table (spec 11 section 3.1, spec 04 media codes) ------- */

typedef struct
{
  const char *pwg;        /* PWG media keyword */
  const char *ppd;        /* PPD PageSize name */
  int pp;                 /* byte-code paper code (BeginMedia c3) */
  int ss;                 /* CPCA media size code */
  double pt_w, pt_h;      /* size in points */
  int w, h;               /* raster size in pixels at 600 dpi */
  int segs;               /* S = ceil(W/64) */
  int l;                  /* plane row length in bytes */
  int margin;             /* unprintable border in pixels */
} ufr_paper_t;

extern const ufr_paper_t ufr_papers[];
extern const int ufr_npapers;

const ufr_paper_t *ufr_paper_by_ppd(const char *name);
const ufr_paper_t *ufr_paper_by_pwg(const char *name);
/* Closest size by point dimensions (within tolerance pts); NULL if none. */
const ufr_paper_t *ufr_paper_by_points(double w, double h, double tol);

/* ---- registration (spec 11 section 8) ----------------------------- */

typedef struct
{
  int valid;
  /* micrometres, planes in K, Y, M, C order; left, centre, right */
  int gap[4][3];
} ufr_reg_t;

#define UFR_MAX_REG_ENTRIES 63

typedef struct
{
  int n;
  int8_t off[UFR_MAX_REG_ENTRIES + 1];
  uint8_t code[UFR_MAX_REG_ENTRIES + 1];
  uint16_t count[UFR_MAX_REG_ENTRIES + 1];
} ufr_reglist_t;

/* Per-segment offsets and run-length list for one plane.  Returns the
 * number of segments written into seg_off (== paper->segs).  Returns -1 if
 * the list would need more than 63 entries. */
int ufr_reg_plane(const ufr_paper_t *paper, const int gap[3],
                    int8_t *seg_off, ufr_reglist_t *list);

/* ---- page ---------------------------------------------------------- */

typedef struct
{
  const ufr_paper_t *paper;
  int mono;               /* 1: only plane 0 has data */
  int ib;                 /* image bytes per row: ceil(W / 4) */
  uint8_t *img[4];        /* planes K, Y, M, C: H rows of ib bytes, 2 bpp */
} ufr_page_t;

/* Allocate zeroed image planes (planes 1..3 are NULL for mono pages). */
int ufr_page_init(ufr_page_t *pg, const ufr_paper_t *paper, int mono);
void ufr_page_free(ufr_page_t *pg);

/* Parity byte for a flag map (spec 11 section 4). */
uint8_t ufr_flag_parity(const uint8_t *flag);
void ufr_flag_map(int ib, uint8_t flag[256]);

/* BeginJob + BeginMedia + SetPaperSource. */
void ufr_emit_job_start(cbuf_t *out, const ufr_paper_t *paper);
/* One page: BeginPage .. EndPage.  `reg` may be NULL (no correction).
 * `capacity` of 0 selects the default floor(L*64*1.5).  Returns 0 or -1. */
int ufr_emit_page(cbuf_t *out, const ufr_page_t *pg,
                    const ufr_reg_t *reg, size_t capacity);
/* EndMedia + EndJob. */
void ufr_emit_job_end(cbuf_t *out);

#endif
