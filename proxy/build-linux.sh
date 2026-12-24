#!/usr/bin/env bash
# Cross-compiles the proxy DLL on Linux, without Visual Studio or the Windows SDK.
#
# Needs:  llvm-ml (LLVM), vkd3d-compiler (vkd3d), and a MinGW-w64 Clang driver:
#         python3 -m venv .venv && .venv/bin/pip install ziglang
#         CXX="$PWD/.venv/bin/python -m ziglang c++" CC="$PWD/.venv/bin/python -m ziglang cc" proxy/build-linux.sh
#         CC/CXX default to "zig cc" / "zig c++".
# Output: proxy/build-linux/d3d12.dll and legacygpu.ini. proxy/build-linux/adaptertest.exe is a
#         multi-GPU regression test (test/run_proton_test.sh); proxytest is only built by build.cmd.
set -euo pipefail
cd "$(dirname "$0")"
read -ra cc <<<"${CC:-zig cc}"
read -ra cxx <<<"${CXX:-zig c++}"
out=build-linux
mkdir -p "$out/gen" "$out/obj"

vkd3d-compiler -x hlsl -b dxbc-tpf -p cs_5_0 -e main -o "$out/gen/empty_cs.dxbc" shaders/empty_cs.hlsl
{
    echo 'static const unsigned char g_emptyCS[] = {'
    od -An -v -tu1 "$out/gen/empty_cs.dxbc" | sed -E 's/ +([0-9]+)/\1,/g'
    echo '};'
} >"$out/gen/empty_cs.h"

flags=(-target x86_64-windows-gnu -O2 -DNDEBUG -DWIN32_LEAN_AND_MEAN -DNOMINMAX
       -fno-sanitize=undefined -I"$out/gen" -Isrc)
objs=() jobs=()
for f in proxy hooks meshprof generate; do
    "${cxx[@]}" "${flags[@]}" -std=c++17 -c "src/$f.cpp" -o "$out/obj/$f.o" &
    jobs+=($!)
    objs+=("$out/obj/$f.o")
done
for job in "${jobs[@]}"; do wait "$job"; done
"${cc[@]}" "${flags[@]}" -c src/vtidx.c -o "$out/obj/vtidx.o"
llvm-ml -m64 /nologo /c /Fo"$out/obj/exports.obj" src/exports.asm
objs+=("$out/obj/vtidx.o" "$out/obj/exports.obj")
"${cxx[@]}" -target x86_64-windows-gnu -shared -s -o "$out/d3d12.dll" "${objs[@]}" src/d3d12.def \
    -ldxguid -lgdi32 -luser32 -lkernel32
"${cxx[@]}" "${flags[@]}" -std=c++17 -static test/adapter_test.cpp -o "$out/adaptertest.exe" -ldxguid -ldxgi -ld3d12
cp legacygpu.ini "$out/"
echo "built $PWD/$out/d3d12.dll"
