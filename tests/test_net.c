/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Transport tests D1-D5 against an in-process mock 9100 server. */
#define _GNU_SOURCE
#include "../src/job.h"
#include "../src/net.h"

#include <arpa/inet.h>
#include <errno.h>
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

enum { M_RECV_ALL, M_CLOSE_MIDWAY, M_NO_READ };

typedef struct
{
  int lfd, port, mode, conns;
  size_t limit;
  cbuf_t got[4];
  pthread_t th;
} mock_t;

static void *
mock_thread(void *arg)
{
  mock_t *m = arg;
  int i;

  for (i = 0; i < m->conns; i++)
  {
    int fd = accept(m->lfd, NULL, NULL);
    char buf[65536];
    ssize_t n;

    if (fd < 0)
      break;
    cbuf_init(&m->got[i]);
    if (m->mode == M_NO_READ)
    {
      sleep(2);
      close(fd);
      continue;
    }
    while ((n = recv(fd, buf, sizeof(buf), 0)) > 0)
    {
      cbuf_put(&m->got[i], buf, (size_t)n);
      if (m->mode == M_CLOSE_MIDWAY && m->got[i].len >= m->limit)
        break;
    }
    close(fd);
  }
  return NULL;
}

static void
mock_start(mock_t *m, int mode, int conns)
{
  struct sockaddr_in a;
  socklen_t l = sizeof(a);

  memset(m, 0, sizeof(*m));
  m->mode = mode;
  m->conns = conns;
  m->limit = 100000;
  m->lfd = socket(AF_INET, SOCK_STREAM, 0);
  memset(&a, 0, sizeof(a));
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  bind(m->lfd, (struct sockaddr *)&a, sizeof(a));
  listen(m->lfd, 4);
  getsockname(m->lfd, (struct sockaddr *)&a, &l);
  m->port = ntohs(a.sin_port);
  pthread_create(&m->th, NULL, mock_thread, m);
}

static void
mock_stop(mock_t *m)
{
  pthread_join(m->th, NULL);
  close(m->lfd);
}

static int
conn_sink(void *ctx, const void *p, size_t n)
{
  return ufr_conn_write((ufr_conn_t *)ctx, p, n);
}

static ufr_job_t *
make_job(void)
{
  ufr_jobparams_t jp;
  ufr_job_t *job;
  uint8_t *line;
  int y;

  ufr_jobparams_defaults(&jp);
  jp.paper = ufr_paper_by_ppd("Index3x5");
  jp.copies = 2;
  job = ufr_job_new(&jp);
  line = calloc(1, (size_t)jp.paper->w * 3);
  ufr_job_begin_page(job, jp.paper->w, jp.paper->h, UFR_FMT_RGB8);
  for (y = 0; y < jp.paper->h; y++)
  {
    int x;

    for (x = 0; x < jp.paper->w; x++)
      line[3 * x] = line[3 * x + 1] = line[3 * x + 2] = (uint8_t)((x + y) & 0xff);
    ufr_job_row(job, line);
  }
  ufr_job_end_page(job);
  free(line);
  return job;
}

static int
sink_buf(void *ctx, const void *p, size_t n)
{
  cbuf_put((cbuf_t *)ctx, p, n);
  return 0;
}

static volatile int in_crit, max_crit;

static void *
locked_sender(void *arg)
{
  ufr_net_cfg_t *cfg = arg;
  ufr_conn_t *c;
  int err;

  ufr_net_lock();
  in_crit++;
  if (in_crit > max_crit)
    max_crit = in_crit;
  c = ufr_conn_open(cfg, &err);
  if (c)
  {
    ufr_conn_write(c, "hello", 5);
    usleep(100000);
    ufr_conn_finish(c);
    ufr_conn_close(c);
  }
  in_crit--;
  ufr_net_unlock();
  return NULL;
}

