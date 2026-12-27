#!/bin/bash
# Builds $OUT/frame_test.exe from the objects of the app (run windows/app/build.sh first).
set -e
cd "$(dirname "$0")/../../.."
OUT="$(realpath -m "${OUT:-windows/build}")"; VCVARS="${VCVARS:-C:\\BuildTools\\VC\\Auxiliary\\Build\\vcvars64.bat}"; O="$OUT/appobj"; w() { cygpath -w "$1"; }
mkdir -p "$OUT/frameobj"
cat > "$OUT/frameobj/build.bat" <<BAT
@call "$VCVARS" >nul
@cl /nologo /std:c++20 /O2 /EHsc /utf-8 /W3 /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /Iengine\\include /Iwindows\\engine /Iwindows\\app /Iplatform\\common /Fo"$(w "$OUT/frameobj")\\\\" windows\\tests\\frame\\frame_test.cpp "$(w "$O/frame.obj")" "$(w "$O/graphics.obj")" "$(w "$O/foundation.obj")" "$(w "$O/image_io.obj")" "$(w "$O/heif.obj")" "$(w "$O")\\koma_color*.obj" /Fe"$(w "$OUT/frame_test.exe")" /link windowscodecs.lib bcrypt.lib shlwapi.lib ole32.lib oleaut32.lib user32.lib advapi32.lib shell32.lib mscms.lib windowsapp.lib d3d11.lib
BAT
cmd //c "$(w "$OUT/frameobj/build.bat")"
