/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Status providers and IPP mapping.
 */
#define _GNU_SOURCE
#include "status.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* ------------------------------------------------------------------ */
/* Mapping                                                             */
/* ------------------------------------------------------------------ */

static const struct { uint32_t bit; const char *kw; } reason_names[] =
{
  { UFR_R_MEDIA_LOW, "media-low-report" },
  { UFR_R_MEDIA_EMPTY, "media-empty-error" },
  { UFR_R_TONER_LOW, "toner-low-report" },
  { UFR_R_TONER_EMPTY, "toner-empty-error" },
  { UFR_R_DOOR_OPEN, "door-open-error" },
  { UFR_R_COVER_OPEN, "cover-open-error" },
  { UFR_R_MEDIA_JAM, "media-jam-error" },
  { UFR_R_OFFLINE, "offline-report" },
  { UFR_R_SERVICE, "service-requested" },
  { UFR_R_INPUT_TRAY_MISSING, "input-tray-missing-error" },
  { UFR_R_OUTPUT_TRAY_MISSING, "output-tray-missing-error" },
  { UFR_R_SUPPLY_MISSING, "marker-supply-missing-error" },
  { UFR_R_OUTPUT_ALMOST_FULL, "output-area-almost-full-report" },
  { UFR_R_OUTPUT_FULL, "output-area-full-error" },
  { UFR_R_WASTE_ALMOST_FULL, "marker-waste-almost-full-report" },
  { UFR_R_WASTE_FULL, "marker-waste-full-error" },
  { UFR_R_OPC_NEAR_EOL, "opc-near-eol-report" },
  { UFR_R_OPC_LIFE_OVER, "opc-life-over-error" },
  { UFR_R_FUSER_OVER, "fuser-over-temp-error" },
  { UFR_R_FUSER_UNDER, "fuser-under-temp-error" },
  { UFR_R_INTERLOCK_OPEN, "interlock-open-error" },
  { UFR_R_MEDIA_NEEDED, "media-needed-error" },
  { UFR_R_OTHER, "other-error" },
};

int
ufr_reasons_to_strings(uint32_t reasons, const char **out, int max)
{
  size_t i;
  int n = 0;

  for (i = 0; i < sizeof(reason_names) / sizeof(reason_names[0]) && n < max; i++)
    if (reasons & reason_names[i].bit)
      out[n++] = reason_names[i].kw;
  return n;
}

/* prtAlertCode (RFC 3805) -> reason bit */
static uint32_t
alert_to_reason(int code)
{
  switch (code)
  {
    case 3: return UFR_R_COVER_OPEN;                 /* coverOpen */
    case 5: return UFR_R_INTERLOCK_OPEN;             /* interlockOpen */
    case 8: return UFR_R_MEDIA_JAM;                  /* jam */
    case 22: return UFR_R_OFFLINE;                   /* subunitOffline */
    case 29: case 30: case 33: return UFR_R_SERVICE; /* failures */
    case 501: return UFR_R_DOOR_OPEN;                /* doorOpen */
    case 801: return UFR_R_INPUT_TRAY_MISSING;       /* inputMediaTrayMissing */
    case 807: return UFR_R_MEDIA_LOW;                /* inputMediaSupplyLow */
    case 808: return UFR_R_MEDIA_EMPTY;              /* inputMediaSupplyEmpty */
    case 809: return UFR_R_MEDIA_NEEDED;             /* inputMediaChangeRequest */
    case 901: return UFR_R_OUTPUT_TRAY_MISSING;
    case 902: return UFR_R_OUTPUT_ALMOST_FULL;
    case 903: return UFR_R_OUTPUT_FULL;
    case 1001: case 1003: case 1004: return UFR_R_FUSER_UNDER;
    case 1002: return UFR_R_FUSER_OVER;
    case 1101: return UFR_R_TONER_EMPTY;             /* markerTonerEmpty */
    case 1104: return UFR_R_TONER_LOW;               /* markerTonerAlmostEmpty */
    case 1107: return UFR_R_WASTE_ALMOST_FULL;
    case 1109: return UFR_R_WASTE_FULL;
    case 1111: return UFR_R_OPC_NEAR_EOL;
    case 1112: return UFR_R_OPC_LIFE_OVER;
    case 1113: return UFR_R_TONER_LOW;               /* developer almost empty */
    case 1114: return UFR_R_TONER_EMPTY;             /* developer empty */
    case 1115: return UFR_R_SUPPLY_MISSING;          /* toner cartridge missing */
    default: return 0;
  }
}

