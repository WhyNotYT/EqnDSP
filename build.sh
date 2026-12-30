#!/usr/bin/env bash
# Builds in containers; needs only podman.
#   ./build.sh          dist/linux/EqnDSP.vst3
#   ./build.sh windows  dist/windows/EqnDSP.vst3
#   ./build.sh test     the Linux plugin, then runs the DSP tests
#   ./build.sh release  both plugins, and a zip of each
set -euo pipefail
cd "$(dirname "$0")"
target=${1:-linux}

sdks=iPlug2/Dependencies/IPlug
[ -f iPlug2/iPlug2.cmake ] || git submodule update --init --depth 1 iPlug2
[ -d $sdks/VST3_SDK/public.sdk ] || (cd $sdks && ./download-vst3-sdk.sh)

# image, Containerfile, script
in_container() {
  podman build -q -t "$1" - < "$2" > /dev/null
  podman run --rm --security-opt label=disable -v "$PWD:$PWD" -w "$PWD" "$1" bash -ec "$3"
}

linux() {
  in_container eqndsp Containerfile '
    cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release -DIPLUG_DEPLOY_PLUGINS=OFF > build.log || { cat build.log; exit 1; }
    ninja -C build EqnDSP-vst3 '"${1:-}"'
    rm -rf dist/linux && mkdir -p dist/linux && cp -rL build/out/EqnDSP.vst3 dist/linux/ && strip dist/linux/EqnDSP.vst3/Contents/*/*.so
    '"${1:+build/$1}"
}

windows() {
  in_container eqndsp-windows Containerfile.windows '
    cmake -G Ninja -B build-win -DCMAKE_BUILD_TYPE=Release -DIPLUG_DEPLOY_PLUGINS=OFF -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_SYSTEM_PROCESSOR=AMD64 \
      -DCMAKE_{C_COMPILER=x86_64-w64-mingw32-gcc,CXX_COMPILER=x86_64-w64-mingw32-g++,RC_COMPILER=/compat/bin/windres} \
      -DCMAKE_{C,CXX}_FLAGS="-isystem /compat/include" -DCMAKE_{MODULE,EXE}_LINKER_FLAGS=-L/compat/lib > build.log 2>&1 || { cat build.log; exit 1; }
    ninja -C build-win EqnDSP-vst3
    rm -rf dist/windows && mkdir -p dist/windows/EqnDSP.vst3 && cp -r build-win/out/EqnDSP.vst3/Contents dist/windows/EqnDSP.vst3/
    x86_64-w64-mingw32-strip dist/windows/EqnDSP.vst3/Contents/*/*.vst3'
}

# platform, install folder
package() {
  local version dir
  version=$(sed -n 's/^project(.* VERSION \(.*\))/\1/p' CMakeLists.txt)
  dir=EqnDSP-$version-$1-x86_64
  rm -rf "dist/$dir" "dist/$dir.zip" && mkdir "dist/$dir"
  cp -r "dist/$1/EqnDSP.vst3" "dist/$dir/"
  printf 'EqnDSP %s\n\nCopy the EqnDSP.vst3 folder to\n\n    %s\n\nthen rescan plugins in your DAW. EqnDSP is an effect, by WhyNotYT.\n' "$version" "$2" > "dist/$dir/INSTALL.txt"
  for file in LICENSE iPlug2/LICENSE.txt $sdks/VST3_SDK/LICENSE.txt iPlug2/Dependencies/IGraphics/NanoVG/LICENSE.txt resources/fonts/JetBrainsMono-OFL.txt; do
    printf '======== %s ========\n\n' "$file"; cat "$file"; echo
  done > "dist/$dir/LICENSES.txt"
  sed -n '1,/^\*\/\|\*\/$/p' exprtk.hpp >> "dist/$dir/LICENSES.txt"
  podman run --rm --security-opt label=disable -v "$PWD:$PWD" -w "$PWD/dist" eqndsp cmake -E tar cf "$dir.zip" --format=zip "$dir"
  rm -r "dist/$dir"
  echo "dist/$dir.zip"
}

case $target in
  linux) linux ;;
  windows) windows ;;
  test) linux EquationTest ;;
  release)
    linux
    windows
    package linux '~/.vst3'
    package windows 'C:\Program Files\Common Files\VST3' ;;
  *) sed -n '2,6s/^# *//p' "$0"; exit 1 ;;
esac
