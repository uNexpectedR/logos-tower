#!/usr/bin/env bash
# The rules' and the module surface's tests (no Qt, no Logos SDK). Needs a gamekit checkout:
# GAMEKIT=path (default ../gamekit next to this repository).
set -euo pipefail
cd "$(dirname "$0")/.."
source "${GAMEKIT:-$PWD/../../gamekit}/sdk/test/deps.sh"
OUT=${TMPDIR:-/tmp}/tower_test
g++ -O2 -std=c++17 -Wall -Wextra -Isrc -Igk -I"$GK_SDK/test" -I"$SI" -I"$NJ" -I"$CI" \
    test/game_test.cpp test/bot.cpp src/tower.cpp src/tower_host.cpp "$GK_SDK/test/testkit.cpp" \
    gk/record.cpp gk/check.cpp gk/pow.cpp gk/claim.cpp gk/beacon.cpp gk/session.cpp gk/host.cpp gk/score.cpp gk/board.cpp \
    -L"$SL" -L"$CL" -lsodium -lcurl -pthread -o "$OUT"
LD_LIBRARY_PATH="$SL:$CL" "$OUT" "$@"
