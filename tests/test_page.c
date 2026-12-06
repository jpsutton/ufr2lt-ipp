/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Page byte-code vectors: spec 11 section 7 and 8.3. */
#include "../src/bytecode.h"
#include "sha256.h"
#include "testgen.h"

#include <stdio.h>
#include <string.h>

static int failures;

static void
check_buf(const char *name, const cbuf_t *b, size_t want_len, const char *want_sha)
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

static const ufr_paper_t *
paper(const char *ppd)
{
  return ufr_paper_by_ppd(ppd);
}

static void
one(const char *name, const char *size, int mono, void (*gen)(ufr_page_t *),
    const ufr_reg_t *reg, size_t cap, size_t len, const char *sha)
{
  ufr_page_t pg;
  cbuf_t b;

  ufr_page_init(&pg, paper(size), mono);
  if (gen)
    gen(&pg);
  cbuf_init(&b);
  ufr_emit_job_start(&b, pg.paper);
  ufr_emit_page(&b, &pg, reg, cap);
  ufr_emit_job_end(&b);
  check_buf(name, &b, len, sha);
  cbuf_free(&b);
  ufr_page_free(&pg);
}

static void
blank_gen(ufr_page_t *pg)
{
  (void)pg;
}

int
main(void)
{
  ufr_reg_t reg;
  int i;

  gen_test_reg(&reg);

  /* geometry sanity */
  for (i = 0; i < ufr_npapers; i++)
  {
    const ufr_paper_t *p = &ufr_papers[i];
    int ib = (p->w + 3) / 4, l = 276 + ((ib + 3) & ~3);

    if (p->w != (int)(p->pt_w * 600 / 72 + 0.5) || p->h != (int)(p->pt_h * 600 / 72 + 0.5) ||
        p->margin != (!strcmp(p->ppd, "EnvMonarch") || !strcmp(p->ppd, "Env10") ||
                      !strcmp(p->ppd, "EnvDL") || !strcmp(p->ppd, "EnvC5") ? 236 : 118))
    {
      failures++;
      printf("FAIL geometry %s: %dx%d margin %d\n", p->ppd, p->w, p->h, p->margin);
    }
    if (p->segs != (p->w + 63) / 64 || p->l != l)
    {
      failures++;
      printf("FAIL geometry %s: S=%d L=%d (want %d %d)\n", p->ppd, p->segs, p->l,
             (p->w + 63) / 64, l);
    }
  }

  one("blank", "Letter", 0, blank_gen, NULL, 0, 217741,
      "bb886a844c9b6d769361e38e92d390a7764d90eaad25bfef8bca9995cbd4a368");
  one("pattern", "Letter", 0, gen_pattern, NULL, 0, 264333,
      "4a1ec62ee93ad0bb8893cc293bc5d6d4765e06956983ae633a5e3d60127e52c3");
  one("noise", "Letter", 0, gen_noise, NULL, 0, 402849,
      "58071518826091cfe908d35e150818ab1715c4662933329a9a31a401ad28c37e");
  one("noise cap3000", "Letter", 0, gen_noise, NULL, 3000, 408937,
      "a07caa5ae5567a4cdae0157cb2465d4829869add2d2c0287b62cbbc94be99d03");
  one("mono pattern", "Letter", 1, gen_pattern, NULL, 0, 108273,
      "31e9aecd8c2fe503a7f0a2fb60ff83f13df047239c0b39a0d31227be2c48d7c6");
  one("big block", "Letter", 0, gen_bigblock, NULL, 0, 336197,
      "023b78850b83d1b98b0c824d8a44c0014db09be4bf1347629514bd4794018175");
  one("A5 pattern", "A5", 0, gen_pattern, NULL, 0, 154441,
      "d4826d70bb0cb41028027bcdd60b9316605c4d1721af346ce0f9dc82aa0884a6");
  one("A5 pattern reg", "A5", 0, gen_pattern, &reg, 0, 154537,
      "d3d174c49ddcc632140cc99145cf204ef2e37d5a9dcf600ba94ab54cba96a12a");
  one("Letter pattern reg", "Letter", 0, gen_pattern, &reg, 0, 264429,
      "d0b38df34394212de57fa980f2ec2de3308b13afcdd51759ceac64a0ce90a780");

  /* two-page document: pattern page then noise page */
  {
    ufr_page_t p1, p2;
    cbuf_t b;

    ufr_page_init(&p1, paper("Letter"), 0);
    ufr_page_init(&p2, paper("Letter"), 0);
    gen_pattern(&p1);
    gen_noise(&p2);
    cbuf_init(&b);
    ufr_emit_job_start(&b, p1.paper);
    ufr_emit_page(&b, &p1, NULL, 0);
    ufr_emit_page(&b, &p2, NULL, 0);
    ufr_emit_job_end(&b);
    check_buf("two pages", &b, 667150,
              "389b5782c10d584416febfc1573004cfe167db5e008564d5fa0f53b2a856447f");
    cbuf_free(&b);
    ufr_page_free(&p1);
    ufr_page_free(&p2);
  }

  if (failures)
  {
    printf("%d failure(s)\n", failures);
    return 1;
  }
  printf("page: all OK\n");
  return 0;
}