/*
 * Measured behaviour of the device (spec 06 "Measured error states (G4)"):
 *   cover open        err 0x08 (doorOpen), alert 3, hrDeviceStatus 5, hrPrinterStatus 1
 *   cassette removed  err 0x80 (lowPaper, not noPaper), alert 808, hrDeviceStatus 3, input level 0
 *   cartridge removed err 0x10 (noToner), alert 1115, supplies level -2
 * Not measurable safely (standard values used): jam, toner low, toner empty.
 */
void
ufr_status_derive(ufr_status_t *st)
{
  uint32_t r = 0;
  int i, a_cover = 0, a_jam = 0, a_media_empty = 0, a_missing = 0, a_toner_empty = 0;

  for (i = 0; i < st->nalerts; i++)
  {
    int c = st->alert_code[i];

    if (c == 3)
      a_cover = 1;
    else if (c == 8 || (c >= 1301 && c <= 1399))
      a_jam = 1;
    else if (c == 808)
      a_media_empty = 1;
    else if (c == 1115)
      a_missing = 1;
    else if (c == 1101)
      a_toner_empty = 1;
    else
      r |= alert_to_reason(c);
  }
  if (a_cover)
    r |= UFR_R_COVER_OPEN;
  if (a_jam)
    r |= UFR_R_MEDIA_JAM;
  if (a_media_empty)
    r |= UFR_R_MEDIA_EMPTY;
  if (a_missing)
    r |= UFR_R_SUPPLY_MISSING;
  if (a_toner_empty)
    r |= UFR_R_TONER_EMPTY;

  /* hrPrinterDetectedErrorState (RFC 1759 bits), first octet */
  if (st->nerr >= 1)
  {
    uint8_t b = st->err[0];

    if (b & 0x80)                      /* lowPaper: empty when the cassette is out */
      r |= (a_media_empty || (st->have_input_level && st->input_level == 0))
             ? UFR_R_MEDIA_EMPTY : UFR_R_MEDIA_LOW;
    if (b & 0x40)
      r |= UFR_R_MEDIA_EMPTY;        /* noPaper */
    if (b & 0x20)
      r |= UFR_R_TONER_LOW;          /* lowToner */
    if (b & 0x10)                      /* noToner: missing cartridge or empty */
      r |= a_missing ? UFR_R_SUPPLY_MISSING : UFR_R_TONER_EMPTY;
    if (b & 0x08)
      r |= UFR_R_COVER_OPEN;         /* doorOpen */
    if (b & 0x04)
      r |= UFR_R_MEDIA_JAM;
    if (b & 0x02)
      r |= UFR_R_OFFLINE;
    if (b & 0x01)
      r |= UFR_R_SERVICE;
  }
  if (st->nerr >= 2)
  {
    uint8_t b = st->err[1];

    if (b & 0x80) r |= UFR_R_INPUT_TRAY_MISSING;
    if (b & 0x40) r |= UFR_R_OUTPUT_TRAY_MISSING;
    if (b & 0x20) r |= UFR_R_SUPPLY_MISSING;
    if (b & 0x10) r |= UFR_R_OUTPUT_ALMOST_FULL;
    if (b & 0x08) r |= UFR_R_OUTPUT_FULL;
    if (b & 0x04) r |= UFR_R_MEDIA_EMPTY;
  }

  /* marker levels: 0 = empty, 1..10 % = low; -2 (unknown) is a missing cartridge, handled above */
  for (i = 0; i < st->nsup; i++)
  {
    int lv = st->sup[i].level;

    if (lv == 0)
      r |= UFR_R_TONER_EMPTY;
    else if (lv > 0 && lv <= 10)
      r |= UFR_R_TONER_LOW;
  }
  /* empty implies low; keep the stronger keyword */
  if (r & (UFR_R_TONER_EMPTY | UFR_R_SUPPLY_MISSING))
    r &= ~UFR_R_TONER_LOW;
  if (r & UFR_R_MEDIA_EMPTY)
    r &= ~UFR_R_MEDIA_LOW;

  /* device down with nothing above explaining it */
  if (st->valid && st->hr_dev_status == 5 && !(r & UFR_R_STOPPING))
    r |= UFR_R_OTHER;

  st->reasons = r;
  if (!st->valid)
    st->ipp_state = 5;
  else if (r & UFR_R_STOPPING)
    st->ipp_state = 5;
  else if (st->hr_status == 4 || st->hr_status == 5)
    st->ipp_state = 4;
  else
    st->ipp_state = 3;
}

