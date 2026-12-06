/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * ufr2lt-ipp: IPP printer application for the Canon LBP7110Cw.
 * Built on PAPPL; the native-stream encoder is in the parent directory.
 */
#define _GNU_SOURCE
#include "app.h"

#include <errno.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static pappl_pr_driver_t drivers[] =
{
  { UFR_DRIVER_NAME, "Canon LBP7110Cw", UFR_DEVICE_ID, NULL }
};

static void
usage_cb(void *data)
{
  (void)data;
  puts("Canon LBP7110Cw options (name=value, use with -o):\n"
       "  config=PATH                  configuration file (TOML)\n"
       "  printer.host=HOST            printer address; added at startup when no printer exists\n"
       "  printer.port=9100            raw print port\n"
       "  ipp.listen=localhost         address to listen on ('*' = all interfaces)\n"
       "  ipp.port=1631                IPP port\n"
       "  status.snmp_community=public SNMP community for status\n"
       "  status.enabled=true          poll the printer over SNMP\n"
       "  registration.mode=auto       auto | off | manual\n"
       "  defaults.media=na_letter_8.5x11in  defaults.color_mode=color  defaults.quality=normal\n"
       "  logging.level=info           logging.file=-\n"
       "See docs/CONFIG.md for every key.");
}

static pappl_loglevel_t
loglevel_from(const char *s)
{
  if (!strcmp(s, "debug")) return PAPPL_LOGLEVEL_DEBUG;
  if (!strcmp(s, "warn")) return PAPPL_LOGLEVEL_WARN;
  if (!strcmp(s, "error")) return PAPPL_LOGLEVEL_ERROR;
  if (!strcmp(s, "fatal")) return PAPPL_LOGLEVEL_FATAL;
  return PAPPL_LOGLEVEL_INFO;
}

static void
default_state_file(char *buf, size_t sz)
{
  const char *xdg = getenv("XDG_STATE_HOME"), *home = getenv("HOME");

  if (geteuid() == 0)
    snprintf(buf, sz, "/var/lib/ufr2lt-ipp/state");
  else if (xdg && *xdg)
    snprintf(buf, sz, "%s/ufr2lt-ipp/state", xdg);
  else if (home)
    snprintf(buf, sz, "%s/.local/state/ufr2lt-ipp/state", home);
  else
    snprintf(buf, sz, "/tmp/ufr2lt-ipp.state");
}

static void
mkdir_p_parent(const char *path)
{
  char tmp[512], *p;

  snprintf(tmp, sizeof(tmp), "%s", path);
  for (p = tmp + 1; *p; p++)
    if (*p == '/')
    {
      *p = 0;
      mkdir(tmp, 0700);
      *p = '/';
    }
}

static void
no_advert_cb(pappl_printer_t *printer, void *data)
{
  (void)data;
  papplPrinterSetDNSSDName(printer, NULL);
}

static void
queue_limit_cb(pappl_printer_t *printer, void *data)
{
  (void)data;
  papplPrinterSetMaxActiveJobs(printer, g_cfg.max_queued_jobs);
}

static pappl_system_t *
system_cb(int num_options, cups_option_t *options, void *data)
{
  pappl_system_t *system;
  char err[256], warn[256], statefile[512];
  const char *cfgpath = NULL, *names[64], *values[64];
  int i, n = 0;
  static char state_path[512];
  static pappl_version_t versions[1] =
    { { "Canon LBP7110Cw printer application", "", UFR_APP_VERSION, { 0, 1, 0, 0 } } };

  (void)data;
  for (i = 0; i < num_options && n < 64; i++)
  {
    if (!strcmp(options[i].name, "config"))
      cfgpath = options[i].value;
    else
    {
      names[n] = options[i].name;
      values[n++] = options[i].value;
    }
  }

  ufr_cfg_defaults(&g_cfg);
  if (ufr_cfg_load(&g_cfg, cfgpath, n, names, values, err, sizeof(err), warn, sizeof(warn)))
  {
    fprintf(stderr, "ufr2lt-ipp: configuration error: %s\n", err);
    return NULL;
  }

  system = papplSystemCreate(PAPPL_SOPTIONS_WEB_INTERFACE | PAPPL_SOPTIONS_WEB_LOG | PAPPL_SOPTIONS_NO_TLS,
                             "Canon LBP7110Cw", g_cfg.ipp_port, NULL,
                             g_cfg.spool_dir[0] ? g_cfg.spool_dir : NULL, g_cfg.log_file,
                             loglevel_from(g_cfg.log_level), NULL, false);
  if (!system)
    return NULL;
  if (warn[0])
    papplLog(system, PAPPL_LOGLEVEL_WARN, "%s", warn);

  /* bind only where asked: localhost by default (spec 03 Security) */
  if (!papplSystemAddListeners(system, !strcmp(g_cfg.ipp_listen, "*") ? NULL : g_cfg.ipp_listen))
  {
    papplLog(system, PAPPL_LOGLEVEL_FATAL, "Unable to listen on %s port %d", g_cfg.ipp_listen,
             g_cfg.ipp_port);
    papplSystemDelete(system);
    return NULL;
  }

  papplSystemSetPrinterDrivers(system, (int)(sizeof(drivers) / sizeof(drivers[0])), drivers,
                               ufr_autoadd_cb, NULL, ufr_driver_cb, "ufr2lt-ipp");
  papplSystemSetFooterHTML(system, "Canon LBP7110Cw printer application " UFR_APP_VERSION);
  papplSystemSetVersions(system, 1, versions);
  ufr_register_filters(system);

  if (g_cfg.state_file[0])
    snprintf(state_path, sizeof(state_path), "%s", g_cfg.state_file);
  else
  {
    default_state_file(statefile, sizeof(statefile));
    snprintf(state_path, sizeof(state_path), "%s", statefile);
  }
  mkdir_p_parent(state_path);
  papplSystemSetSaveCallback(system, (pappl_save_cb_t)papplSystemSaveState, state_path);

  if (!papplSystemLoadState(system, state_path) && g_cfg.printer_host[0])
  {
    char uri[400];

    snprintf(uri, sizeof(uri), "ufr2lt://%s:%d", g_cfg.printer_host, g_cfg.printer_port);
    if (!papplPrinterCreate(system, 0, g_cfg.printer_name, UFR_DRIVER_NAME, UFR_DEVICE_ID, uri))
      papplLog(system, PAPPL_LOGLEVEL_ERROR, "Unable to add the printer %s", uri);
    else
      papplLog(system, PAPPL_LOGLEVEL_INFO, "Added printer '%s' at %s", g_cfg.printer_name, uri);
  }

  papplSystemIteratePrinters(system, queue_limit_cb, NULL);
  if (!g_cfg.ipp_advertise)
  {
    /* no mDNS/DNS-SD announcements unless asked (spec: bind only what we own) */
    papplSystemSetDNSSDName(system, NULL);
    papplSystemIteratePrinters(system, no_advert_cb, NULL);
  }
  return system;
}

int
main(int argc, char *argv[])
{
  umask(077);                       /* spool, state and log files are private */
  ufr_register_device_scheme();
  return papplMainloop(argc, argv, UFR_APP_VERSION, NULL,
                       (int)(sizeof(drivers) / sizeof(drivers[0])), drivers, ufr_autoadd_cb,
                       ufr_driver_cb, NULL, NULL, system_cb, usage_cb, "ufr2lt-ipp");
}
