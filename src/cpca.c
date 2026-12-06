/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * CPCA print-job envelope, written from spec/04-ufr2lt-wire-format.md.
 */
#include "cpca.h"

#include <string.h>

#define SEND_SLICE 65534

static void
record(cbuf_t *out, unsigned flags, unsigned cmd, const void *payload, size_t len)
{
  static const uint8_t hdr_tail[10] = { 0xff, 0xff, 0x00, 0x00, 0, 0, 0, 0, 0, 0 };

  cbuf_u8(out, 0xCD);
  cbuf_u8(out, 0xCA);
  cbuf_u8(out, 0x10);
  cbuf_u8(out, flags);
  cbuf_u16(out, cmd);
  cbuf_u16(out, 0);              /* sequence */
  cbuf_u16(out, (unsigned)len);
  cbuf_put(out, hdr_tail, sizeof(hdr_tail));
  cbuf_put(out, payload, len);
  cbuf_flush(out);
}

static void
rec_hex(cbuf_t *out, unsigned cmd, const char *hex)
{
  uint8_t tmp[160];
  size_t n = strlen(hex) / 2, i;

  for (i = 0; i < n; i++)
  {
    unsigned v;
    unsigned c0 = (unsigned char)hex[2 * i], c1 = (unsigned char)hex[2 * i + 1];

    v = (c0 <= '9' ? c0 - '0' : c0 - 'a' + 10) << 4;
    v |= (c1 <= '9' ? c1 - '0' : c1 - 'a' + 10);
    tmp[i] = (uint8_t)v;
  }
  record(out, 0, cmd, tmp, n);
}

void
cpca_timestamp(time_t t, uint32_t *w0, uint32_t *w1)
{
  struct tm tm;
  unsigned wd;

  gmtime_r(&t, &tm);
  wd = tm.tm_wday == 0 ? 7 : (unsigned)tm.tm_wday;
  *w0 = ((uint32_t)(tm.tm_year + 1900) << 20) | ((uint32_t)(tm.tm_mon + 1) << 16) |
        ((uint32_t)tm.tm_mday << 11) | (wd << 8);
  *w1 = ((uint32_t)tm.tm_hour << 24) | ((uint32_t)tm.tm_min << 16) |
        (uint32_t)(tm.tm_sec * 1000);
}

size_t
cpca_utf8_cut(const char *s, size_t max)
{
  size_t n = s ? strlen(s) : 0;

  if (n <= max)
    return n;
  n = max;
  while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80)
    n--;
  return n;
}

/* [03 f2][u8 n][bytes] */
static void
put_string(cbuf_t *b, const char *s, size_t n)
{
  cbuf_u8(b, 0x03);
  cbuf_u8(b, 0xf2);
  cbuf_u8(b, (unsigned)n);
  cbuf_put(b, s, n);
}

static void
tlv_begin(cbuf_t *b, unsigned tag, size_t len)
{
  cbuf_u16(b, tag);
  cbuf_u16(b, (unsigned)len);
}

static void
setting_record(cbuf_t *out, unsigned code, const char *key, const char *val)
{
  cbuf_t p;

  cbuf_init(&p);
  cbuf_put(&p, "\x00\x00\x00\x00\x00\x8f\x00", 7);
  cbuf_u8(&p, code);
  cbuf_u8(&p, (unsigned)strlen(key));
  cbuf_put(&p, key, strlen(key));
  cbuf_u8(&p, (unsigned)strlen(val));
  cbuf_put(&p, val, strlen(val));
  record(out, 0, 0x1d, p.data, p.len);
  cbuf_free(&p);
}

