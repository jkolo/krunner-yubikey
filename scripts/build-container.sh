#!/bin/bash
# Build the container images with podman.
# Usage: scripts/build-container.sh [builder|test]     (default: test)

set -euo pipefail
cd "$(dirname "$0")/.."

stage="${1:-test}"
image="registry.kolosowscy.pl/krunner-yubikey-oath:$stage-latest"
podman build --target "$stage" --tag "$image" .
echo "Built $image"
