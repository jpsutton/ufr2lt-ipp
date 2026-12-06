/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Printer status: model, IPP mapping, status providers (none / mock / SNMP),
 * background poller, and job-completion detection (spec 06, 10 G14).
 */
#ifndef UFR_STATUS_H
#define UFR_STATUS_H

#include "snmp.h"

#include <stdint.h>

/* printer-state-reasons (registered keywords only) */
enum
{
  UFR_R_MEDIA_LOW = 1u << 0,          /* media-low */
  UFR_R_MEDIA_EMPTY = 1u << 1,        /* media-empty */
  UFR_R_TONER_LOW = 1u << 2,          /* toner-low */
  UFR_R_TONER_EMPTY = 1u << 3,        /* toner-empty */
  UFR_R_DOOR_OPEN = 1u << 4,          /* door-open */
  UFR_R_COVER_OPEN = 1u << 5,         /* cover-open */
  UFR_R_MEDIA_JAM = 1u << 6,          /* media-jam */
  UFR_R_OFFLINE = 1u << 7,            /* offline-report */
  UFR_R_SERVICE = 1u << 8,            /* service-requested */
  UFR_R_INPUT_TRAY_MISSING = 1u << 9, /* input-tray-missing */
  UFR_R_OUTPUT_TRAY_MISSING = 1u << 10,
  UFR_R_SUPPLY_MISSING = 1u << 11,    /* marker-supply-missing */
  UFR_R_OUTPUT_ALMOST_FULL = 1u << 12,
  UFR_R_OUTPUT_FULL = 1u << 13,
  UFR_R_WASTE_ALMOST_FULL = 1u << 14, /* marker-waste-almost-full */
  UFR_R_WASTE_FULL = 1u << 15,        /* marker-waste-full */
  UFR_R_OPC_NEAR_EOL = 1u << 16,      /* opc-near-eol */
  UFR_R_OPC_LIFE_OVER = 1u << 17,     /* opc-life-over */
  UFR_R_FUSER_OVER = 1u << 18,        /* fuser-over-temp */
  UFR_R_FUSER_UNDER = 1u << 19,       /* fuser-under-temp */
  UFR_R_INTERLOCK_OPEN = 1u << 20,    /* interlock-open */
  UFR_R_MEDIA_NEEDED = 1u << 21,      /* media-needed */
  UFR_R_OTHER = 1u << 22              /* other */
};

#define UFR_MAX_SUPPLIES 8
#define UFR_MAX_ALERTS 16

typedef struct
{
  int index;
  char name[64];            /* "Black Toner" */
  char color[8];            /* "#000000" */
  int level;                /* percent 0..100, -1 unknown, -2 unavailable, -3 ok-unknown */
} ufr_supply_t;

typedef struct
{
  int valid;                /* a status poll succeeded */
  int hr_status;            /* hrPrinterStatus: 3 idle, 4 printing, 5 warmup */
  int hr_dev_status;        /* hrDeviceStatus: 2 running, 3 warning, 5 down */
  int have_input_level;
  int input_level;          /* prtInputCurrentLevel of the cassette, -3 = some, 0 = empty */
  uint8_t err[2];
  int nerr;
  int have_life;
  unsigned long life_pages; /* prtMarkerLifeCount */
  int nsup;
  ufr_supply_t sup[UFR_MAX_SUPPLIES];
  int nalerts;
  int alert_code[UFR_MAX_ALERTS];
  int alert_sev[UFR_MAX_ALERTS];
  /* derived by ufr_status_derive() */
  uint32_t reasons;
  int ipp_state;            /* 3 idle, 4 processing, 5 stopped */
  char last_error[128];
} ufr_status_t;

/* Fill reasons and ipp_state from the raw fields. */
void ufr_status_derive(ufr_status_t *st);
/* Registered keywords for the reason bits; returns count. */
int ufr_reasons_to_strings(uint32_t reasons, const char **out, int max);

/* reasons that stop the printer (the others are warnings/reports) */
#define UFR_R_STOPPING \
  (UFR_R_MEDIA_EMPTY | UFR_R_TONER_EMPTY | UFR_R_DOOR_OPEN | UFR_R_COVER_OPEN | \
   UFR_R_MEDIA_JAM | UFR_R_OFFLINE | UFR_R_SERVICE | UFR_R_INPUT_TRAY_MISSING | \
   UFR_R_OUTPUT_TRAY_MISSING | UFR_R_SUPPLY_MISSING | UFR_R_OUTPUT_FULL | \
   UFR_R_WASTE_FULL | UFR_R_OPC_LIFE_OVER | UFR_R_FUSER_OVER | UFR_R_FUSER_UNDER | \
   UFR_R_INTERLOCK_OPEN | UFR_R_MEDIA_NEEDED | UFR_R_OTHER)

typedef struct ufr_status_provider ufr_status_provider_t;

struct ufr_status_provider
{
  const char *name;
  int (*poll)(ufr_status_provider_t *p, ufr_status_t *out);   /* 0 ok, -1 failed */
  void (*destroy)(ufr_status_provider_t *p);
  void *priv;
};

/* Providers */
ufr_status_provider_t *ufr_status_none(void);          /* "no status": always fails */
ufr_status_provider_t *ufr_status_mock(void);          /* scriptable */
void ufr_status_mock_set(ufr_status_provider_t *p, const ufr_status_t *st, int fail);
ufr_status_provider_t *ufr_status_snmp(const snmp_cfg_t *cfg);
void ufr_status_destroy(ufr_status_provider_t *p);

/* Spec 06 interface: state and consumables (both poll the provider). */
int ufr_status_get_state(ufr_status_provider_t *p, int *ipp_state, uint32_t *reasons);
int ufr_status_get_consumables(ufr_status_provider_t *p, ufr_supply_t *out, int max);

/* Background poller: never blocks printing; keeps the last good result. */
typedef struct ufr_poller ufr_poller_t;

ufr_poller_t *ufr_poller_start(ufr_status_provider_t *p, int interval_s);
void ufr_poller_stop(ufr_poller_t *pl);
/* Copy the cached status.  Returns seconds since the last successful poll, or
 * -1 if there has been none.  *failures counts consecutive failed polls. */
int ufr_poller_get(ufr_poller_t *pl, ufr_status_t *out, int *failures);
void ufr_poller_kick(ufr_poller_t *pl);   /* poll as soon as possible */

/*
 * Completion detection (spec 10 G14): done when the life page counter has
 * risen by `pages` and the printer is idle again.  Returns 0 done, 1 timed
 * out, -1 aborted (abort_flag).  Timeout is 2 min + 20 s per page unless
 * timeout_s > 0.  poll_ms is the polling interval.
 */
int ufr_wait_complete(ufr_status_provider_t *p, unsigned long start_life, int pages,
                        int timeout_s, int poll_ms, const volatile int *abort_flag);

#endif
