/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * ufr2lt-mock-printer: a fake LBP7110Cw for software-only testing.
 *   TCP  raw print port : stores each job as DIR/job-N.bin, checks the stream,
 *                         then "prints" it (life counter rises, status 4 -> 3)
 *   UDP  SNMPv1 agent   : Printer MIB values of spec 06
 *   TCP  CPCA over HTTP : registration values of the test unit (spec 06/11)
 * SIGUSR1 toggles doorOpen, SIGUSR2 toggles a low cyan toner level.
 */
#define _GNU_SOURCE
#include "../src/bytecode.h"
#include "../src/colour.h"
#include "../src/cpca_http.h"
#include "../src/snmp.h"
#include "../src/streamcheck.h"

#include <arpa/inet.h>
#include <getopt.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static const char *outdir = ".";
static volatile int door_open, toner_low, quit;
static volatile int hr_status = 3;
static volatile long life = 3299;
static volatile int jobs;
static int print_delay_s = 2;

static void
on_usr1(int s) { (void)s; door_open = !door_open; }
static void
on_usr2(int s) { (void)s; toner_low = !toner_low; }
static void
on_term(int s) { (void)s; quit = 1; }

static int
listen_on(int type, int port)
{
  struct sockaddr_in a;
  int fd = socket(AF_INET, type, 0), one = 1;

  setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  memset(&a, 0, sizeof(a));
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  a.sin_port = htons((uint16_t)port);
  if (bind(fd, (struct sockaddr *)&a, sizeof(a)) < 0)
  {
    perror("bind");
    exit(1);
  }
  if (type == SOCK_STREAM)
    listen(fd, 8);
  return fd;
}

/* ---------------------------------------------------------------- print */

static void *
print_sim(void *arg)
{
  long pages = (long)arg;

  hr_status = 4;
  sleep((unsigned)print_delay_s);
  life += pages;
  hr_status = 3;
  return NULL;
}

static void *
conn_thread(void *arg)
{
  int fd = (int)(long)arg;
  cbuf_t buf;
  uint8_t tmp[65536];
  ssize_t n;
  char path[512];
  int idx = ++jobs;
  stream_info_t info;
  FILE *f;

  cbuf_init(&buf);
  while ((n = recv(fd, tmp, sizeof(tmp), 0)) > 0)
    cbuf_put(&buf, tmp, (size_t)n);
  close(fd);
  snprintf(path, sizeof(path), "%s/job-%d.bin", outdir, idx);
  if ((f = fopen(path, "wb")) != NULL)
  {
    fwrite(buf.data, 1, buf.len, f);
    fclose(f);
  }
  if (ufr_stream_parse(buf.data, buf.len, &info, NULL, NULL) == 0)
  {
    pthread_t t;

    printf("job-%d.bin: %zu bytes, %u pages, '%s' by '%s'%s\n", idx, buf.len, info.pages,
           info.title, info.user, info.reg_nonzero ? ", registration applied" : "");
    pthread_create(&t, NULL, print_sim, (void *)(long)info.pages);
    pthread_detach(t);
  }
  else
    printf("job-%d.bin: %zu bytes, INVALID STREAM: %s\n", idx, buf.len, info.err);
  fflush(stdout);
  cbuf_free(&buf);
  return NULL;
}

static void *
tcp_thread(void *arg)
{
  int lfd = (int)(long)arg;

  while (!quit)
  {
    struct pollfd p = { lfd, POLLIN, 0 };

    if (poll(&p, 1, 200) > 0)
    {
      int fd = accept(lfd, NULL, NULL);
      pthread_t t;

      if (fd >= 0 && pthread_create(&t, NULL, conn_thread, (void *)(long)fd) == 0)
        pthread_detach(t);
    }
  }
  return NULL;
}

/* ---------------------------------------------------------------- SNMP */

