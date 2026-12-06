/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * PAPPL driver for the Canon LBP7110Cw: driver data, raster callbacks that
 * feed the native-stream encoder, the ufr2lt:// raw device scheme, status.
 */
#define _GNU_SOURCE
#include "app.h"
#include "../cpca_http.h"
#include "../net.h"

#include <cups/raster.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

ufr_cfg_t g_cfg;

/* ------------------------------------------------------------------ */
/* Per-printer data                                                    */
/* ------------------------------------------------------------------ */

typedef struct
{
  char host[256];
  int port;
  ufr_status_provider_t *prov;
  ufr_poller_t *poller;
  int paused_by_us;
} app_printer_t;

static atomic_int g_offline;          /* last 9100 connect failed */

static void
printer_delete_cb(pappl_printer_t *printer, pappl_pr_driver_data_t *data)
{
  app_printer_t *ap = data->extension;

  (void)printer;
  if (!ap)
    return;
  ufr_poller_stop(ap->poller);
  ufr_status_destroy(ap->prov);
  free(ap);
  data->extension = NULL;
}

/* "ufr2lt://host:port" or "socket://host:port" -> host, port */
static int
parse_device_uri(const char *uri, char *host, size_t hsz, int *port)
{
  const char *p = strstr(uri, "://");
  ufr_net_cfg_t c;
  char tmp[300], *slash;

  if (!p)
    return -1;
  ufr_net_defaults(&c);
  snprintf(tmp, sizeof(tmp), "%s", p + 3);
  if ((slash = strchr(tmp, '/')) != NULL)
    *slash = 0;
  if (ufr_net_parse_hostport(&c, tmp))
    return -1;
  snprintf(host, hsz, "%s", c.host);
  *port = c.port;
  return 0;
}

/* ------------------------------------------------------------------ */
/* Media types                                                         */
/* ------------------------------------------------------------------ */

static const struct { const char *type; int code; } media_types[] =
{
  { "stationery", CPCA_MEDIA_AUTO },
  { "auto", CPCA_MEDIA_AUTO },
  { "stationery-lightweight", 0x0a },
  { "stationery-heavyweight", 0x08 },
  { "stationery-coated", 0x4d },
  { "transparency", 0x04 },
  { "labels", 0x07 },
  { "envelope", 0x06 },
  { "envelope-heavyweight", 0x5c },
};

static int
media_type_code(const char *type)
{
  size_t i;

  if (!type || !*type)
    return CPCA_MEDIA_AUTO;
  for (i = 0; i < sizeof(media_types) / sizeof(media_types[0]); i++)
    if (!strcmp(type, media_types[i].type))
      return media_types[i].code;
  return -1;
}

/* ------------------------------------------------------------------ */
/* Job handling                                                        */
/* ------------------------------------------------------------------ */

typedef struct
{
  ufr_job_t *job;
  ufr_jobparams_t p;
  int in_page;
  int have_life;
  unsigned long start_life;
  app_printer_t *ap;
} app_job_t;

static bool send_job(pappl_job_t *job, app_job_t *aj, pappl_device_t *device);

static app_printer_t *
job_printer_data(pappl_job_t *job)
{
  pappl_pr_driver_data_t d;

  papplPrinterGetDriverData(papplJobGetPrinter(job), &d);
  return d.extension;
}

static const char *
vendor_opt(pappl_pr_options_t *o, const char *name)
{
  return cupsGetOption(name, (int)o->num_vendor, o->vendor);
}

