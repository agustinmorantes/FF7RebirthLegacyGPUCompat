#!/usr/bin/env bash
# Runs adaptertest.exe under Proton for several adapter orders at once, each in its own folder.
# usage: run_proton_test.sh <Proton folder> [d3d12.dll to test] (default: the build-linux one)
# It uses a temporary prefix, never a game's. Expects GPUs without mesh shaders.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
proton_dir="$(cd "$1" && pwd)"
proton="$proton_dir/proton"
build="$here/../build-linux"
dll="${2:-$build/d3d12.dll}"
tmp="$(mktemp -d)"
export STEAM_COMPAT_DATA_PATH="$tmp/prefix" STEAM_COMPAT_CLIENT_INSTALL_PATH="$tmp" WINEDEBUG="${WINEDEBUG:--all}"
export SteamAppId=0 SteamGameId=0 PROTONFIXES_DISABLE=1 UMU_ID=0
mkdir -p "$tmp/prefix"
trap 'WINEPREFIX="$tmp/prefix/pfx" "$1/files/bin/wineserver" -k 2>/dev/null || true; rm -rf "$tmp"' EXIT
timeout 90 "$proton" run cmd /c exit >"$tmp/setup.log" 2>&1 || { tail -20 "$tmp/setup.log"; exit 1; }
# Each proton launch rewrites the prefix, so the parallel runs start its wine directly.
export WINEPREFIX="$tmp/prefix/pfx" WINEDLLOVERRIDES="d3d12,d3d12core,dxgi=n" WINEFSYNC=1
export LD_LIBRARY_PATH="$1/files/lib:$1/files/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
orders=(0 1 00 010 10) pids=() status=0
for o in "${orders[@]}"; do
    mkdir "$tmp/$o"
    cp "$dll" "$tmp/$o/d3d12.dll"
    cp "$build/adaptertest.exe" "$here/../legacygpu.ini" "$tmp/$o/"
    # An empty emulation shader keeps the "no converted shaders" message box away.
    mkdir "$tmp/$o/legacygpu_shaders" && printf x >"$tmp/$o/legacygpu_shaders/0.emucs7.cso"
    (cd "$tmp/$o" && timeout 45 "$proton_dir/files/bin/wine" ./adaptertest.exe "$o" >out.txt 2>err.txt) &
    pids+=($!)
done
for i in "${!orders[@]}"; do
    code=0; wait "${pids[$i]}" || code=$?
    echo "=== order ${orders[$i]}: exit $code"
    cat "$tmp/${orders[$i]}/out.txt"
    [ "$code" = 0 ] || [ "$code" = 77 ] || { status=1; tail -5 "$tmp/${orders[$i]}/err.txt"; }
    [ -z "${KEEP_LOGS:-}" ] || cp "$tmp/${orders[$i]}/legacygpu.log" "$KEEP_LOGS-${orders[$i]}.log" || true
done
exit $status
