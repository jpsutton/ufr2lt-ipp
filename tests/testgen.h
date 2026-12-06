/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Reference page builders from spec 11 section 7 / 12 section 8. */
#ifndef TEST_GEN_H
#define TEST_GEN_H

#include "../src/bytecode.h"

void lcg_fill(uint8_t *out, size_t n, uint32_t seed);
void gen_pattern(ufr_page_t *pg);     /* pattern page (color or mono) */
void gen_noise(ufr_page_t *pg);       /* rows 0-99 of plane 0, LCG seed 2 */
void gen_bigblock(ufr_page_t *pg);    /* rows 0-63 of plane 0, LCG seed 3 */

/* Registration values of the test unit (spec 11 section 8.3), K,Y,M,C. */
void gen_test_reg(ufr_reg_t *reg);

#endif
