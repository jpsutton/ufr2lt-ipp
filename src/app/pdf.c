/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * PDF input: render with Ghostscript at 600 dpi to a PNM stream and feed the
 * pages to the encoder band by band (spec 05 "Rendering").
 */
#define _GNU_SOURCE
#include "app.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static int
pnm_int(FILE *f)
{
  int c, v = 0, got = 0;

  while ((c = fgetc(f)) != EOF)
  {
    if (c == '#')
    {
      while ((c = fgetc(f)) != EOF && c != '\n')
        ;
    }
    else if (c >= '0' && c <= '9')
    {
      v = c - '0';
      got = 1;
      break;
    }
    else if (c > ' ')
      return -1;
  }
  if (!got)
    return -1;
  while ((c = fgetc(f)) != EOF && c >= '0' && c <= '9')
    v = v * 10 + (c - '0');
  return v;               /* the byte after the number (whitespace) is consumed */
}

/* Read "P5"/"P6" page header. Returns channels (1/3) or 0 at EOF/error. */
static int
pnm_header(FILE *f, int *w, int *h)
{
  int c1 = fgetc(f), c2, maxv;

  if (c1 == EOF)
    return 0;
  c2 = fgetc(f);
  if (c1 != 'P' || (c2 != '5' && c2 != '6'))
    return 0;
  if ((*w = pnm_int(f)) <= 0 || (*h = pnm_int(f)) <= 0 || (maxv = pnm_int(f)) != 255)
    return 0;
  return c2 == '6' ? 3 : 1;
}

