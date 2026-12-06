#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Start the app against a mock 9100 server in /tmp/ufr2lt-it (for integration tests).
# usage: start-app.sh [extra -o options...]
D=/tmp/ufr2lt-it
mkdir -p $D/spool $D/out
if [ -f $D/app.pid ] && kill -0 "$(cat $D/app.pid)" 2>/dev/null; then kill "$(cat $D/app.pid)"; sleep 1; fi
rm -f $D/state $D/app.log
if ! { [ -f $D/mock.pid ] && kill -0 "$(cat $D/mock.pid)" 2>/dev/null; }; then
  python3 "$(dirname "$0")/mock9100.py" 19100 $D/out > $D/mock.log 2>&1 &
  echo $! > $D/mock.pid
  sleep 1
fi
"$(dirname "$0")/../../build/ufr2lt-ipp" server -o ipp.port=18631 -o printer.host=127.0.0.1 \
  -o printer.port=19100 -o status.enabled=false -o registration.mode=off -o logging.level=debug \
  -o logging.file=$D/app.log -o paths.state_file=$D/state -o paths.spool_dir=$D/spool "$@" \
  > $D/app.out 2>&1 &
echo $! > $D/app.pid
sleep 2
