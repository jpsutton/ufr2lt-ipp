/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Stock colour separation and device tone curves (spec 05, "Stock pipeline, measured").
 * The separation is a formula fitted to black-box measurements of the stock driver; the
 * tone curves are the device's own (downloaded at run time, with a built-in fallback).
 */
#ifndef UFR_COLOUR_H
#define UFR_COLOUR_H

#include <stdint.h>

/* Tone curves in the device order C, M, Y, K; 1024 entries of 10 bits each. */
typedef struct
{
  uint16_t v[4][1024];
} ufr_curves_t;

enum { UFR_CURVE_C = 0, UFR_CURVE_M, UFR_CURVE_Y, UFR_CURVE_K };

/* The fallback curves of spec 05 (17 points, linear interpolation). */
void ufr_curves_builtin(ufr_curves_t *c);
/* Identity curves (for tests). */
void ufr_curves_identity(ufr_curves_t *c);
/* Monotonic 10-bit sanity check of downloaded curves. */
int ufr_curves_valid(const ufr_curves_t *c);

/* One-time table setup (thread safe); called by the functions below. */
void ufr_colour_init(void);

/* sRGB -> nominal coverage 0..1 of K, C, M, Y before the tone curves (spec 05 formulas). */
void ufr_separate(uint8_t r, uint8_t g, uint8_t b, float out[4]);

/* sRGB -> tone-corrected 10-bit coverage of K, C, M, Y: curve[round(v*1023)]. */
void ufr_separate_1023(const ufr_curves_t *curves, uint8_t r, uint8_t g, uint8_t b,
                         uint16_t out[4]);

#endif
