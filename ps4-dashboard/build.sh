#!/bin/sh
# Builds the PS4 package in Docker, so no local toolchain is needed. The
# image (OpenOrbis toolchain, clang 18) is built from docker/ the first time.
set -e
cd "$(dirname "$0")"
IMAGE=ps4-dashboard-oo:v0.5.4
if ! docker image inspect "$IMAGE" >/dev/null 2>&1; then
	docker build --platform linux/amd64 -t "$IMAGE" docker
fi
exec docker run --rm --platform linux/amd64 \
	-v "$PWD":/src -w /src \
	"$IMAGE" make "$@"
