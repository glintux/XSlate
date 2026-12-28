#!/bin/sh
# When an installed app may bring Wi-Fi up. AppWifiPolicy is freestanding C++17.
#
#   host-tests/appwifi/run.sh
set -e
cd "$(dirname "$0")"
BUILD_DIR="${TMPDIR:-/tmp}/$(basename "${CXX:-c++}")-appwifi-tests-$(cd ../.. && pwd | cksum | cut -d" " -f1)"
mkdir -p "$BUILD_DIR"
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -O2 test_appwifi.cpp \
  -o "$BUILD_DIR/test_appwifi"
"$BUILD_DIR/test_appwifi"
