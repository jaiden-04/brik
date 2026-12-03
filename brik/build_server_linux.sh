#!/usr/bin/env bash
# Builds BrikServer and BrikBot for Linux (x86-64, SSE4.2 baseline) into dist-linux/.
# Needs: build-essential cmake (and ninja-build, optional).
# Usage: ./build_server_linux.sh [--clean]
set -euo pipefail

root="$(cd "$(dirname "$0")" && pwd)"
build="$root/build-linux"
dist="$root/dist-linux"

if [[ "${1:-}" == "--clean" ]]; then rm -rf "$build"; fi

generator=()
if command -v ninja >/dev/null; then generator=(-G Ninja); fi

cmake -S "$root" -B "$build" "${generator[@]}" \
  -DCMAKE_BUILD_TYPE=Release \
  -DBRIK_BUILD_PLAYER=OFF \
  -DBRIK_BUILD_SERVER=ON \
  -DBRIK_PORTABLE_CPU=ON
cmake --build "$build" --target brik_server brik_bot --parallel
cmake --install "$build" --prefix "$dist"

echo "Built $dist/BrikServer and $dist/BrikBot"
