#!/bin/bash
set -e

rm -rf $DEST
mkdir -p $DEST

BRAND_EXE=$(sed -n 's/^BRAND_EXE=//p' "$(dirname "$0")/../brand.env" | tr -d '\r')

#### copy exe ####
cp "$GITHUB_WORKSPACE/build/$BRAND_EXE.exe" $DEST
cp "$GITHUB_WORKSPACE/build/$BRAND_EXE.pdb" $DEST || true

source "$(dirname "$0")/extract_core_artifact.sh"
