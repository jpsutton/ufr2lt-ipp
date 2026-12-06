/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Configuration loader.
 */
#define _GNU_SOURCE
#include "config.h"

#include <ctype.h>
#include <errno.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

void
ufr_cfg_defaults(ufr_cfg_t *c)
{
  memset(c, 0, sizeof(*c));
  strcpy(c->printer_name, "Canon LBP7110Cw");
  c->printer_port = 9100;
  strcpy(c->transport, "raw");
  c->connect_timeout_s = 10;
  c->write_timeout_s = 120;
  c->idle_timeout_s = 30;
  c->snmp_port = 161;
  c->http_port = 80;
  c->connect_retries = 3;
  c->max_queued_jobs = 25;
  strcpy(c->ipp_listen, "localhost");
  c->ipp_port = 1631;
  c->ipp_advertise = 0;
  c->status_enabled = 1;
  strcpy(c->snmp_community, "public");
  c->poll_interval_s = 30;
  c->snmp_timeout_ms = 1500;
  c->wait_completion = 1;
  c->stop_on_error = 1;
  strcpy(c->def_media, "na_letter_8.5x11in");
  strcpy(c->def_color, "color");
  strcpy(c->def_quality, "normal");
  strcpy(c->registration, "auto");
  strcpy(c->halftone, "screen");
  strcpy(c->tone_curves, "auto");
  c->levels[0] = 0;
  c->levels[1] = 85;
  c->levels[2] = 170;
  c->levels[3] = 255;
  c->reg_ttl_s = 300;
  strcpy(c->log_level, "info");
  strcpy(c->log_file, "-");
  strcpy(c->gs_path, "gs");
}

static int
parse_bool(const char *v, int *out)
{
  if (!strcasecmp(v, "true") || !strcmp(v, "1") || !strcasecmp(v, "yes") ||
      !strcasecmp(v, "on"))
    *out = 1;
  else if (!strcasecmp(v, "false") || !strcmp(v, "0") || !strcasecmp(v, "no") ||
           !strcasecmp(v, "off"))
    *out = 0;
  else
    return -1;
  return 0;
}

static int
parse_int(const char *v, int lo, int hi, int *out)
{
  char *end;
  long n = strtol(v, &end, 10);

  if (!*v || *end || n < lo || n > hi)
    return -1;
  *out = (int)n;
  return 0;
}

static int
one_of(const char *v, const char *const *list)
{
  for (; *list; list++)
    if (!strcmp(v, *list))
      return 1;
  return 0;
}

#define STR(field, name) do { if (!strcmp(key, name)) { \
  if (strlen(value) >= sizeof(c->field)) { snprintf(err, errsz, "%s: value too long", key); return -1; } \
  strcpy(c->field, value); return 0; } } while (0)
#define INT(field, name, lo, hi) do { if (!strcmp(key, name)) { \
  if (parse_int(value, lo, hi, &c->field)) { snprintf(err, errsz, "%s: '%s' is not an integer in %d..%d", key, value, lo, hi); return -1; } \
  return 0; } } while (0)
#define BOOL(field, name) do { if (!strcmp(key, name)) { \
  if (parse_bool(value, &c->field)) { snprintf(err, errsz, "%s: '%s' is not a boolean", key, value); return -1; } \
  return 0; } } while (0)

