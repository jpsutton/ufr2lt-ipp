/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Minimal SNMPv1 client (GET / GETNEXT over UDP), enough for the Printer MIB
 * status of spec 06.  No dependency on net-snmp.
 */
#ifndef UFR_SNMP_H
#define UFR_SNMP_H

#include <stddef.h>
#include <stdint.h>

#define SNMP_MAX_OID 20
#define SNMP_MAX_VAL 256

typedef struct
{
  uint32_t arcs[SNMP_MAX_OID];
  int n;
} snmp_oid_t;

typedef struct
{
  snmp_oid_t oid;
  int tag;                     /* BER tag of the value (0x02 int, 0x04 string, ...) */
  int present;                 /* 0 for noSuchObject/noSuchInstance/endOfMibView/NULL */
  int64_t num;                 /* for integer / counter / gauge / timeticks */
  uint8_t val[SNMP_MAX_VAL];   /* raw bytes for octet strings (and OIDs) */
  size_t vlen;
} snmp_var_t;

typedef struct
{
  char host[256];
  int port;                    /* default 161 */
  char community[64];          /* default "public" */
  int timeout_ms;              /* per attempt, default 1500 */
  int retries;                 /* extra attempts, default 1 */
} snmp_cfg_t;

void snmp_cfg_defaults(snmp_cfg_t *cfg);
int snmp_parse_oid(const char *s, snmp_oid_t *oid);
void snmp_oid_str(const snmp_oid_t *oid, char *buf, size_t sz);

/* Returns 0 on success; -1 on timeout/transport error; >0 SNMP error-status. */
int snmp_get(const snmp_cfg_t *cfg, const snmp_oid_t *oids, int n, snmp_var_t *out);
int snmp_getnext(const snmp_cfg_t *cfg, const snmp_oid_t *oid, snmp_var_t *out);

/* Packet helpers exposed for the mock agent in the tests. */
size_t snmp_build_request(uint8_t *buf, size_t cap, int pdu_tag, int reqid,
                          const char *community, const snmp_oid_t *oids, int n);
int snmp_parse_request(const uint8_t *buf, size_t len, int *pdu_tag, int *reqid,
                       char *community, size_t csz, snmp_oid_t *oids, int maxn);
size_t snmp_build_response(uint8_t *buf, size_t cap, int reqid, const char *community,
                           int errstatus, int errindex, const snmp_var_t *vars, int n);

#endif
