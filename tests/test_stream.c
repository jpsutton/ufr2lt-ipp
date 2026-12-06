/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Stream conformance and end-to-end tests (spec 08 C1-C3, C7, C8, C8c). */
#include "../src/job.h"
#include "../src/streamcheck.h"
#include "testgen.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(c, ...) do { if (!(c)) { failures++; printf("FAIL: "); \
  printf(__VA_ARGS__); printf("\n"); } } while (0)

static int
sink_buf(void *ctx, const void *p, size_t n)
{
  cbuf_put((cbuf_t *)ctx, p, n);
  return 0;
}

typedef struct
{
  const ufr_page_t *expect[4];
  unsigned n, bad;
  int mono_seen, copies, collate;
} cmp_t;

static void
page_cb(void *ctx, unsigned page, int W, int H, int mono, const uint8_t *const img[4])
{
  cmp_t *c = ctx;
  int p;

  c->n++;
  c->mono_seen = mono;
  /* collated: 0 1 0 1 ...; uncollated: 0 0 1 1 ... */
  {
    unsigned idx = c->collate ? page % 2 : page / (unsigned)c->copies;

    page = idx;
  }
  for (p = 0; p < (mono ? 1 : 4); p++)
    if (memcmp(img[p], c->expect[page]->img[p], (size_t)H * c->expect[page]->ib))
    {
      c->bad++;
      printf("  page %u plane %d image differs (W=%d)\n", page, p, W);
    }
  if (mono)
    for (p = 1; p < 4; p++)
    {
      size_t i;
      for (i = 0; i < (size_t)H * c->expect[page]->ib; i++)
        if (img[p][i])
        {
          c->bad++;
          printf("  mono page %u plane %d not empty\n", page, p);
          break;
        }
    }
}

static void
parse_ok(const char *name, const cbuf_t *b, stream_info_t *info, cmp_t *cmp)
{
  int rc = ufr_stream_parse(b->data, b->len, info, cmp ? page_cb : NULL, cmp);

  CHECK(rc == 0, "%s: parse error: %s", name, info->err);
  if (cmp)
    CHECK(cmp->bad == 0, "%s: %u plane mismatches", name, cmp->bad);
  if (rc == 0)
    printf("ok   %s: %u msgs, %u pages, %u transfers\n", name, info->nmsgs, info->pages,
           info->transfers);
}

/* source raster: gradient + colour patches */
static void
make_row(uint8_t *line, int w, int y, int rgb)
{
  int x;

  for (x = 0; x < w; x++)
  {
    uint8_t r = (uint8_t)((x * 255) / w), g = (uint8_t)((y * 255) / 6600),
            b = (uint8_t)(((x / 300 + y / 300) & 1) ? 255 : 40);

    if (rgb)
    {
      line[3 * x] = r;
      line[3 * x + 1] = g;
      line[3 * x + 2] = b;
    }
    else
      line[x] = (uint8_t)((r + g) / 2);
  }
}

static void
e2e(const char *name, const char *size, int mono, ufr_quality_t q, int copies,
    int collate, const ufr_reg_t *reg)
{
  ufr_jobparams_t jp;
  ufr_job_t *job;
  const ufr_paper_t *paper = ufr_paper_by_ppd(size);
  ufr_page_t ref[2];
  ufr_ht_t *ht[2];
  uint8_t *line = malloc((size_t)paper->w * 3);
  cbuf_t out;
  stream_info_t info;
  cmp_t cmp;
  int pg, y;

  ufr_jobparams_defaults(&jp);
  jp.paper = paper;
  jp.mono = mono;
  jp.ht.quality = q;
  jp.ht.mode = UFR_HT_SCREEN;
  jp.copies = copies;
  jp.collate = collate;
  if (reg)
    jp.reg = *reg;
  snprintf(jp.title, sizeof(jp.title), "e2e %s", name);
  snprintf(jp.user, sizeof(jp.user), "tester");
  snprintf(jp.host, sizeof(jp.host), "testhost");

  job = ufr_job_new(&jp);
  memset(&cmp, 0, sizeof(cmp));
  cmp.copies = copies;
  cmp.collate = collate;
  for (pg = 0; pg < 2; pg++)
  {
    ufr_page_init(&ref[pg], paper, mono);
    ht[pg] = ufr_ht_new(&ref[pg], &jp.ht);
    ufr_job_begin_page(job, paper->w, paper->h, mono ? UFR_FMT_GRAY8 : UFR_FMT_RGB8);
    for (y = 0; y < paper->h; y++)
    {
      make_row(line, paper->w, y + pg * 700, !mono);
      ufr_ht_row(ht[pg], y, line, paper->w, mono ? UFR_FMT_GRAY8 : UFR_FMT_RGB8);
      ufr_job_row(job, line);
    }
    ufr_job_end_page(job);
    ufr_ht_free(ht[pg]);
  }
  /* the job quantises identically only if given identical rows; rebuild the
   * second reference with the shifted rows used above (done in the loop) */
  cmp.expect[0] = &ref[0];
  cmp.expect[1] = &ref[1];

  cbuf_init(&out);
  CHECK(ufr_job_write(job, 1796519030, sink_buf, &out) == 0, "%s: write failed", name);
  parse_ok(name, &out, &info, &cmp);

  /* copies */
  CHECK(info.declared_pages == 2u * (unsigned)copies, "%s: declared %u pages, want %u",
        name, info.declared_pages, 2u * (unsigned)copies);
  CHECK(info.pages == 2u * (unsigned)copies, "%s: parsed %u pages", name, info.pages);
  CHECK(info.mono == mono, "%s: envelope mono %d", name, info.mono);
  CHECK(!strcmp(info.title, jp.title), "%s: title '%s'", name, info.title);
  CHECK(!strcmp(info.user, "tester"), "%s: user '%s'", name, info.user);
  CHECK(!strcmp(info.host, "testhost"), "%s: host '%s'", name, info.host);
  CHECK(info.paper_code == paper->pp, "%s: paper code %d", name, info.paper_code);
  CHECK(info.media_size == paper->ss, "%s: media size %02x", name, info.media_size);
  if (reg)
    CHECK(info.reg_nonzero, "%s: expected registration lists", name);

  cbuf_free(&out);
  ufr_page_free(&ref[0]);
  ufr_page_free(&ref[1]);
  ufr_job_free(job);
  free(line);
}

