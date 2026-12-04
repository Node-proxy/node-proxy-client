#!/bin/bash
# Builds the Windows installer (Inno Setup) from deployment/windows-amd64.
# Usage: VERSION=0.1.0 script/build_installer.sh   (run from the repo root, on Windows with Inno Setup 6)
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
VERSION="${VERSION:-0.0.0}"
NUMERIC="${VERSION%%-*}"
IFS=. read -r MAJOR MINOR PATCH <<< "$NUMERIC"
ISCC="${ISCC:-/c/Program Files (x86)/Inno Setup 6/ISCC.exe}"
MSYS2_ARG_CONV_EXCL="*" "$ISCC" \
  "-DAppVersion=$VERSION" "-DAppVersionMajor=${MAJOR:-0}" "-DAppVersionMinor=${MINOR:-0}" "-DAppVersionPatch=${PATCH:-0}" \
  script/windows_installer.iss
