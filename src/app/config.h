/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Configuration (spec 07): TOML subset, precedence CLI > environment >
 * config file > built-in defaults.  Validated at startup.
 */
#ifndef UFR_CONFIG_H
#define UFR_CONFIG_H

#include <stddef.h>

typedef struct
{
  /* [printer] */
  char printer_name[128];
  char printer_host[256];       /* empty = no printer auto-added */
  int printer_port;             /* 9100 */
  char transport[8];            /* raw | lpd (lpd is accepted but not implemented) */
  int connect_timeout_s;        /* 10 */
  int write_timeout_s;          /* 120 */
  int idle_timeout_s;           /* 30 */
  int snmp_port;                /* 161 */
  int http_port;                /* 80: CPCA management channel (registration) */
  int connect_retries;          /* 3 */
  int max_queued_jobs;          /* 25: queue limit, then server-error-busy */
  /* [ipp] */
  char ipp_listen[128];         /* localhost */
  int ipp_port;                 /* 1631 */
  int ipp_advertise;            /* 0: no DNS-SD advertising (default) */
  /* [status] */
  int status_enabled;           /* 1 */
  char snmp_community[64];      /* public */
  int poll_interval_s;          /* 30 */
  int snmp_timeout_ms;          /* 1500 */
  int stop_on_error;            /* 1: printer-state = stopped while the device reports an error */
  int wait_completion;          /* 1: hold the job until the life counter rises */
  /* [defaults] */
  char def_media[64];           /* na_letter_8.5x11in */
  char def_color[16];           /* color | monochrome */
  char def_quality[16];         /* draft | normal | high */
  /* [tone] */
  int levels[4];                /* densities of the four 2-bit values: 0,85,170,255 */
  char halftone[12];            /* screen | diffusion */
  char tone_curves[12];         /* auto | builtin */
  /* [registration] */
  char registration[16];        /* auto | off | manual */
  int reg_ttl_s;                /* 300 */
  int reg_manual[12];           /* K,Y,M,C x left,centre,right (micrometres) */
  /* [logging] and paths */
  char log_level[16];           /* info */
  char log_file[256];           /* "-" = stderr */
  char spool_dir[256];
  char state_file[256];
  char gs_path[256];            /* ghostscript binary */
} ufr_cfg_t;

void ufr_cfg_defaults(ufr_cfg_t *c);

/*
 * Load `path` (may be NULL: search the default locations), then apply
 * environment variables UFR2LT_IPP_<SECTION>_<KEY>, then the name=value
 * overrides.  Returns 0 or -1 with a message in err.
 */
int ufr_cfg_load(ufr_cfg_t *c, const char *path, int nover, const char *const *names,
                   const char *const *values, char *err, size_t errsz, char *warn,
                   size_t warnsz);

/* Set one key ("section.key"). Returns 0 or -1 (err filled). */
int ufr_cfg_set(ufr_cfg_t *c, const char *key, const char *value, char *err, size_t errsz);

/* Check cross-field constraints. */
int ufr_cfg_validate(const ufr_cfg_t *c, char *err, size_t errsz);

#endif
