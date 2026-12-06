/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Registration read over CPCA/HTTP against a mock device (spec 06, 11 section 8). */
#define _GNU_SOURCE
#include "../src/cpca_http.h"
#include "sha256.h"
#include "testgen.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static int failures;

#define CHECK(c, ...) do { if (!(c)) { failures++; printf("FAIL: "); \
  printf(__VA_ARGS__); printf("\n"); } } while (0)

typedef struct
{
  int lfd, port, mode;      /* mode 1: garbage reply, 2: zero reg (all zero values) */
  int req_ok;
  char host[64];
} mock_t;

static void
be16(uint8_t *p, unsigned v)
{
  p[0] = (uint8_t)(v >> 8);
  p[1] = (uint8_t)v;
}

static void *
srv(void *arg)
{
  mock_t *m = arg;
  int fd = accept(m->lfd, NULL, NULL);
  char buf[16384];
  size_t got = 0, hdr_end = 0, clen = 0;

  if (fd < 0)
    return NULL;
  for (;;)
  {
    ssize_t n = recv(fd, buf + got, sizeof(buf) - got - 1, 0);
    char *he;

    if (n <= 0)
      break;
    got += (size_t)n;
    buf[got] = 0;
    he = strstr(buf, "\r\n\r\n");
    if (he)
    {
      char *cl = strstr(buf, "Content-Length: ");

      hdr_end = (size_t)(he - buf) + 4;
      clen = cl ? (size_t)atol(cl + 16) : 0;
      if (got >= hdr_end + clen)
        break;
    }
  }

  /* validate request structure */
  m->req_ok = !strncmp(buf, "POST /cpca-capt HTTP/1.1\r\n", 26) &&
              strstr(buf, "Content-Type: Multipart/Related;boundary=") &&
              strstr(buf, "<xop:Include href=\"cid:") &&
              memcmp(buf + hdr_end, "\r\n--", 4) == 0 &&
              strstr(buf + hdr_end, "</SOAP-ENV:Envelope>\n\r\n--") != NULL;
  {
    const uint8_t *msg = NULL;
    size_t i;
    uint8_t *b = (uint8_t *)buf;

    for (i = hdr_end; i + 20 < got; i++)
      if (b[i] == 0xCD && b[i + 1] == 0xCA)
      {
        msg = b + i;
        break;
      }
    m->req_ok = m->req_ok && msg && msg[2] == 0x10 && msg[3] == 0x04 && msg[4] == 0x00 &&
                msg[5] == 0x66 && msg[6] == 0x00 && msg[7] == 0x01 && msg[10] == 0 &&
                msg[11] == 0 &&
                /* payload: 01 ec | 1 object 0x259 | 1 attr 0x0965 */
                msg[20] == 0x01 && msg[21] == 0xec && msg[25] == 0x01 && msg[26] == 0x00 &&
                msg[27] == 0x00 && msg[28] == 0x02 && msg[29] == 0x59 && msg[30] == 0x00 &&
                msg[31] == 0x01 && msg[32] == 0x09 && msg[33] == 0x65;
  }

  {
    uint8_t body[512], resp[1024];
    size_t bl = 0, rl;
    /* device order K, C, M, Y */
    static const int16_t dev[12] = { 5, -4, -5, 90, 46, 29, 42, -15, -20, -330, -263, -331 };
    uint8_t cp[20 + 2 + 4 + 2 + 2 + 2 + 4 + 24];
    int i;
    size_t off = 0;
    char hdr[256];

    memset(cp, 0, sizeof(cp));
    cp[0] = 0xCD; cp[1] = 0xCA; cp[2] = 0x10; cp[3] = 0x01;
    be16(cp + 4, 0x0066);
    be16(cp + 6, 1);
    be16(cp + 8, (unsigned)(sizeof(cp) - 20));
    off = 20;
    be16(cp + off, 1); off += 2;                       /* objects */
    cp[off++] = 0; cp[off++] = 0; cp[off++] = 0x02; cp[off++] = 0x59;
    be16(cp + off, 1); off += 2;                       /* attrs */
    be16(cp + off, 0x0965); off += 2;
    be16(cp + off, 28); off += 2;
    cp[off++] = 0; cp[off++] = 0; cp[off++] = 0x02; cp[off++] = 0xf4;
    for (i = 0; i < 12; i++, off += 2)
      be16(cp + off, m->mode == 2 ? 0 : (unsigned)(uint16_t)dev[i]);

    if (m->mode == 1)
      bl = (size_t)snprintf((char *)body, sizeof(body), "garbage");
    else
    {
      bl = (size_t)snprintf((char *)body, sizeof(body),
                            "\r\n--B\r\nContent-Type: application/xop+xml\r\n\r\n<x/>\r\n--B\r\n"
                            "Content-Type: application/binary\r\n\r\n");
      memcpy(body + bl, cp, sizeof(cp));
      bl += sizeof(cp);
      bl += (size_t)snprintf((char *)body + bl, sizeof(body) - bl, "\r\n--B--");
    }
    rl = (size_t)snprintf(hdr, sizeof(hdr),
                          "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: %zu\r\n\r\n", bl);
    memcpy(resp, hdr, rl);
    memcpy(resp + rl, body, bl);
    send(fd, resp, rl + bl, 0);
  }
  close(fd);
  return NULL;
}

