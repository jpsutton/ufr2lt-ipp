/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * CPCA over HTTP, written from spec/06-transport-and-status.md.
 */
#include "cpca_http.h"
#include "net.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void
put_be16(uint8_t *p, unsigned v)
{
  p[0] = (uint8_t)(v >> 8);
  p[1] = (uint8_t)v;
}

static void
put_be32(uint8_t *p, uint32_t v)
{
  p[0] = (uint8_t)(v >> 24);
  p[1] = (uint8_t)(v >> 16);
  p[2] = (uint8_t)(v >> 8);
  p[3] = (uint8_t)v;
}

size_t
cpca_build_get(uint8_t *buf, size_t cap, unsigned seq, const uint32_t *objs, int nobj,
               const uint16_t *attrs, int nattr)
{
  size_t pl = 2 + 4 + 4 * (size_t)nobj + 2 + 2 * (size_t)nattr, off, i;

  if (cap < 20 + pl)
    return 0;
  memset(buf, 0, 20);
  buf[0] = 0xCD;
  buf[1] = 0xCA;
  buf[2] = 0x10;
  buf[3] = 0x04;                       /* request */
  put_be16(buf + 4, 0x0066);           /* Get attributes */
  put_be16(buf + 6, seq);
  put_be16(buf + 8, (unsigned)pl);
  /* management channel: data1 and data2 are 0 (spec 06, device-tested vector) */
  off = 20;
  put_be16(buf + off, 0x01ec);
  off += 2;
  put_be32(buf + off, (uint32_t)nobj);
  off += 4;
  for (i = 0; i < (size_t)nobj; i++, off += 4)
    put_be32(buf + off, objs[i]);
  put_be16(buf + off, (unsigned)nattr);
  off += 2;
  for (i = 0; i < (size_t)nattr; i++, off += 2)
    put_be16(buf + off, attrs[i]);
  return off;
}

void
cpca_http_build_request(cbuf_t *out, const char *host, const uint8_t *msg, size_t msglen,
                        const char *boundary, const char *cid, const char *ns)
{
  cbuf_t body, hdr;
  char line[512];

  cbuf_init(&body);
  cbuf_init(&hdr);

  /* body, byte for byte as observed: an extra empty line, then the parts */
  cbuf_put(&body, "\r\n", 2);
  snprintf(line, sizeof(line), "--%s\r\n", boundary);
  cbuf_put(&body, line, strlen(line));
  cbuf_put(&body,
           "Content-Type: application/xop+xml;charset=UTF-8;type=\"application/soap+xml\"\r\n"
           "Content-Transfer-Encoding: binary\r\n"
           "Content-ID: <soap@soap>\r\n\r\n",
           strlen("Content-Type: application/xop+xml;charset=UTF-8;type=\"application/soap+xml\"\r\n"
                  "Content-Transfer-Encoding: binary\r\n"
                  "Content-ID: <soap@soap>\r\n\r\n"));
  snprintf(line, sizeof(line),
           "<?xml version=\"1.0\"?>\n"
           "<SOAP-ENV:Envelope xmlns:SOAP-ENV=\"http://schemas.xmlsoap.org/soap/envelope/\" "
           "xmlns:xop=\"http://www.w3.org/2004/08/xop/include\" "
           "xmlns:cpca=\"http://%s/cpca-capt/%s\" "
           "SOAP-ENV:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\">"
           "<SOAP-ENV:Header/><SOAP-ENV:Body><cpca:CpcaMessage><cpca:CpcaData>"
           "<xop:Include href=\"cid:%s\"/></cpca:CpcaData></cpca:CpcaMessage>"
           "</SOAP-ENV:Body></SOAP-ENV:Envelope>\n",
           host, ns, cid);
  cbuf_put(&body, line, strlen(line));
  /* the boundary line after the XML part must follow CR LF: a bare LF gives HTTP 500 */
  snprintf(line, sizeof(line),
           "\r\n--%s\r\nContent-Type: application/octet-stream\r\n"
           "Content-Transfer-Encoding: binary\r\nContent-ID: <%s>\r\n\r\n",
           boundary, cid);
  cbuf_put(&body, line, strlen(line));
  cbuf_put(&body, msg, msglen);
  snprintf(line, sizeof(line), "\r\n--%s--", boundary);
  cbuf_put(&body, line, strlen(line));

  snprintf(line, sizeof(line),
           "POST /cpca-capt HTTP/1.1\r\nHost: %s\r\n"
           "Content-Type: Multipart/Related;boundary=%s;type=\"application/xop+xml\";"
           "start=\"<soap@soap>\";start-info=\"application/soap+xml\"\r\n"
           "Content-Length: %zu\r\n\r\n",
           host, boundary, body.len);
  cbuf_put(out, line, strlen(line));
  cbuf_put(out, body.data, body.len);
  cbuf_free(&body);
  cbuf_free(&hdr);
}

