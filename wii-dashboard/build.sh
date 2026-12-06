#!/bin/sh
# Builds boot.dol in Docker: devkitPPC + nightly Rust (see docker/Dockerfile).
# Also writes boot.version, which publish.sh puts next to it on Home
# Assistant for over-the-air updates.
#
#   ./build.sh              boot.dol and boot.version
#   ./build.sh forwarder    forwarder/forwarder.dol, for channel/make_wad.py
set -e
cd "$(dirname "$0")"
docker build -q -t wii-dashboard-build docker >/dev/null
if [ "$1" = forwarder ]; then
    exec docker run --rm -v "$PWD":/src -w /src wii-dashboard-build make -C forwarder
fi
BUILD_ID=$(date +%s)
# Cargo's registry and git checkouts survive between runs in a volume.
docker run --rm -e BUILD_ID="$BUILD_ID" -v "$PWD":/src -v wii-dashboard-cargo:/opt/cargo/registry \
    -v wii-dashboard-git:/opt/cargo/git -w /src wii-dashboard-build sh -c '
    cargo build --release -p wii-dashboard --target powerpc-unknown-eabi.json \
        -Z build-std=core,alloc -Z json-target-spec "$@" &&
    elf2dol target/powerpc-unknown-eabi/release/wii-dashboard.elf boot.dol' sh "$@"
printf 'build=%s\nsize=%s\nsha256=%s\n' "$BUILD_ID" "$(wc -c < boot.dol | tr -d ' ')" \
    "$(shasum -a 256 boot.dol | cut -d' ' -f1)" > boot.version
ls -l boot.dol
