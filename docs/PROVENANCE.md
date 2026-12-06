# Clean-room provenance

The specification (`spec/*.md` below) is not part of this repository; it is kept in a
separate private repository.

## Roles

* **Dirty side**: a separate session with access to the vendor driver in a container.
  It produced the specification. It sent text only.
* **Clean side** (this repository): wrote the implementation from the specification and
  public sources. It never had, opened, ran, disassembled or searched for the vendor
  driver, its libraries, data files, or leaked source.

## What was used

| Source | Use |
|---|---|
| `spec/*.md` (13 files, received 2026-12-06; `01-requirements`, `09-glossary` and `README` replaced by amendment 1, then `01-requirements`, `03-ipp-interface`, `05-raster-and-color`, `06-transport-and-status` and `10-spec-gap-register` by amendment 2, `06-transport-and-status` again (amendments 3 and 5), `10-spec-gap-register` (4, 5) and `03-ipp-interface` (5), all on the same day) | the only source for the native stream: envelope, byte-code, SLIM, geometry, registration, status OIDs, CPCA framing, option and media tables |
| public standards: IPP RFC 8010/8011, PWG 5100.x, RFC 1157 (SNMPv1), RFC 3805 (Printer MIB alert codes, as I remembered them), RFC 1759 error-state bits | IPP/SNMP behaviour |
| PAPPL 1.4.9 (Apache-2.0) source and libcups 2.4 headers | IPP server framework; patched locally |
| Ghostscript (system package) | PDF rendering |

No Canon file, ICC profile, tone table or driver data is read or linked at build or run time.

## What the specification did not give and how it was decided

| Topic | Decision | Basis |
|---|---|---|
| colour conversion, tone, halftone | first a simple under-colour-removal transform with linear tone and error diffusion (spec 05 suggestions; it printed far too dark); then, after the owner asked for the stock behaviour, the formulas of spec 05 "Stock pipeline, measured" (amendment 6): `src/colour_tables.h`, `src/colour_fallback.h` and `tests/sepvectors.h` are generated from the tables of that spec section; screens are built from the lattice vectors given there | spec 05, owner-approved fitted approximation of the stock behaviour (not Canon data files) |
| LittleCMS/ICC | not used in v1 | optional after amendment 2 |
| colour mode of a mixed job | decided from `print-color-mode` | spec 03 after amendment 2 |
| SNMP alert-code mapping | the measured table of spec 06 (amendment 5); standard prtAlertCode / error-state values for jam, toner low and toner empty | spec 06 |
| CPCA/HTTP exact bytes | first built from the listing in spec 06 (bare LF before the boundary: wrong, the device answers 500); corrected from the device-tested byte string of amendment 2 | spec 06 |
| orientation of PDF output | landscape = content rotated 90° counter-clockwise | IPP definition; not in spec |

Everything byte-level in `src/slim.c`, `src/bytecode.c` and `src/cpca.c` follows spec 04, 11
and 12 and is checked against their vectors (`tests/`).