static void
u32_rec(cbuf_t *out, unsigned cmd, unsigned tag, uint32_t v)
{
  uint8_t p[6] = { (uint8_t)(tag >> 8), (uint8_t)tag, (uint8_t)(v >> 24),
                   (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v };

  record(out, 0, cmd, p, sizeof(p));
}

void
cpca_build_job_segs(cbuf_t *out, const cpca_job_t *job, const cpca_seg_t *segs,
                    size_t nsegs_in)
{
  static const uint8_t id_const[16] = { 0x8b, 0xf2, 0x3a, 0x27, 0x2e, 0x1e, 0x44, 0xd4,
                                        0xb2, 0x1f, 0x57, 0x32, 0x97, 0xd7, 0x93, 0xab };
  static const char *const const132 =
    "0131030000000000000000000320000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000032000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000032000000000000000000000000000000000000000000000000000000000"
    "00000000";
  const char *title = job->title ? job->title : "";
  const char *user = job->user ? job->user : "";
  size_t tn = cpca_utf8_cut(title, 32), un = cpca_utf8_cut(user, 32);
  uint8_t host[16];
  uint8_t idblk[64];
  cbuf_t p;
  size_t i, nsend, content_len = 0, si = 0, so = 0;
  unsigned count;

  /* host name: ASCII, first 15 bytes, NUL padded */
  memset(host, 0, sizeof(host));
  if (job->host)
    for (i = 0; i < 15 && job->host[i]; i++)
    {
      unsigned char ch = (unsigned char)job->host[i];

      host[i] = (ch >= 0x20 && ch < 0x7f) ? ch : '?';
    }
  memcpy(idblk, id_const, 16);
  memset(idblk + 16, 0, 16);
  memcpy(idblk + 32, host, 16);
  memcpy(idblk + 48, host, 16);

  /* 1. job attributes (0x6b) */
  cbuf_init(&p);
  count = 9;
  if (tn == 0)
    count -= 2;
  if (un == 0)
    count -= 1;
  cbuf_u16(&p, count);
  tlv_begin(&p, 0x00f0, 1);  cbuf_u8(&p, 0x01);
  tlv_begin(&p, 0x0130, 3);  cbuf_put(&p, "\x03\x00\x00", 3);
  tlv_begin(&p, 0x000d, 1);  cbuf_u8(&p, 0x04);
  if (tn)
  {
    tlv_begin(&p, 0x0004, tn + 3);  put_string(&p, title, tn);
    tlv_begin(&p, 0x0117, tn + 3);  put_string(&p, title, tn);
  }
  if (un)
  {
    tlv_begin(&p, 0x0006, un + 3);  put_string(&p, user, un);
  }
  tlv_begin(&p, 0x0118, 64);  cbuf_put(&p, idblk, 64);
  tlv_begin(&p, 0x000c, 1);   cbuf_u8(&p, 0x32);
  tlv_begin(&p, 0x0009, 8);   cbuf_u32(&p, job->ts0);  cbuf_u32(&p, job->ts1);
  record(out, 0, 0x6b, p.data, p.len);
  cbuf_free(&p);

  /* 2..12 */
  rec_hex(out, 0x12, "07d70001");
  rec_hex(out, 0x12, const132);
  rec_hex(out, 0x14, "00000000");
  rec_hex(out, 0x15, "08b302");
  cbuf_init(&p);
  cbuf_u16(&p, 0x082b);
  put_string(&p, title, tn);
  record(out, 0, 0x15, p.data, p.len);
  cbuf_free(&p);
  rec_hex(out, 0x15, "07d70001");
  rec_hex(out, 0x15, "07d91700000000");
  rec_hex(out, 0x15, "07d80f");
  rec_hex(out, 0x15, "084a04");
  rec_hex(out, 0x15, "07da00");
  rec_hex(out, 0x15, "08a5fefefffe000000000000000003");

  /* 13..22 */
  rec_hex(out, 0x17, "00000000");
  rec_hex(out, 0x18, "002e830000");
  {
    uint8_t m[3] = { 0x08, 0x38, (uint8_t)(job->mono ? 0x03 : 0x01) };
    record(out, 0, 0x18, m, 3);
  }
  rec_hex(out, 0x18, "07d70001");
  rec_hex(out, 0x18, "07e004");
  rec_hex(out, 0x18, "086e010b0000");
  rec_hex(out, 0x18, "003a0802580258");
  rec_hex(out, 0x18, "08ca06");
  {
    uint8_t m[15] = { 0x07, 0xed, (uint8_t)job->media_type, 0xfe, 0x00,
                      (uint8_t)job->paper->ss, 0, 0, 0, 0, 0, 0, 0, 0, 0x03 };
    record(out, 0, 0x18, m, 15);
  }
  rec_hex(out, 0x18, "094c01");

  /* 23. device settings; optional ones come before PAPER-SAVE */
  if (job->settings & CPCA_SET_BARCODE_MODE1)
    setting_record(out, 0xff, "DEVELOPING-BIAS-K", "MODE1");
  if (job->settings & CPCA_SET_NO_SIZE_CHECK)
    setting_record(out, 0xff, "CHKPAPERSIZE", "OFF");
  setting_record(out, 0x83, "PAPER-SAVE", "OFF");

  /* Send records */
  for (i = 0; i < nsegs_in; i++)
    content_len += segs[i].n;
  nsend = content_len ? (content_len + SEND_SLICE - 1) / SEND_SLICE : 1;
  for (i = 0; i < nsend; i++)
  {
    size_t want = SEND_SLICE, got = 0;
    cbuf_t s;

    cbuf_init(&s);
    cbuf_u8(&s, 0x01);
    while (want > 0 && si < nsegs_in)
    {
      size_t avail = segs[si].n - so, take = avail < want ? avail : want;

      cbuf_put(&s, segs[si].p + so, take);
      so += take;
      want -= take;
      got += take;
      if (so == segs[si].n)
      {
        si++;
        so = 0;
      }
    }
    (void)got;
    record(out, i + 1 < nsend ? 0x02 : 0x00, 0x1a, s.data, s.len);
    cbuf_free(&s);
  }

  /* trailer */
  record(out, 0, 0x19, NULL, 0);
  u32_rec(out, 0x15, 0x0113, job->npages);
  record(out, 0, 0x16, NULL, 0);
  u32_rec(out, 0x12, 0x0113, job->npages);
  u32_rec(out, 0x12, 0x07d6, (uint32_t)(SEND_SLICE * (nsend - 1)));
  {
    uint8_t m[3] = { 0x09, 0x6e, (uint8_t)(job->mono ? 0x03 : 0x02) };
    record(out, 0, 0x12, m, 3);
  }
  record(out, 0, 0x13, "\x00", 1);
}

void
cpca_build_job(cbuf_t *out, const cpca_job_t *job, const uint8_t *content,
               size_t content_len)
{
  cpca_seg_t seg = { content, content_len };

  cpca_build_job_segs(out, job, &seg, 1);
}
