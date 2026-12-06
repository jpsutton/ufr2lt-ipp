/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Job context implementation.
 */
#include "job.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct ufr_job
{
  ufr_jobparams_t p;
  cbuf_t *pages;
  unsigned npages, cap;
  size_t bytes, max_page;

  /* current page */
  ufr_page_t pg;
  ufr_ht_t *ht;
  int in_page, y, src_w, src_h;
  ufr_pixfmt_t fmt;
};

void
ufr_jobparams_defaults(ufr_jobparams_t *p)
{
  memset(p, 0, sizeof(*p));
  p->paper = ufr_paper_by_ppd("Letter");
  p->media_type = CPCA_MEDIA_AUTO;
  ufr_ht_params_defaults(&p->ht);
  p->copies = 1;
  p->collate = 1;
  snprintf(p->user, sizeof(p->user), "anonymous");
  snprintf(p->host, sizeof(p->host), "localhost");
}

ufr_job_t *
ufr_job_new(const ufr_jobparams_t *p)
{
  ufr_job_t *job;

  if (!p || !p->paper)
    return NULL;
  job = calloc(1, sizeof(*job));
  if (!job)
    return NULL;
  job->p = *p;
  if (job->p.copies < 1)
    job->p.copies = 1;
  if (job->p.copies > 999)
    job->p.copies = 999;
  return job;
}

void
ufr_job_free(ufr_job_t *job)
{
  unsigned i;

  if (!job)
    return;
  if (job->in_page)
  {
    ufr_ht_free(job->ht);
    ufr_page_free(&job->pg);
  }
  for (i = 0; i < job->npages; i++)
    cbuf_free(&job->pages[i]);
  free(job->pages);
  free(job);
}

int
ufr_job_begin_page(ufr_job_t *job, int src_w, int src_h, ufr_pixfmt_t fmt)
{
  if (job->in_page)
    return -1;
  if (ufr_page_init(&job->pg, job->p.paper, job->p.mono))
    return -1;
  job->ht = ufr_ht_new(&job->pg, &job->p.ht);
  if (!job->ht)
  {
    ufr_page_free(&job->pg);
    return -1;
  }
  job->in_page = 1;
  job->y = 0;
  job->src_w = src_w;
  job->src_h = src_h;
  job->fmt = fmt;
  return 0;
}

int
ufr_job_row(ufr_job_t *job, const uint8_t *line)
{
  if (!job->in_page)
    return -1;
  if (job->y < job->p.paper->h)
    ufr_ht_row(job->ht, job->y, line, job->src_w, job->fmt);
  job->y++;
  return 0;
}

int
ufr_job_end_page(ufr_job_t *job)
{
  cbuf_t *slot;
  int rc;

  if (!job->in_page)
    return -1;

  if (job->npages == job->cap)
  {
    unsigned ncap = job->cap ? job->cap * 2 : 8;
    cbuf_t *np = realloc(job->pages, ncap * sizeof(cbuf_t));

    if (!np)
      return -1;
    job->pages = np;
    job->cap = ncap;
  }
  slot = &job->pages[job->npages];
  cbuf_init(slot);
  rc = ufr_emit_page(slot, &job->pg, job->p.reg.valid ? &job->p.reg : NULL, 0);

  ufr_ht_free(job->ht);
  job->ht = NULL;
  ufr_page_free(&job->pg);
  job->in_page = 0;

  if (rc)
  {
    cbuf_free(slot);
    return -1;
  }
  job->npages++;
  job->bytes += slot->len;
  if (slot->len > job->max_page)
    job->max_page = slot->len;
  return 0;
}

unsigned
ufr_job_pages(const ufr_job_t *job)
{
  return job->npages;
}

size_t
ufr_job_bytes(const ufr_job_t *job)
{
  return job->bytes;
}

size_t
ufr_job_max_page(const ufr_job_t *job)
{
  return job->max_page;
}

int
ufr_job_write(const ufr_job_t *job, time_t when, ufr_sink_t sink, void *ctx)
{
  cbuf_t start, end, out;
  cpca_seg_t *segs;
  size_t nsegs = 0;
  unsigned i, c;
  cpca_job_t cj;
  int rc;

  if (job->npages == 0)
    return -1;

  segs = malloc(((size_t)job->npages * job->p.copies + 2) * sizeof(*segs));
  if (!segs)
    return -1;

  cbuf_init(&start);
  cbuf_init(&end);
  ufr_emit_job_start(&start, job->p.paper);
  ufr_emit_job_end(&end);

  segs[nsegs].p = start.data;
  segs[nsegs++].n = start.len;
  if (job->p.collate)
  {
    for (c = 0; c < (unsigned)job->p.copies; c++)
      for (i = 0; i < job->npages; i++)
      {
        segs[nsegs].p = job->pages[i].data;
        segs[nsegs++].n = job->pages[i].len;
      }
  }
  else
  {
    for (i = 0; i < job->npages; i++)
      for (c = 0; c < (unsigned)job->p.copies; c++)
      {
        segs[nsegs].p = job->pages[i].data;
        segs[nsegs++].n = job->pages[i].len;
      }
  }
  segs[nsegs].p = end.data;
  segs[nsegs++].n = end.len;

  memset(&cj, 0, sizeof(cj));
  cj.title = job->p.title;
  cj.user = job->p.user;
  cj.host = job->p.host;
  cpca_timestamp(when, &cj.ts0, &cj.ts1);
  cj.mono = job->p.mono;
  cj.media_type = job->p.media_type;
  cj.paper = job->p.paper;
  cj.npages = job->npages * (unsigned)job->p.copies;
  cj.settings = job->p.settings;

  cbuf_init(&out);
  out.flush_cb = sink;
  out.flush_ctx = ctx;
  cpca_build_job_segs(&out, &cj, segs, nsegs);
  cbuf_flush(&out);
  rc = out.oom ? -1 : 0;

  cbuf_free(&out);
  cbuf_free(&start);
  cbuf_free(&end);
  free(segs);
  return rc;
}