bool
ufr_job_start(pappl_job_t *job, pappl_pr_options_t *options, pappl_device_t *device)
{
  app_job_t *aj = calloc(1, sizeof(*aj));
  const ufr_paper_t *paper;
  int type;
  const char *v;
  char host[64] = "";

  (void)device;
  if (!aj)
    return false;
  ufr_jobparams_defaults(&aj->p);
  aj->ap = job_printer_data(job);

  /* media size */
  paper = ufr_paper_by_pwg(options->media.size_name);
  if (!paper)
    paper = ufr_paper_by_points(options->media.size_width * 72.0 / 2540.0,
                                  options->media.size_length * 72.0 / 2540.0, 3.0);
  if (!paper)
  {
    papplLogJob(job, PAPPL_LOGLEVEL_ERROR, "Unsupported media size '%s' (%dx%d)",
                options->media.size_name, options->media.size_width, options->media.size_length);
    papplJobSetMessage(job, "Unsupported media size %s", options->media.size_name);
    free(aj);
    return false;
  }
  aj->p.paper = paper;

  type = media_type_code(options->media.type);
  if (type < 0)
  {
    papplLogJob(job, PAPPL_LOGLEVEL_ERROR, "Unsupported media type '%s'", options->media.type);
    papplJobSetMessage(job, "Unsupported media type %s", options->media.type);
    free(aj);
    return false;
  }
  aj->p.media_type = type;

  /* One color decision for the whole native job (spec 03 "Mixed documents"):
   * monochrome only when the job asked for it. */
  aj->p.mono = options->print_color_mode == PAPPL_COLOR_MODE_MONOCHROME ||
               options->print_color_mode == PAPPL_COLOR_MODE_AUTO_MONOCHROME ||
               options->print_color_mode == PAPPL_COLOR_MODE_BI_LEVEL ||
               options->print_color_mode == PAPPL_COLOR_MODE_PROCESS_MONOCHROME;

  switch (options->print_quality)
  {
    case IPP_QUALITY_DRAFT: aj->p.ht.quality = UFR_Q_DRAFT; break;
    case IPP_QUALITY_HIGH: aj->p.ht.quality = UFR_Q_HIGH; break;
    default: aj->p.ht.quality = UFR_Q_NORMAL; break;
  }
  if ((v = vendor_opt(options, "toner-save")) != NULL)
    aj->p.ht.toner_save = !strcmp(v, "true") || !strcmp(v, "1") || !strcmp(v, "on");
  {
    int k;

    for (k = 0; k < 4; k++)
      aj->p.ht.levels[k] = (uint8_t)g_cfg.levels[k];
    aj->p.ht.mode = !strcmp(g_cfg.halftone, "diffusion") ? UFR_HT_DIFFUSION : UFR_HT_SCREEN;
  }
  aj->p.copies = options->copies > 0 ? options->copies : 1;
  aj->p.collate = 1;
  snprintf(aj->p.title, sizeof(aj->p.title), "%s", papplJobGetName(job) ? papplJobGetName(job) : "");
  snprintf(aj->p.user, sizeof(aj->p.user), "%s",
           papplJobGetUsername(job) && *papplJobGetUsername(job) ? papplJobGetUsername(job)
                                                                : "anonymous");
  gethostname(host, sizeof(host) - 1);
  snprintf(aj->p.host, sizeof(aj->p.host), "%s", host);

  /* registration */
  if (!strcmp(g_cfg.registration, "manual"))
  {
    memcpy(aj->p.reg.gap, g_cfg.reg_manual, sizeof(g_cfg.reg_manual));
    aj->p.reg.valid = 1;
  }
  else if (!strcmp(g_cfg.registration, "auto") && aj->ap && aj->ap->host[0])
  {
    ufr_cpca_registration_cached(aj->ap->host, g_cfg.http_port, 3000, g_cfg.reg_ttl_s, &aj->p.reg);
    papplLogJob(job, PAPPL_LOGLEVEL_INFO, "Registration %s",
                aj->p.reg.valid ? "read from the device" : "not available, using none");
  }

  /* device tone curves (spec 05/06): downloaded from the unit, cached by calibration time */
  if (!strcmp(g_cfg.tone_curves, "auto") && aj->ap && aj->ap->host[0])
  {
    int fb = ufr_cpca_curves_cached(aj->ap->host, g_cfg.http_port, 4000, g_cfg.reg_ttl_s,
                                      &aj->p.ht.curves);

    if (fb)
      papplLogJob(job, PAPPL_LOGLEVEL_WARN, "Tone curves not available from the device (%s), using the built-in fallback",
                  ufr_cpca_curves_last_error());
    else
      papplLogJob(job, PAPPL_LOGLEVEL_INFO, "Tone curves from the device");
  }

  /* life counter before sending (completion detection, G14) */
  if (g_cfg.status_enabled && g_cfg.wait_completion && aj->ap && aj->ap->prov)
  {
    ufr_status_t st;

    if (aj->ap->prov->poll(aj->ap->prov, &st) == 0 && st.have_life)
    {
      aj->have_life = 1;
      aj->start_life = st.life_pages;
    }
  }

  aj->job = ufr_job_new(&aj->p);
  if (!aj->job)
  {
    free(aj);
    return false;
  }

  /* Second or later document of a multiple-document job: the previous native
   * job was kept.  Same media/color/quality: keep appending to it.  Otherwise
   * end it (send it) and start a new native job (spec 03 "Mixed documents"). */
  {
    app_job_t *prev = papplJobGetData(job);

    if (prev)
    {
      if (prev->p.paper == aj->p.paper && prev->p.mono == aj->p.mono &&
          prev->p.media_type == aj->p.media_type && prev->p.ht.quality == aj->p.ht.quality &&
          prev->p.ht.toner_save == aj->p.ht.toner_save && prev->p.copies == aj->p.copies)
      {
        ufr_job_free(aj->job);
        free(aj);
        papplLogJob(job, PAPPL_LOGLEVEL_INFO, "Continuing the native job with the next document");
        return true;
      }
      papplLogJob(job, PAPPL_LOGLEVEL_INFO, "Media or color changed: ending the native job");
      papplJobSetData(job, NULL);
      if (!send_job(job, prev, device))
      {
        ufr_job_free(aj->job);
        free(aj);
        return false;
      }
    }
  }
  papplJobSetData(job, aj);
  papplLogJob(job, PAPPL_LOGLEVEL_INFO,
              "Native job: %s, %s, %s, %d copies, media type %02x", paper->ppd,
              aj->p.mono ? "monochrome" : "color",
              aj->p.ht.quality == UFR_Q_DRAFT ? "draft" : aj->p.ht.quality == UFR_Q_HIGH ? "high" : "normal",
              aj->p.copies, aj->p.media_type);
  return true;
}

