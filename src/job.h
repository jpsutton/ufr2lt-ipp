/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Job context: collects the pages of one IPP job and writes the native
 * UFR II LT stream (spec 04 + 11 + 12).  No dependency on CUPS or PAPPL.
 */
#ifndef UFR_JOB_H
#define UFR_JOB_H

#include "bytecode.h"
#include "cpca.h"
#include "halftone.h"

#include <time.h>

typedef struct
{
  const ufr_paper_t *paper;
  int mono;                  /* 1 = monochrome job */
  int media_type;            /* CPCA media type code, default CPCA_MEDIA_AUTO */
  ufr_ht_params_t ht;      /* halftone, tone curves, levels, quality, toner save */
  int copies;                /* 1..999 */
  int collate;               /* 1 = page 1..n repeated; 0 = each page repeated */
  char title[256];
  char user[256];
  char host[64];             /* name of the machine building the job */
  ufr_reg_t reg;           /* registration values, reg.valid = 0 for none */
  unsigned settings;         /* CPCA_SET_* */
} ufr_jobparams_t;

typedef struct ufr_job ufr_job_t;

typedef int (*ufr_sink_t)(void *ctx, const void *data, size_t len);

void ufr_jobparams_defaults(ufr_jobparams_t *p);

ufr_job_t *ufr_job_new(const ufr_jobparams_t *p);
void ufr_job_free(ufr_job_t *job);

/* Start a page whose source raster is src_w x src_h pixels (600 dpi, placed
 * at the sheet's top-left corner).  Returns 0 or -1. */
int ufr_job_begin_page(ufr_job_t *job, int src_w, int src_h, ufr_pixfmt_t fmt);
/* Next source row (rows are consumed in order). */
int ufr_job_row(ufr_job_t *job, const uint8_t *line);
/* Finish the page and encode it. */
int ufr_job_end_page(ufr_job_t *job);

unsigned ufr_job_pages(const ufr_job_t *job);        /* pages added so far */
size_t ufr_job_bytes(const ufr_job_t *job);          /* byte-code bytes so far */
/* Largest single page of byte-code so far (for the 8 MB warning of G13). */
size_t ufr_job_max_page(const ufr_job_t *job);

/* Stream the complete native job (all copies) to the sink.  `when` is the
 * job build time for the envelope timestamp.  Returns 0 or -1. */
int ufr_job_write(const ufr_job_t *job, time_t when, ufr_sink_t sink, void *ctx);

#endif
