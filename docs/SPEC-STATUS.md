# Status against the specification

Legend: **done** = implemented and tested in software; **hw** = needs the real printer;
**limit** = knowingly not (fully) implemented.

## Native stream (spec 04, 11, 12)

| Item | State |
|---|---|
| SLIM codec: V1–V4, 2000 random round trips with the spec's decoder semantics | done |
| Page byte-code, planes, flag map, parity, strips, big blocks, early stop (capacity 3000) | done: all 10 reference hashes of spec 11 §7/§8.3 match |
| Registration (spec 11 §8): lists for all 14 sizes and the A5/Letter page hashes | done |
| CPCA envelope, Send splitting, three whole-job vectors of spec 04 (blank, mono, two-page) | done: lengths and SHA-256 match |
| Strings: 32-byte limit on UTF-8 boundary, empty title/user, host name, timestamp | done |
| Geometry of every size, margin clearing (118 px / 236 px) | done |
| Stream parser/verifier (`ufr2lt-inspect`) used by the tests and by the mock printer | done |
| Print on the device (C9, C10, G8 for *this* implementation) | done on hardware for Letter colour, Letter mono and Letter with registration (2026-12-06, owner present, printed by the dirty side from the `hwtests/` files): correct layout, colours, greys only for mono, aligned colours with registration. A4 not printed (no A4 paper at the site); host-checked only |

## Acceptance tests of spec 08

| ID | Result |
|---|---|
| A1 IPP Everywhere conformance (`ipp-everywhere.test`) | all steps pass except one required attribute: `overrides-supported` (per-document/page overrides) — **limit** |
| A2 attributes of spec 03 | done: all 49 present (checked by script against the list in spec 03) |
| A3–A5 Validate-Job | done |
| A6 Print-Job PDF | done against the mock printer; the same native stream format printed correctly on the device (test pages); PDF and JPEG jobs through CUPS and the application printed correctly on the device (Letter, colour and monochrome, 2 collated copies; 2026-12-06) |
| A7 Create-Job + 2x Send-Document | done: both documents, in order, one native job |
| A8 Cancel-Job | done (cancel while processing: nothing sent) |
| A9 Get-Job-Attributes after completion; history | done |
| A10 Get-Jobs | done |
| B1–B4, B6–B8, B10, B11 | done (previews inspected: text PDF, colour, JPEG, PWG, landscape, mono; 3 copies = 3x pages; malformed PDF aborts the job, app stays up; 50-page PDF) |
| B5 each size | geometry of all 14 tested; full-job tests ran with Letter, Legal, A4 |
| B9 draft/normal/high | all produce valid streams; visual quality **hw** |
| C1–C8c native stream conformance | done (`make check`) |
| C9, C10 | done on hardware (see above) |
| D1–D5 transport | done (mock 9100: byte-identical delivery, refused connect with retries, mid-write close, write timeout, serialization) |
| D6 restart with queued jobs | done (manual test: held job restored; not in the automated suite) |
| D7 LPD | **limit** (optional) |
| E1–E5 status | done with mock providers and a mock SNMP agent; E2/E3 with the real SNMP client against a scripted agent replaying the measured states (cover open, cassette out, cartridge removed) and the standard values |
| E6 real device idle | **hw** |
| F1 config 0600 | warning when wider (it does not refuse to start); files created 0600 |
| F2 no setuid | done (nothing is installed setuid) |
| F3 logs | no community string or document data is logged (checked in the status run) |
| F4 bind address | localhost by default; the PAPPL control socket was world-writable and is now 0600 (patch) |
| F5 no Canon code or data | done |
| F6 systemd unit | written (`packaging/ufr2lt-ipp.service`, hardened, runs as the sysusers user `ufr2lt-ipp`). The same sandbox options (no namespaces) were run as a transient user unit with a PDF job (Ghostscript works with `MemoryDenyWriteExecute`); the package was installed in a clean Arch container and the app started as that user. The real system service is **not run on hardware** |
| G1 peak RSS | 72 MB while printing a 50-page PDF and an 8-page 2.7 MB/page job (limit 512 MiB) |
| G2 photo | Letter JPEG 2.3 MB of page data, completes |
| G3 first page | 4-page Letter PDF, from submission to last byte sent: about 7 s (Ghostscript + halftone + SLIM) |
| H1 golden tests | done |
| H2 raster fixtures | partly: halftone behaviour tests (white/black/grey/margins, three modes), no stored pixel hashes |
| H3 colour ΔE | **limit** (not measured; needs the device) |

## Deviations from the specification (all accepted by the dirty side, amendments 1 and 2)