static void
run(int mode, const char *name, int expect_ok, int expect_zero)
{
  mock_t m;
  struct sockaddr_in a;
  socklen_t l = sizeof(a);
  pthread_t th;
  ufr_reg_t reg, want;
  char err[160] = "";
  int rc;

  memset(&m, 0, sizeof(m));
  m.mode = mode;
  m.lfd = socket(AF_INET, SOCK_STREAM, 0);
  memset(&a, 0, sizeof(a));
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  bind(m.lfd, (struct sockaddr *)&a, sizeof(a));
  listen(m.lfd, 2);
  getsockname(m.lfd, (struct sockaddr *)&a, &l);
  m.port = ntohs(a.sin_port);
  pthread_create(&th, NULL, srv, &m);

  rc = ufr_cpca_read_registration("127.0.0.1", m.port, 2000, &reg, err, sizeof(err));
  pthread_join(th, NULL);
  close(m.lfd);

  CHECK(m.req_ok, "%s: mock device did not like the request", name);
  CHECK((rc == 0) == expect_ok, "%s: rc=%d err='%s'", name, rc, err);
  if (expect_ok)
  {
    gen_test_reg(&want);
    if (expect_zero)
      memset(want.gap, 0, sizeof(want.gap));
    CHECK(reg.valid && !memcmp(reg.gap, want.gap, sizeof(want.gap)),
          "%s: values differ (order trap?)", name);
  }
  printf("ok   %s\n", name);
}

static void
unhexs(const char *h, uint8_t *out, size_t *n)
{
  size_t i = 0;

  for (; h[0] && h[1]; h += 2)
  {
    unsigned v;

    if (h[0] == ' ')
    {
      h--;
      continue;
    }
    sscanf(h, "%2x", &v);
    out[i++] = (uint8_t)v;
  }
  *n = i;
}