/* ------------------------------------------------------------------ */
/* Providers                                                           */
/* ------------------------------------------------------------------ */

static int
none_poll(ufr_status_provider_t *p, ufr_status_t *out)
{
  (void)p;
  memset(out, 0, sizeof(*out));
  snprintf(out->last_error, sizeof(out->last_error), "no status provider");
  return -1;
}

ufr_status_provider_t *
ufr_status_none(void)
{
  ufr_status_provider_t *p = calloc(1, sizeof(*p));

  if (p)
  {
    p->name = "none";
    p->poll = none_poll;
  }
  return p;
}

typedef struct
{
  ufr_status_t st;
  int fail;
  pthread_mutex_t lock;
} mock_t;

static int
mock_poll(ufr_status_provider_t *p, ufr_status_t *out)
{
  mock_t *m = p->priv;
  int fail;

  pthread_mutex_lock(&m->lock);
  *out = m->st;
  fail = m->fail;
  pthread_mutex_unlock(&m->lock);
  if (fail)
  {
    memset(out, 0, sizeof(*out));
    snprintf(out->last_error, sizeof(out->last_error), "mock failure");
    return -1;
  }
  out->valid = 1;
  ufr_status_derive(out);
  return 0;
}

static void
mock_destroy(ufr_status_provider_t *p)
{
  free(p->priv);
}

ufr_status_provider_t *
ufr_status_mock(void)
{
  ufr_status_provider_t *p = calloc(1, sizeof(*p));
  mock_t *m = calloc(1, sizeof(*m));

  if (!p || !m)
  {
    free(p);
    free(m);
    return NULL;
  }
  pthread_mutex_init(&m->lock, NULL);
  m->st.hr_status = 3;
  p->name = "mock";
  p->poll = mock_poll;
  p->destroy = mock_destroy;
  p->priv = m;
  return p;
}

void
ufr_status_mock_set(ufr_status_provider_t *p, const ufr_status_t *st, int fail)
{
  mock_t *m = p->priv;

  pthread_mutex_lock(&m->lock);
  m->st = *st;
  m->fail = fail;
  pthread_mutex_unlock(&m->lock);
}

/* ---- SNMP ---------------------------------------------------------- */

static const char *
oid_str(char *buf, size_t sz, const char *fmt, int a)
{
  snprintf(buf, sz, fmt, a);
  return buf;
}

