# Configuration

TOML subset (sections, `key = "string" | number | true/false`, `#` comments).
Precedence: command line (`ufr2lt-ipp server -o section.key=value`) >
environment (`UFR2LT_IPP_<SECTION>_<KEY>`, e.g. `UFR2LT_IPP_IPP_PORT=1700`) > config file >
defaults. File search order: `-o config=PATH`, `$UFR2LT_IPP_CONFIG`,
`/etc/ufr2lt-ipp/config.toml`, `~/.config/ufr2lt-ipp/config.toml`.
The file may hold the SNMP community: keep it mode 0600 (a warning is logged
otherwise). Bad values stop the start-up with a message naming file, line and key.
`packaging/config.toml` is a complete, commented sample (it is parsed by a test).

| Key | Default | Meaning |
|---|---|---|
| `printer.name` | `LBP7110Cw` | queue name |
| `printer.host` | — | printer address; the printer is added at first start when none exists |
| `printer.port` | 9100 | raw print port |
| `printer.transport` | `raw` | `raw` (`lpd` accepted, not implemented) |
| `printer.snmp_port` | 161 | UDP port for SNMP status |
| `printer.http_port` | 80 | CPCA management channel (registration) |
| `printer.connect_timeout_s` | 10 | TCP connect timeout |
| `printer.write_timeout_s` | 120 | per blocked write |
| `printer.idle_timeout_s` | 30 | wait for the peer to close after the last byte |
| `printer.connect_retries` | 3 | extra connect attempts, backoff 2 s, 4 s, 8 s … |
| `printer.max_queued_jobs` | 25 | queue limit, then `server-error-busy` |
| `ipp.listen` | `localhost` | `*` = all interfaces |
| `ipp.port` | 1631 | |
| `ipp.advertise` | false | DNS-SD announcements |
| `status.enabled` | true | SNMP polling |
| `status.snmp_community` | `public` | |
| `status.poll_interval_s` | 30 | |
| `status.snmp_timeout_ms` | 1500 | |
| `status.wait_completion` | true | hold the job until the life counter rose and the printer is idle (spec 10 G14); 2 min + 20 s/page timeout, then the job is marked completed with a message |
| `status.stop_on_error` | true | `printer-state` = stopped (queue held, no `paused` reason) while the device reports cover open, jam, cartridge missing, toner empty, or paper out with a job waiting; the keywords are `cover-open-error`, `media-jam-error`, `marker-supply-missing-error`, `toner-empty-error`, `media-empty-error`, `other-error`. Warnings (`toner-low-report`, `media-low-report`) never stop the printer |
| `defaults.media` | `na_letter_8.5x11in` | one of the 14 sizes |
| `defaults.color_mode` | `color` | `color` or `monochrome` |
| `defaults.quality` | `normal` | `draft`, `normal`, `high` |
| `tone.halftone` | `screen` | `screen`: stock clustered-dot screens (default); `diffusion`: error diffusion (Floyd–Steinberg, Stucki for high quality) |
| `tone.curves` | `auto` | `auto`: download the device's four tone curves over CPCA/HTTP (cached by calibration time), fallback table if that fails; `builtin`: always the fallback table |
| `tone.levels` | `0,85,170,255` | density of the four 2-bit pixel values (spec 05: linear spacing until measured); four increasing integers starting at 0, at most 255 |
| `registration.mode` | `auto` | `auto` reads the unit's colour registration over CPCA/HTTP (cached `ttl_s`, zero correction on failure), `off`, or `manual` |
| `registration.ttl_s` | 300 | |
| `registration.values` | — | manual: 12 integers K,Y,M,C × left,centre,right in micrometres |
| `logging.level` | `info` | `debug` … `fatal` |
| `logging.file` | `-` | `-` = stderr |
| `paths.spool_dir` | PAPPL default | |
| `paths.state_file` | `~/.local/state/ufr2lt-ipp/state` (`/var/lib/…` as root) | queue and printer settings, restored at start |
| `paths.ghostscript` | `gs` | |

## Behaviour notes

- Colour is decided once per native job from `print-color-mode` (not "any page is colour").
- Pages of one IPP job that share size, media type, colour mode and quality go into one native
  job; a change ends it and starts a new one. Several documents (Create-Job + Send-Document)
  follow the same rule.
- Copies are sent as repeated pages (collated), as the printer has no copy count in the stream.
- `orientation-requested` rotates PDF output (landscape = 90° counter-clockwise on the sheet).
  JPEG/PNG/PWG input is handled by PAPPL itself.
- Margins: pixels outside the imageable area (14.17 pt, 28.35 pt on envelopes) are cleared by the
  encoder because the device prints right up to the edge.