long
cpca_http_find_message(const uint8_t *resp, size_t len, const uint8_t **msg)
{
  size_t i;
  static const char marker[] = "Content-Type: application/binary";

  /* the CPCA message is the data of the part with Content-Type: application/binary */
  for (i = 0; i + sizeof(marker) < len; i++)
    if (!memcmp(resp + i, marker, sizeof(marker) - 1))
    {
      size_t j;

      for (j = i; j + 4 <= len; j++)
        if (!memcmp(resp + j, "\r\n\r\n", 4))
        {
          size_t s = j + 4, pl;

          if (len - s < 20 || resp[s] != 0xCD || resp[s + 1] != 0xCA)
            return -1;
          pl = (size_t)resp[s + 8] << 8 | resp[s + 9];
          if (s + 20 + pl > len)
            return -1;          /* incomplete: keep reading */
          *msg = resp + s;
          return (long)(20 + pl);
        }
      return -1;
    }

  /* Search after the HTTP headers for a response header: CD CA 10 01 */
  for (i = 0; i + 20 <= len; i++)
    if (resp[i] == 0xCD && resp[i + 1] == 0xCA && resp[i + 2] == 0x10 && resp[i + 3] == 0x01)
    {
      size_t pl = (size_t)resp[i + 8] << 8 | resp[i + 9];

      if (i + 20 + pl > len)
        return -1;
      *msg = resp + i;
      return (long)(20 + pl);
    }
  return -1;
}

int
cpca_parse_registration(const uint8_t *msg, size_t len, ufr_reg_t *reg)
{
  const uint8_t *p;
  size_t n, off = 0;
  unsigned nobj, i, nattr, a;
  int16_t dev[12];
  int k, found = 0;

  if (len < 22 || msg[0] != 0xCD || msg[1] != 0xCA)
    return -1;
  if ((unsigned)(msg[4] << 8 | msg[5]) != 0x0066)
    return -1;
  p = msg + 20;
  n = len - 20;
  if (n < 2)
    return -1;
  nobj = (unsigned)(p[0] << 8 | p[1]);
  off = 2;
  for (i = 0; i < nobj; i++)
  {
    uint32_t id;

    if (n - off < 6)
      return -1;
    id = (uint32_t)p[off] << 24 | (uint32_t)p[off + 1] << 16 | (uint32_t)p[off + 2] << 8 |
         p[off + 3];
    nattr = (unsigned)(p[off + 4] << 8 | p[off + 5]);
    off += 6;
    for (a = 0; a < nattr; a++)
    {
      unsigned aid, alen;

      if (n - off < 4)
        return -1;
      aid = (unsigned)(p[off] << 8 | p[off + 1]);
      alen = (unsigned)(p[off + 2] << 8 | p[off + 3]);
      off += 4;
      if (n - off < alen)
        return -1;
      if (id == 0x259 && aid == 0x0965 && alen >= 4 + 24)
      {
        for (k = 0; k < 12; k++)
          dev[k] = (int16_t)(p[off + 4 + 2 * k] << 8 | p[off + 5 + 2 * k]);
        found = 1;
      }
      off += alen;
    }
  }
  if (!found)
    return -1;

  /* device order is K, C, M, Y; planes use K, Y, M, C ("order trap") */
  memset(reg, 0, sizeof(*reg));
  for (k = 0; k < 3; k++)
  {
    reg->gap[0][k] = dev[0 + k];      /* K */
    reg->gap[3][k] = dev[3 + k];      /* C */
    reg->gap[2][k] = dev[6 + k];      /* M */
    reg->gap[1][k] = dev[9 + k];      /* Y */
  }
  reg->valid = 1;
  return 0;
}