bool
ufr_job_abort(pappl_job_t *job)
{
  app_job_t *aj = papplJobGetData(job);

  if (!aj)
    return false;
  papplJobSetData(job, NULL);
  ufr_job_free(aj->job);
  free(aj);
  return true;
}

const ufr_paper_t *
ufr_job_paper(pappl_job_t *job)
{
  app_job_t *aj = papplJobGetData(job);

  return aj ? aj->p.paper : NULL;
}

int
ufr_job_mono(pappl_job_t *job)
{
  app_job_t *aj = papplJobGetData(job);

  return aj ? aj->p.mono : 0;
}

bool
ufr_job_page_begin(pappl_job_t *job, int w, int h, ufr_pixfmt_t fmt)
{
  app_job_t *aj = papplJobGetData(job);

  if (!aj || aj->in_page)
    return false;
  if (ufr_job_begin_page(aj->job, w, h, fmt))
    return false;
  aj->in_page = 1;
  return true;
}

bool
ufr_job_page_row(pappl_job_t *job, const uint8_t *line)
{
  app_job_t *aj = papplJobGetData(job);

  return aj && aj->in_page && ufr_job_row(aj->job, line) == 0;
}

bool
ufr_job_page_end(pappl_job_t *job)
{
  app_job_t *aj = papplJobGetData(job);
  size_t before;

  if (!aj || !aj->in_page)
    return false;
  aj->in_page = 0;
  before = ufr_job_bytes(aj->job);
  if (ufr_job_end_page(aj->job))
    return false;
  if (ufr_job_bytes(aj->job) - before > 8u << 20)
    papplLogJob(job, PAPPL_LOGLEVEL_WARN, "Page %u has %lu bytes of data (> 8 MB); the device may run out of memory",
                ufr_job_pages(aj->job), (unsigned long)(ufr_job_bytes(aj->job) - before));
  return true;
}

/* Raster callbacks used by PAPPL's own JPEG/PNG/PWG-raster paths */

static bool
cb_rstartjob(pappl_job_t *job, pappl_pr_options_t *options, pappl_device_t *device)
{
  return ufr_job_start(job, options, device);
}

static bool
cb_rstartpage(pappl_job_t *job, pappl_pr_options_t *options, pappl_device_t *device,
              unsigned page)
{
  ufr_pixfmt_t fmt;

  (void)device;
  (void)page;
  if (options->header.cupsBitsPerColor != 8 ||
      (options->header.cupsBitsPerPixel != 8 && options->header.cupsBitsPerPixel != 24))
  {
    papplLogJob(job, PAPPL_LOGLEVEL_ERROR, "Unsupported raster format %ux%u bits",
                options->header.cupsBitsPerColor, options->header.cupsBitsPerPixel);
    return false;
  }
  fmt = options->header.cupsBitsPerPixel == 8 ? UFR_FMT_GRAY8 : UFR_FMT_RGB8;
  return ufr_job_page_begin(job, (int)options->header.cupsWidth,
                              (int)options->header.cupsHeight, fmt);
}

static bool
cb_rwriteline(pappl_job_t *job, pappl_pr_options_t *options, pappl_device_t *device,
              unsigned y, const unsigned char *line)
{
  (void)options;
  (void)device;
  (void)y;
  return ufr_job_page_row(job, line);
}

static bool
cb_rendpage(pappl_job_t *job, pappl_pr_options_t *options, pappl_device_t *device,
            unsigned page)
{
  (void)options;
  (void)device;
  (void)page;
  return ufr_job_page_end(job);
}

/* The native job's sink: write through the PAPPL device. */
typedef struct
{
  pappl_device_t *device;
  pappl_job_t *job;
} sink_t;

static int
dev_sink(void *ctx, const void *p, size_t n)
{
  sink_t *s = ctx;

  if (papplJobIsCanceled(s->job))
    return -1;
  return papplDeviceWrite(s->device, p, n) < 0 ? -1 : 0;
}

/* device context of the ufr2lt:// scheme (declared below) */
typedef struct
{
  ufr_net_cfg_t cfg;
  ufr_conn_t *conn;
  pappl_device_t *device;
  volatile int abort_flag;
} app_dev_t;