int
ufr_cfg_set(ufr_cfg_t *c, const char *key, const char *value, char *err, size_t errsz)
{
  STR(printer_name, "printer.name");
  STR(printer_host, "printer.host");
  INT(printer_port, "printer.port", 1, 65535);
  if (!strcmp(key, "printer.transport"))
  {
    static const char *const ok[] = { "raw", "lpd", NULL };

    if (!one_of(value, ok))
    {
      snprintf(err, errsz, "printer.transport: '%s' must be raw or lpd", value);
      return -1;
    }
    strcpy(c->transport, value);
    return 0;
  }
  INT(snmp_port, "printer.snmp_port", 1, 65535);
  INT(http_port, "printer.http_port", 1, 65535);
  INT(connect_timeout_s, "printer.connect_timeout_s", 1, 600);
  INT(write_timeout_s, "printer.write_timeout_s", 1, 3600);
  INT(idle_timeout_s, "printer.idle_timeout_s", 1, 600);
  INT(connect_retries, "printer.connect_retries", 0, 20);
  INT(max_queued_jobs, "printer.max_queued_jobs", 1, 1000);
  STR(ipp_listen, "ipp.listen");
  INT(ipp_port, "ipp.port", 1, 65535);
  BOOL(ipp_advertise, "ipp.advertise");
  BOOL(status_enabled, "status.enabled");
  STR(snmp_community, "status.snmp_community");
  INT(poll_interval_s, "status.poll_interval_s", 1, 3600);
  INT(snmp_timeout_ms, "status.snmp_timeout_ms", 100, 30000);
  BOOL(wait_completion, "status.wait_completion");
  BOOL(stop_on_error, "status.stop_on_error");
  STR(def_media, "defaults.media");
  if (!strcmp(key, "defaults.color_mode"))
  {
    static const char *const ok[] = { "color", "monochrome", NULL };

    if (!one_of(value, ok))
    {
      snprintf(err, errsz, "defaults.color_mode: '%s' must be color or monochrome", value);
      return -1;
    }
    strcpy(c->def_color, value);
    return 0;
  }
  if (!strcmp(key, "defaults.quality"))
  {
    static const char *const ok[] = { "draft", "normal", "high", NULL };

    if (!one_of(value, ok))
    {
      snprintf(err, errsz, "defaults.quality: '%s' must be draft, normal or high", value);
      return -1;
    }
    strcpy(c->def_quality, value);
    return 0;
  }
  if (!strcmp(key, "tone.halftone"))
  {
    static const char *const ok[] = { "screen", "diffusion", NULL };

    if (!one_of(value, ok))
    {
      snprintf(err, errsz, "tone.halftone: '%s' must be screen or diffusion", value);
      return -1;
    }
    strcpy(c->halftone, value);
    return 0;
  }
  if (!strcmp(key, "tone.curves"))
  {
    static const char *const ok[] = { "auto", "builtin", NULL };

    if (!one_of(value, ok))
    {
      snprintf(err, errsz, "tone.curves: '%s' must be auto (download from the device) or builtin", value);
      return -1;
    }
    strcpy(c->tone_curves, value);
    return 0;
  }
  if (!strcmp(key, "tone.levels"))
  {
    int v[4], n = sscanf(value, "%d,%d,%d,%d", v, v + 1, v + 2, v + 3);

    if (n != 4 || v[0] != 0 || v[1] <= v[0] || v[2] <= v[1] || v[3] <= v[2] || v[3] > 255)
    {
      snprintf(err, errsz, "tone.levels: need four increasing densities starting at 0 and at most 255, e.g. 0,85,170,255");
      return -1;
    }
    memcpy(c->levels, v, sizeof(v));
    return 0;
  }
  if (!strcmp(key, "registration.mode"))
  {
    static const char *const ok[] = { "auto", "off", "manual", NULL };

    if (!one_of(value, ok))
    {
      snprintf(err, errsz, "registration.mode: '%s' must be auto, off or manual", value);
      return -1;
    }
    strcpy(c->registration, value);
    return 0;
  }
  INT(reg_ttl_s, "registration.ttl_s", 0, 86400);
  if (!strcmp(key, "registration.values"))
  {
    int v[12], n = sscanf(value, "%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d", v, v + 1, v + 2,
                          v + 3, v + 4, v + 5, v + 6, v + 7, v + 8, v + 9, v + 10, v + 11);

    if (n != 12)
    {
      snprintf(err, errsz, "registration.values: need 12 comma-separated integers (K,Y,M,C x L,C,R)");
      return -1;
    }
    memcpy(c->reg_manual, v, sizeof(v));
    return 0;
  }
  if (!strcmp(key, "logging.level"))
  {
    static const char *const ok[] = { "debug", "info", "warn", "error", "fatal", NULL };

    if (!one_of(value, ok))
    {
      snprintf(err, errsz, "logging.level: '%s' must be debug, info, warn, error or fatal", value);
      return -1;
    }
    strcpy(c->log_level, value);
    return 0;
  }
  STR(log_file, "logging.file");
  STR(spool_dir, "paths.spool_dir");
  STR(state_file, "paths.state_file");
  STR(gs_path, "paths.ghostscript");
  snprintf(err, errsz, "unknown configuration key '%s'", key);
  return -1;
}

int
ufr_cfg_validate(const ufr_cfg_t *c, char *err, size_t errsz)
{
  if (!strcmp(c->registration, "manual"))
  {
    int i, any = 0;

    for (i = 0; i < 12; i++)
      any |= c->reg_manual[i] != 0;
    (void)any;       /* all-zero manual values are legal: they mean no correction */
  }
  if (c->printer_host[0] && strpbrk(c->printer_host, " /\\\"'"))
  {
    snprintf(err, errsz, "printer.host: invalid host name '%s'", c->printer_host);
    return -1;
  }
  return 0;
}

static char *
trim(char *s)
{
  char *e;

  while (isspace((unsigned char)*s))
    s++;
  e = s + strlen(s);
  while (e > s && isspace((unsigned char)e[-1]))
    *--e = 0;
  return s;
}

