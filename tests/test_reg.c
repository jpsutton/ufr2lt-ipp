/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Registration lists for every paper size (spec 11 section 8.3 and 8.4, C8a). */
#include "../src/bytecode.h"
#include "testgen.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

static void
list_hex(const ufr_reglist_t *l, char *out)
{
  int i;

  out[0] = 0;
  for (i = 0; i < l->n; i++)
    out += sprintf(out, "%s%02x%02x00%02x", i ? " " : "", l->count[i], (uint8_t)l->off[i], l->code[i]);
}

static void
check(const char *size, const char *want[4])
{
  const ufr_paper_t *p = ufr_paper_by_ppd(size);
  ufr_reg_t reg;
  int pl;

  gen_test_reg(&reg);
  for (pl = 0; pl < 4; pl++)
  {
    int8_t off[128];
    ufr_reglist_t l;
    char got[256];

    if (ufr_reg_plane(p, reg.gap[pl], off, &l) < 0)
      strcpy(got, "(too many entries)");
    else
      list_hex(&l, got);
    if (strcmp(got, want[pl]))
    {
      failures++;
      printf("FAIL %s plane %d: got '%s' want '%s'\n", size, pl, got, want[pl]);
    }
  }
}

int
main(void)
{
  /* K, Y, M, C per size; Legal and Foolscap equal Letter */
  const char *L[4] = { "40ff0004 10ff0002",
                       "05080002 23070002 23070004 05080004",
                       "0cff0004 33000004 11000002",
                       "16fe0004 3aff0004" };
  const char *tab[][5] =
  {
    { "Letter", L[0], L[1], L[2], L[3] },
    { "Legal", L[0], L[1], L[2], L[3] },
    { "Foolscap", L[0], L[1], L[2], L[3] },
    { "Statement", "32ff0004 02ff0002", "1a070002 1a070004", "31000004 03000002", "08fe0004 2cff0004" },
    { "Executive", "3aff0004 0aff0002", "22070002 22070004", "06ff0004 33000004 0b000002", "10fe0004 34ff0004" },
    { "A5", "34ff0004 03ff0002", "1b070002 1c070004", "32000004 05000002", "09fe0004 2eff0004" },
    { "B5", "3aff0004 0aff0002", "21070002 23070004", "06ff0004 33000004 0b000002", "10fe0004 34ff0004" },
    { "EnvMonarch", "25000004", "12070002 13070004", "1c000004 09010004", "25ff0004" },
    { "Env10", "27000004", "13070002 14070004", "1e000004 09010004", "01fe0004 26ff0004" },
    { "EnvDL", "29000004", "14070002 15070004", "1f000004 0a010004", "02fe0004 27ff0004" },
    { "EnvC5", "36ff0004 06ff0002", "1e070002 1e070004", "02ff0004 33000004 07000002", "0cfe0004 30ff0004" },
    { "Index3x5", "1d000004", "0e070002 0f070004", "18000004 05010004", "1dff0004" },
    { "16K", "3cff0004 0cff0002", "02080002 22070002 23070004 01080004", "08ff0004 33000004 0d000002", "12fe0004 36ff0004" },
  };
  size_t i;
  const ufr_paper_t *a4 = ufr_paper_by_ppd("A4");
  ufr_reg_t reg;
  int8_t off[128];
  ufr_reglist_t l;
  char got[256];

  for (i = 0; i < sizeof(tab) / sizeof(tab[0]); i++)
  {
    const char *w[4] = { tab[i][1], tab[i][2], tab[i][3], tab[i][4] };

    check(tab[i][0], w);
    printf("ok   registration lists %s\n", tab[i][0]);
  }
  /* A4, K plane (spec 11 section 8.3) */
  gen_test_reg(&reg);
  ufr_reg_plane(a4, reg.gap[0], off, &l);
  list_hex(&l, got);
  if (strcmp(got, "3fff0004 0fff0002"))
  {
    failures++;
    printf("FAIL A4 K: %s\n", got);
  }
  else
    printf("ok   registration list A4 K\n");

  /* zero correction is exactly {S,0,0,1} */
  {
    int zero[3] = { 0, 0, 0 };

    ufr_reg_plane(ufr_paper_by_ppd("Letter"), zero, off, &l);
    list_hex(&l, got);
    if (strcmp(got, "50000001"))
    {
      failures++;
      printf("FAIL zero registration: %s\n", got);
    }
    else
      printf("ok   zero registration = {S,0,0,1}\n");
  }
  if (failures)
  {
    printf("%d failure(s)\n", failures);
    return 1;
  }
  printf("reg: all OK\n");
  return 0;
}
