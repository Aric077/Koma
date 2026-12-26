#!/bin/bash
# Usage: build_shaders.sh <generated hlsl dir>   Compiles every kernel in parallel.
cd "$1" || exit 1
DXC="${DXC:-/c/Program Files (x86)/Windows Kits/10/bin/10.0.22621.0/x64/dxc.exe}"
one() { "$DXC" -nologo -T cs_6_0 -E main -O3 -Gis -HV 2021 $3 -Fo "$2.cso" "$1.hlsl" >"$2.log" 2>&1 || { echo "FAIL $2"; head -15 "$2.log"; exit 1; }; }
pids=()
for f in k_*.hlsl; do n=${f%.hlsl}; one "$n" "$n" "" & pids+=($!); done
one k_grain_sublayer_accum k_grain_sublayer_accum.night "-D night_grain=true" & pids+=($!)
one k_grain_sublayer_accum k_grain_sublayer_accum.density "-D density_grain=true" & pids+=($!)
for k in k_original k_post_grading; do one $k $k.wide "-D wide_gamut=true" & pids+=($!); done
one k_output_scanner_81 k_output_scanner_81.wide "-D wide_gamut=true" & pids+=($!)
one k_output_paper_wc_81 k_output_paper_wc_81.wide "-D wide_gamut=true" & pids+=($!)
one k_output_paper_wc_81 k_output_paper_wc_81.endura "-D use_endura=true" & pids+=($!)
one k_output_paper_wc_81 k_output_paper_wc_81.endura.wide "-D use_endura=true -D wide_gamut=true" & pids+=($!)
bad=0; for p in "${pids[@]}"; do wait $p || bad=1; done
echo "compiled $(ls *.cso | wc -l) shaders, failed=$bad"; exit $bad