int
ufr_cpca_read_registration(const char *host, int port, int timeout_ms, ufr_reg_t *reg,
                             char *err, size_t errsz)
{
  ufr_net_cfg_t cfg;
  ufr_conn_t *c;
  uint8_t msg[128];
  size_t ml;
  static const uint32_t objs[1] = { 0x259 };
  static const uint16_t attrs[1] = { 0x0965 };
  cbuf_t req, resp;
  uint8_t buf[4096];
  int e = 0, rc = -1;
  const uint8_t *m;
  long mlen;

  memset(reg, 0, sizeof(*reg));
  ufr_net_defaults(&cfg);
  snprintf(cfg.host, sizeof(cfg.host), "%s", host);
  cfg.port = port > 0 ? port : 80;
  cfg.connect_timeout_ms = timeout_ms;
  cfg.write_timeout_ms = timeout_ms;
  cfg.idle_timeout_ms = timeout_ms;
  cfg.retries = 0;

  c = ufr_conn_open(&cfg, &e);
  if (!c)
  {
    snprintf(err, errsz, "cannot connect to %s:%d for registration (%s)", host, cfg.port,
             strerror(e));
    return -1;
  }
  ml = cpca_build_get(msg, sizeof(msg), 1, objs, 1, attrs, 1);
  cbuf_init(&req);
  cbuf_init(&resp);
  cpca_http_build_request(&req, host, msg, ml, "canonboundary7110", "reg1@cpca", "admin");
  if (ufr_conn_write(c, req.data, req.len) != 0)
  {
    snprintf(err, errsz, "write failed (%s)", strerror(errno));
    goto done;
  }
  for (;;)
  {
    long n = ufr_conn_read(c, buf, sizeof(buf), timeout_ms);

    if (n < 0)
    {
      if (resp.len == 0)
      {
        snprintf(err, errsz, "no HTTP response (%s)", strerror(errno));
        goto done;
      }
      break;
    }
    if (n == 0)
      break;
    cbuf_put(&resp, buf, (size_t)n);
    if (resp.len > (1 << 20))
      break;
    /* stop early once the CPCA message is complete */
    if (cpca_http_find_message(resp.data, resp.len, &m) > 0)
      break;
  }
  mlen = cpca_http_find_message(resp.data, resp.len, &m);
  if (mlen < 0)
  {
    snprintf(err, errsz, "no CPCA message in the reply");
    goto done;
  }
  if (cpca_parse_registration(m, (size_t)mlen, reg) != 0)
  {
    snprintf(err, errsz, "registration attribute missing from the reply");
    goto done;
  }
  rc = 0;

done:
  cbuf_free(&req);
  cbuf_free(&resp);
  ufr_conn_close(c);
  return rc;
}

static pthread_mutex_t cache_lock = PTHREAD_MUTEX_INITIALIZER;
static ufr_reg_t cache_reg;
static time_t cache_time;
static char cache_host[256];

void
ufr_cpca_registration_cached(const char *host, int port, int timeout_ms, int ttl_s,
                               ufr_reg_t *reg)
{
  char err[160];
  time_t now = time(NULL);

  pthread_mutex_lock(&cache_lock);
  if (cache_reg.valid && !strcmp(cache_host, host) && now - cache_time < ttl_s)
  {
    *reg = cache_reg;
    pthread_mutex_unlock(&cache_lock);
    return;
  }
  pthread_mutex_unlock(&cache_lock);

  if (ufr_cpca_read_registration(host, port, timeout_ms, reg, err, sizeof(err)) != 0)
  {
    memset(reg, 0, sizeof(*reg));
    pthread_mutex_lock(&cache_lock);
    cache_reg.valid = 0;               /* never reuse stale values */
    pthread_mutex_unlock(&cache_lock);
    return;
  }
  pthread_mutex_lock(&cache_lock);
  cache_reg = *reg;
  cache_time = now;
  snprintf(cache_host, sizeof(cache_host), "%s", host);
  pthread_mutex_unlock(&cache_lock);
}

/* ------------------------------------------------------------------ */
/* Generic management call and tone curves                             */
/* ------------------------------------------------------------------ */

size_t
cpca_build_request(uint8_t *buf, size_t cap, unsigned cmd, unsigned seq, const uint8_t *payload,
                   size_t plen)
{
  if (cap < 20 + plen || plen > 65535)
    return 0;
  memset(buf, 0, 20);
  buf[0] = 0xCD;
  buf[1] = 0xCA;
  buf[2] = 0x10;
  buf[3] = 0x04;
  put_be16(buf + 4, cmd);
  put_be16(buf + 6, seq);
  put_be16(buf + 8, (unsigned)plen);
  if (plen)
    memcpy(buf + 20, payload, plen);
  return 20 + plen;
}

