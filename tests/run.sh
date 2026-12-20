#!/bin/bash
# Modified for Flickerless (2026): also runs tests/games_test.cpp and tests/update_test.cpp.
# Runs every test. From the repository root: bash tests/run.sh
#   1. unit tests of the portable logic (any C++17 compiler)
#   2. driver interface declarations vs. the vendors' SDK headers (downloads them)
#   3. end-to-end run of the real exe under Wine against mock drivers
set -eu
cd "$(dirname "$0")/.."
echo "### unit tests"
unit=$(mktemp)   # outside the tree, which may sit on a no-exec mount
g++ -std=c++17 -Wall -Wextra -o "$unit" tests/core_test.cpp
"$unit"
g++ -std=c++17 -Wall -Wextra -o "$unit" tests/games_test.cpp
"$unit"
g++ -std=c++17 -Wall -Wextra -o "$unit" tests/update_test.cpp
"$unit"
rm -f "$unit"
echo "### vendor header check"
bash tests/abi_check.sh
echo "### build"
sh build.sh
# the test switches (FLICKERLESS_TEST_*) exist only in the test build
if strings -el Flickerless.exe | grep -q FLICKERLESS_TEST; then echo "FAIL  the release build reads test switches"; exit 1; fi
echo "release build has no test switches"
echo "### end-to-end under Wine"
bash tests/wine_test.sh
