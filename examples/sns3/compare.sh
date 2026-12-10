#!/usr/bin/env bash
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=${SNS3_DEFICIT_ROOT:?Set SNS3_DEFICIT_ROOT}
mkdir -p "$root/fixtures"
cp -n "$here/fixtures/geo8-exclusive-cell1.txt" "$root/fixtures/"
cmp "$here/fixtures/geo8-exclusive-cell1.txt" "$root/fixtures/geo8-exclusive-cell1.txt"
common=(--cellCount=8 --cardinality=2 --utPerCell=3 --offeredRate=4Mbps --simTime=+1.501s)
bash "$here/run-case.sh" geo8-witness-01-deficit --scheduler=deficit "${common[@]}"
bash "$here/run-case.sh" geo8-witness-01-global-deficit --scheduler=global-deficit "${common[@]}" \
    --compatibilityFile="$root/fixtures/geo8-exclusive-cell1.txt"
python3 "$here/../../tests/sns3/audit_global.py" "$root"
