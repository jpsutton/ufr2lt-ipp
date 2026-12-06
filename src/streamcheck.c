/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Native stream parser, written from spec 04, 11 and 12.
 */
#include "streamcheck.h"
#include "slim.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const uint8_t comp_param[4][8] =
{
  { 0x0d, 0x04, 0x02, 0x01, 0xfc, 0x00, 0x50, 0x00 },
  { 0x03, 0x0c, 0x03, 0x03, 0x00, 0xfd, 0x50, 0x00 },
  { 0x0a, 0x05, 0x02, 0x02, 0x01, 0xfc, 0x50, 0x00 },
  { 0x05, 0x0a, 0x02, 0x02, 0xff, 0xfa, 0x50, 0x00 }
};

static int
fail(stream_info_t *info, const char *fmt, ...)
{
  va_list ap;

  if (!info->err[0])
  {
    va_start(ap, fmt);
    vsnprintf(info->err, sizeof(info->err), fmt, ap);
    va_end(ap);
  }
  return -1;
}

static unsigned
be16(const uint8_t *p)
{
  return (unsigned)p[0] << 8 | p[1];
}

static uint32_t
be32(const uint8_t *p)
{
  return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void
copy_tlv_string(char *dst, size_t dsz, const uint8_t *v, size_t n)
{
  /* 03 f2 len bytes */
  size_t len;

  dst[0] = 0;
  if (n < 3)
    return;
  len = v[2];
  if (len > n - 3)
    len = n - 3;
  if (len >= dsz)
    len = dsz - 1;
  memcpy(dst, v + 3, len);
  dst[len] = 0;
}

/* ------------------------------------------------------------------ */
/* Envelope                                                            */
/* ------------------------------------------------------------------ */

static int
parse_envelope(const uint8_t *buf, size_t len, stream_info_t *info, uint8_t **content)
{
  size_t pos = 0, clen = 0, ccap = 0;
  unsigned expect_flags_more = 0;
  uint8_t *c = NULL;
  uint32_t seen_07d6 = 0;
  int have_07d6 = 0, last_cmd = -1;
  unsigned trailer_pages[2] = { 0, 0 }, ntrailer = 0;
  unsigned nsend_total = 0, first = 1;

  (void)expect_flags_more;
  while (pos < len)
  {
    const uint8_t *h = buf + pos, *pl;
    unsigned cmd, flags, plen;

    if (len - pos < 20)
      return fail(info, "truncated message header at %zu", pos);
    if (h[0] != 0xCD || h[1] != 0xCA)
      return fail(info, "bad sync at %zu", pos);
    if (h[2] != 0x10)
      return fail(info, "bad class %02x at %zu", h[2], pos);
    flags = h[3];
    cmd = be16(h + 4);
    if (be16(h + 6) != 0)
      return fail(info, "sequence != 0 at %zu", pos);
    plen = be16(h + 8);
    if (be32(h + 10) != 0xFFFF0000u || be32(h + 14) != 0 || be16(h + 18) != 0)
      return fail(info, "bad data1/data2/reserved at %zu", pos);
    if (len - pos - 20 < plen)
      return fail(info, "payload overruns stream at %zu", pos);
    pl = h + 20;
    info->nmsgs++;

    if (first && cmd != 0x6b)
      return fail(info, "first record is %04x, not 6b", cmd);
    first = 0;

    switch (cmd)
    {
      case 0x6b:
        {
          unsigned count, i, off = 2;

          if (plen < 2)
            return fail(info, "short job attributes");
          count = be16(pl);
          for (i = 0; i < count; i++)
          {
            unsigned tag, tl;

            if (off + 4 > plen)
              return fail(info, "job attribute TLV overrun");
            tag = be16(pl + off);
            tl = be16(pl + off + 2);
            off += 4;
            if (off + tl > plen)
              return fail(info, "job attribute value overrun");
            if (tag == 0x0004)
              copy_tlv_string(info->title, sizeof(info->title), pl + off, tl);
            else if (tag == 0x0006)
              copy_tlv_string(info->user, sizeof(info->user), pl + off, tl);
            else if (tag == 0x0118 && tl == 64)
            {
              memcpy(info->host, pl + off + 32, 15);
              info->host[15] = 0;
            }
            else if (tag == 0x0009 && tl == 8)
            {
              info->ts0 = be32(pl + off);
              info->ts1 = be32(pl + off + 4);
            }
            off += tl;
          }
          if (off != plen)
            return fail(info, "job attributes: %u trailing bytes", plen - off);
        }
        break;

      case 0x18:
        if (plen == 3 && pl[0] == 0x08 && pl[1] == 0x38)
          info->mono = pl[2] == 0x03;
        else if (plen == 15 && pl[0] == 0x07 && pl[1] == 0xed)
        {
          info->media_type = pl[2];
          info->media_size = pl[5];
        }
        break;

      case 0x1d:
        info->settings_seen++;
        break;

      case 0x1a:
        if (plen < 1 || pl[0] != 0x01)
          return fail(info, "Send payload does not start with 01");
        if (flags != 0x02 && flags != 0x00)
          return fail(info, "Send flags %02x", flags);
        if (clen + plen - 1 > ccap)
        {
          size_t ncap = ccap ? ccap : 65536;
          uint8_t *nc;

          while (ncap < clen + plen)
            ncap *= 2;
          nc = realloc(c, ncap);
          if (!nc)
            return fail(info, "out of memory");
          c = nc;
          ccap = ncap;
        }
        memcpy(c + clen, pl + 1, plen - 1);
        clen += plen - 1;
        info->nsend++;
        nsend_total++;
        /* a Send with flags 02 must be full */
        if (flags == 0x02 && plen != 65535)
          return fail(info, "non-final Send is %u bytes", plen);
        break;

      case 0x15:
      case 0x12:
        if (plen == 6 && pl[0] == 0x01 && pl[1] == 0x13)
        {
          if (ntrailer < 2)
            trailer_pages[ntrailer++] = be32(pl + 2);
        }
        else if (plen == 6 && pl[0] == 0x07 && pl[1] == 0xd6)
        {
          seen_07d6 = be32(pl + 2);
          have_07d6 = 1;
        }
        break;
    }
    last_cmd = (int)cmd;
    pos += 20 + plen;
  }

  if (pos != len)
    return fail(info, "stream does not end on a record boundary");
  if (last_cmd != 0x13)
    return fail(info, "last record is %04x, not 13", last_cmd);
  if (info->nsend == 0)
    return fail(info, "no Send records");
  if (!have_07d6 || seen_07d6 != 65534u * (nsend_total - 1))
    return fail(info, "07d6 value %u does not match %u Send records", seen_07d6,
                nsend_total);
  if (ntrailer != 2 || trailer_pages[0] != trailer_pages[1])
    return fail(info, "page count records missing or different");
  info->declared_pages = trailer_pages[0];
  info->content_bytes = clen;
  *content = c;
  return 0;
}

/* ------------------------------------------------------------------ */
/* Byte-code                                                           */
/* ------------------------------------------------------------------ */

typedef struct
{
  int W, H, L, IB, S, R, mono;
  uint8_t *plane[4];            /* R * L */
  int listn[4];
  int list_off[4][64];
  int list_cnt[4][64];
  int list_code[4][64];
  unsigned char *covered[4];    /* per plane row: 1 when received */
  int next_row[4];              /* next expected row per plane (in-strip order) */
} page_t;

static void
page_free(page_t *pg)
{
  int p;

  for (p = 0; p < 4; p++)
  {
    free(pg->plane[p]);
    free(pg->covered[p]);
  }
  memset(pg, 0, sizeof(*pg));
}

static int
page_alloc(page_t *pg, int W, int H, int mono)
{
  int p;

  memset(pg, 0, sizeof(*pg));
  pg->W = W;
  pg->H = H;
  pg->mono = mono;
  pg->IB = (W + 3) / 4;
  pg->L = 276 + ((pg->IB + 3) & ~3);
  pg->S = (W + 63) / 64;
  pg->R = H + 48;
  for (p = 0; p < 4; p++)
  {
    pg->plane[p] = calloc((size_t)pg->R, (size_t)pg->L);
    pg->covered[p] = calloc((size_t)pg->R, 1);
    if (!pg->plane[p] || !pg->covered[p])
      return -1;
  }
  return 0;
}

typedef struct
{
  const uint8_t *c;
  size_t n, pos;
} rd_t;

/* Read an attribute value after its tag.  Returns number of components. */
static int
read_value(rd_t *r, int32_t v[2], stream_info_t *info)
{
  uint8_t t;

  if (r->pos >= r->n)
    return fail(info, "byte-code ends inside attribute");
  t = r->c[r->pos++];
  if (t < 0x80)
  {
    v[0] = t;
    return 1;
  }
#define NEED(k) do { if (r->n - r->pos < (size_t)(k)) \
  return fail(info, "byte-code ends inside value"); } while (0)
  switch (t)
  {
    case 0x80: NEED(1); v[0] = r->c[r->pos]; r->pos += 1; return 1;
    case 0x84: NEED(2); v[0] = (int32_t)be16(r->c + r->pos); r->pos += 2; return 1;
    case 0x85: NEED(4); v[0] = (int32_t)be16(r->c + r->pos);
               v[1] = (int32_t)be16(r->c + r->pos + 2); r->pos += 4; return 2;
    case 0x88: NEED(4); v[0] = (int32_t)be32(r->c + r->pos); r->pos += 4; return 1;
    case 0xa4: NEED(2); v[0] = (int16_t)be16(r->c + r->pos); r->pos += 2; return 1;
    case 0xa5: NEED(4); v[0] = (int16_t)be16(r->c + r->pos);
               v[1] = (int16_t)be16(r->c + r->pos + 2); r->pos += 4; return 2;
    case 0xa8: NEED(4); v[0] = (int32_t)be32(r->c + r->pos); r->pos += 4; return 1;
  }
  return fail(info, "unknown value type %02x at %zu", t, r->pos - 1);
#undef NEED
}

