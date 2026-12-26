#!/bin/bash
# Builds and runs the upstream colour management test with MSVC and the default stack size.
set -e
cd "$(dirname "$0")/../../platform"
OUT="$(realpath -m "${OUT:-../windows/build}")/cms"; VCVARS="${VCVARS:-C:\\BuildTools\\VC\\Auxiliary\\Build\\vcvars64.bat}"
mkdir -p "$OUT"
cat > "$OUT/cl.bat" <<BAT
@call "$VCVARS" >nul
@cl /nologo /std:c++17 /O2 /EHsc /W4 /utf-8 /I. tests\\test_platform_cms.cpp common\\koma_color_space.cpp ^
 windows\\KomaWinDisplayCMS.cpp android\\KomaAndroidColor.cpp /Fo"$(cygpath -w "$OUT")\\\\" /Fe"$(cygpath -w "$OUT/test.exe")"
BAT
cmd //c "$(cygpath -w "$OUT/cl.bat")"
"$OUT/test.exe"