/* Device-tested reference vectors of spec 06 (amendment 2) */
static void
reference_vectors(void)
{
  uint8_t msg[64], want[64], reply[1024], resp[2048];
  size_t ml, wl, rl, n;
  static const uint32_t objs[1] = { 0x259 };
  static const uint16_t attrs[1] = { 0x0965 };
  cbuf_t req;
  sha256_t sh;
  char hex[65], cl[32];
  const uint8_t *m;
  long mlen;
  ufr_reg_t reg, want_reg;

  ml = cpca_build_get(msg, sizeof(msg), 1, objs, 1, attrs, 1);
  unhexs("cdca1004 0066 0001 000e 00000000 00000000 0000 01ec 00000001 00000259 0001 0965", want, &wl);
  CHECK(ml == 34 && ml == wl && !memcmp(msg, want, ml), "reference request message (%zu bytes)", ml);

  cbuf_init(&req);
  cpca_http_build_request(&req, "192.168.0.15", msg, ml, "B", "x@y", "admin");
  snprintf(cl, sizeof(cl), "Content-Length: 723\r\n");
  CHECK(req.len == 917, "reference HTTP request length %zu (want 917)", req.len);
  CHECK(memmem(req.data, req.len, cl, strlen(cl)) != NULL, "Content-Length: 723");
  sha256_init(&sh);
  sha256_update(&sh, req.data, req.len);
  sha256_hex(&sh, hex);
  CHECK(!strcmp(hex, "08c6a27186fc763d8dd7530b36b56bcc183f334382cd8dd56b0801ad0c7dfde7"),
        "reference HTTP request SHA-256 %s", hex);
  cbuf_free(&req);

  /* tone-curve acquire: /resource namespace, 910 bytes (spec 06 amendment 7) */
  {
    static const uint8_t id[4] = { 0xf3, 0, 0, 0 };
    uint8_t m2[64], w2[64];
    size_t l2 = cpca_build_request(m2, sizeof(m2), 0x0031, 3, id, 4), wl2;
    cbuf_t r2;
    sha256_t s2;
    char h2[65];

    unhexs("cdca1004 0031 0003 0004 00000000 00000000 0000 f3000000", w2, &wl2);
    CHECK(l2 == wl2 && !memcmp(m2, w2, l2), "acquire request message");
    cbuf_init(&r2);
    cpca_http_build_request(&r2, "192.168.0.15", m2, l2, "B", "x@y", "resource");
    CHECK(r2.len == 910, "acquire HTTP request length %zu (want 910)", r2.len);
    CHECK(memmem(r2.data, r2.len, "Content-Length: 716\r\n", 21) != NULL, "Content-Length: 716");
    sha256_init(&s2);
    sha256_update(&s2, r2.data, r2.len);
    sha256_hex(&s2, h2);
    CHECK(!strcmp(h2, "c2432d1a128e694a9da8a0a8931a311d2606bfbcab9de8b1f30c84da9129e347"),
          "acquire request SHA-256 %s", h2);
    cbuf_free(&r2);
  }

  /* device reply: no Content-Length, long boundary, binary part */
  unhexs("cdca1001 0066 0001 0028 00000000 00000000 0000 0001 00000259 0001 0965 001c 000002f4 "
         "0005 fffc fffb 005a 002e 001d 002a fff1 ffec feb6 fef9 feb5", reply, &rl);
  CHECK(rl == 60, "reply vector is 60 bytes (%zu)", rl);
  n = (size_t)snprintf((char *)resp, sizeof(resp),
       "HTTP/1.1 200 OK\r\nAccept-Ranges: bytes\r\nConnection: close\r\n"
       "Content-Type: Multipart/Related; boundary=___Canon_MIME_Boundary004399___; "
       "type=\"application/xop+xml\"; start=\"<SoapEnvelopePart@>\"; start-info=\"application/soap+xml\"\r\n\r\n"
       "--___Canon_MIME_Boundary004399___\r\nContent-Type: application/xop+xml\r\n"
       "Content-ID: <SoapEnvelopePart@>\r\n\r\n<soap/>\r\n"
       "--___Canon_MIME_Boundary004399___\r\nContent-Type: application/binary\r\n"
       "Content-Transfer-Encoding: binary\r\nContent-ID: <1234@192.168.0.15>\r\n\r\n");
  memcpy(resp + n, reply, rl);
  n += rl;
  n += (size_t)snprintf((char *)resp + n, sizeof(resp) - n, "\r\n--___Canon_MIME_Boundary004399___--");
  mlen = cpca_http_find_message(resp, n, &m);
  CHECK(mlen == 60 && !memcmp(m, reply, 60), "reply: binary part located (%ld)", mlen);
  CHECK(cpca_parse_registration(m, (size_t)mlen, &reg) == 0, "reply: registration decodes");
  gen_test_reg(&want_reg);
  CHECK(!memcmp(reg.gap, want_reg.gap, sizeof(reg.gap)), "reply: values K,Y,M,C = spec 11 section 8.3");
  printf("ok   device-tested reference vectors (request 917 bytes, reply 60 bytes)\n");
}

