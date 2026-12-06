/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Minimal SNMPv1 client.
 */
#define _GNU_SOURCE
#include "snmp.h"

#include <errno.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

void
snmp_cfg_defaults(snmp_cfg_t *cfg)
{
  memset(cfg, 0, sizeof(*cfg));
  cfg->port = 161;
  strcpy(cfg->community, "public");
  cfg->timeout_ms = 1500;
  cfg->retries = 1;
}

int
snmp_parse_oid(const char *s, snmp_oid_t *oid)
{
  char *end;

  oid->n = 0;
  if (*s == '.')
    s++;
  while (*s)
  {
    unsigned long v = strtoul(s, &end, 10);

    if (end == s || oid->n >= SNMP_MAX_OID)
      return -1;
    oid->arcs[oid->n++] = (uint32_t)v;
    s = end;
    if (*s == '.')
      s++;
    else if (*s)
      return -1;
  }
  return oid->n >= 2 ? 0 : -1;
}

void
snmp_oid_str(const snmp_oid_t *oid, char *buf, size_t sz)
{
  size_t off = 0;
  int i;

  buf[0] = 0;
  for (i = 0; i < oid->n && off + 12 < sz; i++)
    off += (size_t)snprintf(buf + off, sz - off, "%s%u", i ? "." : "", oid->arcs[i]);
}

/* ------------------------------------------------------------------ */
/* BER encoding                                                        */
/* ------------------------------------------------------------------ */

typedef struct
{
  uint8_t *buf;
  size_t cap, len;
  int err;
} enc_t;

static void
e_byte(enc_t *e, unsigned b)
{
  if (e->len < e->cap)
    e->buf[e->len++] = (uint8_t)b;
  else
    e->err = 1;
}

/* Build TLV bodies into a scratch buffer, then wrap. */
static size_t
wrap(enc_t *e, int tag, const uint8_t *body, size_t n)
{
  size_t start = e->len;

  e_byte(e, (unsigned)tag);
  if (n < 128)
    e_byte(e, (unsigned)n);
  else if (n < 256)
  {
    e_byte(e, 0x81);
    e_byte(e, (unsigned)n);
  }
  else
  {
    e_byte(e, 0x82);
    e_byte(e, (unsigned)(n >> 8));
    e_byte(e, (unsigned)(n & 255));
  }
  if (e->len + n <= e->cap)
  {
    memcpy(e->buf + e->len, body, n);
    e->len += n;
  }
  else
    e->err = 1;
  return e->len - start;
}

static size_t
enc_int(uint8_t *out, int64_t v)
{
  uint8_t tmp[9];
  int n = 0, i;

  do
  {
    tmp[n++] = (uint8_t)(v & 0xff);
    v >>= 8;
  }
  while (!((v == 0 && !(tmp[n - 1] & 0x80)) || (v == -1 && (tmp[n - 1] & 0x80))));
  for (i = 0; i < n; i++)
    out[i] = tmp[n - 1 - i];
  return (size_t)n;
}

static size_t
enc_oid(uint8_t *out, const snmp_oid_t *oid)
{
  size_t n = 0;
  int i;

  out[n++] = (uint8_t)(oid->arcs[0] * 40 + oid->arcs[1]);
  for (i = 2; i < oid->n; i++)
  {
    uint32_t v = oid->arcs[i];
    uint8_t tmp[5];
    int k = 0;

    do
    {
      tmp[k++] = (uint8_t)(v & 0x7f);
      v >>= 7;
    }
    while (v);
    while (k > 0)
    {
      k--;
      out[n++] = (uint8_t)(tmp[k] | (k ? 0x80 : 0));
    }
  }
  return n;
}

static void
put_tlv(uint8_t *scratch, size_t *len, int tag, const uint8_t *body, size_t n)
{
  enc_t e = { scratch + *len, 4096, 0, 0 };

  wrap(&e, tag, body, n);
  *len += e.len;
}