int
main(void)
{
  ufr_reg_t reg;

  gen_test_reg(&reg);

  /* collated / uncollated copies, color and mono, a few sizes, registration */
  e2e("letter color normal", "Letter", 0, UFR_Q_NORMAL, 1, 1, NULL);
  e2e("letter color draft x3", "Letter", 0, UFR_Q_DRAFT, 3, 1, &reg);
  e2e("a4 mono high", "A4", 1, UFR_Q_HIGH, 2, 0, NULL);
  e2e("a5 color reg", "A5", 0, UFR_Q_NORMAL, 1, 1, &reg);
  e2e("env10 color", "Env10", 0, UFR_Q_DRAFT, 1, 1, &reg);

  /* malformed streams must be rejected */
  {
    ufr_jobparams_t jp;
    ufr_job_t *job;
    cbuf_t out;
    stream_info_t info;
    uint8_t *line;
    int y;

    ufr_jobparams_defaults(&jp);
    jp.paper = ufr_paper_by_ppd("Index3x5");
    job = ufr_job_new(&jp);
    line = calloc(1, (size_t)jp.paper->w * 3);
    ufr_job_begin_page(job, jp.paper->w, jp.paper->h, UFR_FMT_RGB8);
    for (y = 0; y < jp.paper->h; y++)
      ufr_job_row(job, line);
    ufr_job_end_page(job);
    cbuf_init(&out);
    ufr_job_write(job, 0, sink_buf, &out);

    CHECK(ufr_stream_parse(out.data, out.len, &info, NULL, NULL) == 0, "blank index: %s",
          info.err);
    CHECK(ufr_stream_parse(out.data, out.len - 1, &info, NULL, NULL) != 0,
          "truncated stream accepted");
    out.data[0] = 0;
    CHECK(ufr_stream_parse(out.data, out.len, &info, NULL, NULL) != 0,
          "bad sync accepted");
    out.data[0] = 0xCD;
    out.data[200] ^= 0x55;
    {
      int rc = ufr_stream_parse(out.data, out.len, &info, NULL, NULL);
      printf("ok   corrupted byte -> %s\n", rc ? info.err : "(still parses; payload flip)");
    }
    cbuf_free(&out);
    free(line);
    ufr_job_free(job);
  }

  /* C8c: string handling */
  {
    ufr_jobparams_t jp;
    ufr_job_t *job;
    cbuf_t out;
    stream_info_t info;
    uint8_t *line;
    int y;

    ufr_jobparams_defaults(&jp);
    jp.paper = ufr_paper_by_ppd("Index3x5");
    /* 31 ASCII + 2-byte char straddling the 32-byte limit, then more */
    memset(jp.title, 'a', 31);
    strcpy(jp.title + 31, "\xc3\xa9\xc3\xa9 tail");
    jp.user[0] = 0;
    job = ufr_job_new(&jp);
    line = calloc(1, (size_t)jp.paper->w * 3);
    ufr_job_begin_page(job, jp.paper->w, jp.paper->h, UFR_FMT_RGB8);
    for (y = 0; y < jp.paper->h; y++)
      ufr_job_row(job, line);
    ufr_job_end_page(job);
    cbuf_init(&out);
    ufr_job_write(job, 0, sink_buf, &out);
    CHECK(ufr_stream_parse(out.data, out.len, &info, NULL, NULL) == 0, "C8c parse: %s",
          info.err);
    CHECK(strlen(info.title) == 31, "C8c: title length %zu", strlen(info.title));
    CHECK(info.user[0] == 0, "C8c: empty user kept out");
    printf("ok   C8c strings\n");
    cbuf_free(&out);
    free(line);
    ufr_job_free(job);
  }

  if (failures)
  {
    printf("%d failure(s)\n", failures);
    return 1;
  }
  printf("stream: all OK\n");
  return 0;
}
