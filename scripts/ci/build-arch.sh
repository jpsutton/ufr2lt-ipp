#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# CI (build): Arch package via packaging/arch/PKGBUILD, written to out/.
#   docker run --rm -v "$PWD:/src" -w /src archlinux:latest scripts/ci/build-arch.sh
# Also runs the unit tests (check() in the PKGBUILD) and the IPP integration suite.
set -euo pipefail
# shellcheck source=scripts/ci/deps-arch.sh
source "$(dirname "$0")/deps-arch.sh"

# makepkg refuses to run as root.
id builder >/dev/null 2>&1 || useradd -m builder
chown -R builder: "$PWD"
su builder -c 'git config --global --add safe.directory "*" 2>/dev/null; cd packaging/arch && makepkg -f --nodeps --noconfirm'
# IPP integration suites against the mock printers, with the binaries makepkg just built.
# shellcheck disable=SC2016  # $PWD is expanded by the inner shell on purpose
su builder -c '
  set -e
  b=$PWD/packaging/arch/src/build
  make tools BUILD="$b"
  rm -rf build; ln -s "$b" build
  tests/integration/run.py
  tests/integration/run_status.py
  rm build
'
rm -rf out; mkdir -p out
mv packaging/arch/*.pkg.tar.zst out/
ls -la out