static bool
send_job(pappl_job_t *job, app_job_t *aj, pappl_device_t *device)
{
  bool ok = true;
  sink_t sink = { device, job };
  unsigned pages;

  if (!aj)
    return false;

  if (aj->in_page)
  {
    aj->in_page = 0;
    ok = false;                       /* page left open: failed mid-page */
    goto done;
  }
  pages = ufr_job_pages(aj->job);
  if (papplJobIsCanceled(job) || pages == 0)
  {
    ok = pages == 0 ? papplJobIsCanceled(job) : true;
    goto done;
  }

  papplLogJob(job, PAPPL_LOGLEVEL_INFO, "Sending %u page(s) x %d copies (%lu bytes of page data)",
              pages, aj->p.copies, (unsigned long)ufr_job_bytes(aj->job));
  if (ufr_job_write(aj->job, time(NULL), dev_sink, &sink) != 0)
  {
    if (!papplJobIsCanceled(job))
    {
      papplLogJob(job, PAPPL_LOGLEVEL_ERROR, "Sending the job to the printer failed");
      papplJobSetMessage(job, "Printer unreachable or connection lost");
      ok = false;
    }
    goto done;
  }
  papplDeviceFlush(device);
  atomic_store(&g_offline, 0);

  /* close the socket cleanly, then watch the device finish */
  {
    app_dev_t *d = papplDeviceGetData(device);

    if (d && d->conn)
    {
      int fr = ufr_conn_finish(d->conn);

      if (fr < 0)
        papplLogJob(job, PAPPL_LOGLEVEL_WARN, "Closing the connection reported an error");
      ufr_conn_close(d->conn);
      d->conn = NULL;
    }
  }
  if (aj->have_life && aj->ap && aj->ap->prov)
  {
    int total = (int)pages * aj->p.copies;
    int rc = ufr_wait_complete(aj->ap->prov, aj->start_life, total, 0, 2000, NULL);

    if (rc == 1)
    {
      papplLogJob(job, PAPPL_LOGLEVEL_WARN,
                  "Printer did not report completion in time; marking the job completed");
      papplJobSetMessage(job, "Completion not confirmed by the printer (timeout)");
    }
    else
      papplLogJob(job, PAPPL_LOGLEVEL_INFO, "Printer reports the job complete");
  }
  papplJobSetCopiesCompleted(job, 1);

done:
  ufr_job_free(aj->job);
  free(aj);
  return ok;
}

bool
ufr_job_finish(pappl_job_t *job, pappl_pr_options_t *options, pappl_device_t *device)
{
  app_job_t *aj = papplJobGetData(job);

  (void)options;
  if (!aj)
    return false;
  if (!aj->in_page && papplJobHasMoreDocuments(job))
    return true;                      /* keep the native job for the next document */
  papplJobSetData(job, NULL);
  return send_job(job, aj, device);
}

/* PWG/Apple raster *files* (documents of multiple-document jobs) */
static bool
cb_printfile(pappl_job_t *job, pappl_pr_options_t *options, pappl_device_t *device)
{
  const char *fn = papplJobGetFilename(job);
  int fd = fn ? open(fn, O_RDONLY) : -1;
  cups_raster_t *ras = fd >= 0 ? cupsRasterOpen(fd, CUPS_RASTER_READ) : NULL;
  cups_page_header2_t h;
  uint8_t *line = NULL;
  int pages = 0, ok = 1;

  if (!ras)
  {
    if (fd >= 0)
      close(fd);
    papplLogJob(job, PAPPL_LOGLEVEL_ERROR, "Unable to open raster file '%s'", fn ? fn : "");
    return false;
  }
  if (!ufr_job_start(job, options, device))
  {
    cupsRasterClose(ras);
    close(fd);
    return false;
  }
  while (ok && cupsRasterReadHeader2(ras, &h))
  {
    unsigned y;
    ufr_pixfmt_t fmt;

    if (h.cupsBitsPerColor != 8 || (h.cupsBitsPerPixel != 8 && h.cupsBitsPerPixel != 24) ||
        h.HWResolution[0] != 600 || h.HWResolution[1] != 600)
    {
      papplLogJob(job, PAPPL_LOGLEVEL_ERROR, "Unsupported raster page (%ux%u bits, %ux%u dpi)",
                  h.cupsBitsPerColor, h.cupsBitsPerPixel, h.HWResolution[0], h.HWResolution[1]);
      ok = 0;
      break;
    }
    fmt = h.cupsBitsPerPixel == 8 ? UFR_FMT_GRAY8 : UFR_FMT_RGB8;
    free(line);
    line = malloc(h.cupsBytesPerLine);
    if (!line || !ufr_job_page_begin(job, (int)h.cupsWidth, (int)h.cupsHeight, fmt))
    {
      ok = 0;
      break;
    }
    for (y = 0; y < h.cupsHeight && ok; y++)
    {
      if (cupsRasterReadPixels(ras, line, h.cupsBytesPerLine) != h.cupsBytesPerLine ||
          !ufr_job_page_row(job, line))
        ok = 0;
      if ((y & 63) == 0 && papplJobIsCanceled(job))
        ok = 0;
    }
    if (!ok || !ufr_job_page_end(job))
    {
      ok = 0;
      break;
    }
    pages++;
  }
  free(line);
  cupsRasterClose(ras);
  close(fd);
  if (!ok || pages == 0)
  {
    ufr_job_abort(job);
    return papplJobIsCanceled(job);
  }
  return ufr_job_finish(job, options, device);
}

static bool
cb_rendjob(pappl_job_t *job, pappl_pr_options_t *options, pappl_device_t *device)
{
  return ufr_job_finish(job, options, device);
}

/* ------------------------------------------------------------------ */
/* ufr2lt:// device scheme: raw 9100 with lazy connect                   */
/* ------------------------------------------------------------------ */

