#!/usr/bin/env bash
set -euo pipefail

root=${1:?Usage: bash bootstrap.sh NEW_ABSOLUTE_ROOT}
[[ "$root" == /* ]]
launcher=${SNS3_LAUNCHER_PYTHON:-python3.12}
uv=${SNS3_UV:-uv}
jobs=${SNS3_BUILD_JOBS:-10}
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)

checkout_pin() {
    local url=$1 revision=$2 directory=$3 depth=${4:-shallow}
    git init -q "$directory"
    git -C "$directory" remote add origin "$url"
    if [[ "$depth" == full ]]; then
        git -C "$directory" fetch origin "$revision"
    else
        git -C "$directory" fetch --depth=1 origin "$revision"
    fi
    git -C "$directory" switch --detach "$revision"
}

"$launcher" -c 'import sys; assert sys.version_info[:2] == (3, 12)'
mkdir "$root"
mkdir "$root/logs" "$root/sources" "$root/runs"
checkout_pin https://gitlab.com/nsnam/ns-3-dev.git ea50b72ab79b1ec5912c66d5b384effa829f18bc "$root/ns"
ns="$root/ns"
sat="$ns/contrib/satellite"
checkout_pin https://github.com/YektaDemirci/sns3_dynamic_bh.git 34c9c50fe0fe186b60cca82bdeba085273ddfe79 "$sat" full
cp -R "$here/../../src/sns3/model" "$here/../../src/sns3/examples" "$sat/"
git -C "$sat" submodule update --init --depth=1
checkout_pin https://github.com/sns3/traffic.git 2710ed71c2cba9d92940bdf53ad85159504329d9 "$ns/contrib/traffic"
checkout_pin https://github.com/sns3/stats.git 003f6a29ce74808d0b2579fd16a9718f793f5bfe "$ns/contrib/magister-stats"
checkout_pin https://github.com/YektaDemirci/forecastDVBperspective.git 118bcd834217767f2bac8dccdd08ad6e196dbf78 "$root/sources/forecastDVBperspective"

"$uv" venv "$root/.venv" --python "$launcher"
"$uv" pip install --python "$root/.venv/bin/python" cmake==3.28.3 ninja==1.13.0
export PATH="$root/.venv/bin:$PATH"
cd "$ns"
"$launcher" ./ns3 configure --build-profile=optimized --enable-examples --enable-modules=satellite,magister-stats --enable-logs --disable-werror \
    >"$root/logs/configure.log" 2>&1
/usr/bin/time -p "$launcher" ./ns3 build sat-fwd-link-beam-hopping-example-dynamic -j "$jobs" \
    >"$root/logs/build.log" 2>&1
