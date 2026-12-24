#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# psxr-version.txt is the one place PSXR's version is written. Fails when it is not x.y.z, or when this is a run
# for a tag (GitHub Actions) that says another version.
set -euo pipefail
V=$(head -n 1 "$(dirname "$0")/../../psxr-version.txt")
echo "$V" | grep -Eqx '[0-9]+\.[0-9]+\.[0-9]+' || { echo "psxr-version.txt: '$V' is not x.y.z" >&2; exit 1; }
if [ "${GITHUB_REF_TYPE:-}" = tag ] && [ "${GITHUB_REF_NAME:-}" != "v$V" ]; then
  echo "the tag ${GITHUB_REF_NAME:-} is not v$V (psxr-version.txt)" >&2
  exit 1
fi
echo "PSXR $V"
