/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * ufr2lt-mkjob: build a native UFR II LT job file from a PNM image or the
 * built-in test page.  Useful for offline checks; never talks to a printer.
 */
#include "../src/job.h"
#include "../src/testpage.h"

#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int
write_cb(void *ctx, const void *p, size_t n)
{
  return fwrite(p, 1, n, (FILE *)ctx) == n ? 0 : -1;
}

static int
pnm_token(FILE *f, char *buf, size_t sz)
{
  int c;
  size_t n = 0;

  while ((c = fgetc(f)) != EOF)
  {
    if (c == '#')
      while ((c = fgetc(f)) != EOF && c != '\n')
        ;
    else if (c > ' ')
      break;
  }
  while (c != EOF && c > ' ' && n + 1 < sz)
  {
    buf[n++] = (char)c;
    c = fgetc(f);
  }
  buf[n] = 0;
  return n ? 0 : -1;
}

static void
usage(void)
{
  fprintf(stderr,
          "usage: ufr2lt-mkjob [options] (image.pnm | --testpage) -o job.bin\n"
          "  -p SIZE     PPD-style size name (default Letter; see below)\n"
          "  -m          monochrome job\n"
          "  -q Q        draft | normal | high\n"
          "  -c N        copies (1-999)     -U  uncollated\n"
          "  -s          toner save\n"
          "  -t TITLE -u USER -H HOST -T UNIXTIME\n"
          "  -r K0,K1,K2,Y0,Y1,Y2,M0,M1,M2,C0,C1,C2   registration (micrometres)\n"
          "  -M N        media type code in hex (default fe = auto)\n"
          "sizes:");
  for (int i = 0; i < ufr_npapers; i++)
    fprintf(stderr, " %s", ufr_papers[i].ppd);
  fprintf(stderr, "\n");
}

int
main(int argc, char **argv)
{
  ufr_jobparams_t jp;
  const char *out = NULL, *in = NULL;
  int testpage = 0, opt;
  time_t when = time(NULL);
  static const struct option lo[] = { { "testpage", 0, NULL, 'X' }, { NULL, 0, NULL, 0 } };

  ufr_jobparams_defaults(&jp);
  while ((opt = getopt_long(argc, argv, "p:mq:c:Ust:u:H:T:r:M:o:", lo, NULL)) != -1)
    switch (opt)
    {
      case 'p':
        jp.paper = ufr_paper_by_ppd(optarg);
        if (!jp.paper)
        {
          usage();
          return 2;
        }
        break;
      case 'm': jp.mono = 1; break;
      case 'q':
        jp.ht.quality = !strcmp(optarg, "draft") ? UFR_Q_DRAFT
                   : !strcmp(optarg, "high") ? UFR_Q_HIGH : UFR_Q_NORMAL;
        break;
      case 'c': jp.copies = atoi(optarg); break;
      case 'U': jp.collate = 0; break;
      case 's': jp.ht.toner_save = 1; break;
      case 't': snprintf(jp.title, sizeof(jp.title), "%s", optarg); break;
      case 'u': snprintf(jp.user, sizeof(jp.user), "%s", optarg); break;
      case 'H': snprintf(jp.host, sizeof(jp.host), "%s", optarg); break;
      case 'T': when = (time_t)atoll(optarg); break;
      case 'M': jp.media_type = (int)strtol(optarg, NULL, 16); break;
      case 'o': out = optarg; break;
      case 'X': testpage = 1; break;
      case 'r':
      {
        int v[12], n = sscanf(optarg, "%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d", v, v + 1,
                              v + 2, v + 3, v + 4, v + 5, v + 6, v + 7, v + 8, v + 9,
                              v + 10, v + 11);

        if (n != 12)
        {
          usage();
          return 2;
        }
        memcpy(jp.reg.gap, v, sizeof(v));
        jp.reg.valid = 1;
        break;
      }
      default:
        usage();
        return 2;
    }
  if (optind < argc)
    in = argv[optind];
  if (!out || (!in && !testpage))
  {
    usage();
    return 2;
  }

  ufr_job_t *job = ufr_job_new(&jp);
  const ufr_paper_t *paper = jp.paper;
  uint8_t *line = malloc((size_t)paper->w * 3 + 16);

  if (!job || !line)
    return 1;

  if (testpage)
  {
    if (!jp.title[0])
      snprintf(jp.title, sizeof(jp.title), "Test page");
    ufr_job_free(job);
    job = ufr_job_new(&jp);
    ufr_job_begin_page(job, paper->w, paper->h, jp.mono ? UFR_FMT_GRAY8 : UFR_FMT_RGB8);
    for (int y = 0; y < paper->h; y++)
    {
      uint8_t *rgb = malloc((size_t)paper->w * 3);

      ufr_testpage_row(paper, paper->ppd, y, rgb);
      if (jp.mono)
        for (int x = 0; x < paper->w; x++)
          line[x] = (uint8_t)((2126 * rgb[3 * x] + 7152 * rgb[3 * x + 1] +
                               722 * rgb[3 * x + 2] + 5000) / 10000);
      else
        memcpy(line, rgb, (size_t)paper->w * 3);
      free(rgb);
      ufr_job_row(job, line);
    }
    ufr_job_end_page(job);
  }
  else
  {
    FILE *f = fopen(in, "rb");
    char tok[32];
    int w, h, maxv, ch;
    uint8_t *src;

    if (!f || pnm_token(f, tok, sizeof(tok)) || (strcmp(tok, "P5") && strcmp(tok, "P6")))
    {
      fprintf(stderr, "ufr2lt-mkjob: %s is not a binary PNM (P5/P6)\n", in);
      return 1;
    }
    ch = tok[1] == '6' ? 3 : 1;
    if (pnm_token(f, tok, sizeof(tok)) || (w = atoi(tok)) <= 0 ||
        pnm_token(f, tok, sizeof(tok)) || (h = atoi(tok)) <= 0 ||
        pnm_token(f, tok, sizeof(tok)) || (maxv = atoi(tok)) != 255)
    {
      fprintf(stderr, "ufr2lt-mkjob: unsupported PNM header\n");
      return 1;
    }
    src = malloc((size_t)w * ch);
    if (!jp.title[0])
      snprintf(jp.title, sizeof(jp.title), "%s", in);
    ufr_job_free(job);
    job = ufr_job_new(&jp);
    ufr_job_begin_page(job, w, h, ch == 3 ? UFR_FMT_RGB8 : UFR_FMT_GRAY8);
    for (int y = 0; y < h; y++)
    {
      if (fread(src, ch, (size_t)w, f) != (size_t)w)
      {
        fprintf(stderr, "ufr2lt-mkjob: short image\n");
        return 1;
      }
      /* the halftoner handles mono conversion of RGB rows itself */
      ufr_job_row(job, src);
    }
    ufr_job_end_page(job);
    free(src);
    fclose(f);
  }

  FILE *o = fopen(out, "wb");

  if (!o || ufr_job_write(job, when, write_cb, o) || fclose(o))
  {
    fprintf(stderr, "ufr2lt-mkjob: cannot write %s\n", out);
    return 1;
  }
  printf("wrote %s: %u page(s) x %d copies, %zu bytes of page byte-code\n", out,
         ufr_job_pages(job), jp.copies, ufr_job_bytes(job));
  ufr_job_free(job);
  free(line);
  return 0;
}
