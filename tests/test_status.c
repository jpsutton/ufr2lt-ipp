/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Status tests E1-E6 against a mock SNMPv1 agent and the mock provider. */
#define _GNU_SOURCE
#include "../src/status.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static int failures;

#define CHECK(c, ...) do { if (!(c)) { failures++; printf("FAIL: "); \
  printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---- mock agent ---------------------------------------------------- */

#define MAXE 64

typedef struct
{
  snmp_var_t e[MAXE];
  int n;
  pthread_mutex_t lock;
  int fd, port, stop;
  pthread_t th;
} agent_t;

static int
oid_cmp(const snmp_oid_t *a, const snmp_oid_t *b)
{
  int i;

  for (i = 0; i < a->n && i < b->n; i++)
    if (a->arcs[i] != b->arcs[i])
      return a->arcs[i] < b->arcs[i] ? -1 : 1;
  return a->n - b->n;
}

static void
add_int(agent_t *a, const char *oid, int tag, int64_t v)
{
  snmp_var_t *e = &a->e[a->n++];

  memset(e, 0, sizeof(*e));
  snmp_parse_oid(oid, &e->oid);
  e->tag = tag;
  e->num = v;
  e->present = 1;
}

static void
add_str(agent_t *a, const char *oid, const char *s)
{
  snmp_var_t *e = &a->e[a->n++];

  memset(e, 0, sizeof(*e));
  snmp_parse_oid(oid, &e->oid);
  e->tag = 0x04;
  e->vlen = strlen(s);
  memcpy(e->val, s, e->vlen);
  e->present = 1;
}

static void
add_bytes(agent_t *a, const char *oid, const uint8_t *b, size_t n)
{
  snmp_var_t *e = &a->e[a->n++];

  memset(e, 0, sizeof(*e));
  snmp_parse_oid(oid, &e->oid);
  e->tag = 0x04;
  e->vlen = n;
  memcpy(e->val, b, n);
  e->present = 1;
}

static snmp_var_t *
find(agent_t *a, const snmp_oid_t *o)
{
  int i;

  for (i = 0; i < a->n; i++)
    if (!oid_cmp(&a->e[i].oid, o))
      return &a->e[i];
  return NULL;
}

static void *
agent_thread(void *arg)
{
  agent_t *a = arg;

  while (!a->stop)
  {
    struct pollfd pfd = { a->fd, POLLIN, 0 };
    uint8_t buf[2048], out[2048];
    struct sockaddr_in from;
    socklen_t fl = sizeof(from);
    ssize_t got;
    int tag, reqid, n, i;
    char comm[64];
    snmp_oid_t oids[16];
    snmp_var_t resp[16];
    size_t ol;

    if (poll(&pfd, 1, 100) <= 0)
      continue;
    got = recvfrom(a->fd, buf, sizeof(buf), 0, (struct sockaddr *)&from, &fl);
    if (got <= 0)
      continue;
    n = snmp_parse_request(buf, (size_t)got, &tag, &reqid, comm, sizeof(comm), oids, 16);
    if (n < 1 || strcmp(comm, "public"))
      continue;
    pthread_mutex_lock(&a->lock);
    for (i = 0; i < n; i++)
    {
      memset(&resp[i], 0, sizeof(resp[i]));
      if (tag == 0xa0)
      {
        snmp_var_t *f = find(a, &oids[i]);

        if (f)
          resp[i] = *f;
        else
          resp[i].oid = oids[i];
      }
      else
      {
        int best = -1, k;

        for (k = 0; k < a->n; k++)
          if (oid_cmp(&a->e[k].oid, &oids[i]) > 0 &&
              (best < 0 || oid_cmp(&a->e[k].oid, &a->e[best].oid) < 0))
            best = k;
        if (best >= 0)
          resp[i] = a->e[best];
        else
          resp[i].oid = oids[i];        /* endOfMibView (reported as NULL) */
      }
    }
    pthread_mutex_unlock(&a->lock);
    ol = snmp_build_response(out, sizeof(out), reqid, comm, 0, 0, resp, n);
    sendto(a->fd, out, ol, 0, (struct sockaddr *)&from, fl);
  }
  return NULL;
}

