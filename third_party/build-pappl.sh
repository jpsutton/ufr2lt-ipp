#!/bin/sh
# Fetch PAPPL 1.4.9, apply the local patch (multiple-document jobs, registered
# "offline-report" keyword) and build the static library into third_party/pappl.
set -e
cd "$(dirname "$0")"
if [ ! -d pappl ]; then
  git clone --depth 1 --branch v1.4.9 https://github.com/michaelrsweet/pappl pappl
fi
cd pappl
if ! grep -q papplJobHasMoreDocuments pappl/job.h; then
  git apply ../patches/0001-multiple-document-jobs.patch
fi
[ -f Makedefs ] || ./configure --disable-shared
make -j"$(nproc)"
echo "built: $(pwd)/pappl/libpappl.a"
