#!/bin/bash
# Builds the Windows app into $OUT/app (run windows/build.sh and windows/raw/build.sh first). Run from Git Bash.
set -e
cd "$(dirname "$0")/../.."
OUT="$(realpath -m "${OUT:-windows/build}")"; VCVARS="${VCVARS:-C:\\BuildTools\\VC\\Auxiliary\\Build\\vcvars64.bat}"; PY="${PYTHON:-python}"
APP="$OUT/app"; G="$OUT/appgen"; O="$OUT/appobj"; mkdir -p "$G" "$O" "$APP/web"
"$PY" windows/appgen/generate.py app/src "$G"
"$PY" windows/app/icon.py "$O/koma.ico"
w() { cygpath -w "$1"; }
INC="/I\"$(w "$G")\" /I\"$(w "$OUT/gen")\" /Iengine\\include /Iwindows\\engine /Iwindows\\app"
FLAGS="/nologo /std:c++20 /O2 /EHsc /utf-8 /bigobj /W3 /wd4244 /wd4267 /wd4305 /wd4838 /wd4018 /wd4477 /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS"
cat > "$O/build.bat" <<BAT
@call "$VCVARS" >nul
@rc /nologo /i "$(w "$O")" /i windows\\app /fo "$(w "$O/koma.res")" windows\\app\\koma.rc || exit /b 1
@cl $FLAGS /MP6 /c $INC /Fo"$(w "$O")\\\\" windows\\app\\*.cpp platform\\common\\*.cpp platform\\windows\\*.cpp windows\\engine\\*.cpp || exit /b 1
@link /nologo /SUBSYSTEM:WINDOWS /STACK:8388608 /MANIFEST:NO /OUT:"$(w "$APP/Koma.exe")" "$(w "$O")\\*.obj" "$(w "$O/koma.res")" windows\\third_party\\webview2\\WebView2Loader.dll.lib d3d12.lib d3d11.lib dxgi.lib dcomp.lib d3dcompiler.lib dwmapi.lib windowscodecs.lib bcrypt.lib crypt32.lib winsqlite3.lib comctl32.lib shell32.lib shlwapi.lib ole32.lib oleaut32.lib user32.lib gdi32.lib advapi32.lib windowsapp.lib mscms.lib uuid.lib
BAT
cmd //c "$(w "$O/build.bat")"
"$PY" windows/app/web.py app/web "$APP/web"
cp windows/app/web/* "$APP/web/"
mkdir -p "$APP/recipes" "$APP/shaders" "$APP/licenses"
cp -r recipes/v1 "$APP/recipes/"
cp "$OUT"/gen/hlsl/*.cso "$OUT/gen/hlsl/writes.txt" "$APP/shaders/"
cp windows/third_party/webview2/WebView2Loader.dll "$APP/"
cp LICENSE NOTICE.md SPEKTRAFILM_LICENSE.txt "$APP/licenses/"
cp vendor/LICENSE.LGPL "$APP/licenses/LibRaw-LICENSE.LGPL"; cp vendor/COPYRIGHT "$APP/licenses/LibRaw-COPYRIGHT"; cp vendor/SOURCE.md "$APP/licenses/LibRaw-SOURCE.md"
cp windows/app/licenses/* "$APP/licenses/"
cp vendor/skyseg/LICENSE "$APP/licenses/SkySegmentation-LICENSE"; cp vendor/skyseg/SOURCE.md "$APP/licenses/SkySegmentation-SOURCE.md"
# On-device models. The two downloads are described in windows/ai/README.md; without them the matching feature reports that it is unavailable.
M="${MODELS:-$OUT/models}"; mkdir -p "$APP/models"
[ -f "$APP/models/sky.onnx" ] || "$PY" windows/ai/sky_onnx.py vendor/skyseg/SkySegmentation.mlpackage "$APP/models/sky.onnx"
for m in birefnet:subject dinov2:similar; do
  [ -f "$APP/models/${m#*:}.onnx" ] || [ ! -f "$M/${m%:*}/model.onnx" ] || "$PY" windows/ai/onnx_edit.py ${m%:*} "$M/${m%:*}/model.onnx" "$APP/models/${m#*:}.onnx"
done
