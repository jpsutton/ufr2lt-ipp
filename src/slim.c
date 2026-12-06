/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * SLIM band codec, written from spec/12-slim-codec.md.
 */
#include "slim.h"

#include <string.h>

#define MINCOPY 2
#define MAXCOPY 16383
#define XORKEY 0xBC

/* ------------------------------------------------------------------ */
/* Bit writer                                                          */
/* ------------------------------------------------------------------ */

typedef struct
{
  uint8_t *buf;
  size_t len;       /* completed bytes */
  uint32_t acc;     /* pending bits, right aligned */
  int nbits;        /* number of pending bits (0..7) */
} bitw_t;

static void
put_bits(bitw_t *w, uint32_t value, int nbits)
{
  while (nbits > 0)
  {
    int take = 8 - w->nbits;
    if (take > nbits)
      take = nbits;
    uint32_t chunk = (value >> (nbits - take)) & ((1u << take) - 1u);
    w->acc = (w->acc << take) | chunk;
    w->nbits += take;
    nbits -= take;
    if (w->nbits == 8)
    {
      w->buf[w->len++] = (uint8_t)(w->acc ^ XORKEY);
      w->acc = 0;
      w->nbits = 0;
    }
  }
}

static void
put_count(bitw_t *w, unsigned n)
{
  static const struct { uint8_t bits; uint8_t len; } prefix[7] =
  {
    { 0x3, 2 },   /* k=0 : 11     */
    { 0x2, 2 },   /* k=1 : 10     */
    { 0x1, 2 },   /* k=2 : 01     */
    { 0x1, 3 },   /* k=3 : 001    */
    { 0x1, 4 },   /* k=4 : 0001   */
    { 0x1, 5 },   /* k=5 : 00001  */
    { 0x1, 6 }    /* k=6 : 000001 */
  };

  if (n == 0)
  {
    put_bits(w, 0, 6);
    return;
  }

  int k = 0;
  while ((2u << k) <= n)
    k++;
  put_bits(w, prefix[k].bits, prefix[k].len);
  if (k > 0)
    put_bits(w, n - (1u << k), k);
}

enum { C_UP, C_LEFT, C_FAR, C_UPALT, C_LEFTALT };

static void
put_copy(bitw_t *w, int kind, unsigned n)
{
  if (n > 127)
  {
    put_bits(w, 0x03, 8);                    /* PREFIX */
    put_count(w, (n >> 7) & 127);
  }

  switch (kind)
  {
    case C_UP:      put_bits(w, 0x1, 1); break;
    case C_LEFT:    put_bits(w, 0x1, 4); break;
    case C_FAR:     put_bits(w, 0x1, 5); break;
    case C_UPALT:   put_bits(w, 0x3, 4); break;
    case C_LEFTALT: put_bits(w, 0x1, 6); break;
  }
  put_count(w, n & 127);
}

/* ------------------------------------------------------------------ */
/* Encoder                                                             */
/* ------------------------------------------------------------------ */

static inline int
match_len(const uint8_t *in, long p, long d, long room)
{
  long i = 0;

  if (room > MAXCOPY)
    room = MAXCOPY;
  while (i < room && in[p + i - d] == in[p + i])
    i++;
  return (int)i;
}

