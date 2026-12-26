#!/bin/bash
# Generates shaders and CPU kernels, then builds the comparison tool. Run from Git Bash.
# Output goes to $OUT (default: windows/build).
set -e
cd "$(dirname "$0")"
OUT="$(realpath -m "${OUT:-build}")"; VCVARS="${VCVARS:-C:\\BuildTools\\VC\\Auxiliary\\Build\\vcvars64.bat}"
mkdir -p "$OUT/gen" "$OUT/obj"
python shadergen/msl_translate.py ../engine/shaders/chromafilm_kernels.metal "$OUT/gen"
bash shadergen/build_shaders.sh "$OUT/gen/hlsl"
cat > "$OUT/cl.bat" <<BAT
@call "$VCVARS" >nul
@cl /nologo /std:c++20 /O2 /EHsc /utf-8 /MP6 /W3 /wd4244 /wd4267 /wd4305 /wd4838 /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS ^
 /I"$(cygpath -w "$OUT/gen")" /Iengine /I..\\engine\\include /Fo"$(cygpath -w "$OUT/obj")\\\\" ^
 engine\\*.cpp tests\\golden.cpp /Fe"$(cygpath -w "$OUT/golden.exe")" d3d12.lib dxgi.lib /link /STACK:8388608
BAT
cmd //c "$(cygpath -w "$OUT/cl.bat")"
