#!/usr/bin/env bash
# Runs the voice engine's tests on the Pi, with made-up mics and no sound: ./test/run.sh [ssh host]
set -euo pipefail; cd "$(dirname "$0")/.."
tar c core test | ssh -o LogLevel=ERROR "${1:-karaoke}" 'd=$(mktemp -d); trap "rm -rf $d" EXIT; tar x -C $d; cd $d; for t in engine smart song; do g++ -std=c++17 -O2 -ffast-math -fno-finite-math-only -mcpu=cortex-a53 -w -pthread -o $t test/${t}_test.cpp && ./$t; echo "$t failures: $?"; done'
