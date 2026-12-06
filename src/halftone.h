/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Colour conversion and 2-bit halftoning (spec/05-raster-and-color.md).
 * Default: the stock separation and device tone curves of spec 05 and clustered-dot
 * screens.  Error diffusion stays available as an option.
 */
#ifndef UFR_HALFTONE_H
#define UFR_HALFTONE_H

#include "bytecode.h"
#include "colour.h"

typedef enum
{
  UFR_Q_DRAFT = 0,
  UFR_Q_NORMAL,
  UFR_Q_HIGH
} ufr_quality_t;

typedef enum
{
  UFR_HT_SCREEN = 0,         /* clustered-dot ordered screens (default) */
  UFR_HT_DIFFUSION           /* error diffusion: Floyd-Steinberg (draft, normal), Stucki (high) */
} ufr_ht_mode_t;

typedef enum
{
  UFR_FMT_GRAY8 = 1,         /* 1 byte per pixel, 0 = black, 255 = white */
  UFR_FMT_RGB8               /* 3 bytes per pixel, sRGB */
} ufr_pixfmt_t;

typedef struct
{
  ufr_quality_t quality;
  ufr_ht_mode_t mode;
  int toner_save;              /* 1: 30 % lighter */
  uint8_t levels[4];           /* densities (0..255) of the four 2-bit values, default 0,85,170,255 */
  ufr_curves_t curves;       /* device tone curves C, M, Y, K (default: the built-in fallback) */
} ufr_ht_params_t;

void ufr_ht_params_defaults(ufr_ht_params_t *p);
/* lv[0] must be 0 and the values strictly increasing. */
int ufr_levels_valid(const uint8_t lv[4]);

typedef struct ufr_ht ufr_ht_t;

/*
 * Create a halftoner that writes into `pg`.  Source rasters are placed at the top-left
 * corner of the sheet; anything outside the source is white.  Pixels outside the imageable
 * area (paper->margin) are cleared.  `params` may be NULL for the defaults.
 */
ufr_ht_t *ufr_ht_new(ufr_page_t *pg, const ufr_ht_params_t *params);
void ufr_ht_free(ufr_ht_t *ht);

/* Process source row y (must be called with increasing y).  src_w pixels. */
void ufr_ht_row(ufr_ht_t *ht, int y, const uint8_t *line, int src_w, ufr_pixfmt_t fmt);

#endif
