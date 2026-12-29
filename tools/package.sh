#!/usr/bin/env bash
set -euo pipefail
bin=$1
sdk=$2
case "$(uname -s)" in
    Darwin) platform=macos; suffix=msl; export COPYFILE_DISABLE=1 ;;
    Linux)  platform=linux; suffix=spv ;;
    *) echo "Unsupported package host" >&2; exit 1 ;;
esac
archive="Grenville-$platform-$(uname -m).tar.gz"

# Stage a fresh runtime so editor binaries, local map links and obsolete
# assets from a previous build can never enter the archive.
mkdir -p dist
stage=$(mktemp -d "$PWD/dist/.package.XXXXXXXX")
trap 'rm -rf -- "$stage"' EXIT
game="$stage/Grenville"
mkdir -p "$game/maps"
install -m644 maps/grenville.glb maps/grenville.rooms "$game/maps/"
"$bin/grenville" --check-lighting "$game/maps/grenville.glb"
cp "$bin/grenville" README.md ENGINE_NOTES.md ASSET_IMPORT.md "$game/"
cp -R assets "$game/"
# A development prefix may contain stale shaders for another backend.
mkdir -p "$game/shaders"
cp "$sdk"/bin/shaders/*."$suffix" "$bin/shaders/ground_mist.frag.$suffix" "$game/shaders/"
cp -R "$sdk/bin/assets/audio" "$game/assets/"
# Older development SDKs may have left source fonts in this prefix.
mkdir -p "$game/assets/ui/names"
cp "$sdk"/bin/assets/ui/{type.r8,FONT-LICENSE} "$game/assets/ui/"
cp "$sdk"/bin/assets/ui/names/{names.fwn,LICENSE-*.txt} "$game/assets/ui/names/"
if [[ -f "$sdk/bin/assets/ui/names/cjk.fwn" ]]; then
    cp "$sdk/bin/assets/ui/names/cjk.fwn" "$game/assets/ui/names/"
fi
cp -R "$sdk/licenses" "$game/"
tar --exclude=Grenville/assets/motion.glb -C "$stage" -czf "$stage/$archive" Grenville
cp -R "$game" dist/
# Clean up the obsolete generated sidecar when refreshing an older package.
rm -f -- dist/Grenville/maps/grenville.lighting
mv "$stage/$archive" dist/
echo "Packaged dist/$archive"
