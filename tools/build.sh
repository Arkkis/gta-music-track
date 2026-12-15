#!/bin/bash
# tools/build.sh -- build/musictrack.asi: src/*.cpp cross-built as a 32-bit MSVC-ABI DLL with clang-cl and the MSVC SDK in /opt/msvc
# (MSVC_ROOT), as gta-coop-core's asi-build.sh does; and build/GTAMusic.exe, the helper that plays the music (helper/), beside it, and musictrack-radio.txt.
# tools/build.sh release: the same into build-release/, without the MUSICTRACK_TEST_* switches (what tools/package.sh ships).
set -e
root="$(cd "$(dirname "$0")/.." && pwd)"
out=build; defs=(/DMUSICTRACK_VERSION=\"$(tr -d '[:space:]' < "$root/VERSION")\")
[ "$1" = release ] && { out=build-release; defs+=(/DMUSICTRACK_RELEASE); }
msvc="${MSVC_ROOT:-/opt/msvc}"
v=$(ls "$msvc/vc/tools/msvc" | sort -V | tail -1); k=$(ls "$msvc/kits/10/include" | sort -V | tail -1)
inc=(/imsvc "$msvc/vc/tools/msvc/$v/include" /imsvc "$msvc/kits/10/include/$k/ucrt" /imsvc "$msvc/kits/10/include/$k/um" /imsvc "$msvc/kits/10/include/$k/shared")
lib=("/libpath:$msvc/vc/tools/msvc/$v/lib/x86" "/libpath:$msvc/kits/10/lib/$k/ucrt/x86" "/libpath:$msvc/kits/10/lib/$k/um/x86")
mkdir -p "$root/$out"; cd "$root/$out"
clang-cl --target=i686-pc-windows-msvc /nologo /O2 /Oy- /MT /EHsc /W3 /GS- -fuse-ld=lld "${inc[@]}" /std:c++17 /D_CRT_SECURE_NO_WARNINGS "${defs[@]}" \
	/LD "$root"/src/*.cpp /Fe:musictrack.asi /link "${lib[@]}" winmm.lib dsound.lib shell32.lib /nologo
llvm-rc -no-preprocess -fo gtamusic.res "$(realpath --relative-to=. "$root/helper/gtamusic.rc")"	# relative: llvm-rc takes /data... for a flag
clang-cl --target=i686-pc-windows-msvc /arch:SSE2 -msse2 /nologo /O2 /MT /EHsc /W3 /GS- -fuse-ld=lld "${inc[@]}" /std:c++17 /D_CRT_SECURE_NO_WARNINGS \
	"$root"/helper/*.cpp gtamusic.res /Fe:GTAMusic.exe /link "${lib[@]}" winmm.lib user32.lib winhttp.lib /subsystem:windows /nologo
cp "$root/musictrack-radio.txt" .
rm -f -- *.obj *.res musictrack.lib musictrack.exp
echo "BUILD OK ($out/musictrack.asi $(stat -c %s musictrack.asi) bytes, $out/GTAMusic.exe $(stat -c %s GTAMusic.exe) bytes)"
