/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "testgen.h"

#include <string.h>

void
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

void
gen_pattern(ufr_page_t *pg)
{
  int H = pg->paper->h, IB = pg->ib, y;

  for (y = 0; y < H; y++)
  {
    int p = (y / 300) % 4, k0 = y % IB, k;

    if (pg->mono && p != 0)
      continue;
    for (k = k0; k < k0 + 200 && k < IB; k++)
      pg->img[p][(size_t)y * IB + k] = p == 0 ? 0xFF : 0xAA;
  }
}

void
gen_noise(ufr_page_t *pg)
{
  lcg_fill(pg->img[0], (size_t)100 * pg->ib, 2);
}

void
gen_bigblock(ufr_page_t *pg)
{
  lcg_fill(pg->img[0], (size_t)64 * pg->ib, 3);
}

void
gen_test_reg(ufr_reg_t *reg)
{
  static const int g[4][3] = { { 5, -4, -5 }, { -330, -263, -331 },
                               { 42, -15, -20 }, { 90, 46, 29 } };

  reg->valid = 1;
  memcpy(reg->gap, g, sizeof(g));
}
