# Koma for Windows

Port of the Koma v1.2.0 film engine from Metal to Direct3D 12. Original work by the Koma authors,
Apache-2.0; see `LICENSE` and `NOTICE.md` in the repository root. Recipe data in `recipes/v1` is unchanged.

| Path | Contents |
|---|---|
| `shadergen/msl_translate.py` | Turns the original `chromafilm_kernels.metal` into HLSL and into double precision C++. Formulas are never retyped. |
| `engine/cf_engine.cpp` | Port of `engine/src/cf_metal_engine.mm`, same C ABI (`chromafilm_metal.h`) |
| `engine/cf_recipe.cpp` | Port of `engine/src/cf_recipe.mm` without Apple frameworks |
| `engine/gpu_d3d12.cpp`, `engine/gpu_cpu.cpp` | GPU backend and the CPU reference used for checking |
| `appgen/` | Turns the original Objective-C++ application (`app/src`) into C++20 at build time; the originals are not edited |
| `app/` | Foundation runtime, window, WebView2 host, canvas, dialogs, image files, export |
| `ai/` | Prepares the three on-device models (sky, subject, burst similarity); see `ai/README.md` |
| `AGENT.md` | Control by Claude Code, Codex and other MCP clients |
| `raw/` | Builds the original RAW helper and LibRaw as `koma-raw.exe` and a replaceable `libraw-koma.dll` |
| `installer/` | Setup program, packer, portable package |
| `tests/frame/` | Exact checks of the canvas, borders and HEIC; independent check of gain map files |
| `tests/selftest.cpp` | Checks the GPU of another PC against stored results |
| `tests/agent/run.py` | Runs the original agent and MCP tests from `app/tests` |
| `tests/golden.cpp`, `tests/compare.py` | Same cases on macOS and Windows, compared numerically |

Build with Git Bash, MSVC and the Windows SDK: `bash windows/build.sh` (engine), `bash windows/raw/build.sh`, then
`bash windows/app/build.sh`, with `OUT` set to the output folder and `PYTHON` to a Python 3. The original engine renders the
reference data on a GitHub macOS runner (`.github/workflows/golden.yml`).

Installer: `bash windows/installer/build.sh` writes `dist/` with a single setup file and a portable folder with a self test
for other PCs. It uses only what Windows brings along (`cabinet.dll`), needs no administrator and never touches the catalog.

Ported: the whole engine, including grading, masks, mist, histograms, soft proofing, tiled 8/16-bit export and
render versions 1 to 8. The application runs with library, editing, RAW and
JPEG/PNG/TIFF/HEIC export, HDR gain maps, film borders, mounts, date stamps, diptychs, contact sheets, read-only
Lightroom and Capture One catalogs, subject and sky masks, reference matching, automatic grading, burst clustering and all 26 MCP tools.

Different from macOS: borders and mounts use Windows fonts (Consolas, Segoe UI, Segoe Script) for Menlo/SF Mono, SF and Snell
Roundhand; HEIC has 10 bits only if the graphics driver can encode them and 8 otherwise; Apple Vision and Core ML are replaced
as described in `ai/README.md`.

Changes to upstream files: `tools/koma_agent.py` (finds `Koma.exe`), `platform/common/koma_color_space.hpp` (LUT storage moved to the heap) and
`platform/windows/KomaWinDisplayCMS.hpp` (`NOMINMAX`), so the bundled colour test builds and passes on Windows.