size_t
snmp_build_request(uint8_t *buf, size_t cap, int pdu_tag, int reqid, const char *community,
                   const snmp_oid_t *oids, int n)
{
  uint8_t vbl[2048], pdu[2300], msg[2400], tmp[64];
  size_t vlen = 0, plen = 0, mlen = 0, l;
  int i;
  enc_t e = { buf, cap, 0, 0 };

  for (i = 0; i < n; i++)
  {
    uint8_t vb[128];
    size_t vl = 0;

    l = enc_oid(tmp, &oids[i]);
    put_tlv(vb, &vl, 0x06, tmp, l);
    put_tlv(vb, &vl, 0x05, NULL, 0);
    put_tlv(vbl, &vlen, 0x30, vb, vl);
  }
  l = enc_int(tmp, reqid);
  put_tlv(pdu, &plen, 0x02, tmp, l);
  l = enc_int(tmp, 0);
  put_tlv(pdu, &plen, 0x02, tmp, l);
  put_tlv(pdu, &plen, 0x02, tmp, l);
  put_tlv(pdu, &plen, 0x30, vbl, vlen);

  l = enc_int(tmp, 0);
  put_tlv(msg, &mlen, 0x02, tmp, l);
  put_tlv(msg, &mlen, 0x04, (const uint8_t *)community, strlen(community));
  put_tlv(msg, &mlen, pdu_tag, pdu, plen);

  wrap(&e, 0x30, msg, mlen);
  return e.err ? 0 : e.len;
}

size_t
snmp_build_response(uint8_t *buf, size_t cap, int reqid, const char *community,
                    int errstatus, int errindex, const snmp_var_t *vars, int n)
{
  uint8_t vbl[3000], pdu[3200], msg[3300], tmp[SNMP_MAX_VAL + 64];
  size_t vlen = 0, plen = 0, mlen = 0, l;
  int i;
  enc_t e = { buf, cap, 0, 0 };

  for (i = 0; i < n; i++)
  {
    uint8_t vb[600];
    size_t vl = 0;

    l = enc_oid(tmp, &vars[i].oid);
    put_tlv(vb, &vl, 0x06, tmp, l);
    if (!vars[i].present)
      put_tlv(vb, &vl, 0x05, NULL, 0);
    else if (vars[i].tag == 0x04 || vars[i].tag == 0x06)
      put_tlv(vb, &vl, vars[i].tag, vars[i].val, vars[i].vlen);
    else
    {
      l = enc_int(tmp, vars[i].num);
      put_tlv(vb, &vl, vars[i].tag, tmp, l);
    }
    put_tlv(vbl, &vlen, 0x30, vb, vl);
  }
  l = enc_int(tmp, reqid);
  put_tlv(pdu, &plen, 0x02, tmp, l);
  l = enc_int(tmp, errstatus);
  put_tlv(pdu, &plen, 0x02, tmp, l);
  l = enc_int(tmp, errindex);
  put_tlv(pdu, &plen, 0x02, tmp, l);
  put_tlv(pdu, &plen, 0x30, vbl, vlen);
  l = enc_int(tmp, 0);
  put_tlv(msg, &mlen, 0x02, tmp, l);
  put_tlv(msg, &mlen, 0x04, (const uint8_t *)community, strlen(community));
  put_tlv(msg, &mlen, 0xa2, pdu, plen);
  wrap(&e, 0x30, msg, mlen);
  return e.err ? 0 : e.len;
}

/* ------------------------------------------------------------------ */
/* BER decoding                                                        */
/* ------------------------------------------------------------------ */

typedef struct
{
  const uint8_t *p;
  size_t n;
} span_t;

/* Read one TLV from *s; returns 0 and sets tag/body, advances *s. */
static int
next_tlv(span_t *s, int *tag, span_t *body)
{
  size_t len;

  if (s->n < 2)
    return -1;
  *tag = s->p[0];
  len = s->p[1];
  s->p += 2;
  s->n -= 2;
  if (len & 0x80)
  {
    int k = (int)(len & 0x7f);

    if (k < 1 || k > 3 || s->n < (size_t)k)
      return -1;
    len = 0;
    while (k--)
    {
      len = (len << 8) | s->p[0];
      s->p++;
      s->n--;
    }
  }
  if (len > s->n)
    return -1;
  body->p = s->p;
  body->n = len;
  s->p += len;
  s->n -= len;
  return 0;
}

static int64_t
dec_int(span_t b)
{
  int64_t v = 0;
  size_t i;

  if (b.n == 0)
    return 0;
  v = (b.p[0] & 0x80) ? -1 : 0;
  for (i = 0; i < b.n && i < 8; i++)
    v = (v << 8) | b.p[i];
  return v;
}

