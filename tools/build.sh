#!/bin/bash
# tools/build.sh -- build/musictrack.asi: src/*.cpp cross-built as a 32-bit MSVC-ABI DLL with clang-cl and the MSVC SDK in /opt/msvc
# (MSVC_ROOT), as gta-coop-core's asi-build.sh does. One plugin for every game: it finds Miles by its import names, not by address.
set -e
root="$(cd "$(dirname "$0")/.." && pwd)"
msvc="${MSVC_ROOT:-/opt/msvc}"
v=$(ls "$msvc/vc/tools/msvc" | sort -V | tail -1); k=$(ls "$msvc/kits/10/include" | sort -V | tail -1)
inc=(/imsvc "$msvc/vc/tools/msvc/$v/include" /imsvc "$msvc/kits/10/include/$k/ucrt" /imsvc "$msvc/kits/10/include/$k/um" /imsvc "$msvc/kits/10/include/$k/shared")
lib=("/libpath:$msvc/vc/tools/msvc/$v/lib/x86" "/libpath:$msvc/kits/10/lib/$k/ucrt/x86" "/libpath:$msvc/kits/10/lib/$k/um/x86")
mkdir -p "$root/build"; cd "$root/build"
clang-cl --target=i686-pc-windows-msvc /nologo /O2 /Oy- /MT /EHsc /W3 /GS- -fuse-ld=lld "${inc[@]}" /std:c++17 /D_CRT_SECURE_NO_WARNINGS \
	/LD "$root"/src/*.cpp /Fe:musictrack.asi /link "${lib[@]}" winmm.lib shlwapi.lib /nologo
rm -f *.obj musictrack.lib musictrack.exp
echo "BUILD OK (build/musictrack.asi, $(stat -c %s musictrack.asi) bytes)"