static bool
dev_open(pappl_device_t *device, const char *uri, const char *name)
{
  app_dev_t *d = calloc(1, sizeof(*d));
  char host[256];
  int port;

  (void)name;
  if (!d)
    return false;
  if (parse_device_uri(uri, host, sizeof(host), &port))
  {
    free(d);
    papplDeviceError(device, "Bad device URI '%s'", uri);
    return false;
  }
  ufr_net_defaults(&d->cfg);
  snprintf(d->cfg.host, sizeof(d->cfg.host), "%s", host);
  d->cfg.port = port;
  d->cfg.connect_timeout_ms = g_cfg.connect_timeout_s * 1000;
  d->cfg.write_timeout_ms = g_cfg.write_timeout_s * 1000;
  d->cfg.idle_timeout_ms = g_cfg.idle_timeout_s * 1000;
  d->cfg.retries = g_cfg.connect_retries;
  d->device = device;
  papplDeviceSetData(device, d);
  return true;
}

static void
dev_close(pappl_device_t *device)
{
  app_dev_t *d = papplDeviceGetData(device);

  if (!d)
    return;
  if (d->conn)
  {
    ufr_conn_finish(d->conn);
    ufr_conn_close(d->conn);
  }
  free(d);
  papplDeviceSetData(device, NULL);
}

static void
on_retry(void *ctx, int attempt, int err)
{
  app_dev_t *d = ctx;

  papplDeviceError(d->device, "Connect to %s:%d failed (%s), retry %d", d->cfg.host,
                   d->cfg.port, strerror(err), attempt);
}

static ssize_t
dev_write(pappl_device_t *device, const void *buf, size_t n)
{
  app_dev_t *d = papplDeviceGetData(device);

  if (!d)
    return -1;
  if (!d->conn)
  {
    int err = 0;

    d->conn = ufr_conn_open_retry(&d->cfg, &err, &d->abort_flag, on_retry, d);
    if (!d->conn)
    {
      atomic_store(&g_offline, 1);
      papplDeviceError(device, "Unable to connect to %s:%d: %s", d->cfg.host, d->cfg.port,
                       strerror(err));
      return -1;
    }
  }
  if (ufr_conn_write(d->conn, buf, n) != 0)
  {
    papplDeviceError(device, "Write to %s:%d failed: %s", d->cfg.host, d->cfg.port,
                     strerror(errno));
    ufr_conn_close(d->conn);
    d->conn = NULL;
    return -1;
  }
  return (ssize_t)n;
}

static ssize_t
dev_read(pappl_device_t *device, void *buf, size_t n)
{
  (void)device;
  (void)buf;
  (void)n;
  return 0;                 /* the printer sends nothing on 9100 */
}

static pappl_preason_t
dev_status(pappl_device_t *device)
{
  (void)device;
  return PAPPL_PREASON_NONE;
}

void
ufr_register_device_scheme(void)
{
  papplDeviceAddScheme("ufr2lt", PAPPL_DEVTYPE_CUSTOM_NETWORK, NULL, dev_open, dev_close,
                       dev_read, dev_write, dev_status, NULL);
}

/* ------------------------------------------------------------------ */
/* Status callback                                                     */
/* ------------------------------------------------------------------ */

static void
default_supplies(pappl_printer_t *printer)
{
  static const struct { const char *name; pappl_supply_color_t color; } t[4] =
  {
    { "Black Toner", PAPPL_SUPPLY_COLOR_BLACK }, { "Cyan Toner", PAPPL_SUPPLY_COLOR_CYAN },
    { "Magenta Toner", PAPPL_SUPPLY_COLOR_MAGENTA }, { "Yellow Toner", PAPPL_SUPPLY_COLOR_YELLOW }
  };
  pappl_supply_t s[4];
  int i;

  memset(s, 0, sizeof(s));
  for (i = 0; i < 4; i++)
  {
    snprintf(s[i].description, sizeof(s[i].description), "%s", t[i].name);
    s[i].is_consumed = true;
    s[i].level = -1;                 /* unknown until the device answers */
    s[i].type = PAPPL_SUPPLY_TYPE_TONER;
    s[i].color = t[i].color;
  }
  papplPrinterSetSupplies(printer, 4, s);
}