static bool
pdf_filter(pappl_job_t *job, pappl_device_t *device, void *data)
{
  pappl_pr_options_t *options = papplJobCreatePrintOptions(job, 1, true);
  const ufr_paper_t *paper;
  int mono, landscape, rev_landscape, rev_portrait;
  int gw, gh, outfd[2], pages = 0, status = 0, failed = 0;
  char dim[64], sdev[32];
  pid_t pid;
  FILE *in, *errf = tmpfile();
  char errline[200] = "";

  (void)data;
  if (!options)
    return false;
  if (!ufr_job_start(job, options, device))
  {
    papplJobDeletePrintOptions(options);
    return false;
  }
  paper = ufr_job_paper(job);
  mono = ufr_job_mono(job);
  landscape = options->orientation_requested == IPP_ORIENT_LANDSCAPE;
  rev_landscape = options->orientation_requested == IPP_ORIENT_REVERSE_LANDSCAPE;
  rev_portrait = options->orientation_requested == IPP_ORIENT_REVERSE_PORTRAIT;
  gw = (landscape || rev_landscape) ? paper->h : paper->w;
  gh = (landscape || rev_landscape) ? paper->w : paper->h;
  snprintf(dim, sizeof(dim), "-g%dx%d", gw, gh);
  snprintf(sdev, sizeof(sdev), "-sDEVICE=%s", mono ? "pgmraw" : "ppmraw");

  if (pipe(outfd) < 0)
  {
    ufr_job_abort(job);
    papplJobDeletePrintOptions(options);
    return false;
  }
  signal(SIGPIPE, SIG_IGN);
  pid = fork();
  if (pid < 0)
  {
    close(outfd[0]);
    close(outfd[1]);
    ufr_job_abort(job);
    papplJobDeletePrintOptions(options);
    return false;
  }
  if (pid == 0)
  {
    int nul = open("/dev/null", O_RDONLY);

    dup2(nul, 0);
    dup2(outfd[1], 1);
    if (errf)
      dup2(fileno(errf), 2);
    close(outfd[0]);
    close(outfd[1]);
    execlp(g_cfg.gs_path, g_cfg.gs_path, "-q", "-dNOPAUSE", "-dBATCH", "-dSAFER", sdev, "-r600",
           dim, "-dFIXEDMEDIA", "-dPDFFitPage", "-dTextAlphaBits=4", "-dGraphicsAlphaBits=4",
           "-dAutoRotatePages=/None", "-sOutputFile=-", papplJobGetFilename(job), (char *)NULL);
    _exit(127);
  }
  close(outfd[1]);
  in = fdopen(outfd[0], "rb");

  for (;;)
  {
    int w, h, ch, y, x;
    uint8_t *page = NULL, *row;
    int ow, oh;

    ch = pnm_header(in, &w, &h);
    if (!ch)
      break;
    ow = (landscape || rev_landscape) ? h : w;     /* rotated size */
    oh = (landscape || rev_landscape) ? w : h;
    row = malloc((size_t)(ow > w ? ow : w) * ch + 8);
    if (!row || !ufr_job_page_begin(job, ow, oh, ch == 3 ? UFR_FMT_RGB8 : UFR_FMT_GRAY8))
    {
      free(row);
      failed = 1;
      break;
    }

    if (landscape || rev_landscape || rev_portrait)
    {
      /* whole-page buffer needed for rotation */
      page = malloc((size_t)w * h * ch);
      if (!page || fread(page, (size_t)w * ch, (size_t)h, in) != (size_t)h)
      {
        free(page);
        free(row);
        failed = 1;
        break;
      }
      for (y = 0; y < oh && !failed; y++)
      {
        for (x = 0; x < ow; x++)
        {
          int sx, sy;

          if (landscape)
          {
            sx = w - 1 - y;      /* new(x,y) = L(lw-1-y, x) */
            sy = x;
          }
          else if (rev_landscape)
          {
            sx = y;              /* new(x,y) = L(y, lh-1-x) */
            sy = h - 1 - x;
          }
          else
          {
            sx = w - 1 - x;      /* 180 degrees */
            sy = h - 1 - y;
          }
          memcpy(row + (size_t)x * ch, page + ((size_t)sy * w + sx) * ch, (size_t)ch);
        }
        if (!ufr_job_page_row(job, row))
          failed = 1;
        if ((y & 63) == 0 && papplJobIsCanceled(job))
          failed = 1;
      }
      free(page);
    }
    else
    {
      for (y = 0; y < h; y++)
      {
        if (fread(row, (size_t)w * ch, 1, in) != 1)
        {
          failed = 1;
          break;
        }
        if (!ufr_job_page_row(job, row))
        {
          failed = 1;
          break;
        }
        if ((y & 63) == 0 && papplJobIsCanceled(job))
        {
          failed = 1;
          break;
        }
      }
    }
    free(row);
    if (failed || !ufr_job_page_end(job))
    {
      failed = 1;
      break;
    }
    pages++;
    papplJobSetImpressionsCompleted(job, 1);
  }

  if (failed)
    kill(pid, SIGTERM);
  fclose(in);
  waitpid(pid, &status, 0);
  if (errf)
  {
    rewind(errf);
    if (fgets(errline, sizeof(errline), errf))
      errline[strcspn(errline, "\r\n")] = 0;
    fclose(errf);
  }

  if (papplJobIsCanceled(job))
  {
    ufr_job_abort(job);
    papplJobDeletePrintOptions(options);
    return true;
  }
  if (failed || pages == 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0)
  {
    papplLogJob(job, PAPPL_LOGLEVEL_ERROR, "Unable to render the PDF (%d page(s) done, gs status %d): %s",
                pages, WIFEXITED(status) ? WEXITSTATUS(status) : -1, errline);
    papplJobSetMessage(job, "Unable to process the PDF document");
    ufr_job_abort(job);
    papplJobDeletePrintOptions(options);
    return false;
  }

  papplJobSetImpressions(job, pages);
  {
    bool ok = ufr_job_finish(job, options, device);

    papplJobDeletePrintOptions(options);
    return ok;
  }
}

void
ufr_register_filters(pappl_system_t *system)
{
  papplSystemAddMIMEFilter(system, "application/pdf", "image/pwg-raster", pdf_filter, NULL);
}
