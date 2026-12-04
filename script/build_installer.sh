#!/bin/bash
# Builds the Windows installer (Inno Setup) from deployment/windows-amd64 with the identity from brand.env.
# Usage: VERSION=0.1.0 script/build_installer.sh   (run from the repo root, on Windows with Inno Setup 6)
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
while IFS='=' read -r key value; do
  [[ "$key" =~ ^BRAND_[A-Z_]+$ ]] && printf -v "$key" '%s' "${value%$'\r'}"
done < brand.env
VERSION="${VERSION:-0.0.0}"
NUMERIC="${VERSION%%-*}"
IFS=. read -r MAJOR MINOR PATCH <<< "$NUMERIC"
ISCC="${ISCC:-/c/Program Files (x86)/Inno Setup 6/ISCC.exe}"
MSYS2_ARG_CONV_EXCL="*" "$ISCC" \
  "-DAppName=$BRAND_NAME" "-DAppExe=$BRAND_EXE" "-DCoreExe=$BRAND_CORE_EXE" "-DBrandId=$BRAND_ID" \
  "-DPublisher=$BRAND_COMPANY" "-DAppIdGuid=$(tr -d '{}' <<< "$BRAND_INSTALLER_APPID")" \
  "-DAppVersion=$VERSION" "-DAppVersionMajor=${MAJOR:-0}" "-DAppVersionMinor=${MINOR:-0}" "-DAppVersionPatch=${PATCH:-0}" \
  script/windows_installer.iss