size_t
slim_encode(const uint8_t *rows, int L, int N, const uint8_t cp[8],
            size_t out_capacity, uint8_t *out, int *rows_encoded)
{
  bitw_t w = { out, 0, 0, 0 };
  long d_up[2], d_left[2], d_far;
  int y1 = cp[3], x1 = cp[1];
  int u = 0, l = 0;
  uint8_t ring[16];
  int top = 15, count = 0;
  int r;

  d_up[0] = (long)cp[2] * L + (int8_t)cp[4];
  d_up[1] = (long)cp[3] * L + (int8_t)cp[5];
  d_left[0] = cp[0];
  d_left[1] = cp[1];
  d_far = cp[6] + 256L * cp[7];

  memset(ring, 0, sizeof(ring));

  for (r = 0; r < N; r++)
  {
    long base = (long)r * L;
    long pos = 0;
    size_t save_len;
    uint32_t save_acc;
    int save_bits;

    if (L < 1)
      continue;
    if (out_capacity < w.len || out_capacity - w.len <= 15)
      break;

    save_len = w.len;
    save_acc = w.acc;
    save_bits = w.nbits;

    while (pos < L)
    {
      long room = L - pos;
      int n = 0, kind = -1;
      long d;

      /* 1. UP */
      d = d_up[u];
      if ((u == 0 || y1 != 0) && d > 0 && base + pos - d >= 0 &&
          (n = match_len(rows, base + pos, d, room)) >= MINCOPY)
        kind = C_UP;

      /* 2. LEFT */
      if (kind < 0)
      {
        d = d_left[l];
        if ((l == 0 || x1 != 0) && d > 0 && base + pos - d >= 0 &&
            (n = match_len(rows, base + pos, d, room)) >= MINCOPY)
          kind = C_LEFT;
      }

      /* 3. FAR (source must be in the same row) */
      if (kind < 0)
      {
        d = d_far;
        if (d != 0 && pos - d >= 0 &&
            (n = match_len(rows, base + pos, d, room)) >= MINCOPY)
          kind = C_FAR;
      }

      /* 4. UP_ALT */
      if (kind < 0)
      {
        int a = 1 - u;
        d = d_up[a];
        if ((a == 0 || y1 != 0) && d > 0 && base + pos - d >= 0 &&
            (n = match_len(rows, base + pos, d, room)) >= MINCOPY)
        {
          kind = C_UPALT;
          u = a;
        }
      }

      /* 5. LEFT_ALT */
      if (kind < 0)
      {
        int a = 1 - l;
        d = d_left[a];
        if ((a == 0 || x1 != 0) && d > 0 && base + pos - d >= 0 &&
            (n = match_len(rows, base + pos, d, room)) >= MINCOPY)
        {
          kind = C_LEFTALT;
          l = a;
        }
      }

      if (kind >= 0)
      {
        put_copy(&w, kind, (unsigned)n);
        pos += n;
      }
      else
      {
        uint8_t b = rows[base + pos];
        int i, hit = -1;

        for (i = 0; i < count; i++)
          if (ring[(top - i) & 15] == b)
          {
            hit = i;
            break;
          }

        if (hit >= 0)
        {
          int j;

          put_bits(&w, 0x1, 2);                 /* CACHE */
          put_bits(&w, (uint32_t)hit, 4);
          for (j = top - hit + 1; j <= top; j++)
            ring[(j - 1) & 15] = ring[j & 15];
          ring[top & 15] = b;
        }
        else
        {
          if (b == 0)
            put_bits(&w, 0x02, 8);              /* ZERO */
          else
          {
            put_bits(&w, 0x2, 4);               /* LITERAL */
            put_bits(&w, (uint32_t)(uint8_t)~b, 8);
          }
          top = (top + 1) & 15;
          ring[top] = b;
          if (count < 16)
            count++;
        }
        pos++;
      }

      if (pos < L && (out_capacity < w.len || out_capacity - w.len < 16))
      {
        w.len = save_len;
        w.acc = save_acc;
        w.nbits = save_bits;
        goto stopped;
      }
    }
    continue;

stopped:
    break;
  }

  *rows_encoded = r;

  /* END */
  put_bits(&w, 0x07, 10);
  if (w.nbits)
    put_bits(&w, 0, 8 - w.nbits);
  while (w.len & 3)
    w.buf[w.len++] = XORKEY;

  return w.len;
}

/* ------------------------------------------------------------------ */
/* Decoder                                                             */
/* ------------------------------------------------------------------ */

typedef struct
{
  const uint8_t *data;
  size_t len;
  size_t bitpos;
  int error;
} bitr_t;

static unsigned
get_bit(bitr_t *r)
{
  size_t byte = r->bitpos >> 3;
  unsigned v;

  if (byte >= r->len)
  {
    r->error = 1;
    return 0;
  }
  v = (r->data[byte] ^ XORKEY) >> (7 - (r->bitpos & 7));
  r->bitpos++;
  return v & 1;
}