/* ---- scripted device for the tone-curve download (list, get attributes, acquire) ---- */
typedef struct
{
  int lfd, port, conns;
  int cmds[8];
  int n;
  uint8_t stamp[8];
} cmock_t;

static void *
curve_srv(void *arg)
{
  cmock_t *m = arg;
  int i;

  for (i = 0; i < m->conns; i++)
  {
    int fd = accept(m->lfd, NULL, NULL);
    char buf[16384];
    size_t got = 0, hdr_end = 0, clen = 0;
    const uint8_t *msg = NULL;
    size_t k;
    uint8_t *resp;
    unsigned cmd;

    if (fd < 0)
      break;
    for (;;)
    {
      ssize_t r = recv(fd, buf + got, sizeof(buf) - got - 1, 0);
      char *he;

      if (r <= 0)
        break;
      got += (size_t)r;
      buf[got] = 0;
      he = strstr(buf, "\r\n\r\n");
      if (he)
      {
        char *cl = strstr(buf, "Content-Length: ");

        hdr_end = (size_t)(he - buf) + 4;
        clen = cl ? (size_t)atol(cl + 16) : 0;
        if (got >= hdr_end + clen)
          break;
      }
    }
    for (k = hdr_end; k + 20 < got; k++)
      if ((uint8_t)buf[k] == 0xCD && (uint8_t)buf[k + 1] == 0xCA)
      {
        msg = (const uint8_t *)buf + k;
        break;
      }
    cmd = msg ? (unsigned)(msg[4] << 8 | msg[5]) : 0;
    m->cmds[m->n++] = (int)cmd;
    resp = calloc(1, 20000);
    {
      size_t pl = 0, hl;
      char hdr[160];
      uint8_t *pay = resp + 20 + 400;     /* payload built after a gap, then moved */
      uint8_t *body = malloc(20000);
      size_t bl;
      int j;

      if (cmd == 0x72)
      {
        be16(pay, 2);
        pay[2] = 0xf3; pay[6] = 0xf3; pay[9] = 1;
        pl = 10;
      }
      else if (cmd == 0x66)
      {
        be16(pay, 1);
        pay[2] = 0xf3;
        be16(pay + 6, 2);
        be16(pay + 8, 0x00b2); be16(pay + 10, 4);
        be16(pay + 16, 0x00b4); be16(pay + 18, 8);
        memcpy(pay + 20, m->stamp, 8);
        pl = 28;
      }
      else if (cmd == 0x31 && !strstr(buf, "/cpca-capt/resource"))
      {
        pl = (size_t)-1;                 /* the device answers with an empty binary part */
      }
      else if (cmd == 0x31)
      {
        ufr_curves_t cv;
        int c, t;

        ufr_curves_identity(&cv);              /* distinguishable from the fallback */
        pay[0] = 0xf3;
        for (c = 0; c < 4; c++)
          for (t = 0; t < 1024; t++)
            be16(pay + 4 + (c * 1024 + t) * 2, (unsigned)((t * (t + c * 64)) / (1023 + c * 64)));
        pl = 4 + 8192;
      }
      resp[0] = 0xCD; resp[1] = 0xCA; resp[2] = 0x10; resp[3] = 0x01;
      be16(resp + 4, cmd);
      be16(resp + 6, msg ? (unsigned)(msg[6] << 8 | msg[7]) : 0);
      bl = (size_t)snprintf((char *)body, 20000,
                            "\r\n--B\r\nContent-Type: application/xop+xml\r\n\r\n<x/>\r\n--B\r\n"
                            "Content-Type: application/binary\r\n\r\n");
      if (pl != (size_t)-1)
      {
        be16(resp + 8, (unsigned)pl);
        memmove(resp + 20, pay, pl);
        memcpy(body + bl, resp, 20 + pl);
        bl += 20 + pl;
      }
      bl += (size_t)snprintf((char *)body + bl, 20000 - bl, "\r\n--B--");
      hl = (size_t)snprintf(hdr, sizeof(hdr), "HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n");
      send(fd, hdr, hl, 0);
      for (j = 0; (size_t)j < bl; j += 4096)
        send(fd, body + j, bl - (size_t)j > 4096 ? 4096 : bl - (size_t)j, 0);
      free(body);
    }
    free(resp);
    close(fd);
  }
  return NULL;
}

