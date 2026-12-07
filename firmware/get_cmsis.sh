#!/bin/sh
# Fetch the CMSIS headers, startup file and system file at fixed versions.
set -e
mkdir -p cmsis
cd cmsis
[ -d cmsis_device_l4 ] || git clone --depth 1 --branch v1.7.5 https://github.com/STMicroelectronics/cmsis_device_l4
[ -d CMSIS_5 ] || git clone --depth 1 --branch 5.9.0 --filter=blob:none --sparse https://github.com/ARM-software/CMSIS_5 \
  && (cd CMSIS_5 && git sparse-checkout set CMSIS/Core/Include)
