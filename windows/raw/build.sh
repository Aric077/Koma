#!/bin/bash
# Builds libraw-koma.dll (LGPL 2.1, replaceable) and koma-raw.exe from the pinned LibRaw source in vendor/.
set -e
cd "$(dirname "$0")/../.."
OUT="$(realpath -m "${OUT:-windows/build}")"; VCVARS="${VCVARS:-C:\\BuildTools\\VC\\Auxiliary\\Build\\vcvars64.bat}"
zip=vendor/LibRaw-42f89c16.zip; src="$OUT/raw/LibRaw-42f89c165763272a5482a254c446337f8048e0df"
echo "95a5c092fd12c16359b8a13afac58bf1b4aaad50e27d2c9221f275c496b79ca2  $zip" | sha256sum -c - >/dev/null
mkdir -p "$OUT/raw/obj" "$OUT/app"
[[ -d "$src" ]] || unzip -q "$zip" -d "$OUT/raw"
find "$src/src" -name '*.cpp' ! -name '.*' ! -name '*_ph.cpp' -exec cygpath -w {} \; | sed 's/.*/"&"/; s/\\/\\\\/g' > "$OUT/raw/files.rsp"
w() { cygpath -w "$1"; }
cat > "$OUT/raw/build.bat" <<BAT
@call "$VCVARS" >nul
@cd /d "$(w "$OUT/raw/obj")"
@if exist "$(w "$OUT/app")\\libraw-koma.dll" goto exe
@cl /nologo /std:c++17 /O2 /EHsc /MP6 /w /LD /DWIN32 /DLIBRAW_BUILDLIB /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /I"$(w "$src")" @"$(w "$OUT/raw/files.rsp")" /Fe"$(w "$OUT/app/libraw-koma.dll")" ws2_32.lib /link /IMPLIB:"$(w "$OUT/raw/libraw-koma.lib")" >build.log || (type build.log & exit /b 1)
:exe
@cl /nologo /std:c++20 /O2 /EHsc /w /DWIN32 /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /I"$(w "$src")" /I"$(w "$PWD/windows/raw")" "$(w "$PWD/raw/main.cpp")" /Fe"$(w "$OUT/app/koma-raw.exe")" "$(w "$OUT/raw/libraw-koma.lib")" /link /MANIFEST:EMBED /MANIFESTINPUT:"$(w "$PWD/windows/app/utf8.manifest")"
BAT
cmd //c "$(w "$OUT/raw/build.bat")"