static int
finish_page(page_t *pg, stream_info_t *info, unsigned pageno, stream_page_cb cb,
            void *ctx)
{
  int p, i, s;
  uint8_t *img[4] = { NULL, NULL, NULL, NULL };
  int rc = 0;

  for (p = 0; p < 4; p++)
  {
    int r;

    for (r = 0; r < pg->R; r++)
      if (pg->covered[p][r] != 1)
      {
        rc = fail(info, "page %u plane %d row %d covered %d times", pageno, p, r,
                  pg->covered[p][r]);
        goto done;
      }
  }

  if (!cb)
    goto done;

  for (p = 0; p < 4; p++)
  {
    int8_t segoff[128];
    int k = 0, e;

    for (e = 0; e < pg->listn[p]; e++)
      for (s = 0; s < pg->list_cnt[p][e] && k < 128; s++)
        segoff[k++] = (int8_t)pg->list_off[p][e];
    if (k != pg->S)
    {
      rc = fail(info, "plane %d registration list covers %d of %d segments", p, k, pg->S);
      goto done;
    }
    img[p] = calloc((size_t)pg->H, (size_t)pg->IB);
    if (!img[p])
    {
      rc = fail(info, "out of memory");
      goto done;
    }
    for (i = 0; i < pg->H; i++)
      for (s = 0; s < pg->S; s++)
      {
        int src = 24 + i + segoff[s];
        int cnt = pg->IB - 16 * s;

        if (cnt <= 0)
          break;
        if (cnt > 16)
          cnt = 16;
        if (src >= 0 && src < pg->R)
          memcpy(img[p] + (size_t)i * pg->IB + 16 * s,
                 pg->plane[p] + (size_t)src * pg->L + 276 + 16 * s, (size_t)cnt);
      }
  }
  cb(ctx, pageno, pg->W, pg->H, pg->mono, (const uint8_t *const *)img);

done:
  for (p = 0; p < 4; p++)
    free(img[p]);
  return rc;
}

