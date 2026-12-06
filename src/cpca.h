/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * CPCA print-job envelope (spec/04-ufr2lt-wire-format.md).
 * Clean-room implementation written from the spec text only.
 */
#ifndef UFR_CPCA_H
#define UFR_CPCA_H

#include "bytecode.h"

#include <time.h>

#define CPCA_MEDIA_AUTO 0xfe

/* optional device settings (0x1d records, spec 04) */
#define CPCA_SET_BARCODE_MODE1   0x01   /* DEVELOPING-BIAS-K=MODE1 */
#define CPCA_SET_NO_SIZE_CHECK   0x02   /* CHKPAPERSIZE=OFF */

typedef struct
{
  const char *title;        /* UTF-8, may be NULL/empty */
  const char *user;         /* UTF-8, may be NULL/empty */
  const char *host;         /* ASCII host name of the machine building the job */
  uint32_t ts0, ts1;        /* timestamp words, see cpca_timestamp() */
  int mono;                 /* 1 = monochrome job */
  int media_type;           /* media type code (spec 04 "Media codes") */
  const ufr_paper_t *paper;
  unsigned npages;          /* pages in the Send content (pages x copies) */
  unsigned settings;        /* CPCA_SET_* flags */
} cpca_job_t;

/* Encode a UTC time into the two timestamp words of TLV 0x0009. */
void cpca_timestamp(time_t t, uint32_t *w0, uint32_t *w1);

/* Largest prefix (<= max bytes) of s that ends on a UTF-8 boundary. */
size_t cpca_utf8_cut(const char *s, size_t max);

/* A piece of the Send content (page byte-code); pieces may repeat. */
typedef struct
{
  const uint8_t *p;
  size_t n;
} cpca_seg_t;

/*
 * Same as cpca_build_job() but the content is the concatenation of `nsegs`
 * segments (a segment may appear several times, e.g. for copies).  If
 * out->flush_cb is set the output is streamed through it record by record.
 */
void cpca_build_job_segs(cbuf_t *out, const cpca_job_t *job, const cpca_seg_t *segs,
                         size_t nsegs);

/*
 * Append a complete native job: envelope records around `content`, the page
 * byte-code stream (job start .. job end), split into Send records.
 */
void cpca_build_job(cbuf_t *out, const cpca_job_t *job, const uint8_t *content,
                    size_t content_len);

#endif
