#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
python3 scripts/build.py --fetch-only
node --check app/html/app.js
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
g++ -std=c++17 -Wall -Wextra -Werror -pedantic -pthread -Iapp -Ivendor \
    app/detector.cpp app/runtime.cpp tests/detector_test.cpp -o "$tmp/test"
"$tmp/test"