static int
snmp_poll(ufr_status_provider_t *p, ufr_status_t *out)
{
  const snmp_cfg_t *cfg = p->priv;
  snmp_oid_t oids[24];
  snmp_var_t v[24];
  char tmp[96];
  int n = 0, i, rc, nsup = 4;
  int i_dev, i_prn, i_err, i_life, i_desc, i_max, i_lvl;

  memset(out, 0, sizeof(*out));
  snmp_parse_oid("1.3.6.1.2.1.25.3.2.1.5.1", &oids[i_dev = n++]);
  snmp_parse_oid("1.3.6.1.2.1.25.3.5.1.1.1", &oids[i_prn = n++]);
  snmp_parse_oid("1.3.6.1.2.1.25.3.5.1.2.1", &oids[i_err = n++]);
  snmp_parse_oid("1.3.6.1.2.1.43.10.2.1.4.1.1", &oids[i_life = n++]);
  i_desc = n;
  for (i = 1; i <= nsup; i++)
    snmp_parse_oid(oid_str(tmp, sizeof(tmp), "1.3.6.1.2.1.43.11.1.1.6.1.%d", i), &oids[n++]);
  i_max = n;
  for (i = 1; i <= nsup; i++)
    snmp_parse_oid(oid_str(tmp, sizeof(tmp), "1.3.6.1.2.1.43.11.1.1.8.1.%d", i), &oids[n++]);
  i_lvl = n;
  for (i = 1; i <= nsup; i++)
    snmp_parse_oid(oid_str(tmp, sizeof(tmp), "1.3.6.1.2.1.43.11.1.1.9.1.%d", i), &oids[n++]);

  rc = snmp_get(cfg, oids, n, v);
  if (rc < 0)
  {
    snprintf(out->last_error, sizeof(out->last_error), "SNMP request to %.60s failed",
             cfg->host);
    return -1;
  }
  if (rc > 0)
  {
    snprintf(out->last_error, sizeof(out->last_error), "SNMP error-status %d", rc);
    return -1;
  }
  if (!v[i_prn].present)
  {
    snprintf(out->last_error, sizeof(out->last_error), "no hrPrinterStatus in reply");
    return -1;
  }

  out->valid = 1;
  out->hr_status = (int)v[i_prn].num;
  if (v[i_dev].present)
    out->hr_dev_status = (int)v[i_dev].num;
  if (v[i_err].present && v[i_err].tag == 0x04)
  {
    out->nerr = v[i_err].vlen > 2 ? 2 : (int)v[i_err].vlen;
    memcpy(out->err, v[i_err].val, (size_t)out->nerr);
  }
  {
    /* optional: cassette level (prtInputCurrentLevel); a device without it still works */
    snmp_oid_t io;
    snmp_var_t iv;

    snmp_parse_oid("1.3.6.1.2.1.43.8.2.1.10.1.1", &io);
    if (snmp_get(cfg, &io, 1, &iv) == 0 && iv.present)
    {
      out->have_input_level = 1;
      out->input_level = (int)iv.num;
    }
  }
  if (v[i_life].present)
  {
    out->have_life = 1;
    out->life_pages = (unsigned long)v[i_life].num;
  }
  for (i = 0; i < nsup; i++)
  {
    ufr_supply_t *s = &out->sup[out->nsup];
    char desc[SNMP_MAX_VAL + 1];
    int64_t mx = v[i_max + i].present ? v[i_max + i].num : -2;
    int64_t lv = v[i_lvl + i].present ? v[i_lvl + i].num : -2;
    static const struct { const char *key, *name, *color; } colors[] =
    {
      { "Black", "Black Toner", "#000000" }, { "Cyan", "Cyan Toner", "#00FFFF" },
      { "Magenta", "Magenta Toner", "#FF00FF" }, { "Yellow", "Yellow Toner", "#FFFF00" }
    };
    size_t k;

    if (!v[i_desc + i].present)
      continue;
    memcpy(desc, v[i_desc + i].val, v[i_desc + i].vlen);
    desc[v[i_desc + i].vlen] = 0;
    s->index = i + 1;
    snprintf(s->name, sizeof(s->name), "Toner %d", i + 1);
    snprintf(s->color, sizeof(s->color), "#808080");
    for (k = 0; k < 4; k++)
      if (strcasestr(desc, colors[k].key))
      {
        snprintf(s->name, sizeof(s->name), "%s", colors[k].name);
        snprintf(s->color, sizeof(s->color), "%s", colors[k].color);
      }
    if (lv < 0)
      s->level = lv < -3 ? -2 : (int)lv;       /* -1 unknown, -2 n/a, -3 ok */
    else if (mx > 0)
      s->level = (int)(lv * 100 / mx);
    else
      s->level = (int)lv;
    if (s->level > 100)
      s->level = 100;
    out->nsup++;
  }

  /* alert table: walk prtAlertCode (column 7) */
  {
    snmp_oid_t cur, base;

    snmp_parse_oid("1.3.6.1.2.1.43.18.1.1.7", &base);
    cur = base;
    while (out->nalerts < UFR_MAX_ALERTS)
    {
      snmp_var_t nv;
      snmp_oid_t sev;

      if (snmp_getnext(cfg, &cur, &nv) != 0 || !nv.present || nv.oid.n <= base.n ||
          memcmp(nv.oid.arcs, base.arcs, sizeof(uint32_t) * (size_t)base.n))
        break;
      cur = nv.oid;
      out->alert_code[out->nalerts] = (int)nv.num;
      out->alert_sev[out->nalerts] = 0;
      sev = nv.oid;
      sev.arcs[base.n - 1] = 2;          /* column 2: prtAlertSeverityLevel */
      {
        snmp_var_t sv;

        if (snmp_get(cfg, &sev, 1, &sv) == 0 && sv.present)
          out->alert_sev[out->nalerts] = (int)sv.num;
      }
      out->nalerts++;
    }
  }

  ufr_status_derive(out);
  return 0;
}

static void
snmp_destroy(ufr_status_provider_t *p)
{
  free(p->priv);
}

ufr_status_provider_t *
ufr_status_snmp(const snmp_cfg_t *cfg)
{
  ufr_status_provider_t *p = calloc(1, sizeof(*p));
  snmp_cfg_t *c = calloc(1, sizeof(*c));

  if (!p || !c)
  {
    free(p);
    free(c);
    return NULL;
  }
  *c = *cfg;
  p->name = "snmp";
  p->poll = snmp_poll;
  p->destroy = snmp_destroy;
  p->priv = c;
  return p;
}

