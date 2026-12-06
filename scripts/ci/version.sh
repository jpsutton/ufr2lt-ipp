#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Print the version, after checking that the PKGBUILD and the application agree.
set -euo pipefail
cd "$(dirname "$0")/../.."
pkg=$(sed -n 's/^pkgver=//p' packaging/arch/PKGBUILD)
app=$(sed -n 's/^#define UFR_APP_VERSION "\(.*\)"$/\1/p' src/app/app.h)
if [ -z "$pkg" ] || [ "$pkg" != "$app" ]; then
  echo "version mismatch: PKGBUILD pkgver=$pkg, src/app/app.h UFR_APP_VERSION=$app" >&2
  exit 1
fi
echo "$pkg"
