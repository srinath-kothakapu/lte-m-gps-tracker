#!/bin/sh
# Logs of real GNSS receivers: the test files of gpsd and two longer drives.
set -e
dir=${1:-real_logs}
git clone -q --depth 1 --filter=blob:none --sparse https://github.com/ntpsec/gpsd.git "$dir/gpsd"
git -C "$dir/gpsd" sparse-checkout set test/daemon
git clone -q --depth 1 https://github.com/esutton/gps-nmea-log-files.git "$dir/gps-nmea-log-files"