1. **Colour pipeline** = the stock one as measured in spec 05 "Stock pipeline, measured"
   (amendment 6): the fitted separation formulas, the device's tone curves (downloaded over
   CPCA/HTTP; the 17-point fallback of the spec is used when the download fails) and clustered-dot
   screens. No ICC/LittleCMS. The four 2-bit levels stay nominal (`tone.levels` = 0/85/170/255);
   error diffusion is kept as an option (`tone.halftone = diffusion`). Tests: all 24 spec vectors,
   screen linearity and periodicity, flat patches against the spec's after-curve columns.
   The curve download (list, timestamp, acquire with the `/cpca-capt/resource` SOAP namespace,
   amendment 7) works on the real device.
2. **Colour mode of a job** follows `print-color-mode`; `auto` would give colour (spec 03). `auto`
   is not offered, the spec lists `color` and `monochrome`.
3. **`printer-state`** follows the measured error table of spec 06 (amendment 5, G4): cover open →
   `cover-open-error`, cassette out (lowPaper + alert 808 or input level 0) → `media-empty-error`
   (stopped only while a job is waiting), cartridge missing (noToner + alert 1115) →
   `marker-supply-missing-error`, toner empty → `toner-empty-error`, jam → `media-jam-error`, device
   down without another cause → `other-error`; `toner-low-report` and `media-low-report` do not stop
   the printer. `status.stop_on_error` is on by default; the printer is stopped without the `paused`
   reason (PAPPL patch). Jam, toner low and toner empty use the standard values (not measurable
   safely). A refused 9100 connection aborts the job after the retries and sets `offline-report`.
4. **Orientation** for PDF follows IPP (landscape = 90° counter-clockwise); it is applied after
   Ghostscript has fitted each page to the sheet, so a portrait PDF with `landscape` ends up upright.
5. **Not implemented**: LPD (optional), TLS (spec: none), `overrides-supported` (spec 03: not
   required in v1, not advertised; the only expected `ipp-everywhere.test` deviation),
   subscriptions, job accounting, calibration curves, duplex (device has none).
6. PAPPL is patched (`third_party/patches/README.md`).

## Answered questions (amendment 2)

* **CPCA/HTTP framing**: a bare LF before the boundary after the SOAP envelope makes the device
  answer HTTP 500; every boundary line needs CR LF. Fixed. The request built by
  `cpca_http_build_request()` now reproduces the device-tested reference vector (917 bytes,
  `Content-Length: 723`, SHA-256 `08c6a271…dfde7`), the CPCA message header uses data1 = data2 = 0
  on this channel, and the 60-byte reply vector decodes to the spec 11 §8.3 values
  (`tests/test_cpca_http.c`).
* **When the device starts marking**: not measured; the completion test (life counter + idle)
  does not depend on it (spec 10 G14).
* **Tone response of levels 1 and 2**: not measured; linear default, configurable.

## Still open

* **G4** is closed for cover open, cassette out and cartridge missing (measured). Jam, toner low
  and toner empty rely on the standard values.
* Everything marked **hw** above.

## Hardware results so far

`make hwtests` writes four native job files to `hwtests/`. The dirty side checked them on the host
(independent decoder and re-encoder: identical blocks, margins clear, registration §8.2 reproduced)
and, with the owner present, printed three on the device: Letter colour (job 81), Letter mono (82),
Letter with registration (83). Each: counter +1, `hrPrinterStatus` 4 → 3, no error bits.
The first job after hours of idle needed about 90 s from submission to the counter rising
(wake-up), later ones 20–25 s; the completion wait (2 min + 20 s per page, then "completed" with a
warning) covers that.

Through CUPS (2026-12-06, owner present): a queue `lbp7110cw` (everywhere PPD) on
`ufr2lt-ipp` printed a colour PDF test page, a monochrome page, two collated copies and a JPEG; the
counter rose by exactly the number of sheets each time. The first JPEG (linear error-diffusion
pipeline) came out far too dark; with the stock separation, curves and screens (amendment 6) it was
"a definite improvement"; the same job with the curves downloaded from the unit (amendment 7)
looked essentially identical to the fallback table, as expected.

With the final pipeline (stock separation, device curves downloaded from the unit, clustered-dot
screens), through CUPS, owner present: a colour JPEG, a monochrome page and two collated copies all
printed correctly (counter +1, +1, +2).

Not yet run on hardware: PDF text pages in small type, draft/high quality, media types other than
Auto, sizes other than Letter, `tone.levels` tuning, error-state reporting against the real device
(replayed from measurements only), and the systemd service.
