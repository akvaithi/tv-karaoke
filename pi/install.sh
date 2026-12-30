#!/bin/bash
# Install or update the Pi from the server: pi/install.sh [ssh host]
# It builds and tests here first, refuses while the box is in use (FORCE=1 overrides), and the Pi puts its last working
# version back if the new one fails its checks.
set -euo pipefail
cd "$(dirname "$0")/.."; H=${1:-karaoke}; S="ssh -o LogLevel=ERROR $H"; mkdir -p pi/build/out
F="-std=c++17 -O2 -ffast-math -fno-finite-math-only -pthread"
for t in engine smart song; do
  g++ $F -w -o pi/build/out/$t-test test/${t}_test.cpp
  pi/build/out/$t-test > pi/build/out/log || { grep FAIL pi/build/out/log; echo "The $t test failed. Nothing was installed."; exit 1; }
done
docker build -q -t karaoke-build pi/build >/dev/null
docker run --rm --memory 2g --network none -u "$(id -u)" -v "$PWD:/src:ro" -v "$PWD/pi/build/out:/out" -w /src karaoke-build \
  aarch64-linux-gnu-g++ $F -mcpu=cortex-a53 -Wall -Wno-misleading-indentation pi/engine/engine.cpp -o /out/engine -lasound
python3 -c 'import ast,glob
for f in glob.glob("pi/server/*.py")+glob.glob("pi/system/*.py"): ast.parse(open(f).read(), f)'
[ -n "${BUILD_ONLY:-}" ] && { echo "Built and tested, not installed."; exit 0; }
$S "FORCE=${FORCE:-} python3 -" < pi/system/idle.py || { echo "Nothing was installed. Try again when nobody is singing."; exit 1; }
tar c pi/server pi/system -C pi/build/out engine | $S 'rm -rf ~/tv-karaoke; mkdir -p ~/tv-karaoke; tar x -C ~/tv-karaoke'
$S 'sudo bash ~/tv-karaoke/pi/system/update.sh'
