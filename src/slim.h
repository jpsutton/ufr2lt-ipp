/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * SLIM band codec (spec/12-slim-codec.md).
 * Clean-room implementation written from the spec text only.
 */
#ifndef UFR_SLIM_H
#define UFR_SLIM_H

#include <stddef.h>
#include <stdint.h>

/* Extra room the caller must provide in the output buffer beyond out_capacity. */
#define SLIM_OUT_SLACK 64

/*
 * Encode up to N rows of L bytes (contiguous in `rows`) with the 8-byte
 * COMPPARAM `cp`.  `out_capacity` is the logical limit of spec 12 section 5.
 * `out` must hold at least out_capacity + SLIM_OUT_SLACK bytes.
 * Returns the number of bytes written (always a multiple of 4);
 * *rows_encoded receives the number of rows consumed (1..N unless L < 1).
 */
size_t slim_encode(const uint8_t *rows, int L, int N, const uint8_t cp[8],
                   size_t out_capacity, uint8_t *out, int *rows_encoded);

/*
 * Decoder (spec 12 section 7), used by tests.  Decodes into `rows`
 * (capacity max_rows * L bytes).  Returns the number of rows decoded, or -1
 * on malformed input.
 */
int slim_decode(const uint8_t *data, size_t len, int L, int max_rows,
                const uint8_t cp[8], uint8_t *rows);

#endif
