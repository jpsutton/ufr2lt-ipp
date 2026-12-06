/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * ufr2lt-inspect: parse and verify a native UFR II LT job file; optionally
 * write a PNG preview of one page.
 */
#include "../src/streamcheck.h"

#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

typedef struct
{
  unsigned want;
  const char *png;
  int scale;
  int done;
} prev_t;

static void
put32(uint8_t *p, uint32_t v)
{
  p[0] = (uint8_t)(v >> 24);
  p[1] = (uint8_t)(v >> 16);
  p[2] = (uint8_t)(v >> 8);
  p[3] = (uint8_t)v;
}

static void
chunk(FILE *f, const char *type, const uint8_t *data, uint32_t len)
{
  uint8_t hdr[8];
  uint8_t crc[4];
  uLong c;

  put32(hdr, len);
  memcpy(hdr + 4, type, 4);
  fwrite(hdr, 1, 8, f);
  if (len)
    fwrite(data, 1, len, f);
  c = crc32(0, (const Bytef *)type, 4);
  if (len)
    c = crc32(c, data, len);
  put32(crc, (uint32_t)c);
  fwrite(crc, 1, 4, f);
}

static int
level(const uint8_t *plane, int ib, int x, int y)
{
  return (plane[(size_t)y * ib + x / 4] >> (6 - 2 * (x & 3))) & 3;
}

static void
preview_cb(void *ctx, unsigned page, int W, int H, int mono, const uint8_t *const img[4])
{
  prev_t *pv = ctx;
  int ib = (W + 3) / 4, s = pv->scale, ow = W / s, oh = H / s, x, y, dx, dy;
  uint8_t *rows;
  uLongf zlen;
  uint8_t *z, ihdr[13];
  FILE *f;

  (void)mono;
  if (page != pv->want || pv->done)
    return;
  rows = malloc((size_t)oh * (1 + (size_t)ow * 3));
  for (y = 0; y < oh; y++)
  {
    uint8_t *row = rows + (size_t)y * (1 + (size_t)ow * 3);

    row[0] = 0;
    for (x = 0; x < ow; x++)
    {
      double r = 0, g = 0, b = 0;

      for (dy = 0; dy < s; dy++)
        for (dx = 0; dx < s; dx++)
        {
          int px = x * s + dx, py = y * s + dy;
          double k = level(img[0], ib, px, py) / 3.0, ye = level(img[1], ib, px, py) / 3.0,
                 m = level(img[2], ib, px, py) / 3.0, c = level(img[3], ib, px, py) / 3.0;

          r += (1 - c) * (1 - k);
          g += (1 - m) * (1 - k);
          b += (1 - ye) * (1 - k);
        }
      r = r * 255 / (s * s);
      g = g * 255 / (s * s);
      b = b * 255 / (s * s);
      row[1 + 3 * x] = (uint8_t)(r + 0.5);
      row[2 + 3 * x] = (uint8_t)(g + 0.5);
      row[3 + 3 * x] = (uint8_t)(b + 0.5);
    }
  }
  zlen = compressBound((uLong)((size_t)oh * (1 + (size_t)ow * 3)));
  z = malloc(zlen);
  compress2(z, &zlen, rows, (uLong)((size_t)oh * (1 + (size_t)ow * 3)), 6);
  f = fopen(pv->png, "wb");
  if (f)
  {
    static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a };

    fwrite(sig, 1, 8, f);
    put32(ihdr, (uint32_t)ow);
    put32(ihdr + 4, (uint32_t)oh);
    ihdr[8] = 8;
    ihdr[9] = 2;
    ihdr[10] = ihdr[11] = ihdr[12] = 0;
    chunk(f, "IHDR", ihdr, 13);
    chunk(f, "IDAT", z, (uint32_t)zlen);
    chunk(f, "IEND", NULL, 0);
    fclose(f);
    printf("preview of page %u written to %s (%dx%d)\n", page + 1, pv->png, ow, oh);
  }
  pv->done = 1;
  free(z);
  free(rows);
}

int
main(int argc, char **argv)
{
  prev_t pv = { 0, NULL, 4, 0 };
  int opt;
  FILE *f;
  uint8_t *buf;
  long len;
  stream_info_t info;
  int rc;

  while ((opt = getopt(argc, argv, "o:n:s:")) != -1)
    switch (opt)
    {
      case 'o': pv.png = optarg; break;
      case 'n': pv.want = (unsigned)atoi(optarg) - 1; break;
      case 's': pv.scale = atoi(optarg) < 1 ? 1 : atoi(optarg); break;
      default:
        fprintf(stderr, "usage: ufr2lt-inspect [-o preview.png [-n page] [-s scale]] job.bin\n");
        return 2;
    }
  if (optind >= argc || !(f = fopen(argv[optind], "rb")))
  {
    fprintf(stderr, "ufr2lt-inspect: cannot open input\n");
    return 2;
  }
  fseek(f, 0, SEEK_END);
  len = ftell(f);
  fseek(f, 0, SEEK_SET);
  buf = malloc((size_t)len);
  if (fread(buf, 1, (size_t)len, f) != (size_t)len)
    return 2;
  fclose(f);

  rc = ufr_stream_parse(buf, (size_t)len, &info, pv.png ? preview_cb : NULL, &pv);
  printf("file bytes:    %ld\n", len);
  printf("messages:      %u (%u Send)\n", info.nmsgs, info.nsend);
  printf("title/user:    '%s' / '%s'  host '%s'\n", info.title, info.user, info.host);
  printf("timestamp:     %08x %08x\n", info.ts0, info.ts1);
  printf("color mode:    %s\n", info.mono ? "monochrome" : "color");
  printf("media:         type %02x, size code %02x, paper code %d\n", info.media_type,
         info.media_size, info.paper_code);
  printf("pages:         %u (declared %u), %u transfers, %dx%d px\n", info.pages,
         info.declared_pages, info.transfers, info.W, info.H);
  printf("content:       %zu bytes, largest block %zu\n", info.content_bytes, info.max_block);
  printf("registration:  %s\n", info.reg_nonzero ? "applied" : "none");
  if (rc)
  {
    printf("INVALID: %s\n", info.err);
    return 1;
  }
  printf("stream OK\n");
  return 0;
}