typedef struct { const char *oid; int kind; int idx; } mib_t;
/* kinds: 1 dev, 2 prn, 3 err, 4 life, 5 desc, 6 max, 7 level, 8 alert code, 9 alert severity */
static const mib_t mib[] =
{
  { "1.3.6.1.2.1.25.3.2.1.5.1", 1, 0 },
  { "1.3.6.1.2.1.25.3.5.1.1.1", 2, 0 },
  { "1.3.6.1.2.1.25.3.5.1.2.1", 3, 0 },
  { "1.3.6.1.2.1.43.10.2.1.4.1.1", 4, 0 },
  { "1.3.6.1.2.1.43.11.1.1.6.1.1", 5, 1 }, { "1.3.6.1.2.1.43.11.1.1.6.1.2", 5, 2 },
  { "1.3.6.1.2.1.43.11.1.1.6.1.3", 5, 3 }, { "1.3.6.1.2.1.43.11.1.1.6.1.4", 5, 4 },
  { "1.3.6.1.2.1.43.11.1.1.8.1.1", 6, 1 }, { "1.3.6.1.2.1.43.11.1.1.8.1.2", 6, 2 },
  { "1.3.6.1.2.1.43.11.1.1.8.1.3", 6, 3 }, { "1.3.6.1.2.1.43.11.1.1.8.1.4", 6, 4 },
  { "1.3.6.1.2.1.43.11.1.1.9.1.1", 7, 1 }, { "1.3.6.1.2.1.43.11.1.1.9.1.2", 7, 2 },
  { "1.3.6.1.2.1.43.11.1.1.9.1.3", 7, 3 }, { "1.3.6.1.2.1.43.11.1.1.9.1.4", 7, 4 },
  /* alert table row, present only while the cover is open (measured device behaviour) */
  { "1.3.6.1.2.1.43.18.1.1.2.1.4", 9, 0 }, { "1.3.6.1.2.1.43.18.1.1.7.1.4", 8, 0 },
};
#define NMIB ((int)(sizeof(mib) / sizeof(mib[0])))

static int
oid_cmp(const snmp_oid_t *a, const snmp_oid_t *b)
{
  int i;

  for (i = 0; i < a->n && i < b->n; i++)
    if (a->arcs[i] != b->arcs[i])
      return a->arcs[i] < b->arcs[i] ? -1 : 1;
  return a->n - b->n;
}

static int
entry_present(const mib_t *m)
{
  return m->kind < 8 || door_open;
}

static void
fill_var(snmp_var_t *v, const mib_t *m)
{
  static const char *names[4] = { "Black", "Cyan", "Magenta", "Yellow" };

  memset(v, 0, sizeof(*v));
  snmp_parse_oid(m->oid, &v->oid);
  v->present = 1;
  v->tag = 0x02;
  switch (m->kind)
  {
    case 1: v->num = door_open ? 5 : 2; break;
    case 2: v->num = door_open ? 1 : hr_status; break;
    case 8: v->num = 3; break;                 /* coverOpened */
    case 9: v->num = 3; break;                 /* critical */
    case 3:
      v->tag = 0x04;
      v->vlen = 1;
      v->val[0] = door_open ? 0x08 : 0x00;
      break;
    case 4: v->tag = 0x41; v->num = life; break;
    case 5:
      v->tag = 0x04;
      v->vlen = (size_t)snprintf((char *)v->val, sizeof(v->val),
                                 "Canon CRG331 %s Toner for LBP7110Cw", names[m->idx - 1]);
      break;
    case 6: v->num = 100; break;
    case 7: v->num = (m->idx == 2 && toner_low) ? 8 : 100; break;
  }
}