int
cpca_call(const char *host, int port, int timeout_ms, unsigned cmd, unsigned seq,
          const uint8_t *payload, size_t plen, cbuf_t *out, char *err, size_t errsz)
{
  ufr_net_cfg_t cfg;
  ufr_conn_t *c;
  uint8_t msg[256], buf[16384];
  size_t ml;
  cbuf_t req, resp;
  int e = 0, rc = -1;
  const uint8_t *m;
  long mlen;

  ml = cpca_build_request(msg, sizeof(msg), cmd, seq, payload, plen);
  if (!ml)
  {
    snprintf(err, errsz, "request too large");
    return -1;
  }
  ufr_net_defaults(&cfg);
  snprintf(cfg.host, sizeof(cfg.host), "%s", host);
  cfg.port = port > 0 ? port : 80;
  cfg.connect_timeout_ms = timeout_ms;
  cfg.write_timeout_ms = timeout_ms;
  cfg.idle_timeout_ms = timeout_ms;
  cfg.retries = 0;
  c = ufr_conn_open(&cfg, &e);
  if (!c)
  {
    snprintf(err, errsz, "cannot connect to %s:%d (%s)", host, cfg.port, strerror(e));
    return -1;
  }
  cbuf_init(&req);
  cbuf_init(&resp);
  cpca_http_build_request(&req, host, msg, ml, "canonboundary7110", "call@cpca", cmd == 0x0031 ? "resource" : "admin");
  if (ufr_conn_write(c, req.data, req.len) != 0)
  {
    snprintf(err, errsz, "write failed (%s)", strerror(errno));
    goto done;
  }
  for (;;)
  {
    long n = ufr_conn_read(c, buf, sizeof(buf), timeout_ms);

    if (n < 0)
    {
      if (resp.len == 0)
      {
        snprintf(err, errsz, "no HTTP response (%s)", strerror(errno));
        goto done;
      }
      break;
    }
    if (n == 0)
      break;
    cbuf_put(&resp, buf, (size_t)n);
    if (resp.len > (4 << 20))
      break;
    if (cpca_http_find_message(resp.data, resp.len, &m) > 0)
      break;
  }
  mlen = cpca_http_find_message(resp.data, resp.len, &m);
  if (mlen < 0)
  {
    snprintf(err, errsz, "no complete CPCA message in the reply");
    goto done;
  }
  cbuf_put(out, m, (size_t)mlen);
  rc = 0;

done:
  cbuf_free(&req);
  cbuf_free(&resp);
  ufr_conn_close(c);
  return rc;
}

#define CURVE_OBJECT 0xf3000000u

static void
be32w(uint8_t *p, uint32_t v)
{
  put_be32(p, v);
}

