# ufr2lt-ipp: IPP printer application for the LBP7110Cw

An IPP printer application for the Canon LBP7110Cw laser printer (UFR II LT, 600 dpi, four-colour
toner). It is the IPP endpoint the printer does not have: CUPS 2.4 (as a driverless
IPP Everywhere queue), CUPS 3 and any other IPP client talk to it; it rasterises,
halftones, encodes the printer's native stream and sends it to TCP port 9100.

It was written clean-room from a specification of the printer's protocol (see
`docs/PROVENANCE.md`; the specification itself is kept in a separate private repository,
references like "spec 05" in the sources and docs point into it). No Canon code,
library or data file is used. Licence: GPL-3.0-or-later (PAPPL, linked statically,
is Apache-2.0).

Status: all software-level tests pass (byte-exact against every published vector,
IPP conformance, mock printer). Jobs through CUPS and this application printed correctly
on a real LBP7110Cw (Letter, colour and monochrome, copies, photo); see
`docs/SPEC-STATUS.md` for what is still open (other sizes, media types, draft/high quality).

Canon, LBP7110Cw and UFR II are trademarks of their owners. This project is independent and
not affiliated with or endorsed by Canon Inc.; the names only say which printer it works with.

## Install (Arch Linux)

Packages are published to <https://jpsutton.github.io/arch-repo/> (see that repository for
adding it to `pacman.conf`). Then:

```sh
sudo pacman -S ufr2lt-ipp cups
sudo ufr2lt-ipp-setup <printer IP address>   # config, service, CUPS queue "lbp7110cw"
lp -d lbp7110cw file.pdf
```

Or build the package from a checkout: `cd packaging/arch && makepkg -si`.
The service runs as the unprivileged user `ufr2lt-ipp`; the config is
`/etc/ufr2lt-ipp/config.toml` (see `docs/CONFIG.md`). The printer needs a fixed address
(DHCP reservation). After a long idle time the printer needs up to ~90 s to wake.

## Build

Needs: a C compiler, `make`, libcups 2.4 dev files, `pkg-config`, libjpeg, libpng,
zlib, OpenSSL, libusb, PAM and Avahi client dev files (PAPPL's dependencies), and
Ghostscript (`gs`) at run time for PDF.

```sh
third_party/build-pappl.sh      # fetches PAPPL 1.4.9, applies third_party/patches/, builds it
make all tools app              # tests, tools, build/ufr2lt-ipp
make check                      # unit and vector tests
tests/integration/run.py        # IPP integration against a mock 9100 printer (needs `ipptool`)
tests/integration/run_status.py # same with SNMP + CPCA/HTTP status (ufr2lt-mock-printer)
sudo make install               # binary, sample config, systemd unit (PREFIX, DESTDIR supported)
```

PAPPL is patched (`third_party/patches/0001-multiple-document-jobs.patch`): multiple-document
jobs, a few IPP attribute fixes, `/printers/<name>` alias; the list is in
`third_party/patches/README.md`.

## Run

```sh
ufr2lt-ipp server -o printer.host=192.168.0.15          # quick start
ufr2lt-ipp server -o config=/etc/ufr2lt-ipp/config.toml
systemctl enable --now ufr2lt-ipp                          # packaged service
```

The endpoint is `http://localhost:1631/ipp/print` (also `/` and `/printers/<name>`).
It listens on localhost only, without TLS or authentication, unless `ipp.listen` says
otherwise — do not expose it to untrusted networks. A web page (status, jobs, test
page, log) is served on the same port.

Add it to CUPS 2.4 (not done by anything here):

```sh
lpadmin -p lbp7110cw -E -v ipp://localhost:1631/ipp/print -m everywhere
```

Other subcommands come from PAPPL (`ufr2lt-ipp status|jobs|cancel|submit|...`).

## Options exposed

Page size (14 sizes), media type (8 keywords), copies 1–999 (collated), colour or
monochrome, draft/normal/high, orientation, 600x600 dpi, one-sided, and a vendor
`toner-save` boolean. See `docs/CONFIG.md` for the configuration file.

## Tools

| Tool | Purpose |
|---|---|
| `build/ufr2lt-mkjob` | build a native job file from a PNM image or the built-in test page |
| `build/ufr2lt-inspect` | parse and verify a native job file; `-o x.png` renders a page preview |
| `build/ufr2lt-mkpwg` | write the test page as a PWG raster file |
| `build/ufr2lt-mock-printer` | fake printer: 9100 sink, SNMP agent, CPCA/HTTP registration |

`ufr2lt-mkjob --testpage -p Letter -o job.bin` produces a file that can be sent to the
printer with a plain socket copy; **malformed streams can put the device into an Alarm
state that needs a power cycle**, so such tests go through the project owner.

## Layout

```
src/            encoder library (no CUPS/PAPPL dependency): slim, bytecode, cpca, halftone,
                job, streamcheck, net, snmp, status, cpca_http, testpage
src/app/        PAPPL glue: driver, pdf filter, config, main
tools/          command line tools
tests/          unit/vector tests, tests/integration/ (ipptool + mock printer)
third_party/    PAPPL source tree + patch + build script
packaging/      sample config, systemd unit, setup script, Arch PKGBUILD
scripts/ci/     build, version and release-signing scripts used by the workflows
docs/           CONFIG, PROVENANCE, SPEC-STATUS
```

## Development flow

Feature branch -> pull request into `staging` (fast checks only) -> pull request
`staging` -> `release` (full build and tests in an Arch container). Merging into
`release` signs the package, tags `v<version>`, creates the GitHub Release and notifies
the arch-repo. Bump `pkgver` in `packaging/arch/PKGBUILD` and `UFR_APP_VERSION` in
`src/app/app.h` together (`scripts/ci/version.sh` checks they agree).

## Release keys

Packages are signed with a GPG release key. The public half is
`packaging/ufr2lt-ipp-signing-key.asc` (fingerprint `B08A 8B86 04E2 C9A1 5570  B8E3 B868 5D3E 457B BB71`); the private half is the `UFR2LT_IPP_GPG_KEY`
repository secret (armored export, no passphrase). `ARCH_REPO_DISPATCH_TOKEN` (fine-grained
token, Actions: write on `jpsutton/arch-repo`) lets a release notify the pacman repository at
once; without it the repository picks the release up within the hour. To list the project in
that repository, add `jpsutton/ufr2lt-ipp <key fingerprint>` to its `sources.txt` and the
public key to `keys/sources/ufr2lt-ipp.asc`.

## License

GPL-3.0-or-later (`LICENSE`). The statically linked PAPPL is Apache-2.0
(`third_party/patches/README.md`, `/usr/share/licenses/ufr2lt-ipp/PAPPL-LICENSE` in the package).
