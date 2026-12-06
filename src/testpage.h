/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Built-in test page: text, colour bars, tone ramps, registration marks
 * (spec 07 "Test page").  Rendered row by row so it needs no page buffer.
 */
#ifndef UFR_TESTPAGE_H
#define UFR_TESTPAGE_H

#include "bytecode.h"

/* Render row y of the test page for `paper` into `rgb` (paper->w pixels). */
void ufr_testpage_row(const ufr_paper_t *paper, const char *label, int y,
                        uint8_t *rgb);

#endif