int
ufr_cpca_read_tone_curves(const char *host, int port, int timeout_ms, ufr_curves_t *out,
                            uint8_t stamp[8], const uint8_t *known_stamp, char *err, size_t errsz)
{
  static const uint8_t list_req[18] = { 0x00, 0x00, 0x01, 0xec, 0x01, 0x03, 0xf5, 0x17, 0x00,
                                        0x00, 0x07, 0xdd, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
  cbuf_t r;
  uint8_t pl[32];
  int rc = -1, k, i;
  const uint8_t *p;
  size_t n, off;

  /* 1. List objects (reply: object ids f3000000 and f3000001) */
  cbuf_init(&r);
  if (cpca_call(host, port, timeout_ms, 0x0072, 1, list_req, sizeof(list_req), &r, err, errsz))
    goto done;
  cbuf_free(&r);

  /* 2. Get attributes 0x00b2, 0x00b4, 0x2d5a of the curve object; 0x00b4 = calibration time */
  pl[0] = 0x01; pl[1] = 0xec;
  be32w(pl + 2, 1);
  be32w(pl + 6, CURVE_OBJECT);
  put_be16(pl + 10, 3);
  put_be16(pl + 12, 0x00b2);
  put_be16(pl + 14, 0x00b4);
  put_be16(pl + 16, 0x2d5a);
  cbuf_init(&r);
  if (cpca_call(host, port, timeout_ms, 0x0066, 2, pl, 18, &r, err, errsz))
    goto done;
  memset(stamp, 0, 8);
  p = r.data + 20;
  n = r.len - 20;
  if (n >= 2)
  {
    unsigned nobj = (unsigned)(p[0] << 8 | p[1]);

    off = 2;
    while (nobj-- && n - off >= 6)
    {
      unsigned na = (unsigned)(p[off + 4] << 8 | p[off + 5]);

      off += 6;
      while (na-- && n - off >= 4)
      {
        unsigned aid = (unsigned)(p[off] << 8 | p[off + 1]), alen = (unsigned)(p[off + 2] << 8 | p[off + 3]);

        off += 4;
        if (n - off < alen)
          break;
        if (aid == 0x00b4 && alen == 8)
          memcpy(stamp, p + off, 8);
        off += alen;
      }
    }
  }
  cbuf_free(&r);
  if (known_stamp && !memcmp(known_stamp, stamp, 8))
    return 2;                              /* not recalibrated: nothing to download */

  /* 3. Acquire the resource: the object id, then 4 x 1024 big-endian u16 */
  be32w(pl, CURVE_OBJECT);
  cbuf_init(&r);
  if (cpca_call(host, port, timeout_ms, 0x0031, 3, pl, 4, &r, err, errsz))
    goto done;
  if (r.len < 20 + 4 + 8192)
  {
    snprintf(err, errsz, "tone curve reply too short (%zu bytes)", r.len);
    goto done;
  }
  p = r.data + 20 + 4;
  for (k = 0; k < 4; k++)
    for (i = 0; i < 1024; i++)
    {
      size_t o = (size_t)(k * 1024 + i) * 2;

      out->v[k][i] = (uint16_t)(p[o] << 8 | p[o + 1]);
    }
  if (!ufr_curves_valid(out))
  {
    snprintf(err, errsz, "downloaded tone curves are not plausible");
    goto done;
  }
  rc = 0;

done:
  cbuf_free(&r);
  return rc;
}

static pthread_mutex_t curve_lock = PTHREAD_MUTEX_INITIALIZER;
static ufr_curves_t curve_cache;
static uint8_t curve_stamp[8];
static int curve_have;
static time_t curve_checked;
static char curve_host[256];
static char curve_err[200];

const char *
ufr_cpca_curves_last_error(void)
{
  return curve_err;
}

int
ufr_cpca_curves_cached(const char *host, int port, int timeout_ms, int ttl_s, ufr_curves_t *out)
{
  char err[160];
  ufr_curves_t fresh;
  uint8_t stamp[8];
  time_t now = time(NULL);
  int rc;

  pthread_mutex_lock(&curve_lock);
  if (curve_have && !strcmp(curve_host, host) && now - curve_checked < ttl_s)
  {
    *out = curve_cache;
    pthread_mutex_unlock(&curve_lock);
    return 0;
  }
  pthread_mutex_unlock(&curve_lock);

  pthread_mutex_lock(&curve_lock);
  {
    uint8_t known[8];
    int use_known = curve_have && !strcmp(curve_host, host);

    memcpy(known, curve_stamp, 8);
    pthread_mutex_unlock(&curve_lock);
    rc = ufr_cpca_read_tone_curves(host, port, timeout_ms, &fresh, stamp, use_known ? known : NULL,
                                     err, sizeof(err));
  }
  pthread_mutex_lock(&curve_lock);
  snprintf(curve_err, sizeof(curve_err), "%s", rc == 0 || rc == 2 ? "" : err);
  if (rc == 2)
  {
    curve_checked = now;
    *out = curve_cache;
    pthread_mutex_unlock(&curve_lock);
    return 0;
  }
  if (rc == 0)
  {
    curve_cache = fresh;
    memcpy(curve_stamp, stamp, 8);
    snprintf(curve_host, sizeof(curve_host), "%s", host);
    curve_have = 1;
    curve_checked = now;
    *out = curve_cache;
    pthread_mutex_unlock(&curve_lock);
    return 0;
  }
  if (curve_have && !strcmp(curve_host, host))
  {
    /* the curves only change at a recalibration: keep using the last good ones */
    *out = curve_cache;
    curve_checked = now - ttl_s + 30;      /* look again in 30 s */
    pthread_mutex_unlock(&curve_lock);
    return 0;
  }
  pthread_mutex_unlock(&curve_lock);
  ufr_curves_builtin(out);
  return 1;
}
