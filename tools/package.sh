#!/usr/bin/env bash
set -euo pipefail
bin=$1
engine=$2
sdk=$3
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
mkdir -p "$game"/{maps,licenses/SDL3}
install -m644 maps/grenville.glb "$game/maps/"
"$bin/grenville" --check-lighting "$game/maps/grenville.glb"
cp "$bin/grenville" README.md ENGINE_NOTES.md ASSET_IMPORT.md "$game/"
cp -R assets "$game/"
# A development prefix may contain stale shaders for another backend.
mkdir -p "$game/shaders/game"
cp "$sdk"/shaders/*."$suffix" "$bin/shaders/ground_mist.frag.$suffix" "$game/shaders/"
cp "$sdk"/shaders/game/*."$suffix" "$game/shaders/game/"
cp -R "$sdk"/assets/{ui,audio,network} "$game/assets/"

(
    cd "$engine/vendor"
    for file in picoquic/LICENSE opus/COPYING stb/LICENSE.txt ltc/LICENSE.txt pcg/LICENSE.txt \
        qu3e/LICENSE.txt recastnavigation/License.txt picoquic_mbedtls/{LICENSE,MBEDTLS-LICENSE}; do
        mkdir -p "$game/licenses/${file%/*}"
        cp "$file" "$game/licenses/$file"
    done
    sed -n '/cgltf is distributed under MIT license/,$p' cgltf/cgltf.h > "$game/licenses/cgltf.txt"
    sed -n '1,/^ \*\//p' picotls/include/picotls.h > "$game/licenses/picotls.txt"
)
cp -R "$engine"/zig-pkg/sdl-*/{LICENSE.txt,LICENSES} "$game/licenses/SDL3/"
tar --exclude=Grenville/assets/motion.glb -C "$stage" -czf "$stage/$archive" Grenville
cp -R "$game" dist/
# Clean up the obsolete generated sidecar when refreshing an older package.
rm -f -- dist/Grenville/maps/grenville.lighting
mv "$stage/$archive" dist/
echo "Packaged dist/$archive"