static void *
snmp_thread(void *arg)
{
  int fd = (int)(long)arg;

  while (!quit)
  {
    struct pollfd p = { fd, POLLIN, 0 };
    uint8_t buf[2048], out[2048];
    struct sockaddr_in from;
    socklen_t fl = sizeof(from);
    int tag, reqid, n, i, k;
    char comm[64];
    snmp_oid_t oids[16];
    snmp_var_t resp[16];
    ssize_t got;
    size_t ol;

    if (poll(&p, 1, 200) <= 0)
      continue;
    got = recvfrom(fd, buf, sizeof(buf), 0, (struct sockaddr *)&from, &fl);
    if (got <= 0)
      continue;
    n = snmp_parse_request(buf, (size_t)got, &tag, &reqid, comm, sizeof(comm), oids, 16);
    if (n < 1 || strcmp(comm, "public"))
      continue;
    for (i = 0; i < n; i++)
    {
      snmp_oid_t o;
      int hit = -1;

      memset(&resp[i], 0, sizeof(resp[i]));
      resp[i].oid = oids[i];
      for (k = 0; k < NMIB; k++)
      {
        if (!entry_present(&mib[k]))
          continue;
        snmp_parse_oid(mib[k].oid, &o);
        if (tag == 0xa0 && !oid_cmp(&o, &oids[i]))
          hit = k;
        else if (tag == 0xa1 && oid_cmp(&o, &oids[i]) > 0)
        {
          snmp_oid_t best;

          if (hit < 0)
            hit = k;
          else
          {
            snmp_parse_oid(mib[hit].oid, &best);
            if (oid_cmp(&o, &best) < 0)
              hit = k;
          }
        }
      }
      if (hit >= 0)
        fill_var(&resp[i], &mib[hit]);
    }
    ol = snmp_build_response(out, sizeof(out), reqid, comm, 0, 0, resp, n);
    sendto(fd, out, ol, 0, (struct sockaddr *)&from, fl);
  }
  return NULL;
}

/* ---------------------------------------------------------------- HTTP */

static void
be16(uint8_t *p, unsigned v)
{
  p[0] = (uint8_t)(v >> 8);
  p[1] = (uint8_t)v;
}