static int
load_file(ufr_cfg_t *c, const char *path, char *err, size_t errsz, char *warn, size_t warnsz)
{
  FILE *f = fopen(path, "r");
  char line[1024], section[64] = "";
  int ln = 0;
  struct stat st;

  if (!f)
  {
    snprintf(err, errsz, "cannot open %s: %s", path, strerror(errno));
    return -1;
  }
  if (fstat(fileno(f), &st) == 0 && (st.st_mode & 027) && warn)
    snprintf(warn, warnsz, "%s is accessible by other users (mode %04o); it may hold the SNMP community, use 0600 or 0640 (root:group)",
             path, st.st_mode & 07777);

  while (fgets(line, sizeof(line), f))
  {
    char *p, *eq, *key, *val, full[160], tmp[1024];
    int inq = 0;

    ln++;
    /* strip comments outside quotes */
    for (p = line; *p; p++)
    {
      if (*p == '"')
        inq = !inq;
      else if (*p == '#' && !inq)
      {
        *p = 0;
        break;
      }
    }
    p = trim(line);
    if (!*p)
      continue;
    if (*p == '[')
    {
      char *end = strchr(p, ']');

      if (!end)
      {
        snprintf(err, errsz, "%s:%d: malformed section header", path, ln);
        fclose(f);
        return -1;
      }
      *end = 0;
      snprintf(section, sizeof(section), "%s", trim(p + 1));
      continue;
    }
    eq = strchr(p, '=');
    if (!eq)
    {
      snprintf(err, errsz, "%s:%d: expected key = value", path, ln);
      fclose(f);
      return -1;
    }
    *eq = 0;
    key = trim(p);
    val = trim(eq + 1);
    if (*val == '"')
    {
      char *end = strrchr(val + 1, '"');

      if (!end)
      {
        snprintf(err, errsz, "%s:%d: unterminated string", path, ln);
        fclose(f);
        return -1;
      }
      *end = 0;
      val++;
    }
    snprintf(full, sizeof(full), "%s%s%s", section, section[0] ? "." : "", key);
    if (ufr_cfg_set(c, full, val, tmp, sizeof(tmp)))
    {
      snprintf(err, errsz, "%s:%d: %s", path, ln, tmp);
      fclose(f);
      return -1;
    }
  }
  fclose(f);
  return 0;
}

static const char *const all_keys[] =
{
  "printer.name", "printer.host", "printer.port", "printer.transport",
  "printer.snmp_port", "printer.http_port", "printer.connect_timeout_s", "printer.write_timeout_s", "printer.idle_timeout_s",
  "printer.connect_retries", "printer.max_queued_jobs", "ipp.listen", "ipp.port", "ipp.advertise", "status.enabled",
  "status.snmp_community", "status.poll_interval_s", "status.snmp_timeout_ms",
  "status.wait_completion", "status.stop_on_error", "defaults.media", "defaults.color_mode", "defaults.quality",
  "tone.halftone", "tone.curves", "tone.levels", "registration.mode", "registration.ttl_s", "registration.values", "logging.level",
  "logging.file", "paths.spool_dir", "paths.state_file", "paths.ghostscript", NULL
};

int
ufr_cfg_load(ufr_cfg_t *c, const char *path, int nover, const char *const *names,
               const char *const *values, char *err, size_t errsz, char *warn, size_t warnsz)
{
  char def[512];
  int i;
  const char *const *k;

  err[0] = 0;
  if (warn)
    warn[0] = 0;

  if (!path)
    path = getenv("UFR2LT_IPP_CONFIG");
  if (!path)
  {
    const char *home = getenv("HOME");

    if (access("/etc/ufr2lt-ipp/config.toml", R_OK) == 0)
      path = "/etc/ufr2lt-ipp/config.toml";
    else if (home)
    {
      snprintf(def, sizeof(def), "%s/.config/ufr2lt-ipp/config.toml", home);
      if (access(def, R_OK) == 0)
        path = def;
    }
  }
  if (path && load_file(c, path, err, errsz, warn, warnsz))
    return -1;

  /* environment: UFR2LT_IPP_<SECTION>_<KEY> */
  for (k = all_keys; *k; k++)
  {
    char env[160], *p;
    const char *v;
    char tmp[256];

    snprintf(env, sizeof(env), "UFR2LT_IPP_%s", *k);
    for (p = env; *p; p++)
      *p = *p == '.' ? '_' : (char)toupper((unsigned char)*p);
    if ((v = getenv(env)) != NULL && ufr_cfg_set(c, *k, v, tmp, sizeof(tmp)))
    {
      snprintf(err, errsz, "environment %s: %s", env, tmp);
      return -1;
    }
  }

  /* command line overrides */
  for (i = 0; i < nover; i++)
  {
    char tmp[256];

    if (ufr_cfg_set(c, names[i], values[i], tmp, sizeof(tmp)))
    {
      /* names that are not ours (PAPPL's own options) are ignored */
      if (!strncmp(tmp, "unknown configuration key", 25))
        continue;
      snprintf(err, errsz, "option %s: %s", names[i], tmp);
      return -1;
    }
  }
  return ufr_cfg_validate(c, err, errsz);
}
