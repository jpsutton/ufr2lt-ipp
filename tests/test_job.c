/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Whole-job vectors of spec 04 and string handling (C8c). */
#include "../src/cpca.h"
#include "sha256.h"
#include "testgen.h"

#include <stdio.h>
#include <string.h>

static int failures;

static void
check(const char *name, const cbuf_t *b, size_t want_len, const char *want_sha)
{
  sha256_t s;
  char hex[65];

  sha256_init(&s);
  sha256_update(&s, b->data, b->len);
  sha256_hex(&s, hex);
  if (b->len != want_len || strcmp(hex, want_sha))
  {
    failures++;
    printf("FAIL %s: len %zu (want %zu)\n  sha  %s\n  want %s\n", name, b->len,
           want_len, hex, want_sha);
  }
  else
    printf("ok   %s: %zu bytes\n", name, b->len);
}

static void
job(const char *name, int mono, int two_pages, size_t len, const char *sha)
{
  const ufr_paper_t *paper = ufr_paper_by_ppd("Letter");
  ufr_page_t p1, p2;
  cbuf_t content, out;
  cpca_job_t j;

  ufr_page_init(&p1, paper, mono);
  ufr_page_init(&p2, paper, mono);
  cbuf_init(&content);
  cbuf_init(&out);

  ufr_emit_job_start(&content, paper);
  if (two_pages)
  {
    gen_pattern(&p1);
    gen_noise(&p2);
    ufr_emit_page(&content, &p1, NULL, 0);
    ufr_emit_page(&content, &p2, NULL, 0);
  }
  else
    ufr_emit_page(&content, &p1, NULL, 0);   /* blank, or mono pattern */
  ufr_emit_job_end(&content);

  memset(&j, 0, sizeof(j));
  j.title = "test";
  j.user = "molly";
  j.host = "host1";
  j.ts0 = 0x7eac3700;
  j.ts1 = 0x0103c350;
  j.mono = mono;
  j.media_type = CPCA_MEDIA_AUTO;
  j.paper = paper;
  j.npages = two_pages ? 2 : 1;
  cpca_build_job(&out, &j, content.data, content.len);
  check(name, &out, len, sha);

  cbuf_free(&content);
  cbuf_free(&out);
  ufr_page_free(&p1);
  ufr_page_free(&p2);
}

int
main(void)
{
  uint32_t w0, w1;
  char buf[100];
  size_t n;

  job("job blank color", 0, 0, 218848,
      "ea8553c5e042009ec6efa000e032a1b9979363e7fa56e7c9c1ad8405322c682c");

  /* mono job: page = mono pattern page */
  {
    const ufr_paper_t *paper = ufr_paper_by_ppd("Letter");
    ufr_page_t p;
    cbuf_t content, out;
    cpca_job_t j;

    ufr_page_init(&p, paper, 1);
    gen_pattern(&p);
    cbuf_init(&content);
    cbuf_init(&out);
    ufr_emit_job_start(&content, paper);
    ufr_emit_page(&content, &p, NULL, 0);
    ufr_emit_job_end(&content);
    memset(&j, 0, sizeof(j));
    j.title = "test"; j.user = "molly"; j.host = "host1";
    j.ts0 = 0x7eac3700; j.ts1 = 0x0103c350; j.mono = 1;
    j.media_type = CPCA_MEDIA_AUTO; j.paper = paper; j.npages = 1;
    cpca_build_job(&out, &j, content.data, content.len);
    check("job mono", &out, 109338,
          "98ceb6d56350f18103760676e48c4b349e0573c58660d5b4a1ba6057b2bfa330");
    cbuf_free(&content);
    cbuf_free(&out);
    ufr_page_free(&p);
  }

  job("job two pages", 0, 1, 668404,
      "e175effa9221b3ac9b4ee686596338323446c66acc053f978bea9814a4d72afc");

  /* timestamp example: 2026-12-06 Sunday 01:03:50 UTC */
  cpca_timestamp(1796519030, &w0, &w1);
  if (w0 != 0x7eac3700 || w1 != 0x0103c350)
  {
    failures++;
    printf("FAIL timestamp %08x %08x\n", w0, w1);
  }
  else
    printf("ok   timestamp\n");

  /* UTF-8 cut on boundary: 31 ASCII bytes + 2-byte char straddling limit */
  memset(buf, 'a', 31);
  strcpy(buf + 31, "\xc3\xa9\xc3\xa9");
  n = cpca_utf8_cut(buf, 32);
  if (n != 31)
  {
    failures++;
    printf("FAIL utf8 cut %zu\n", n);
  }
  else
    printf("ok   utf8 cut\n");

  if (failures)
  {
    printf("%d failure(s)\n", failures);
    return 1;
  }
  printf("job: all OK\n");
  return 0;
}
