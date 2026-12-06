/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Raw TCP (port 9100) transport, spec 06.
 * One job per connection: connect, write the whole stream, half-close, wait
 * briefly for the peer to close.  Timeouts everywhere; no SIGPIPE.
 */
#ifndef UFR_NET_H
#define UFR_NET_H

#include <stddef.h>

typedef struct
{
  char host[256];
  int port;                    /* default 9100 */
  int connect_timeout_ms;      /* default 10000 */
  int write_timeout_ms;        /* default 120000, per blocked write */
  int idle_timeout_ms;         /* default 30000, wait for peer close after write */
  int retries;                 /* connect attempts after the first, default 3 */
  int retry_delay_ms;          /* first backoff, doubled each time, default 2000 */
} ufr_net_cfg_t;

typedef struct ufr_conn ufr_conn_t;

void ufr_net_defaults(ufr_net_cfg_t *cfg);

/* Parse "host", "host:port" or "[v6]:port" into cfg. Returns 0 or -1. */
int ufr_net_parse_hostport(ufr_net_cfg_t *cfg, const char *s);

/* One connect attempt.  On failure returns NULL and sets *err to an errno
 * value (ECONNREFUSED, ETIMEDOUT, EHOSTUNREACH, ...). */
ufr_conn_t *ufr_conn_open(const ufr_net_cfg_t *cfg, int *err);

/* Connect with the retry/backoff policy of cfg.  `abort_flag` (may be NULL)
 * is polled between attempts; a non-zero value aborts with ECANCELED. */
ufr_conn_t *ufr_conn_open_retry(const ufr_net_cfg_t *cfg, int *err,
                                    const volatile int *abort_flag,
                                    void (*on_retry)(void *ctx, int attempt, int err),
                                    void *ctx);

/* Write all bytes within the write timeout.  Returns 0 or -1 with errno set. */
int ufr_conn_write(ufr_conn_t *c, const void *data, size_t len);

/* Read up to len bytes, waiting at most timeout_ms.  Returns bytes read,
 * 0 at EOF, -1 on error (errno set, ETIMEDOUT on timeout). */
long ufr_conn_read(ufr_conn_t *c, void *buf, size_t len, int timeout_ms);

/* shutdown(SHUT_WR) and wait up to idle_timeout for the peer to close.
 * Returns 0 on clean close, 1 if the peer did not close in time, -1 on error. */
int ufr_conn_finish(ufr_conn_t *c);

void ufr_conn_close(ufr_conn_t *c);

unsigned long long ufr_conn_bytes(const ufr_conn_t *c);

/* Process-wide device lock: one active connection per printer. */
void ufr_net_lock(void);
void ufr_net_unlock(void);

#endif
