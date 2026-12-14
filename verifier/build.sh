#!/usr/bin/env bash
# The WebAssembly verifier: the same rules, so anyone can check a score without this game's code.
set -euo pipefail
cd "$(dirname "$0")"
GAME_SRC="$PWD/../core/src/tower.cpp $PWD/spec_entry.cpp" GAME_INC="$PWD/../core/src" NAME=${NAME:-logos-tower} OUT=${OUT:-$PWD/out} \
    "${GAMEKIT:-$PWD/../../gamekit}/sdk/wasm/build.sh"
