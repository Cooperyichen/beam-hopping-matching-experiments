#!/usr/bin/env bash
set -euo pipefail

root=${SNS3_DEFICIT_ROOT:?Set SNS3_DEFICIT_ROOT to the absolute study directory}
base=${SNS3_BASE_ROOT:-$root}
launcher=${SNS3_LAUNCHER_PYTHON:-python3.12}
[[ "$root" == /* && "$base" == /* ]]
source_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../src/sns3" && pwd)
id=${1:?Provide a unique case ID}
shift
[[ "$id" =~ ^[a-zA-Z0-9_-]+$ ]]
run="$root/runs/$id"
mkdir "$run"
data="$run/contrib/satellite/data"
mkdir -p "$data/"{sims,scenarios,additional-input}
stock="$base/ns/contrib/satellite/data"
for path in "$stock/"*; do
    case ${path##*/} in sims|scenarios|additional-input) ;; *) ln -s "$path" "$data/" ;; esac
done
for folder in scenarios additional-input; do
    for path in "$stock/$folder/"*; do
        ln -s "$path" "$data/$folder/"
    done
done
if [[ " $* " == *" --scenario=leo-tlst3-beam-hopping "* ]]; then
    overlay="$base/sources/forecastDVBperspective"
    folder="$data/scenarios/leo-tlst3-beam-hopping"
    mkdir "$folder"
    for path in "$overlay/leo-tlst3-beam-hopping/"*; do
        if [[ ${path##*/} != antennapatterns ]]; then ln -s "$path" "$folder/"; fi
    done
    ln -s "$overlay/SatAntennaGain72BeamsShifted" "$folder/antennapatterns"
fi
export PATH="$root/.venv/bin:$PATH"
cd "$root/ns"
git -C contrib/satellite rev-parse HEAD >"$run/revision.txt"
git -C contrib/satellite status --short >>"$run/revision.txt"
sha256sum build/contrib/satellite/examples/ns3.46-sat-fwd-link-beam-hopping-example-dynamic-optimized \
    build/lib/libns3.46-satellite-optimized.so >"$run/binary-sha256.txt"
(cd "$source_dir" && find model examples -type f -print0 | sort -z | xargs -0 sha256sum) >"$run/overlay.sha256"
(cd contrib/satellite && sha256sum --check --quiet "$run/overlay.sha256")
command=("$launcher" ./ns3 run sat-fwd-link-beam-hopping-example-dynamic --no-build --cwd "$run" --
    --scenario=geo-33E --scheduler=deficit --userBw=330e6 --simTime=+1.5s --planSuperframes=15
    --RngSeed=12345 --RngRun=1 --shape55=1.2 --shape56=1.2 --shape57=1.2
    --ns3::SatEnvVariables::EnableSimInfoOutput=0 "$@")
printf '%q ' "${command[@]}" >"$run/command.txt"
printf '\n' >>"$run/command.txt"
status=0
/usr/bin/time -p timeout "${SNS3_RUN_TIMEOUT:-900s}" "${command[@]}" >"$run/run.log" 2>&1 || status=$?
printf '%s\n' "$status" >"$run/exit-status.txt"
exit "$status"