static void *
http_thread(void *arg)
{
  int lfd = (int)(long)arg;

  while (!quit)
  {
    struct pollfd pf = { lfd, POLLIN, 0 };
    int fd;
    char buf[16384];
    size_t got = 0, hdr_end = 0, clen = 0;

    if (poll(&pf, 1, 200) <= 0)
      continue;
    fd = accept(lfd, NULL, NULL);
    if (fd < 0)
      continue;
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
    if (got > 0 && !strncmp(buf, "POST /cpca-capt ", 16))
    {
      static const int16_t dev[12] = { 5, -4, -5, 90, 46, 29, 42, -15, -20, -330, -263, -331 };
      uint8_t *msg = calloc(1, 9000), *resp = calloc(1, 20000);
      const uint8_t *rq = NULL;
      size_t i, pl = 0, bl, k;
      unsigned cmd;
      char hdr[160];
      int rl;
      uint8_t *pay;
      static ufr_curves_t curves;
      static int have_curves;

      for (k = hdr_end; k + 20 < got; k++)
        if ((uint8_t)buf[k] == 0xCD && (uint8_t)buf[k + 1] == 0xCA)
        {
          rq = (const uint8_t *)buf + k;
          break;
        }
      cmd = rq ? (unsigned)(rq[4] << 8 | rq[5]) : 0x66;
      pay = msg + 20;
      if (!have_curves)
      {
        ufr_curves_builtin(&curves);
        have_curves = 1;
      }
      if (cmd == 0x72)                                  /* list objects */
      {
        be16(pay, 2);
        pay[2] = 0xf3; pay[6] = 0xf3; pay[9] = 1;
        pl = 10;
      }
      else if (cmd == 0x31 && !strstr(buf, "/cpca-capt/resource"))
      {
        pl = (size_t)-1;                                /* like the device: empty binary part */
      }
      else if (cmd == 0x31)                             /* acquire resource: curves */
      {
        int c, t;

        pay[0] = 0xf3;
        for (c = 0; c < 4; c++)
          for (t = 0; t < 1024; t++)
            be16(pay + 4 + (c * 1024 + t) * 2, curves.v[c][t]);
        pl = 4 + 8192;
      }
      else if (rq && rq[20 + 8] == 0xf3)                /* get attributes of the curve object */
      {
        static const uint8_t stamp[8] = { 0x7e, 0xac, 0x37, 0x00, 0x01, 0x03, 0xc3, 0x50 };

        be16(pay, 1);
        pay[2] = 0xf3;
        be16(pay + 6, 2);
        be16(pay + 8, 0x00b2); be16(pay + 10, 4);
        be16(pay + 16, 0x00b4); be16(pay + 18, 8);
        memcpy(pay + 20, stamp, 8);
        pl = 28;
      }
      else                                              /* registration */
      {
        size_t off = 0;

        be16(pay + off, 1); off += 2;
        pay[off + 2] = 0x02; pay[off + 3] = 0x59; off += 4;
        be16(pay + off, 1); off += 2;
        be16(pay + off, 0x0965); off += 2;
        be16(pay + off, 28); off += 2;
        pay[off + 2] = 0x02; pay[off + 3] = 0xf4; off += 4;
        for (i = 0; i < 12; i++, off += 2)
          be16(pay + off, (unsigned)(uint16_t)dev[i]);
        pl = off;
      }
      msg[0] = 0xCD; msg[1] = 0xCA; msg[2] = 0x10; msg[3] = 0x01;
      be16(msg + 4, cmd);
      be16(msg + 6, rq ? (unsigned)(rq[6] << 8 | rq[7]) : 1);
      {
        char *body = malloc(20000);

        bl = (size_t)snprintf(body, 20000,
                              "\r\n--B\r\nContent-Type: application/xop+xml\r\n\r\n<x/>\r\n--B\r\n"
                              "Content-Type: application/binary\r\n\r\n");
        if (pl != (size_t)-1)
        {
          be16(msg + 8, (unsigned)pl);
          memcpy(body + bl, msg, 20 + pl);
          bl += 20 + pl;
        }
        bl += (size_t)snprintf(body + bl, 20000 - bl, "\r\n--B--");
        rl = snprintf(hdr, sizeof(hdr), "HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n");
        memcpy(resp, hdr, (size_t)rl);
        memcpy(resp + rl, body, bl);
        rl += (int)bl;
        free(body);
      }
      send(fd, resp, (size_t)rl, 0);
      free(msg);
      free(resp);
    }
    close(fd);
  }
  return NULL;
}

int
main(int argc, char **argv)
{
  int tcp = 9100, snmp = 161, http = 80, opt;
  pthread_t t1, t2, t3;

  while ((opt = getopt(argc, argv, "t:s:h:o:d:")) != -1)
    switch (opt)
    {
      case 't': tcp = atoi(optarg); break;
      case 's': snmp = atoi(optarg); break;
      case 'h': http = atoi(optarg); break;
      case 'o': outdir = optarg; break;
      case 'd': print_delay_s = atoi(optarg); break;
      default:
        fprintf(stderr, "usage: ufr2lt-mock-printer [-t tcp-port] [-s snmp-port] [-h http-port] [-o outdir] [-d print-delay-s]\n");
        return 2;
    }
  signal(SIGUSR1, on_usr1);
  signal(SIGUSR2, on_usr2);
  signal(SIGTERM, on_term);
  signal(SIGINT, on_term);
  signal(SIGPIPE, SIG_IGN);
  pthread_create(&t1, NULL, tcp_thread, (void *)(long)listen_on(SOCK_STREAM, tcp));
  pthread_create(&t2, NULL, snmp_thread, (void *)(long)listen_on(SOCK_DGRAM, snmp));
  pthread_create(&t3, NULL, http_thread, (void *)(long)listen_on(SOCK_STREAM, http));
  printf("mock printer: tcp %d, snmp %d, http %d, output %s\n", tcp, snmp, http, outdir);
  fflush(stdout);
  while (!quit)
    sleep(1);
  return 0;
}