static bool
cb_status(pappl_printer_t *printer)
{
  pappl_pr_driver_data_t d;
  app_printer_t *ap;
  ufr_status_t st;
  int failures = 0, age;
  pappl_preason_t reasons = PAPPL_PREASON_NONE;
  pappl_supply_t supplies[UFR_MAX_SUPPLIES];
  int i;

  papplPrinterGetDriverData(printer, &d);
  ap = d.extension;
  if (!ap || !ap->poller)
  {
    default_supplies(printer);
    papplPrinterSetReasons(printer, atomic_load(&g_offline) ? PAPPL_PREASON_OFFLINE : 0,
                           atomic_load(&g_offline) ? 0 : PAPPL_PREASON_OFFLINE);
    return true;
  }

  age = ufr_poller_get(ap->poller, &st, &failures);
  if (age < 0)
  {
    /* never had an answer: transport-derived state only */
    default_supplies(printer);
    papplPrinterSetReasons(printer, atomic_load(&g_offline) ? PAPPL_PREASON_OFFLINE : 0,
                           atomic_load(&g_offline) ? 0 : PAPPL_PREASON_OFFLINE);
    return true;
  }

  if (st.reasons & UFR_R_MEDIA_LOW) reasons |= PAPPL_PREASON_MEDIA_LOW;
  if (st.reasons & UFR_R_MEDIA_EMPTY) reasons |= PAPPL_PREASON_MEDIA_EMPTY;
  if (st.reasons & UFR_R_MEDIA_NEEDED) reasons |= PAPPL_PREASON_MEDIA_NEEDED;
  if (st.reasons & UFR_R_TONER_LOW) reasons |= PAPPL_PREASON_TONER_LOW;
  if (st.reasons & UFR_R_TONER_EMPTY) reasons |= PAPPL_PREASON_TONER_EMPTY;
  if (st.reasons & UFR_R_SUPPLY_MISSING) reasons |= PAPPL_PREASON_MARKER_SUPPLY_MISSING;
  if (st.reasons & UFR_R_DOOR_OPEN) reasons |= PAPPL_PREASON_DOOR_OPEN;
  if (st.reasons & (UFR_R_COVER_OPEN | UFR_R_INTERLOCK_OPEN)) reasons |= PAPPL_PREASON_COVER_OPEN;
  if (st.reasons & UFR_R_MEDIA_JAM) reasons |= PAPPL_PREASON_MEDIA_JAM;
  if (st.reasons & UFR_R_INPUT_TRAY_MISSING) reasons |= PAPPL_PREASON_INPUT_TRAY_MISSING;
  if (st.reasons & UFR_R_WASTE_ALMOST_FULL) reasons |= PAPPL_PREASON_MARKER_WASTE_ALMOST_FULL;
  if (st.reasons & UFR_R_WASTE_FULL) reasons |= PAPPL_PREASON_MARKER_WASTE_FULL;
  if (st.reasons & (UFR_R_OFFLINE | UFR_R_SERVICE | UFR_R_FUSER_OVER | UFR_R_FUSER_UNDER |
                    UFR_R_OPC_LIFE_OVER | UFR_R_OUTPUT_FULL | UFR_R_OUTPUT_TRAY_MISSING |
                    UFR_R_OTHER))
    reasons |= (st.reasons & UFR_R_OFFLINE) ? PAPPL_PREASON_OFFLINE : PAPPL_PREASON_OTHER;
  if (atomic_load(&g_offline) || failures >= 3)
    reasons |= PAPPL_PREASON_OFFLINE;

  papplPrinterSetReasons(printer, reasons, (~reasons) & PAPPL_PREASON_DEVICE_STATUS);

  /* printer-state = stopped for the conditions of spec 06 (G4 table).  An empty
   * cassette stops the printer only while a job is waiting. */
  if (g_cfg.stop_on_error)
  {
    uint32_t stop = st.reasons & UFR_R_STOPPING;
    int want_stop;

    if (stop == UFR_R_MEDIA_EMPTY && papplPrinterGetNumberOfActiveJobs(printer) == 0)
      stop = 0;
    want_stop = st.valid && stop != 0;
    if (want_stop && !ap->paused_by_us)
    {
      papplPrinterSetDeviceStopped(printer, true);
      ap->paused_by_us = 1;
    }
    else if (!want_stop && ap->paused_by_us)
    {
      papplPrinterSetDeviceStopped(printer, false);
      ap->paused_by_us = 0;
    }
  }

  for (i = 0; i < st.nsup && i < UFR_MAX_SUPPLIES; i++)
  {
    memset(&supplies[i], 0, sizeof(supplies[i]));
    snprintf(supplies[i].description, sizeof(supplies[i].description), "%s", st.sup[i].name);
    supplies[i].is_consumed = true;
    supplies[i].level = st.sup[i].level < 0 ? -1 : st.sup[i].level;
    supplies[i].type = PAPPL_SUPPLY_TYPE_TONER;
    supplies[i].color = !strcmp(st.sup[i].color, "#000000") ? PAPPL_SUPPLY_COLOR_BLACK
                      : !strcmp(st.sup[i].color, "#00FFFF") ? PAPPL_SUPPLY_COLOR_CYAN
                      : !strcmp(st.sup[i].color, "#FF00FF") ? PAPPL_SUPPLY_COLOR_MAGENTA
                      : !strcmp(st.sup[i].color, "#FFFF00") ? PAPPL_SUPPLY_COLOR_YELLOW
                                                            : PAPPL_SUPPLY_COLOR_NO_COLOR;
  }
  if (st.nsup > 0)
    papplPrinterSetSupplies(printer, st.nsup, supplies);
  return true;
}

/* ------------------------------------------------------------------ */
/* Test page                                                           */
/* ------------------------------------------------------------------ */

#include "../testpage.h"

