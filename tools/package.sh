#!/bin/bash
# tools/package.sh -- dist/GTA-MusicTrack-<VERSION>.zip, the player's release: scripts/musictrack.asi, scripts/GTAMusic.exe
# from the release build (tools/build.sh release), README.txt, LICENSE.txt and CHANGELOG.txt (plain text, CRLF).
# Refuses while CHANGELOG.md has entries under "## Unreleased" or no "## <VERSION>" section, as gta-coop-core's package.sh does.
# PACKAGE_DRAFT=1: packages anyway, as GTA-MusicTrack-<VERSION>-draft.zip.
set -e
root="$(cd "$(dirname "$0")/.." && pwd)"; cd "$root"
version=$(tr -d '[:space:]' < VERSION)
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "package.sh: VERSION '$version' is not x.y.z" >&2; exit 1; }
unreleased=$(awk '/^## /{s=($0=="## Unreleased")} s && /^- /' CHANGELOG.md)
name="GTA-MusicTrack-$version"
if [ -n "$unreleased" ] || ! grep -qx "## $version" CHANGELOG.md; then
	if [ "$PACKAGE_DRAFT" = 1 ]; then name="$name-draft"
	else echo "package.sh: CHANGELOG.md has entries under Unreleased or no '## $version' section (PACKAGE_DRAFT=1 to package anyway)" >&2; exit 1; fi
fi

# the release build, rebuilt when a source is newer than it
asi=build-release/musictrack.asi
if [ ! -f "$asi" ] || [ -n "$(find src helper tools/build.sh VERSION -newer "$asi" -type f | head -1)" ]; then tools/build.sh release; fi

stage=$(mktemp -d); trap 'rm -rf -- "$stage"' EXIT
mkdir "$stage/scripts"
cp build-release/musictrack.asi build-release/GTAMusic.exe "$stage/scripts/"
sed 's/$/\r/' musictrack-radio.txt > "$stage/scripts/musictrack-radio.txt"
# plain text, CRLF: markdown marks stripped, links as "text (url)"
plain() {
	python3 - "$1" <<'PY'
import re, sys
out = []
for line in open(sys.argv[1], encoding="utf-8").read().split("\n"):
	line = re.sub(r"\[([^\]]+)\]\(([^)]+)\)", r"\1 (\2)", line)
	line = line.replace("**", "").replace("`", "")
	line = re.sub(r"^#{1,6} ", "", line)
	if re.match(r"^\s*\|[\s|:-]+\|\s*$", line): continue
	if line.lstrip().startswith("|"):
		line = "  " + "  ".join(c.strip() for c in line.strip().strip("|").split("|"))
	out.append(line.rstrip())
sys.stdout.write("\r\n".join(out).rstrip("\r\n") + "\r\n")
PY
}
plain README.md > "$stage/README.txt"
plain CHANGELOG.md > "$stage/CHANGELOG.txt"
sed 's/$/\r/' LICENSE > "$stage/LICENSE.txt"

mkdir -p dist; zip="dist/$name.zip"; rm -f -- "$zip"
python3 - "$stage" "$zip" <<'PY'
import os, sys, zipfile
stage, out = sys.argv[1:3]
with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
	for rel in ["scripts/musictrack.asi", "scripts/GTAMusic.exe", "scripts/musictrack-radio.txt", "README.txt", "LICENSE.txt", "CHANGELOG.txt"]:
		zi = zipfile.ZipInfo(rel, date_time=(2026, 1, 1, 0, 0, 0))
		zi.compress_type = zipfile.ZIP_DEFLATED
		zi.external_attr = 0o644 << 16
		z.writestr(zi, open(os.path.join(stage, rel), "rb").read())
PY
echo "package.sh: $zip"
python3 -c "import sys,zipfile; [print('  %8d  %s' % (i.file_size, i.filename)) for i in zipfile.ZipFile(sys.argv[1]).infolist()]" "$zip"