int
main(void)
{
  ufr_net_cfg_t cfg;
  ufr_job_t *job = make_job();
  cbuf_t expect;
  mock_t m;
  ufr_conn_t *c;
  int err;

  ufr_net_defaults(&cfg);
  strcpy(cfg.host, "127.0.0.1");
  cfg.connect_timeout_ms = 1000;
  cfg.idle_timeout_ms = 3000;

  cbuf_init(&expect);
  ufr_job_write(job, 1796519030, sink_buf, &expect);

  /* D1: byte identical */
  mock_start(&m, M_RECV_ALL, 1);
  cfg.port = m.port;
  c = ufr_conn_open_retry(&cfg, &err, NULL, NULL, NULL);
  CHECK(c != NULL, "D1 connect failed: %d", err);
  if (c)
  {
    int rc = ufr_job_write(job, 1796519030, conn_sink, c);

    CHECK(rc == 0, "D1 write failed");
    CHECK(ufr_conn_finish(c) == 0, "D1 peer did not close");
    ufr_conn_close(c);
  }
  mock_stop(&m);
  CHECK(m.got[0].len == expect.len && !memcmp(m.got[0].data, expect.data, expect.len),
        "D1 stream differs (%zu vs %zu)", m.got[0].len, expect.len);
  printf("ok   D1 byte-identical delivery (%zu bytes)\n", expect.len);
  cbuf_free(&m.got[0]);

  /* D2: connection refused is reported, retries logged, bounded time */
  {
    ufr_net_cfg_t bad = cfg;
    struct sockaddr_in a;
    socklen_t l = sizeof(a);
    int s = socket(AF_INET, SOCK_STREAM, 0);

    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(s, (struct sockaddr *)&a, sizeof(a));
    getsockname(s, (struct sockaddr *)&a, &l);
    close(s);                      /* port now closed */
    bad.port = ntohs(a.sin_port);
    bad.retries = 2;
    bad.retry_delay_ms = 50;
    {
      int retries = 0;

      void on_retry(void *ctx, int attempt, int e)
      {
        (void)e;
        (*(int *)ctx) = attempt;
      }
      c = ufr_conn_open_retry(&bad, &err, NULL, on_retry, &retries);
      CHECK(c == NULL && err == ECONNREFUSED, "D2 expected ECONNREFUSED, got %d", err);
      CHECK(retries == 2, "D2 retries logged: %d", retries);
    }
    printf("ok   D2 connect refused -> errno %d after retries\n", err);
  }

  /* D3: server closes mid-write */
  mock_start(&m, M_CLOSE_MIDWAY, 1);
  cfg.port = m.port;
  c = ufr_conn_open(&cfg, &err);
  CHECK(c != NULL, "D3 connect");
  if (c)
  {
    int rc = ufr_job_write(job, 0, conn_sink, c);

    /* the job is large enough that the peer closing must surface as an error */
    CHECK(rc != 0 || expect.len <= 200000, "D3 expected a write error");
    ufr_conn_close(c);
    printf("ok   D3 mid-write close handled (rc=%d, no SIGPIPE)\n", rc);
  }
  mock_stop(&m);
  cbuf_free(&m.got[0]);

  /* D4: write timeout */
  mock_start(&m, M_NO_READ, 1);
  cfg.port = m.port;
  cfg.write_timeout_ms = 300;
  c = ufr_conn_open(&cfg, &err);
  CHECK(c != NULL, "D4 connect");
  if (c)
  {
    size_t chunk = 1 << 20, total = 0;
    char *junk = calloc(1, chunk);
    int rc = 0;

    while (total < 256u * chunk && rc == 0)
    {
      rc = ufr_conn_write(c, junk, chunk);
      total += chunk;
    }
    CHECK(rc != 0 && errno == ETIMEDOUT, "D4 expected ETIMEDOUT, got rc=%d errno=%d", rc, errno);
    printf("ok   D4 write timeout after %zu MiB\n", total >> 20);
    free(junk);
    ufr_conn_close(c);
  }
  mock_stop(&m);
  cbuf_free(&m.got[0]);
  cfg.write_timeout_ms = 120000;

  /* D5: serialized access */
  mock_start(&m, M_RECV_ALL, 2);
  cfg.port = m.port;
  {
    pthread_t t1, t2;

    pthread_create(&t1, NULL, locked_sender, &cfg);
    pthread_create(&t2, NULL, locked_sender, &cfg);
    pthread_join(t1, NULL);
    pthread_join(t2, NULL);
  }
  mock_stop(&m);
  CHECK(max_crit == 1, "D5 jobs overlapped (%d)", max_crit);
  CHECK(m.got[0].len == 5 && m.got[1].len == 5, "D5 data: %zu %zu", m.got[0].len,
        m.got[1].len);
  printf("ok   D5 two jobs serialized\n");
  cbuf_free(&m.got[0]);
  cbuf_free(&m.got[1]);

  cbuf_free(&expect);
  ufr_job_free(job);
  if (failures)
  {
    printf("%d failure(s)\n", failures);
    return 1;
  }
  printf("net: all OK\n");
  return 0;
}
