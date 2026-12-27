#!/bin/bash
# Makes $OUT/dist: Koma-Setup-<version>.exe and the portable folder. Run windows/app/build.sh first. From Git Bash.
set -e
cd "$(dirname "$0")/../.."
OUT="$(realpath -m "${OUT:-windows/build}")"; VCVARS="${VCVARS:-C:\\BuildTools\\VC\\Auxiliary\\Build\\vcvars64.bat}"; PY="${PYTHON:-python}"; w() { cygpath -w "$1"; }
V=$(sed -n 's/.*kKomaVersion = "\(.*\)".*/\1/p' windows/app/image_io.cpp); O="$OUT/setupobj"; D="$OUT/dist"; mkdir -p "$O" "$D"
FLAGS="/nologo /std:c++20 /O2 /EHsc /utf-8 /W3 /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS"
cat > "$O/build.bat" <<BAT
@call "$VCVARS" >nul
@cl $FLAGS /Fo"$(w "$O")\\\\" windows\\installer\\setup.cpp "$(w "$OUT/appobj/koma.res")" /Fe"$(w "$O/uninstall.exe")" /link /SUBSYSTEM:WINDOWS /MANIFEST:NO cabinet.lib bcrypt.lib comctl32.lib shell32.lib shlwapi.lib ole32.lib user32.lib advapi32.lib || exit /b 1
@cl $FLAGS /Iengine\\include /Iwindows\\engine /I"$(w "$OUT/gen")" /Fo"$(w "$O")\\\\" windows\\tests\\selftest.cpp "$(w "$OUT/appobj")\\cf_*.obj" "$(w "$OUT/appobj")\\gpu_*.obj" "$(w "$OUT/appobj/inflate.obj")" "$(w "$OUT/appobj/json.obj")" "$(w "$OUT/appobj")\\koma_color*.obj" /Fe"$(w "$O/koma-selftest.exe")" /link d3d12.lib dxgi.lib mfplat.lib mf.lib mfuuid.lib ole32.lib advapi32.lib user32.lib || exit /b 1
BAT
cmd //c "$(w "$O/build.bat")"
P="$D/Koma-$V-portable"; [ -e "$P" ] && { echo "$P exists: move it away first"; exit 1; }
mkdir -p "$P"; cp -r "$OUT/app" "$P/Koma"; mkdir "$P/selftest"; cp windows/tests/*.rgb8 windows/tests/recipes.txt "$P/selftest/"; cp "$O/koma-selftest.exe" "$P/"; cp windows/installer/portable/* "$P/"
[ -f "${REFERENCE:-$OUT/reference.bin}" ] || "$P/koma-selftest.exe" --make "$(w "$OUT/reference.bin")"
cp "${REFERENCE:-$OUT/reference.bin}" "$P/selftest/reference.bin"; echo "Koma keeps its catalog in the folder data beside this file." > "$P/Koma/portable.txt"
S="$O/program-$$"; mkdir "$S"; cp -r "$OUT"/app/* "$S/"; cp "$O/uninstall.exe" "$S/"
"$PY" windows/installer/pack.py "$(w "$O/uninstall.exe")" "$(w "$S")" "$V" "$(w "$D/Koma-Setup-$V.exe")"
