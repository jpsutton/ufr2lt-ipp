/* SPDX-License-Identifier: GPL-3.0-or-later */
/* ufr2lt-mkpwg: write the built-in test page as a PWG raster file (test input). */
#include "../src/testpage.h"

#include <cups/raster.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int
main(int argc, char **argv)
{
  const char *size = argc > 2 ? argv[2] : "Letter";
  const ufr_paper_t *paper = ufr_paper_by_ppd(size);
  cups_page_header2_t h;
  cups_raster_t *ras;
  uint8_t *row;
  int fd, y, dpi = argc > 3 ? atoi(argv[3]) : 600, step;

  if (argc < 2 || !paper)
  {
    fprintf(stderr, "usage: ufr2lt-mkpwg out.pwg [size] [dpi]\n");
    return 2;
  }
  fd = open(argv[1], O_WRONLY | O_CREAT | O_TRUNC, 0644);
  ras = cupsRasterOpen(fd, CUPS_RASTER_WRITE_PWG);
  cupsRasterInitPWGHeader(&h, pwgMediaForPWG(paper->pwg), "srgb_8", dpi, dpi, "one-sided", NULL);
  cupsRasterWriteHeader2(ras, &h);
  step = 600 / dpi;
  row = malloc((size_t)paper->w * 3);
  {
    uint8_t *out = malloc(h.cupsBytesPerLine);

    for (y = 0; y < (int)h.cupsHeight; y++)
    {
      int x;

      ufr_testpage_row(paper, paper->ppd, y * step, row);
      for (x = 0; x < (int)h.cupsWidth; x++)
        memcpy(out + 3 * x, row + 3 * (x * step < paper->w ? x * step : paper->w - 1), 3);
      cupsRasterWritePixels(ras, out, h.cupsBytesPerLine);
    }
  }
  cupsRasterClose(ras);
  close(fd);
  return 0;
}