static const char *
cb_testpage(pappl_printer_t *printer, char *buffer, size_t bufsize)
{
  pappl_pr_driver_data_t d;
  const ufr_paper_t *paper;
  cups_page_header2_t h;
  cups_raster_t *ras;
  uint8_t *row;
  int fd, y;

  papplPrinterGetDriverData(printer, &d);
  paper = ufr_paper_by_pwg(d.media_default.size_name);
  if (!paper)
    paper = ufr_paper_by_ppd("Letter");

  snprintf(buffer, bufsize, "/tmp/ufr2lt-testpage-%d-XXXXXX.pwg", (int)getpid());
  fd = mkstemps(buffer, 4);
  if (fd < 0)
    return NULL;
  ras = cupsRasterOpen(fd, CUPS_RASTER_WRITE_PWG);
  if (!ras)
  {
    close(fd);
    unlink(buffer);
    return NULL;
  }
  memset(&h, 0, sizeof(h));
  cupsRasterInitPWGHeader(&h, pwgMediaForPWG(paper->pwg), "srgb_8", 600, 600, "one-sided", NULL);
  if (!cupsRasterWriteHeader2(ras, &h))
  {
    cupsRasterClose(ras);
    close(fd);
    unlink(buffer);
    return NULL;
  }
  row = malloc((size_t)h.cupsBytesPerLine > (size_t)paper->w * 3 ? h.cupsBytesPerLine
                                                                 : (size_t)paper->w * 3);
  for (y = 0; y < (int)h.cupsHeight; y++)
  {
    memset(row, 255, h.cupsBytesPerLine);
    if (y < paper->h)
      ufr_testpage_row(paper, paper->ppd, y, row);
    cupsRasterWritePixels(ras, row, h.cupsBytesPerLine);
  }
  free(row);
  cupsRasterClose(ras);
  close(fd);
  return buffer;
}

/* Identify-Printer: the device has no display, so print the test page */
static void
cb_identify(pappl_printer_t *printer, pappl_identify_actions_t actions, const char *message)
{
  char buffer[256];
  const char *fn;

  (void)actions;
  papplLogPrinter(printer, PAPPL_LOGLEVEL_INFO, "Identify-Printer%s%s: printing the test page",
                  message ? ": " : "", message ? message : "");
  if ((fn = cb_testpage(printer, buffer, sizeof(buffer))) != NULL)
    papplJobCreateWithFile(printer, "identify", "image/pwg-raster", "Identify printer", 0, NULL, fn);
}

/* ------------------------------------------------------------------ */
/* Driver callback                                                     */
/* ------------------------------------------------------------------ */

const char *
ufr_autoadd_cb(const char *device_info, const char *device_uri, const char *device_id,
                 void *data)
{
  (void)device_info;
  (void)device_uri;
  (void)data;
  if (device_id && strstr(device_id, "LBP7110Cw") && strstr(device_id, "UFR2LT"))
    return UFR_DRIVER_NAME;
  return NULL;
}

