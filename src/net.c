/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Raw TCP transport.
 */
#define _GNU_SOURCE
#include "net.h"

#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

struct ufr_conn
{
  int fd;
  int write_timeout_ms, idle_timeout_ms;
  unsigned long long bytes;
};

static pthread_mutex_t device_lock = PTHREAD_MUTEX_INITIALIZER;

void
ufr_net_lock(void)
{
  pthread_mutex_lock(&device_lock);
}

void
ufr_net_unlock(void)
{
  pthread_mutex_unlock(&device_lock);
}

void
ufr_net_defaults(ufr_net_cfg_t *cfg)
{
  memset(cfg, 0, sizeof(*cfg));
  cfg->port = 9100;
  cfg->connect_timeout_ms = 10000;
  cfg->write_timeout_ms = 120000;
  cfg->idle_timeout_ms = 30000;
  cfg->retries = 3;
  cfg->retry_delay_ms = 2000;
}

int
ufr_net_parse_hostport(ufr_net_cfg_t *cfg, const char *s)
{
  const char *colon;

  if (!s || !*s)
    return -1;
  if (*s == '[')
  {
    const char *end = strchr(s, ']');

    if (!end || (size_t)(end - s) >= sizeof(cfg->host))
      return -1;
    memcpy(cfg->host, s + 1, (size_t)(end - s - 1));
    cfg->host[end - s - 1] = 0;
    if (end[1] == ':')
      cfg->port = atoi(end + 2);
    return 0;
  }
  colon = strrchr(s, ':');
  if (colon && strchr(s, ':') == colon)
  {
    if ((size_t)(colon - s) >= sizeof(cfg->host))
      return -1;
    memcpy(cfg->host, s, (size_t)(colon - s));
    cfg->host[colon - s] = 0;
    cfg->port = atoi(colon + 1);
  }
  else
  {
    if (strlen(s) >= sizeof(cfg->host))
      return -1;
    strcpy(cfg->host, s);
  }
  return cfg->port > 0 ? 0 : -1;
}

static long long
now_ms(void)
{
  struct timespec ts;

  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

ufr_conn_t *
ufr_conn_open(const ufr_net_cfg_t *cfg, int *err)
{
  struct addrinfo hints, *res = NULL, *ai;
  char portstr[16];
  int fd = -1, lasterr = EHOSTUNREACH, rc;
  ufr_conn_t *c;

  memset(&hints, 0, sizeof(hints));
  hints.ai_socktype = SOCK_STREAM;
  snprintf(portstr, sizeof(portstr), "%d", cfg->port ? cfg->port : 9100);
  rc = getaddrinfo(cfg->host, portstr, &hints, &res);
  if (rc != 0)
  {
    if (err)
      *err = EHOSTUNREACH;
    return NULL;
  }

  for (ai = res; ai; ai = ai->ai_next)
  {
    long long deadline = now_ms() + cfg->connect_timeout_ms;
    struct pollfd pfd;

    fd = socket(ai->ai_family, ai->ai_socktype | SOCK_CLOEXEC | SOCK_NONBLOCK, ai->ai_protocol);
    if (fd < 0)
    {
      lasterr = errno;
      continue;
    }
    rc = connect(fd, ai->ai_addr, ai->ai_addrlen);
    if (rc == 0)
      break;
    if (errno != EINPROGRESS)
    {
      lasterr = errno;
      close(fd);
      fd = -1;
      continue;
    }
    pfd.fd = fd;
    pfd.events = POLLOUT;
    for (;;)
    {
      long long left = deadline - now_ms();

      if (left < 0)
        left = 0;
      rc = poll(&pfd, 1, (int)left);
      if (rc < 0 && errno == EINTR)
        continue;
      break;
    }
    if (rc <= 0)
    {
      lasterr = rc == 0 ? ETIMEDOUT : errno;
      close(fd);
      fd = -1;
      continue;
    }
    {
      int soerr = 0;
      socklen_t sl = sizeof(soerr);

      getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &sl);
      if (soerr == 0)
        break;
      lasterr = soerr;
      close(fd);
      fd = -1;
    }
  }
  freeaddrinfo(res);

  if (fd < 0)
  {
    if (err)
      *err = lasterr;
    return NULL;
  }
  c = calloc(1, sizeof(*c));
  if (!c)
  {
    close(fd);
    if (err)
      *err = ENOMEM;
    return NULL;
  }
  c->fd = fd;
  c->write_timeout_ms = cfg->write_timeout_ms;
  c->idle_timeout_ms = cfg->idle_timeout_ms;
  return c;
}