void
ufr_status_destroy(ufr_status_provider_t *p)
{
  if (!p)
    return;
  if (p->destroy)
    p->destroy(p);
  free(p);
}

int
ufr_status_get_state(ufr_status_provider_t *p, int *ipp_state, uint32_t *reasons)
{
  ufr_status_t st;

  if (p->poll(p, &st) != 0)
    return -1;
  if (ipp_state)
    *ipp_state = st.ipp_state;
  if (reasons)
    *reasons = st.reasons;
  return 0;
}

int
ufr_status_get_consumables(ufr_status_provider_t *p, ufr_supply_t *out, int max)
{
  ufr_status_t st;
  int i;

  if (p->poll(p, &st) != 0)
    return -1;
  for (i = 0; i < st.nsup && i < max; i++)
    out[i] = st.sup[i];
  return i;
}

/* ------------------------------------------------------------------ */
/* Poller                                                              */
/* ------------------------------------------------------------------ */

struct ufr_poller
{
  ufr_status_provider_t *prov;
  int interval_s;
  pthread_t th;
  pthread_mutex_t lock;
  pthread_cond_t cond;
  int stop, kick;
  ufr_status_t last;
  int have;
  time_t last_ok;
  int failures;
};

static void *
poll_thread(void *arg)
{
  ufr_poller_t *pl = arg;

  pthread_mutex_lock(&pl->lock);
  while (!pl->stop)
  {
    ufr_status_t st;
    int rc;
    struct timespec ts;

    pthread_mutex_unlock(&pl->lock);
    rc = pl->prov->poll(pl->prov, &st);
    pthread_mutex_lock(&pl->lock);
    if (rc == 0)
    {
      pl->last = st;
      pl->have = 1;
      pl->last_ok = time(NULL);
      pl->failures = 0;
    }
    else
    {
      pl->failures++;
      snprintf(pl->last.last_error, sizeof(pl->last.last_error), "%s", st.last_error);
    }
    if (pl->stop)
      break;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += pl->interval_s > 0 ? pl->interval_s : 30;
    while (!pl->stop && !pl->kick)
      if (pthread_cond_timedwait(&pl->cond, &pl->lock, &ts) != 0)
        break;
    pl->kick = 0;
  }
  pthread_mutex_unlock(&pl->lock);
  return NULL;
}

ufr_poller_t *
ufr_poller_start(ufr_status_provider_t *p, int interval_s)
{
  ufr_poller_t *pl = calloc(1, sizeof(*pl));

  if (!pl)
    return NULL;
  pl->prov = p;
  pl->interval_s = interval_s;
  pthread_mutex_init(&pl->lock, NULL);
  pthread_cond_init(&pl->cond, NULL);
  if (pthread_create(&pl->th, NULL, poll_thread, pl))
  {
    free(pl);
    return NULL;
  }
  return pl;
}

void
ufr_poller_stop(ufr_poller_t *pl)
{
  if (!pl)
    return;
  pthread_mutex_lock(&pl->lock);
  pl->stop = 1;
  pthread_cond_signal(&pl->cond);
  pthread_mutex_unlock(&pl->lock);
  pthread_join(pl->th, NULL);
  free(pl);
}

int
ufr_poller_get(ufr_poller_t *pl, ufr_status_t *out, int *failures)
{
  int age;

  pthread_mutex_lock(&pl->lock);
  *out = pl->last;
  if (failures)
    *failures = pl->failures;
  age = pl->have ? (int)(time(NULL) - pl->last_ok) : -1;
  pthread_mutex_unlock(&pl->lock);
  return age;
}

void
ufr_poller_kick(ufr_poller_t *pl)
{
  pthread_mutex_lock(&pl->lock);
  pl->kick = 1;
  pthread_cond_signal(&pl->cond);
  pthread_mutex_unlock(&pl->lock);
}

int
ufr_wait_complete(ufr_status_provider_t *p, unsigned long start_life, int pages,
                    int timeout_s, int poll_ms, const volatile int *abort_flag)
{
  time_t deadline = time(NULL) + (timeout_s > 0 ? timeout_s : 120 + 20 * pages);

  for (;;)
  {
    ufr_status_t st;

    if (abort_flag && *abort_flag)
      return -1;
    if (p->poll(p, &st) == 0 && st.have_life && st.life_pages >= start_life + (unsigned)pages &&
        st.hr_status == 3)
      return 0;
    if (time(NULL) >= deadline)
      return 1;
    usleep((useconds_t)(poll_ms > 0 ? poll_ms : 2000) * 1000);
  }
}
