/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Native stream parser / verifier (spec 04 envelope, 11 byte-code, 12 SLIM).
 * Used by tests and the ufr2lt-inspect tool; independent of the encoder paths.
 */
#ifndef UFR_STREAMCHECK_H
#define UFR_STREAMCHECK_H

#include <stddef.h>
#include <stdint.h>

typedef struct
{
  char err[256];            /* first error, empty if the stream is well formed */
  unsigned nmsgs;           /* CPCA messages */
  unsigned nsend;           /* Send records */
  unsigned pages;           /* BeginPage..EndPage pairs */
  unsigned transfers;       /* TransferHalftone operators */
  unsigned declared_pages;  /* from the 0113 trailer records */
  char title[64], user[64], host[32];
  uint32_t ts0, ts1;
  int mono;                 /* envelope color mode (record 0838) */
  int media_type;           /* record 07ed byte 2 */
  int media_size;           /* record 07ed byte 5 */
  int paper_code;           /* BeginMedia c3 */
  int W, H;                 /* BeginPage size (last page) */
  size_t content_bytes;     /* Send content length */
  size_t max_block;         /* largest TransferHalftone block */
  int reg_nonzero;          /* any plane with a registration list != {S,0,0,1} */
  unsigned settings_seen;   /* number of 0x1d records */
} stream_info_t;

/* Called for every page with its de-registered image planes (K,Y,M,C):
 * H rows of ceil(W/4) bytes, 2 bits per pixel. */
typedef void (*stream_page_cb)(void *ctx, unsigned page, int W, int H, int mono,
                               const uint8_t *const img[4]);

/* Returns 0 if the stream is well formed (info->err empty), else -1. */
int ufr_stream_parse(const uint8_t *buf, size_t len, stream_info_t *info,
                       stream_page_cb cb, void *ctx);

#endif