static unsigned
get_bits(bitr_t *r, int n)
{
  unsigned v = 0;

  while (n-- > 0)
    v = (v << 1) | get_bit(r);
  return v;
}

static unsigned
get_count(bitr_t *r)
{
  int z = 0, k;

  if (get_bit(r))
    k = get_bit(r) ? 0 : 1;
  else
  {
    z = 1;
    while (z < 6 && !get_bit(r))
      z++;
    if (z == 6)
      return 0;
    k = z + 1;
  }
  return (1u << k) + (k ? get_bits(r, k) : 0);
}

int
slim_decode(const uint8_t *data, size_t len, int L, int max_rows,
            const uint8_t cp[8], uint8_t *rows)
{
  bitr_t r = { data, len, 0, 0 };
  long d_up[2], d_left[2], d_far;
  int u = 0, l = 0;
  uint8_t ring[16];
  int top = 15, count = 0;
  long o = 0, limit = (long)max_rows * L;
  unsigned prefix = 0;

  d_up[0] = (long)cp[2] * L + (int8_t)cp[4];
  d_up[1] = (long)cp[3] * L + (int8_t)cp[5];
  d_left[0] = cp[0];
  d_left[1] = cp[1];
  d_far = cp[6] + 256L * cp[7];
  memset(ring, 0, sizeof(ring));

  for (;;)
  {
    int kind = -1;
    long d = 0;

    if (r.error)
      return -1;

    if (get_bit(&r))
    {
      kind = C_UP;
    }
    else if (get_bit(&r))
    {
      /* CACHE */
      unsigned idx = get_bits(&r, 4);
      uint8_t b;
      int j;

      if ((int)idx >= count || o >= limit)
        return -1;
      b = ring[(top - (int)idx) & 15];
      for (j = top - (int)idx + 1; j <= top; j++)
        ring[(j - 1) & 15] = ring[j & 15];
      ring[top & 15] = b;
      rows[o++] = b;
      continue;
    }
    else if (get_bit(&r))
    {
      if (get_bit(&r))
        kind = C_UPALT;                      /* 0011 */
      else
      {
        /* LITERAL 0010 */
        uint8_t b = (uint8_t)~get_bits(&r, 8);

        if (o >= limit)
          return -1;
        top = (top + 1) & 15;
        ring[top] = b;
        if (count < 16)
          count++;
        rows[o++] = b;
        continue;
      }
    }
    else if (get_bit(&r))
      kind = C_LEFT;                         /* 0001 */
    else if (get_bit(&r))
      kind = C_FAR;                          /* 00001 */
    else if (get_bit(&r))
      kind = C_LEFTALT;                      /* 000001 */
    else if (get_bit(&r))
    {
      /* 0000001x */
      if (get_bit(&r))
      {
        prefix = get_count(&r);              /* PREFIX */
        continue;
      }
      else
      {
        /* ZERO */
        if (o >= limit)
          return -1;
        top = (top + 1) & 15;
        ring[top] = 0;
        if (count < 16)
          count++;
        rows[o++] = 0;
        continue;
      }
    }
    else
    {
      /* 0000000x: END is 0000000111 */
      if (get_bit(&r) && get_bit(&r) && get_bit(&r))
        break;
      return -1;
    }

    {
      unsigned n = get_count(&r) + 128u * prefix;

      prefix = 0;
      switch (kind)
      {
        case C_UP:      d = d_up[u]; break;
        case C_LEFT:    d = d_left[l]; break;
        case C_FAR:     d = d_far; break;
        case C_UPALT:   u = 1 - u; d = d_up[u]; break;
        case C_LEFTALT: l = 1 - l; d = d_left[l]; break;
      }
      if (d <= 0 || o - d < 0 || o + (long)n > limit || r.error)
        return -1;
      while (n--)
      {
        rows[o] = rows[o - d];
        o++;
      }
    }
  }

  return L > 0 ? (int)(o / L) : 0;
}