bool
ufr_driver_cb(pappl_system_t *system, const char *driver_name, const char *device_uri,
                const char *device_id, pappl_pr_driver_data_t *data, ipp_t **attrs, void *cbdata)
{
  int i, n = 0;
  app_printer_t *ap;
  const ufr_paper_t *def;
  static const char *types[] = { "stationery", "stationery-lightweight", "stationery-heavyweight",
                                 "stationery-coated", "transparency", "labels", "envelope",
                                 "envelope-heavyweight" };

  (void)device_id;
  (void)cbdata;
  if (!driver_name || strcmp(driver_name, UFR_DRIVER_NAME))
  {
    papplLog(system, PAPPL_LOGLEVEL_ERROR, "Unknown driver '%s'", driver_name ? driver_name : "");
    return false;
  }

  data->delete_cb = printer_delete_cb;
  data->rstartjob_cb = cb_rstartjob;
  data->rstartpage_cb = cb_rstartpage;
  data->rwriteline_cb = cb_rwriteline;
  data->rendpage_cb = cb_rendpage;
  data->rendjob_cb = cb_rendjob;
  data->printfile_cb = cb_printfile;
  data->status_cb = cb_status;
  data->testpage_cb = cb_testpage;
  data->identify_cb = cb_identify;
  data->identify_default = PAPPL_IDENTIFY_ACTIONS_DISPLAY;
  data->identify_supported = PAPPL_IDENTIFY_ACTIONS_DISPLAY;
  data->format = "image/pwg-raster";

  snprintf(data->make_and_model, sizeof(data->make_and_model), "Canon LBP7110Cw");
  data->ppm = 14;
  data->ppm_color = 14;
  data->kind = PAPPL_KIND_DOCUMENT | PAPPL_KIND_PHOTO | PAPPL_KIND_ENVELOPE;
  data->has_supplies = true;
  data->orient_default = IPP_ORIENT_PORTRAIT;
  data->color_supported = PAPPL_COLOR_MODE_COLOR | PAPPL_COLOR_MODE_MONOCHROME;
  data->color_default = !strcmp(g_cfg.def_color, "monochrome") ? PAPPL_COLOR_MODE_MONOCHROME
                                                               : PAPPL_COLOR_MODE_COLOR;
  data->content_default = PAPPL_CONTENT_AUTO;
  data->quality_default = !strcmp(g_cfg.def_quality, "draft")  ? IPP_QUALITY_DRAFT
                          : !strcmp(g_cfg.def_quality, "high") ? IPP_QUALITY_HIGH
                                                               : IPP_QUALITY_NORMAL;
  data->scaling_default = PAPPL_SCALING_AUTO;
  data->raster_types = PAPPL_PWG_RASTER_TYPE_SGRAY_8 | PAPPL_PWG_RASTER_TYPE_SRGB_8;
  data->duplex = PAPPL_DUPLEX_NONE;
  data->sides_supported = PAPPL_SIDES_ONE_SIDED;
  data->sides_default = PAPPL_SIDES_ONE_SIDED;
  data->num_resolution = 1;
  data->x_resolution[0] = data->y_resolution[0] = 600;
  data->x_default = data->y_default = 600;
  data->borderless = false;
  data->left_right = 500;               /* 14.17 pt */
  data->bottom_top = 500;

  for (i = 0; i < ufr_npapers && n < PAPPL_MAX_MEDIA; i++)
    data->media[n++] = ufr_papers[i].pwg;
  data->num_media = n;

  def = ufr_paper_by_pwg(g_cfg.def_media);
  if (!def)
    def = ufr_paper_by_ppd("Letter");
  /* ready media: one input ("auto"); sizes and margins filled in completely,
   * PAPPL validates them */
  snprintf(data->media_ready[0].size_name, sizeof(data->media_ready[0].size_name), "%s", def->pwg);
  {
    pwg_media_t *pm = pwgMediaForPWG(def->pwg);

    data->media_ready[0].size_width = pm->width;
    data->media_ready[0].size_length = pm->length;
  }
  data->media_ready[0].bottom_margin = data->bottom_top;
  data->media_ready[0].top_margin = data->bottom_top;
  data->media_ready[0].left_margin = data->left_right;
  data->media_ready[0].right_margin = data->left_right;
  data->media_ready[0].tracking = PAPPL_MEDIA_TRACKING_MARK;
  snprintf(data->media_ready[0].source, sizeof(data->media_ready[0].source), "auto");
  snprintf(data->media_ready[0].type, sizeof(data->media_ready[0].type), "stationery");
  data->media_default = data->media_ready[0];

  data->num_source = 1;
  data->source[0] = "auto";
  data->num_bin = 1;
  data->bin[0] = "auto";
  data->bin_default = 0;
  data->num_type = (int)(sizeof(types) / sizeof(types[0]));
  for (i = 0; i < data->num_type; i++)
    data->type[i] = types[i];

  /* vendor extension: host-side toner save */
  data->num_vendor = 1;
  data->vendor[0] = "toner-save";
  if (attrs)
  {
    *attrs = ippNew();
    ippAddBoolean(*attrs, IPP_TAG_PRINTER, "toner-save-default", 0);
    ippAddBoolean(*attrs, IPP_TAG_PRINTER, "toner-save-supported", 1);
    ippAddString(*attrs, IPP_TAG_PRINTER, IPP_CONST_TAG(IPP_TAG_KEYWORD),
                 "pwg-raster-document-sheet-back", NULL, "normal");
    ippAddString(*attrs, IPP_TAG_PRINTER, IPP_CONST_TAG(IPP_TAG_KEYWORD),
                 "print-rendering-intent-default", NULL, "auto");
    ippAddString(*attrs, IPP_TAG_PRINTER, IPP_CONST_TAG(IPP_TAG_KEYWORD),
                 "print-rendering-intent-supported", NULL, "auto");
    ippAddBoolean(*attrs, IPP_TAG_PRINTER, "preferred-attributes-supported", 0);
    {
      static const char *const docattrs[] = { "document-format", "document-name" };

      ippAddStrings(*attrs, IPP_TAG_PRINTER, IPP_CONST_TAG(IPP_TAG_KEYWORD),
                    "document-creation-attributes-supported", 2, NULL, docattrs);
    }
  }

  /* per-printer status provider and poller */
  ap = calloc(1, sizeof(*ap));
  if (!ap)
    return false;
  if (parse_device_uri(device_uri, ap->host, sizeof(ap->host), &ap->port) != 0)
    ap->host[0] = 0;
  if (g_cfg.status_enabled && ap->host[0])
  {
    snmp_cfg_t sc;

    snmp_cfg_defaults(&sc);
    snprintf(sc.host, sizeof(sc.host), "%s", ap->host);
    sc.port = g_cfg.snmp_port;
    snprintf(sc.community, sizeof(sc.community), "%s", g_cfg.snmp_community);
    sc.timeout_ms = g_cfg.snmp_timeout_ms;
    ap->prov = ufr_status_snmp(&sc);
  }
  else
    ap->prov = ufr_status_none();
  if (ap->prov && g_cfg.status_enabled && ap->host[0])
    ap->poller = ufr_poller_start(ap->prov, g_cfg.poll_interval_s);
  data->extension = ap;
  return true;
}