static void
agent_start(agent_t *a)
{
  struct sockaddr_in sa;
  socklen_t l = sizeof(sa);

  memset(a, 0, sizeof(*a));
  pthread_mutex_init(&a->lock, NULL);
  a->fd = socket(AF_INET, SOCK_DGRAM, 0);
  memset(&sa, 0, sizeof(sa));
  sa.sin_family = AF_INET;
  sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  bind(a->fd, (struct sockaddr *)&sa, sizeof(sa));
  getsockname(a->fd, (struct sockaddr *)&sa, &l);
  a->port = ntohs(sa.sin_port);
}

static void
agent_idle_table(agent_t *a)
{
  int i;
  static const char *names[4] = { "Black", "Cyan", "Magenta", "Yellow" };
  char oid[96], d[96];

  a->n = 0;
  add_int(a, "1.3.6.1.2.1.25.3.2.1.5.1", 0x02, 2);
  add_int(a, "1.3.6.1.2.1.25.3.5.1.1.1", 0x02, 3);
  add_bytes(a, "1.3.6.1.2.1.25.3.5.1.2.1", (const uint8_t *)"\x00", 1);
  add_int(a, "1.3.6.1.2.1.43.10.2.1.4.1.1", 0x41, 3299);
  add_int(a, "1.3.6.1.2.1.43.8.2.1.10.1.1", 0x02, -3);
  for (i = 1; i <= 4; i++)
  {
    snprintf(oid, sizeof(oid), "1.3.6.1.2.1.43.11.1.1.6.1.%d", i);
    snprintf(d, sizeof(d), "Canon CRG331 %s Toner for LBP7110Cw", names[i - 1]);
    add_str(a, oid, d);
    snprintf(oid, sizeof(oid), "1.3.6.1.2.1.43.11.1.1.8.1.%d", i);
    add_int(a, oid, 0x02, 100);
    snprintf(oid, sizeof(oid), "1.3.6.1.2.1.43.11.1.1.9.1.%d", i);
    add_int(a, oid, 0x02, 100);
  }
}

static void
agent_set(agent_t *a, const char *oid, int64_t v)
{
  snmp_oid_t o;
  snmp_var_t *e;

  snmp_parse_oid(oid, &o);
  pthread_mutex_lock(&a->lock);
  e = find(a, &o);
  if (e)
    e->num = v;
  pthread_mutex_unlock(&a->lock);
}

static const char *
has(const ufr_status_t *st, const char *kw)
{
  const char *r[32];
  int n = ufr_reasons_to_strings(st->reasons, r, 32), i;

  for (i = 0; i < n; i++)
    if (!strcmp(r[i], kw))
      return kw;
  return NULL;
}

