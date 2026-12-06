/* SPDX-License-Identifier: GPL-3.0-or-later */
/* SLIM codec tests: vectors V1-V4 of spec 12 section 8, plus round trips. */
#include "../src/slim.h"
#include "sha256.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(cond, ...) do { if (!(cond)) { failures++; \
  printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void
to_hex(const uint8_t *p, size_t n, char *out)
{
  size_t i;
  for (i = 0; i < n; i++)
    sprintf(out + 2 * i, "%02x", p[i]);
  out[2 * n] = 0;
}

static void
lcg_fill(uint8_t *out, size_t n, uint32_t seed)
{
  uint32_t x = seed;
  size_t i;

  for (i = 0; i < n; i++)
  {
    x = (uint32_t)(((uint64_t)x * 1103515245u + 12345u) & 0x7fffffffu);
    out[i] = (x >> 16) & 0xff;
  }
}

static void
unhex(const char *s, uint8_t *out, size_t n)
{
  size_t i;
  for (i = 0; i < n; i++)
  {
    unsigned v;
    sscanf(s + 2 * i, "%2x", &v);
    out[i] = (uint8_t)v;
  }
}

static void
vector(const char *name, const uint8_t *in, int L, int N, const char *cphex,
       size_t cap, int want_rows, const char *want_hex)
{
  uint8_t cp[8], *out = malloc(cap + SLIM_OUT_SLACK);
  char hex[2048];
  int rows = -1;
  size_t n;

  unhex(cphex, cp, 8);
  n = slim_encode(in, L, N, cp, cap, out, &rows);
  to_hex(out, n, hex);
  CHECK(rows == want_rows, "%s: rows %d != %d", name, rows, want_rows);
  CHECK(strcmp(hex, want_hex) == 0, "%s: output mismatch\n got  %s\n want %s",
        name, hex, want_hex);
  printf("%s: %d rows, %zu bytes\n", name, rows, n);

  /* decode back */
  {
    uint8_t *dec = calloc((size_t)N * L, 1);
    int got = slim_decode(out, n, L, N, cp, dec);

    CHECK(got == rows, "%s: decode rows %d != %d", name, got, rows);
    CHECK(got > 0 && memcmp(dec, in, (size_t)got * L) == 0,
          "%s: round trip mismatch", name);
    free(dec);
  }
  free(out);
}

static void
roundtrips(void)
{
  static const char *cps[4] = { "0d040201fc005000", "030c030300fd5000",
                                "0a05020201fc5000", "050a0202fffa5000" };
  int iter, total = 0;
  uint32_t seed = 1234;

  for (iter = 0; iter < 2000; iter++)
  {
    int L = 16 + (int)(seed % 300), N = 1 + (int)((seed >> 8) % 12);
    int mode = (int)((seed >> 4) % 4);
    size_t cap = (size_t)L * N * 3 / 2;
    uint8_t *in = malloc((size_t)L * N), *out, cp[8], *dec;
    int rows, got, i;
    size_t n;

    lcg_fill(in, (size_t)L * N, seed);
    if (mode == 1)  /* sparse */
      for (i = 0; i < L * N; i++)
        if (in[i] > 40)
          in[i] = 0;
    if (mode == 2)  /* few distinct values */
      for (i = 0; i < L * N; i++)
        in[i] = "\x00\x55\xaa\xff"[in[i] & 3];
    if (mode == 3 && L * N > 64)  /* repeated structure */
      for (i = 40; i < L * N; i++)
        in[i] = in[i - 13 + (i % 3)];
    if (iter % 5 == 0)
      cap = 40 + seed % 200;

    unhex(cps[iter & 3], cp, 8);
    out = malloc(cap + SLIM_OUT_SLACK);
    n = slim_encode(in, L, N, cp, cap, out, &rows);
    dec = calloc((size_t)L * N, 1);
    got = slim_decode(out, n, L, N, cp, dec);
    CHECK(got == rows, "rt %d: rows %d vs %d", iter, got, rows);
    CHECK(n % 4 == 0, "rt %d: len %zu not multiple of 4", iter, n);
    CHECK(got >= 0 && memcmp(in, dec, (size_t)got * L) == 0, "rt %d mismatch", iter);
    total++;
    free(in); free(out); free(dec);
    seed = seed * 1664525u + 1013904223u;
  }
  printf("round trips: %d\n", total);
}

int
main(void)
{
  uint8_t in[600], chk[8];
  char hex[32];
  int i;

  /* LCG check value */
  lcg_fill(chk, 8, 1);
  to_hex(chk, 8, hex);
  CHECK(strcmp(hex, "c67e816b4bfbe2fb") == 0, "LCG check %s", hex);

  /* V1 */
  for (i = 0; i < 64; i++)
    in[i] = (uint8_t)((7 * i + 3 * (i / 16)) % 4);
  vector("V1", in, 16, 4, "0d040201fc005000", 16 * 4 * 3 / 2, 4,
         "be937e41935cf0f5982fafaef59878782ef58d8cbbbcbcbc");

  /* V2 */
  memset(in, 0, sizeof(in));
  memset(in + 300, 0x55, 150);
  memset(in + 600 - 600 + 300 + 150, 0x00, 150);
  {
    uint8_t v2[900];
    memset(v2, 0, 300);
    memset(v2 + 300, 0x55, 150);
    memset(v2 + 450, 0x00, 150);
    memset(v2 + 600, 0x55, 150);
    memset(v2 + 750, 0xaa, 150);
    vector("V2", v2, 300, 3, "030c030300fd5000", 300 * 3 * 3 / 2, 3,
           "befdbc849df5e99c3ca29ed41c3ca29ed41c3ca29ed8163ebcc4353c5cbcbcbc");
  }

  /* V3, V4 */
  lcg_fill(in, 128, 1);
  vector("V3", in, 16, 8, "0a05020201fc5000", 16 * 8 * 3 / 2, 7,
         "9f2e3d9b5e2897feb89d68f6103ef5b434b6b00474c422b7442cb78434f6181f"
         "f77c12b6dc1ae696dee99bce7ff039e7927e389e6ec6995e9bd816761408b79c"
         "28f6d415b42803f6a42574703bb7281ef57814b42425357c04b7bc0ef4f813b6"
         "a01037743df5b82af4283a755820f4300936f410f4bc16f4c41f77c03db57c2f"
         "362002350032376434760c3035e80db66025360837ad9a9e459abea9981e81ec"
         "07b520bb");
  vector("V4", in, 16, 8, "050a0202fffa5000", 40, 1,
         "9f2e3d9b5e2897feb89d68f6103ef5b434b6b00474c422bcccbcbcbc");

  roundtrips();

  if (failures)
  {
    printf("%d failure(s)\n", failures);
    return 1;
  }
  printf("slim: all OK\n");
  return 0;
}