static int
dec_oid(span_t b, snmp_oid_t *oid)
{
  size_t i;
  uint32_t v = 0;

  oid->n = 0;
  if (b.n < 1)
    return -1;
  oid->arcs[oid->n++] = b.p[0] / 40 > 2 ? 2 : b.p[0] / 40;
  oid->arcs[oid->n++] = (uint32_t)b.p[0] - 40 * oid->arcs[0];
  for (i = 1; i < b.n; i++)
  {
    v = (v << 7) | (b.p[i] & 0x7f);
    if (!(b.p[i] & 0x80))
    {
      if (oid->n >= SNMP_MAX_OID)
        return -1;
      oid->arcs[oid->n++] = v;
      v = 0;
    }
  }
  return 0;
}

static int
parse_varbinds(span_t vbl, snmp_var_t *out, int max)
{
  int n = 0;

  while (vbl.n > 0)
  {
    int tag;
    span_t vb, oidb, val;
    int vtag;
    snmp_var_t *v;

    if (next_tlv(&vbl, &tag, &vb) || tag != 0x30)
      return -1;
    if (n >= max)
      return -1;
    v = &out[n];
    memset(v, 0, sizeof(*v));
    if (next_tlv(&vb, &tag, &oidb) || tag != 0x06 || dec_oid(oidb, &v->oid))
      return -1;
    if (next_tlv(&vb, &vtag, &val))
      return -1;
    v->tag = vtag;
    switch (vtag)
    {
      case 0x02: case 0x41: case 0x42: case 0x43: case 0x46:
        v->num = vtag == 0x02 ? dec_int(val) : (int64_t)(uint64_t)dec_int(val);
        if (vtag != 0x02 && val.n > 0 && (val.p[0] & 0x80) && val.n <= 4)
        {
          /* unsigned 32-bit value encoded with a leading 00 may be absent */
          uint64_t u = 0;
          size_t i;

          for (i = 0; i < val.n; i++)
            u = (u << 8) | val.p[i];
          v->num = (int64_t)u;
        }
        v->present = 1;
        break;
      case 0x04: case 0x06: case 0x40:
        v->vlen = val.n > SNMP_MAX_VAL ? SNMP_MAX_VAL : val.n;
        memcpy(v->val, val.p, v->vlen);
        v->present = 1;
        break;
      default:           /* NULL, noSuchObject (80), noSuchInstance (81), endOfMibView (82) */
        v->present = 0;
        break;
    }
    n++;
  }
  return n;
}

int
snmp_parse_request(const uint8_t *buf, size_t len, int *pdu_tag, int *reqid,
                   char *community, size_t csz, snmp_oid_t *oids, int maxn)
{
  span_t s = { buf, len }, msg, ver, com, pdu, rid, es, ei, vbl;
  int tag;
  snmp_var_t vars[16];
  int n, i;

  if (next_tlv(&s, &tag, &msg) || tag != 0x30)
    return -1;
  if (next_tlv(&msg, &tag, &ver) || tag != 0x02)
    return -1;
  if (next_tlv(&msg, &tag, &com) || tag != 0x04)
    return -1;
  if (next_tlv(&msg, pdu_tag, &pdu))
    return -1;
  if (next_tlv(&pdu, &tag, &rid) || next_tlv(&pdu, &tag, &es) ||
      next_tlv(&pdu, &tag, &ei) || next_tlv(&pdu, &tag, &vbl) || tag != 0x30)
    return -1;
  *reqid = (int)dec_int(rid);
  snprintf(community, csz, "%.*s", (int)com.n, (const char *)com.p);
  n = parse_varbinds(vbl, vars, 16);
  if (n < 0)
    return -1;
  for (i = 0; i < n && i < maxn; i++)
    oids[i] = vars[i].oid;
  return n;
}

/* Parse a response; returns error-status (>=0), or -1 on malformed. */
static int
parse_response(const uint8_t *buf, size_t len, int want_reqid, snmp_var_t *out, int max,
               int *nvars)
{
  span_t s = { buf, len }, msg, ver, com, pdu, rid, es, ei, vbl;
  int tag, ptag;

  if (next_tlv(&s, &tag, &msg) || tag != 0x30)
    return -1;
  if (next_tlv(&msg, &tag, &ver) || tag != 0x02 || dec_int(ver) != 0)
    return -1;
  if (next_tlv(&msg, &tag, &com) || tag != 0x04)
    return -1;
  if (next_tlv(&msg, &ptag, &pdu) || ptag != 0xa2)
    return -1;
  if (next_tlv(&pdu, &tag, &rid) || next_tlv(&pdu, &tag, &es) ||
      next_tlv(&pdu, &tag, &ei) || next_tlv(&pdu, &tag, &vbl) || tag != 0x30)
    return -1;
  if ((int)dec_int(rid) != want_reqid)
    return -2;      /* stale response, keep waiting */
  *nvars = parse_varbinds(vbl, out, max);
  if (*nvars < 0)
    return -1;
  return (int)dec_int(es);
}

