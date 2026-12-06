/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * CPCA over HTTP (spec 06 "Management channel"): read the unit's colour
 * registration values.  Read-only; failure is never fatal (zero correction).
 */
#ifndef UFR_CPCA_HTTP_H
#define UFR_CPCA_HTTP_H

#include "bytecode.h"
#include "colour.h"

#include <stddef.h>
#include <stdint.h>

/* Build the complete HTTP request for one CPCA message. */
void cpca_http_build_request(cbuf_t *out, const char *host, const uint8_t *msg,
                             size_t msglen, const char *boundary, const char *cid,
                             const char *ns);   /* ns: "admin" (all operations) or "resource" (0x0031) */

/* Build the CPCA Get-attributes (0x0066) message for object/attribute ids. */
size_t cpca_build_get(uint8_t *buf, size_t cap, unsigned seq, const uint32_t *objs, int nobj,
                      const uint16_t *attrs, int nattr);

/* Find and return the CPCA message inside an HTTP response.  Returns the
 * message length (header + payload) and sets *msg, or -1. */
long cpca_http_find_message(const uint8_t *resp, size_t len, const uint8_t **msg);

/* Decode a registration response payload into KYMC-ordered values. */
int cpca_parse_registration(const uint8_t *msg, size_t len, ufr_reg_t *reg);

/* One synchronous read.  Returns 0 and fills reg (reg->valid = 1), else -1
 * with a message in err. */
int ufr_cpca_read_registration(const char *host, int port, int timeout_ms,
                                 ufr_reg_t *reg, char *err, size_t errsz);

/* As above but cached for ttl_s seconds; on failure returns a zero
 * (invalid) registration rather than stale values. */
void ufr_cpca_registration_cached(const char *host, int port, int timeout_ms, int ttl_s,
                                    ufr_reg_t *reg);

/* Build one management request message: flags 0x04, data1 = data2 = 0. */
size_t cpca_build_request(uint8_t *buf, size_t cap, unsigned cmd, unsigned seq,
                          const uint8_t *payload, size_t plen);

/* One CPCA request/response over HTTP (one TCP connection).  On success *resp holds the
 * CPCA response message (header + payload) and the function returns 0. */
int cpca_call(const char *host, int port, int timeout_ms, unsigned cmd, unsigned seq,
              const uint8_t *payload, size_t plen, cbuf_t *resp, char *err, size_t errsz);

/* Device tone curves (spec 06 "Tone-calibration curves"): list objects, read the
 * calibration timestamp, download the four 1024-entry curves (order C, M, Y, K).
 * `stamp` receives the 8-byte timestamp of the last calibration. */
int ufr_cpca_read_tone_curves(const char *host, int port, int timeout_ms, ufr_curves_t *out,
                                uint8_t stamp[8], const uint8_t *known_stamp, char *err,
                                size_t errsz);
/* Returns 0 (curves downloaded), 2 (timestamp equals known_stamp: nothing downloaded), or -1. */

/* Text of the last failure of ufr_cpca_curves_cached() (empty after a success). */
const char *ufr_cpca_curves_last_error(void);

/* Cached: re-reads only the timestamp after ttl_s seconds and downloads again when it changed.
 * Returns 0 with device curves, or 1 with the built-in fallback curves in *out. */
int ufr_cpca_curves_cached(const char *host, int port, int timeout_ms, int ttl_s,
                             ufr_curves_t *out);

#endif