static int
parse_bytecode(const uint8_t *c, size_t n, stream_info_t *info, stream_page_cb cb,
               void *ctx)
{
  rd_t r = { c, n, 0 };
  page_t pg;
  int in_page = 0, saw_job = 0, saw_endjob = 0, saw_media = 0, saw_endmedia = 0;
  int plane_lists_seen = 0;
  int cur_cm = 1;
  unsigned pageno = 0;

  memset(&pg, 0, sizeof(pg));

  while (r.pos < r.n)
  {
    uint8_t b = c[r.pos];

    if (b >= 0x80)
      return fail(info, "unexpected byte %02x at %zu (expected operator)", b, r.pos);
    r.pos++;

    switch (b)
    {
      case 0x01:   /* BeginJob */
        saw_job = 1;
        goto attrs_only;
      case 0x02:   /* BeginMedia */
        saw_media = 1;
        goto attrs_only;
      case 0x51:   /* SetPaperSource */
        goto attrs_only;
      case 0x11:   /* EndJob */
        saw_endjob = 1;
        break;
      case 0x12:   /* EndMedia */
        saw_endmedia = 1;
        break;
      case 0x13:   /* EndPage */
        if (!in_page)
          return fail(info, "EndPage outside a page");
        if (finish_page(&pg, info, pageno, cb, ctx))
          return -1;
        page_free(&pg);
        in_page = 0;
        info->pages++;
        pageno++;
        break;

      case 0x03:   /* BeginPage */
      {
        int W = 0, H = 0;

        if (in_page)
          return fail(info, "nested BeginPage");
        while (r.pos < r.n && c[r.pos] >= 0xa0)
        {
          uint8_t tag = c[r.pos++];
          int32_t v[2] = { 0, 0 };

          if (read_value(&r, v, info) < 0)
            return -1;
          if (tag == 0xe7)
          {
            W = v[0];
            H = v[1];
          }
          else if (tag == 0xcb)
            cur_cm = v[0];
        }
        if (W <= 0 || H <= 0)
          return fail(info, "BeginPage without size");
        if (page_alloc(&pg, W, H, cur_cm == 0))
          return fail(info, "out of memory");
        info->W = W;
        info->H = H;
        if (cur_cm == 0 && !info->mono)
          return fail(info, "mono page in color envelope");
        in_page = 1;
        plane_lists_seen = 0;
        break;
      }

      case 0x61:   /* PrepareHalftone */
      {
        int p;

        if (!in_page)
          return fail(info, "PrepareHalftone outside a page");
        while (r.pos < r.n && c[r.pos] >= 0xa0)
        {
          int32_t v[2];

          r.pos++;
          if (read_value(&r, v, info) < 0)
            return -1;
        }
        /* bare array of 7 u32 */
        if (r.n - r.pos < 2 || c[r.pos] != 0x88 || c[r.pos + 1] != 7 ||
            r.n - r.pos < 2 + 28)
          return fail(info, "PrepareHalftone parameter array missing");
        r.pos += 2 + 28;
        for (p = 0; p < 4; p++)
        {
          uint32_t entries;
          unsigned bytes, e;
          int zero = 0;

          if (r.n - r.pos < 6 + 2 || c[r.pos] != 0x88 || c[r.pos + 1] != 1)
            return fail(info, "plane %d list header missing", p);
          entries = be32(c + r.pos + 2);
          r.pos += 6;
          if (c[r.pos] != 0x9c)
            return fail(info, "plane %d list data block missing", p);
          bytes = c[r.pos + 1];
          r.pos += 2;
          if (bytes != entries * 4 || entries > 63 || r.n - r.pos < bytes)
            return fail(info, "plane %d list length %u / %u entries", p, bytes, entries);
          pg.listn[p] = (int)entries;
          for (e = 0; e < entries; e++)
          {
            pg.list_cnt[p][e] = c[r.pos + 4 * e];
            pg.list_off[p][e] = (int8_t)c[r.pos + 4 * e + 1];
            pg.list_code[p][e] = c[r.pos + 4 * e + 3];
            if (c[r.pos + 4 * e + 2] != 0)
              return fail(info, "plane %d list entry byte 2 not zero", p);
          }
          if (entries == 1 && pg.list_off[p][0] == 0 && pg.list_code[p][0] == 1)
            zero = 1;
          if (!zero)
            info->reg_nonzero = 1;
          r.pos += bytes;
        }
        plane_lists_seen = 1;
        break;
      }

      case 0x62:   /* TransferHalftone */
      {
        int W = 0, N = 0, Y = 0, comp = 0, plane = -1, last = 0;
        uint32_t dsize = 0;
        size_t S;
        const uint8_t *blk;
        uint8_t dbt;

        if (!in_page || !plane_lists_seen)
          return fail(info, "TransferHalftone before PrepareHalftone");
        while (r.pos < r.n && c[r.pos] >= 0xa0)
        {
          uint8_t tag = c[r.pos++];
          int32_t v[2] = { 0, 0 };

          if (read_value(&r, v, info) < 0)
            return -1;
          switch (tag)
          {
            case 0xe3: W = v[0]; N = v[1]; break;
            case 0xe8: Y = v[1]; break;
            case 0xe1: comp = v[0]; break;
            case 0xd7: dsize = (uint32_t)v[0]; break;
            case 0xe5: plane = v[0]; break;
            case 0xe4: last = v[0]; break;
          }
        }
        if (r.pos >= r.n)
          return fail(info, "TransferHalftone without data");
        dbt = c[r.pos++];
        if (dbt == 0x9d)
        {
          if (r.n - r.pos < 2)
            return fail(info, "short data block");
          S = be16(c + r.pos);
          r.pos += 2;
          if (dsize > 65535)
            return fail(info, "u16 data block with u32 size attribute");
        }
        else if (dbt == 0x9e)
        {
          if (r.n - r.pos < 4)
            return fail(info, "short data block");
          S = be32(c + r.pos);
          r.pos += 4;
          if (S <= 65535)
            return fail(info, "u32 data block form used for %zu bytes", S);
        }
        else
          return fail(info, "data block tag %02x", dbt);
        if (S != dsize)
          return fail(info, "d7 size %u != block size %zu", dsize, S);
        if (r.n - r.pos < S)
          return fail(info, "block overruns byte-code");
        blk = c + r.pos;
        r.pos += S;
        if (W != pg.W || comp != 3 || plane < 0 || plane > 3 || N < 1 || Y < 0 ||
            Y + N > pg.R)
          return fail(info, "bad TransferHalftone W=%d N=%d Y=%d comp=%d plane=%d", W, N,
                      Y, comp, plane);

        /* block: COMPPARAM, flag, LE len, data, [tail], 80 */
        {
          uint32_t clen;
          size_t dl, expect;
          int rows, row, rc;
          uint8_t *tmp;

          if (S < 14 || blk[S - 1] != 0x80)
            return fail(info, "block too short or missing terminator");
          if (memcmp(blk, comp_param[plane], 8))
            return fail(info, "COMPPARAM mismatch for plane %d", plane);
          if (blk[8] != (last ? 0x00 : 0x01))
            return fail(info, "block flag %02x with e4=%d", blk[8], last);
          clen = (uint32_t)blk[9] | (uint32_t)blk[10] << 8 | (uint32_t)blk[11] << 16 |
                 (uint32_t)blk[12] << 24;
          dl = clen - 4;
          expect = 13 + dl + (last ? 4 : 0) + 1;
          if (clen < 4 || expect != S)
            return fail(info, "block length field %u inconsistent with size %zu", clen, S);
          if (last)
          {
            static const uint8_t tail[4] = { 0xBD, 0x3C, 0xBC, 0xBC };

            if (memcmp(blk + 13 + dl, tail, 4))
              return fail(info, "end-of-page tail missing");
          }
          if (dl % 4)
            return fail(info, "SLIM data length %zu not a multiple of 4", dl);
          if (S > info->max_block)
            info->max_block = S;

          tmp = calloc((size_t)N, (size_t)pg.L);
          if (!tmp)
            return fail(info, "out of memory");
          rows = slim_decode(blk + 13, dl, pg.L, N, comp_param[plane], tmp);
          if (rows != N)
          {
            free(tmp);
            return fail(info, "SLIM block decoded %d rows, expected %d (plane %d, y %d)",
                        rows, N, plane, Y);
          }
          rc = 0;
          for (row = 0; row < N; row++)
          {
            memcpy(pg.plane[plane] + (size_t)(Y + row) * pg.L, tmp + (size_t)row * pg.L,
                   (size_t)pg.L);
            pg.covered[plane][Y + row]++;
          }
          free(tmp);
          if (rc)
            return -1;
        }
        info->transfers++;
        break;
      }

      default:
        return fail(info, "unknown operator %02x at %zu", b, r.pos - 1);
    }
    continue;

attrs_only:
    while (r.pos < r.n && c[r.pos] >= 0xa0)
    {
      uint8_t tag = c[r.pos++];
      int32_t v[2] = { 0, 0 };

      if (read_value(&r, v, info) < 0)
        return -1;
      if (b == 0x02 && tag == 0xc3)
        info->paper_code = v[0];
    }
  }

  if (in_page)
    return fail(info, "stream ends inside a page");
  if (!saw_job || !saw_media || !saw_endmedia || !saw_endjob)
    return fail(info, "missing BeginJob/BeginMedia/EndMedia/EndJob");
  return 0;
}

int
ufr_stream_parse(const uint8_t *buf, size_t len, stream_info_t *info,
                   stream_page_cb cb, void *ctx)
{
  uint8_t *content = NULL;
  int rc;

  memset(info, 0, sizeof(*info));
  if (parse_envelope(buf, len, info, &content))
  {
    free(content);
    return -1;
  }
  rc = parse_bytecode(content, info->content_bytes, info, cb, ctx);
  free(content);
  if (rc == 0 && info->pages != info->declared_pages)
    rc = fail(info, "page count %u in byte-code, %u declared", info->pages,
              info->declared_pages);
  return rc;
}