/* ------------------------------------------------------------------ */
/* Transport                                                           */
/* ------------------------------------------------------------------ */

static long long
now_ms(void)
{
  struct timespec ts;

  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int
transact(const snmp_cfg_t *cfg, int pdu_tag, const snmp_oid_t *oids, int n, snmp_var_t *out,
         int *nout)
{
  struct addrinfo hints, *res = NULL;
  char port[16];
  uint8_t req[1500], rsp[2048];
  static unsigned counter;
  int reqid = (int)((unsigned)time(NULL) * 31u + ++counter) & 0x7fffffff;
  size_t rl;
  int fd, attempt, result = -1;

  rl = snmp_build_request(req, sizeof(req), pdu_tag, reqid, cfg->community, oids, n);
  if (!rl)
    return -1;
  memset(&hints, 0, sizeof(hints));
  hints.ai_socktype = SOCK_DGRAM;
  snprintf(port, sizeof(port), "%d", cfg->port ? cfg->port : 161);
  if (getaddrinfo(cfg->host, port, &hints, &res) || !res)
    return -1;
  fd = socket(res->ai_family, res->ai_socktype | SOCK_CLOEXEC, res->ai_protocol);
  if (fd < 0)
  {
    freeaddrinfo(res);
    return -1;
  }
  if (connect(fd, res->ai_addr, res->ai_addrlen) < 0)
  {
    close(fd);
    freeaddrinfo(res);
    return -1;
  }
  freeaddrinfo(res);

  for (attempt = 0; attempt <= cfg->retries && result == -1; attempt++)
  {
    long long deadline = now_ms() + cfg->timeout_ms;

    if (send(fd, req, rl, 0) < 0)
      break;
    for (;;)
    {
      struct pollfd pfd = { fd, POLLIN, 0 };
      long long left = deadline - now_ms();
      ssize_t got;
      int rc;

      if (left <= 0)
        break;
      rc = poll(&pfd, 1, (int)left);
      if (rc < 0 && errno == EINTR)
        continue;
      if (rc <= 0)
        break;
      got = recv(fd, rsp, sizeof(rsp), 0);
      if (got <= 0)
      {
        if (got < 0 && (errno == ECONNREFUSED))
          goto out;
        continue;
      }
      rc = parse_response(rsp, (size_t)got, reqid, out, n > 16 ? n : 16, nout);
      if (rc == -2)
        continue;                 /* not ours */
      result = rc;                /* -1 malformed -> stays -1 and we retry */
      break;
    }
  }
out:
  close(fd);
  return result;
}

int
snmp_get(const snmp_cfg_t *cfg, const snmp_oid_t *oids, int n, snmp_var_t *out)
{
  snmp_var_t tmp[32];
  int nout = 0, rc, i, k;

  if (n > 24)
    return -1;
  rc = transact(cfg, 0xa0, oids, n, tmp, &nout);
  if (rc < 0)
    return rc;
  for (i = 0; i < n; i++)
  {
    memset(&out[i], 0, sizeof(out[i]));
    out[i].oid = oids[i];
    for (k = 0; k < nout; k++)
      if (tmp[k].oid.n == oids[i].n &&
          !memcmp(tmp[k].oid.arcs, oids[i].arcs, sizeof(uint32_t) * (size_t)oids[i].n))
      {
        out[i] = tmp[k];
        break;
      }
  }
  return rc;
}

int
snmp_getnext(const snmp_cfg_t *cfg, const snmp_oid_t *oid, snmp_var_t *out)
{
  snmp_var_t tmp[16];
  int nout = 0, rc;

  rc = transact(cfg, 0xa1, oid, 1, tmp, &nout);
  if (rc < 0)
    return rc;
  if (nout < 1)
    return -1;
  *out = tmp[0];
  return rc;
}