int
main(void)
{
  agent_t ag;
  snmp_cfg_t cfg;
  ufr_status_provider_t *p;
  ufr_status_t st;

  /* ---- E6: real-protocol idle read ---- */
  agent_start(&ag);
  agent_idle_table(&ag);
  pthread_create(&ag.th, NULL, agent_thread, &ag);

  snmp_cfg_defaults(&cfg);
  strcpy(cfg.host, "127.0.0.1");
  cfg.port = ag.port;
  cfg.timeout_ms = 500;
  p = ufr_status_snmp(&cfg);

  CHECK(p->poll(p, &st) == 0, "E6 poll failed: %s", st.last_error);
  CHECK(st.valid && st.ipp_state == 3 && st.reasons == 0, "E6 idle: state %d reasons %x",
        st.ipp_state, st.reasons);
  CHECK(st.nsup == 4, "E6 markers: %d", st.nsup);
  CHECK(st.nsup == 4 && !strcmp(st.sup[1].name, "Cyan Toner") &&
        !strcmp(st.sup[1].color, "#00FFFF") && st.sup[1].level == 100,
        "E6 marker 2: %s %s %d", st.sup[1].name, st.sup[1].color, st.sup[1].level);
  CHECK(st.have_life && st.life_pages == 3299, "E6 life count %lu", st.life_pages);
  printf("ok   E6 idle SNMP read: state=%d, %d markers, life=%lu\n", st.ipp_state, st.nsup,
         st.life_pages);

  /* ---- E2/E3: measured states of spec 06 (G4) and the standard values ---- */
  {
    struct
    {
      const char *name;
      int dev, prn, err, alert, sev, input_level, supply3;
      int want_state;
      const char *want_kw;       /* NULL = none */
      const char *absent_kw;
    } t[] =
    {
      { "idle", 2, 3, 0x00, 0, 0, -3, 100, 3, NULL, NULL },
      { "printing", 2, 4, 0x00, 0, 0, -3, 100, 4, NULL, NULL },
      { "front cover open (measured)", 5, 1, 0x08, 3, 3, -3, 100, 5, "cover-open-error", NULL },
      { "cassette pulled out (measured)", 3, 3, 0x80, 808, 4, 0, 100, 5, "media-empty-error", "media-low-report" },
      { "cassette empty, alert only", 3, 3, 0x00, 808, 4, -3, 100, 5, "media-empty-error", NULL },
      { "magenta cartridge removed (measured)", 5, 1, 0x10, 1115, 3, -3, -2, 5, "marker-supply-missing-error", "toner-empty-error" },
      { "toner empty (standard)", 5, 1, 0x10, 1101, 3, -3, 0, 5, "toner-empty-error", "toner-low-report" },
      { "toner low (standard)", 2, 3, 0x20, 1104, 4, -3, 8, 3, "toner-low-report", "toner-empty-error" },
      { "jam (standard)", 5, 1, 0x04, 8, 3, -3, 100, 5, "media-jam-error", NULL },
      { "lowPaper alone", 2, 3, 0x80, 0, 0, -3, 100, 3, "media-low-report", "media-empty-error" },
      { "device down, nothing else", 5, 1, 0x00, 0, 0, -3, 100, 5, "other-error", NULL },
    };
    size_t k;

    for (k = 0; k < sizeof(t) / sizeof(t[0]); k++)
    {
      snmp_oid_t o;
      snmp_var_t *e;

      pthread_mutex_lock(&ag.lock);
      ag.n = 0;
      agent_idle_table(&ag);
      snmp_parse_oid("1.3.6.1.2.1.25.3.2.1.5.1", &o);
      find(&ag, &o)->num = t[k].dev;
      snmp_parse_oid("1.3.6.1.2.1.25.3.5.1.1.1", &o);
      find(&ag, &o)->num = t[k].prn;
      snmp_parse_oid("1.3.6.1.2.1.25.3.5.1.2.1", &o);
      e = find(&ag, &o);
      e->val[0] = (uint8_t)t[k].err;
      snmp_parse_oid("1.3.6.1.2.1.43.8.2.1.10.1.1", &o);
      find(&ag, &o)->num = t[k].input_level;
      snmp_parse_oid("1.3.6.1.2.1.43.11.1.1.9.1.3", &o);
      find(&ag, &o)->num = t[k].supply3;
      if (t[k].alert)
      {
        /* alert indices keep counting on the device; the code is what matters */
        add_int(&ag, "1.3.6.1.2.1.43.18.1.1.2.1.4", 0x02, t[k].sev);
        add_int(&ag, "1.3.6.1.2.1.43.18.1.1.7.1.4", 0x02, t[k].alert);
      }
      pthread_mutex_unlock(&ag.lock);

      CHECK(p->poll(p, &st) == 0, "E3 %s: poll failed", t[k].name);
      CHECK(st.ipp_state == t[k].want_state, "E3 %s: state %d (want %d), reasons %x", t[k].name,
            st.ipp_state, t[k].want_state, st.reasons);
      if (t[k].want_kw)
        CHECK(has(&st, t[k].want_kw), "E3 %s: missing keyword %s (reasons %x)", t[k].name,
              t[k].want_kw, st.reasons);
      else
        CHECK(st.reasons == 0, "E3 %s: unexpected reasons %x", t[k].name, st.reasons);
      if (t[k].absent_kw)
        CHECK(!has(&st, t[k].absent_kw), "E3 %s: unexpected %s", t[k].name, t[k].absent_kw);
    }
    /* back to idle after the condition clears (no stale reasons) */
    pthread_mutex_lock(&ag.lock);
    ag.n = 0;
    agent_idle_table(&ag);
    pthread_mutex_unlock(&ag.lock);
    p->poll(p, &st);
    CHECK(st.ipp_state == 3 && st.reasons == 0 && st.nalerts == 0, "E3 cleared: state %d reasons %x",
          st.ipp_state, st.reasons);
    printf("ok   E2/E3 measured error states and standard values map as spec 06 requires\n");
  }

  /* ---- completion detection ---- */
  ag.n = 0;
  agent_idle_table(&ag);
  agent_set(&ag, "1.3.6.1.2.1.25.3.5.1.1.1", 4);
  {
    pthread_t t;
    int rc;

    void *bump(void *x)
    {
      (void)x;
      usleep(400000);
      agent_set(&ag, "1.3.6.1.2.1.43.10.2.1.4.1.1", 3300);
      agent_set(&ag, "1.3.6.1.2.1.25.3.5.1.1.1", 3);
      return NULL;
    }
    pthread_create(&t, NULL, bump, NULL);
    rc = ufr_wait_complete(p, 3299, 1, 10, 100, NULL);
    pthread_join(t, NULL);
    CHECK(rc == 0, "G14 completion: rc=%d", rc);
    rc = ufr_wait_complete(p, 3300, 1, 1, 100, NULL);
    CHECK(rc == 1, "G14 timeout: rc=%d", rc);
    printf("ok   G14 completion by life counter + idle; timeout path\n");
  }

  /* ---- E4/E5: unreachable agent, cached state kept ---- */
  {
    ufr_status_provider_t *m = ufr_status_mock();
    ufr_status_t good;
    ufr_poller_t *pl;
    int fails, age;

    memset(&good, 0, sizeof(good));
    good.hr_status = 3;
    good.nsup = 1;
    snprintf(good.sup[0].name, sizeof(good.sup[0].name), "Black Toner");
    good.sup[0].level = 55;
    ufr_status_mock_set(m, &good, 0);
    pl = ufr_poller_start(m, 1);
    usleep(300000);
    age = ufr_poller_get(pl, &st, &fails);
    CHECK(age >= 0 && st.valid && st.sup[0].level == 55 && fails == 0, "E5 first poll");
    ufr_status_mock_set(m, &good, 1);        /* provider starts failing */
    ufr_poller_kick(pl);
    usleep(300000);
    age = ufr_poller_get(pl, &st, &fails);
    CHECK(age >= 0 && st.valid && st.sup[0].level == 55 && fails >= 1,
          "E5 cached state kept (age %d fails %d)", age, fails);
    ufr_poller_stop(pl);
    ufr_status_destroy(m);
    printf("ok   E5 failed poll keeps cached state, counts failures\n");
  }

  ag.stop = 1;
  pthread_join(ag.th, NULL);
  {
    ufr_status_t dead;

    cfg.timeout_ms = 200;
    cfg.retries = 0;
    CHECK(p->poll(p, &dead) != 0 && !dead.valid, "E4 dead agent should fail");
    printf("ok   E4 unreachable agent -> failure, no crash (%s)\n", dead.last_error);
  }
  ufr_status_destroy(p);

  /* ---- E1: no provider ---- */
  p = ufr_status_none();
  CHECK(p->poll(p, &st) != 0 && !st.valid, "E1 none provider must report no data");
  ufr_status_destroy(p);
  printf("ok   E1 none provider\n");

  if (failures)
  {
    printf("%d failure(s)\n", failures);
    return 1;
  }
  printf("status: all OK\n");
  return 0;
}
