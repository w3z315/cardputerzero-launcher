#!/bin/sh
# Cross-build for arm64 in Docker or Podman and write dist/cardputerzero-launcher_<version>_arm64.deb.
set -eu
cd "$(dirname "$0")"
VERSION="${1:-$(sed -n 's/^#define VERSION "\(.*\)"/\1/p' src/main.c)}"
DOCKER="${DOCKER:-$(command -v docker || command -v podman)}"
IMAGE=cardputerzero-launcher-build
"$DOCKER" build -q -t "$IMAGE" packaging >/dev/null
"$DOCKER" run --rm -v "$PWD":/src:Z "$IMAGE" sh /src/packaging/build-deb.sh "$VERSION"
ls -l "dist/cardputerzero-launcher_${VERSION}_arm64.deb"