ufr_conn_t *
ufr_conn_open_retry(const ufr_net_cfg_t *cfg, int *err, const volatile int *abort_flag,
                      void (*on_retry)(void *, int, int), void *ctx)
{
  int attempt, delay = cfg->retry_delay_ms, e = 0;

  for (attempt = 0; attempt <= cfg->retries; attempt++)
  {
    ufr_conn_t *c;

    if (abort_flag && *abort_flag)
    {
      if (err)
        *err = ECANCELED;
      return NULL;
    }
    c = ufr_conn_open(cfg, &e);
    if (c)
      return c;
    if (attempt == cfg->retries)
      break;
    if (on_retry)
      on_retry(ctx, attempt + 1, e);
    /* sleep in small steps so cancel is honoured */
    {
      int slept = 0;

      while (slept < delay && !(abort_flag && *abort_flag))
      {
        int step = delay - slept > 100 ? 100 : delay - slept;

        usleep((useconds_t)step * 1000);
        slept += step;
      }
    }
    delay *= 2;
  }
  if (err)
    *err = e;
  return NULL;
}

int
ufr_conn_write(ufr_conn_t *c, const void *data, size_t len)
{
  const char *p = data;

  while (len > 0)
  {
    ssize_t n = send(c->fd, p, len, MSG_NOSIGNAL);

    if (n > 0)
    {
      p += n;
      len -= (size_t)n;
      c->bytes += (unsigned long long)n;
      continue;
    }
    if (n < 0 && errno == EINTR)
      continue;
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
    {
      struct pollfd pfd = { c->fd, POLLOUT, 0 };
      int rc = poll(&pfd, 1, c->write_timeout_ms);

      if (rc == 0)
      {
        errno = ETIMEDOUT;
        return -1;
      }
      if (rc < 0 && errno != EINTR)
        return -1;
      continue;
    }
    if (n == 0)
      errno = EPIPE;
    return -1;
  }
  return 0;
}

long
ufr_conn_read(ufr_conn_t *c, void *buf, size_t len, int timeout_ms)
{
  for (;;)
  {
    struct pollfd pfd = { c->fd, POLLIN, 0 };
    int rc = poll(&pfd, 1, timeout_ms);
    ssize_t n;

    if (rc < 0 && errno == EINTR)
      continue;
    if (rc < 0)
      return -1;
    if (rc == 0)
    {
      errno = ETIMEDOUT;
      return -1;
    }
    n = recv(c->fd, buf, len, 0);
    if (n < 0 && (errno == EINTR || errno == EAGAIN))
      continue;
    return (long)n;
  }
}

int
ufr_conn_finish(ufr_conn_t *c)
{
  long long deadline = now_ms() + c->idle_timeout_ms;

  if (shutdown(c->fd, SHUT_WR) < 0 && errno != ENOTCONN)
    return -1;
  for (;;)
  {
    struct pollfd pfd = { c->fd, POLLIN, 0 };
    long long left = deadline - now_ms();
    char buf[256];
    ssize_t n;
    int rc;

    if (left <= 0)
      return 1;
    rc = poll(&pfd, 1, (int)left);
    if (rc < 0 && errno == EINTR)
      continue;
    if (rc < 0)
      return -1;
    if (rc == 0)
      return 1;
    n = recv(c->fd, buf, sizeof(buf), 0);
    if (n == 0)
      return 0;
    if (n < 0 && errno != EINTR && errno != EAGAIN)
      return errno == ECONNRESET ? 0 : -1;
  }
}

void
ufr_conn_close(ufr_conn_t *c)
{
  if (!c)
    return;
  close(c->fd);
  free(c);
}

unsigned long long
ufr_conn_bytes(const ufr_conn_t *c)
{
  return c->bytes;
}
