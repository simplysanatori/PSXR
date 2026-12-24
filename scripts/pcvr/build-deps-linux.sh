#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The libraries PSXR's Linux package brings with it, into $PSXR_DEPS (default /opt/psxr-deps): PCSX2's own list
# (Qt 6 and the rest, from source), then PSXR's (build-extra-deps.sh). About an hour on GitHub's machines.
#   scripts/pcvr/build-deps-linux.sh WORKDIR
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
mkdir -p "${1:?usage: build-deps-linux.sh WORKDIR}"
WORK=$(cd "$1" && pwd)
PREFIX=${PSXR_DEPS:-/opt/psxr-deps}
cd "$WORK"
# No build machine paths in what ships.
CFLAGS="-ffile-prefix-map=$WORK/deps-build=deps" CXXFLAGS="-ffile-prefix-map=$WORK/deps-build=deps" \
  CMAKE_POLICY_VERSION_MINIMUM=3.5 "$ROOT/.github/workflows/scripts/linux/build-dependencies-qt.sh" "$PREFIX"
CC=clang-18 CXX=clang++-18 PSXR_WORK=$WORK/extra "$ROOT/scripts/pcvr/build-extra-deps.sh" "$PREFIX"