static void
curve_test(void)
{
  cmock_t m;
  struct sockaddr_in a;
  socklen_t l = sizeof(a);
  pthread_t th;
  ufr_curves_t cv;
  uint8_t stamp[8], want_stamp[8] = { 0x7e, 0xac, 0x37, 0x00, 0x01, 0x03, 0xc3, 0x50 };
  char err[160] = "";
  int rc, c, t, bad = 0;

  memset(&m, 0, sizeof(m));
  memcpy(m.stamp, want_stamp, 8);
  m.conns = 5;
  m.lfd = socket(AF_INET, SOCK_STREAM, 0);
  memset(&a, 0, sizeof(a));
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  bind(m.lfd, (struct sockaddr *)&a, sizeof(a));
  listen(m.lfd, 4);
  getsockname(m.lfd, (struct sockaddr *)&a, &l);
  m.port = ntohs(a.sin_port);
  pthread_create(&th, NULL, curve_srv, &m);

  rc = ufr_cpca_read_tone_curves("127.0.0.1", m.port, 2000, &cv, stamp, NULL, err, sizeof(err));
  CHECK(rc == 0, "tone curve download: %s", err);
  CHECK(m.n == 3 && m.cmds[0] == 0x72 && m.cmds[1] == 0x66 && m.cmds[2] == 0x31,
        "request sequence list/get/acquire (%d: %x %x %x)", m.n, m.cmds[0], m.cmds[1], m.cmds[2]);
  CHECK(!memcmp(stamp, want_stamp, 8), "calibration timestamp");
  for (c = 0; c < 4; c++)
    for (t = 0; t < 1024; t++)
      if (cv.v[c][t] != (t * (t + c * 64)) / (1023 + c * 64))
        bad++;
  CHECK(bad == 0, "curve data: %d entries differ (order C, M, Y, K)", bad);
  /* same timestamp: nothing downloaded (list + get only) */
  rc = ufr_cpca_read_tone_curves("127.0.0.1", m.port, 2000, &cv, stamp, want_stamp, err, sizeof(err));
  CHECK(rc == 2 && m.n == 5, "unchanged timestamp skips the download (rc %d, %d requests)", rc, m.n);
  pthread_join(th, NULL);
  close(m.lfd);
  printf("ok   tone curves: list, get attributes, acquire; timestamp skips the download\n");
}

int
main(void)
{
  reference_vectors();
  curve_test();
  run(0, "registration read, K,C,M,Y device order -> K,Y,M,C planes", 1, 0);
  run(2, "all-zero registration is valid and equals no correction", 1, 1);
  run(1, "garbage reply is rejected", 0, 0);

  {
    ufr_reg_t r;
    char err[100];
    int rc = ufr_cpca_read_registration("127.0.0.1", 1, 300, &r, err, sizeof(err));

    CHECK(rc != 0 && !r.valid, "unreachable device must fail cleanly");
    printf("ok   unreachable device: %s\n", err);
  }

  if (failures)
  {
    printf("%d failure(s)\n", failures);
    return 1;
  }
  printf("cpca_http: all OK\n");
  return 0;
}
