#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# CI: build and test dependencies inside an archlinux container (sourced by build-arch.sh).
set -euo pipefail
pacman -Syu --noconfirm --needed base-devel git libcups cups ghostscript openssl avahi \
  libjpeg-turbo libpng libusb pam zlib python net-snmp namcap >/dev/null
